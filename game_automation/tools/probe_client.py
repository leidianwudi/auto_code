"""Bounded JSONL client shared by offline evaluation and regression tools."""
import json
from pathlib import Path
import queue
import subprocess
import threading


class ProbeClient:
    """Keep one offline model session alive; kill it if a request stops responding."""
    def __init__(self, runner, package, models_root=None, timeout=30, stderr=None):
        self.timeout = timeout
        self.sequence = 0
        arguments = [str(Path(runner).resolve()), "--probe-session", str(Path(package).resolve())]
        if models_root:
            arguments += ["--models-root", str(Path(models_root).resolve())]
        self.process = subprocess.Popen(arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=stderr, text=True, encoding="utf-8", bufsize=1)
        self.events = queue.Queue(maxsize=128)

        def read_events():
            try:
                for line in self.process.stdout:
                    if len(line.encode("utf-8")) > 65537:
                        raise ValueError("Oversized probe event")
                    self.events.put(json.loads(line), timeout=1)
            except Exception as error:
                self.events.put(error, timeout=1)
            finally:
                self.events.put(EOFError("Probe process closed stdout"), timeout=1)

        self.reader = threading.Thread(target=read_events, daemon=True)
        self.reader.start()
        try:
            if self.receive().get("type") != "probeReady":
                raise ValueError("Missing probeReady handshake")
        except Exception:
            self.close()
            raise

    def receive(self):
        """Timeout covers blocked native inference, not only script cancellation."""
        try:
            event = self.events.get(timeout=self.timeout)
        except queue.Empty:
            self.close()
            raise TimeoutError("Probe request exceeded timeout") from None
        if isinstance(event, Exception):
            raise event
        return event

    def probe(self, image, action="detect", args=None):
        """Return the matching reply; failed requests remain explicit errors."""
        self.sequence += 1
        request_id = str(self.sequence)
        request = dict(type="probe", requestId=request_id, image=str(Path(image).resolve()),
                       action=action, args=args or {})
        self.process.stdin.write(json.dumps(request, ensure_ascii=False) + chr(10))
        self.process.stdin.flush()
        event = self.receive()
        if event.get("type") != "probeResult" or event.get("requestId") != request_id:
            raise ValueError("Unexpected probe reply identity")
        if event.get("exitCode") != 0:
            raise RuntimeError(json.dumps(event, ensure_ascii=False))
        return event

    def close(self):
        """Graceful EOF first; the owned offline child can then be killed safely."""
        if self.process.poll() is None:
            try:
                self.process.stdin.close()
                self.process.wait(timeout=2)
            except (OSError, subprocess.TimeoutExpired):
                self.process.kill()
                self.process.wait(timeout=2)
        self.process.stdout.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
