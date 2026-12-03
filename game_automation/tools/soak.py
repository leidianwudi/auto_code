"""Run one real worker continuously and sample its parent/worker memory for a bounded duration."""
import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import shutil
import subprocess
import threading
import time


class Memory(ctypes.Structure):
    """PSAPI counters for a single process, never a game process."""
    _fields_ = [("cb", wintypes.DWORD), ("pageFaults", wintypes.DWORD)] + [
        (field, ctypes.c_size_t) for field in (
            "peakWorkingSet", "workingSet", "quotaPeakPaged", "quotaPaged",
            "quotaPeakNonPaged", "quotaNonPaged", "pagefile", "peakPagefile", "privateBytes")]


def counters(pid):
    """Sample a framework process through read-only operating-system accounting."""
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    psapi = ctypes.WinDLL("psapi")
    psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]
    handle = kernel.OpenProcess(0x0400 | 0x0010, False, pid)
    if not handle:
        return {}
    try:
        memory = Memory()
        memory.cb = ctypes.sizeof(memory)
        if not psapi.GetProcessMemoryInfo(handle, ctypes.byref(memory), memory.cb):
            return {}
        count = wintypes.DWORD()
        kernel.GetProcessHandleCount.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        kernel.GetProcessHandleCount(handle, ctypes.byref(count))
        return dict(workingSet=memory.workingSet, privateBytes=memory.privateBytes, handles=count.value)
    finally:
        kernel.CloseHandle(handle)


def prepare(root, seconds, gpu):
    """Create an input-dependent tiny model and an offline case; no game or trained weights."""
    import numpy as np
    import onnx
    from onnx import TensorProto, helper, numpy_helper
    import hashlib
    repo = Path(__file__).resolve().parents[2]
    package = root / "soak.gcase"
    model_dir = root / "models" / "soak"
    package.mkdir(parents=True)
    model_dir.mkdir(parents=True)
    shutil.copyfile(repo / "game_automation/script/examples/offline/template_smoke.gcase/scene.png",
                    package / "scene.png")
    boxes = np.array([[[8,12,24,20,.95,0]]], dtype=np.float32)
    graph = helper.make_graph([
        helper.make_node("ReduceMean", ["images"], ["mean"], axes=[1,2,3], keepdims=0),
        helper.make_node("Constant", [], ["base"], value=numpy_helper.from_array(boxes)),
        helper.make_node("Constant", [], ["mask"], value=numpy_helper.from_array(
            np.array([[[.01,.01,.01,.01,0,0]]], dtype=np.float32))),
        helper.make_node("Mul", ["mean","mask"], ["offset"]),
        helper.make_node("Add", ["base","offset"], ["boxes"])],
        "soak", [helper.make_tensor_value_info("images", TensorProto.FLOAT, [1,3,32,32])],
        [helper.make_tensor_value_info("boxes", TensorProto.FLOAT, [1,1,6])])
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("",17)])
    model.ir_version = 9
    onnx.save(model, model_dir / "model.onnx")
    digest = hashlib.sha256((model_dir / "model.onnx").read_bytes()).hexdigest()
    meta = dict(contractVersion=1, modelVersion="synthetic-soak-v1", file="model.onnx",
                inputLayout="NCHW", inputType="float32", inputSize=32, color="RGB",
                normalization="0_1", letterbox="center_114", outputFormat="xyxy_score_class", classes=["unit"])
    manifest = dict(schemaVersion=1, engineApiVersion=1, capabilityVersion=1, gameId="synthetic",
        id="soak", entry="main.ac", models=dict(detector=dict(id="soak",hash=digest,contractVersion=1)),
        timeouts=dict(startup=30000,entry=(seconds+60)*1000,attempt=(seconds+120)*1000))
    config = dict(source=dict(type="image",path="scene.png"),
                  detector=dict(model="detector",ep="directml",deviceId=gpu))
    for path, value in ((model_dir/"meta.json",meta),(package/"manifest.json",manifest),(package/"case.json",config)):
        path.write_text(json.dumps(value,ensure_ascii=False,indent=2),encoding="utf-8")
    script = 'let start=call("game","now",{}); let next=0; let count=0;\n'
    script += 'while(call("game","now",{}).ms-start.ms < ' + str(seconds*1000) + ') {\n'
    script += 'call("game","capture",{}); let r=call("game","detect",{maxAgeMs:10000});\n'
    script += 'call("game","assert",{condition:r.items.length == 1}); count++;\n'
    script += 'let now=call("game","now",{}); if(now.ms>=next){ let m=call("game","metrics",{}); '
    script += 'call("game","log",{text:JSON.stringify(m)}); next=now.ms+5000;}\n'
    script += 'call("game","sleep",{ms:100}); }\n'
    (package/"main.ac").write_text(script,encoding="utf-8")
    return package


