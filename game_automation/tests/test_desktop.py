"""Run only on an idle interactive desktop; input targets the owned fixture window."""
import argparse
import ctypes
import json
from pathlib import Path
import queue
import subprocess
import tempfile
import threading
import time
import uuid


class Events:
    """Drain each pipe continuously and retain a bounded transcript for failure evidence."""
    def __init__(self, process):
        self.queue = queue.Queue()
        self.history = []

        def reader():
            for line in process.stdout:
                event = json.loads(line)
                self.history.append(event)
                self.queue.put(event)
            self.queue.put(None)

        self.thread = threading.Thread(target=reader, daemon=True)
        self.thread.start()

    def wait(self, predicate, seconds=15, watched=None):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if watched and watched.poll() is not None:
                raise RuntimeError("Runner exited before input; inspect durable result.json")
            try:
                event = self.queue.get(timeout=min(.2, max(.01, end - time.monotonic())))
            except queue.Empty:
                continue
            if event is None:
                raise RuntimeError("Child closed stdout: " + json.dumps(self.history[-5:]))
            if predicate(event):
                return event
        raise TimeoutError("Missing fixture event")


def write_json(path, value):
    Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2), "utf-8")


def run(args):
    """Verify actual input receipts, desktop exclusion and parent release after worker kill."""
    root = Path(args.output).resolve()
    root.mkdir(parents=True, exist_ok=False)
    title = "GameAutomationFixture-" + uuid.uuid4().hex
    stderr = (root / "stderr.log").open("w", encoding="utf-8")
    fixture = subprocess.Popen([str(Path(args.fixture).resolve()), title], stdout=subprocess.PIPE,
                               stderr=stderr, text=True, encoding="utf-8")
    fixture_events = Events(fixture)
    parent = None
    try:
        fixture_events.wait(lambda event: event["type"] == "ready")
        package = root / "input.gcase"
        package.mkdir()
        write_json(package / "manifest.json", dict(schemaVersion=1, engineApiVersion=1,
            capabilityVersion=1, gameId="fixture", id="input", entry="main.ac", recovery="recovery.ac",
            target=dict(title=title, match="exact", processId=fixture.pid),
            timeouts=dict(startup=10000, entry=60000, attempt=90000, cancelGrace=100)))
        write_json(package / "case.json", dict(source=dict(type="window"), params={}))
        (package / "main.ac").write_text('call("game","click",{x:60,y:60});' + chr(10) +
            'call("game","keyDown",{code:"F24"});' + chr(10) +
            'call("game","log",{text:"held"}); call("game","sleep",{ms:50000});', "utf-8")
        (package / "recovery.ac").write_text('call("game","capture",{});' + chr(10) +
            'call("game","assert",{condition:true,message:"owned fixture remains bound"});', "utf-8")
        command = [str(Path(args.runner).resolve()), "--run", str(package), "--output",
                   str(root / "results"), "--allow-input"]
        parent = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=stderr, text=True, encoding="utf-8")
        events = Events(parent)
        started = events.wait(lambda event: event["type"] == "workerStarted")
        fixture_events.wait(lambda event: event["type"] == "click", watched=parent)
        fixture_events.wait(lambda event: event["type"] == "keyDown" and event["value"] == 0x87)
        # A second parent must be rejected before it can bind a worker or emit input.
        contender = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", timeout=10)
        if contender.returncode != 5:
            raise AssertionError("Desktop lease did not reject contender: " + contender.stdout)
        events.wait(lambda event: event["type"] == "worker" and
                    event["event"].get("text") == "held")
        # Terminate only the owned worker, leaving the supervising parent and fixture alive.
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.OpenProcess.restype = ctypes.c_void_p
        kernel.TerminateProcess.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        handle = kernel.OpenProcess(1, False, started["pid"])
        if not handle or not kernel.TerminateProcess(handle, 99):
            raise ctypes.WinError(ctypes.get_last_error())
        kernel.CloseHandle(handle)
        fixture_events.wait(lambda event: event["type"] == "keyUp" and event["value"] == 0x87)
        summary = events.wait(lambda event: event["type"] == "summary")
        code = parent.wait(timeout=10)
        report = json.loads(Path(summary["summaryPath"]).read_text("utf-8"))
        if code != 6 or report["attempts"][0]["failure"]["kind"] != "worker_crash":
            raise AssertionError(report)
        recovery = list(Path(summary["resultDirectory"]).rglob("recovery/result.json"))
        if len(recovery) != 1 or json.loads(recovery[0].read_text("utf-8"))["exitCode"] != 0:
            raise AssertionError("Recovery worker did not restore owned fixture baseline")
        if ctypes.windll.user32.GetAsyncKeyState(0x87) & 0x8000:
            raise AssertionError("F24 remains down")
        write_json(root / "report.json", dict(passed=True, capture=True, actualClickReceipt=True,
            desktopLease=True, workerCrash=True, actualKeyUpReceipt=True, recoveryWorker=True,
            scope="Owned Win32 fixture, not game compatibility", fixtureEvents=fixture_events.history))
        print("Desktop fixture: capture, click, exclusion, crash release and recovery passed")
    except Exception as error:
        results = []
        for path in (root / "results").rglob("result.json"):
            results.append(json.loads(path.read_text("utf-8")))
        blocked = any(item.get("exitCode") == 5 for item in results)
        write_json(root / "report.json", dict(passed=False, blockedByEnvironment=blocked,
            message=str(error), results=results, fixtureEvents=fixture_events.history))
        if blocked:
            print("Desktop fixture blocked by environment; see report.json for native error")
            return 5
        raise
    finally:
        if parent and parent.poll() is None:
            parent.stdin.write(json.dumps(dict(type="cancel")) + chr(10))
            parent.stdin.flush()
            try:
                parent.wait(timeout=10)
            except subprocess.TimeoutExpired:
                parent.kill()
                parent.wait(timeout=5)
        fixture.terminate()
        fixture.wait(timeout=5)
        stderr.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runner", required=True)
    parser.add_argument("--fixture", required=True)
    parser.add_argument("--output", required=True)
    raise SystemExit(run(parser.parse_args()) or 0)