def run(args):
    """Consume protocol continuously, leaving only bounded sample rows and the final report."""
    root = Path(args.output).resolve()
    root.mkdir(parents=True,exist_ok=False)
    package = prepare(root,args.seconds,args.gpu)
    stderr = (root/"stderr.log").open("w",encoding="utf-8")
    process = subprocess.Popen([str(Path(args.runner).resolve()),"--run",str(package),
        "--models-root",str(root/"models"),"--output",str(root/"results")],
        stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=stderr,text=True,encoding="utf-8")
    started = time.monotonic()
    worker_pid = 0
    rows = []
    gpu_rows = []
    summary = {}
    stop = threading.Event()

    def sample():
        """Take framework-only samples while the main thread drains stdout."""
        while not stop.wait(5):
            rows.append(dict(seconds=time.monotonic()-started,parent=counters(process.pid),
                             worker=counters(worker_pid) if worker_pid else {}))
            (root/"samples.json").write_text(json.dumps(rows,indent=2),encoding="utf-8")
    thread = threading.Thread(target=sample)
    thread.start()
    try:
        for line in process.stdout:
            event = json.loads(line)
            if event["type"] == "workerStarted":
                worker_pid = event["pid"]
            elif event["type"] == "worker" and event["event"]["type"] == "log":
                try:
                    gpu_rows.append(json.loads(event["event"]["text"]))
                except ValueError:
                    pass
            elif event["type"] == "summary":
                summary = event
        code = process.wait(timeout=15)
    finally:
        stop.set()
        thread.join()
        if process.poll() is None:
            process.kill()
            process.wait()
        stderr.close()
    stable = [row for row in rows if row["seconds"] >= args.warmup and row["worker"]]
    growth = {}
    for role in ("parent","worker"):
        for counter in ("workingSet","privateBytes","handles"):
            values = [row[role].get(counter,0) for row in stable if row[role].get(counter,0)]
            if values:
                growth[role+"."+counter] = dict(first=values[0],last=values[-1],peak=max(values),
                    change=(values[-1]-values[0])/values[0])
    passed = code == 0 and time.monotonic()-started >= args.seconds and stable and all(
        value["change"] < .05 for name,value in growth.items() if not name.endswith("handles"))
    report = dict(passed=bool(passed),seconds=time.monotonic()-started,exitCode=code,
        fixture="synthetic input-dependent 32px model, not game performance",
        warmupSeconds=args.warmup,growth=growth,gpu=gpu_rows,summary=summary)
    (root/"report.json").write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding="utf-8")
    print(json.dumps(dict(passed=bool(passed),output=str(root),growth=growth),indent=2))
    return 0 if passed else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runner",required=True)
    parser.add_argument("--output",required=True)
    parser.add_argument("--seconds",type=int,default=1800)
    parser.add_argument("--warmup",type=int,default=60)
    parser.add_argument("--gpu",type=int,required=True)
    arguments = parser.parse_args()
    if not 5 <= arguments.seconds <= 3300 or not 0 <= arguments.warmup < arguments.seconds:
        parser.error("seconds must be 5..3300 and warmup must be smaller")
    raise SystemExit(run(arguments))
