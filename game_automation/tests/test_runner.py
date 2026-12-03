"""Exercise real worker processes, lifecycle semantics and failure isolation.

Run with Python's standard library; --vision additionally uses onnx/numpy to
generate a tiny deterministic model, never a downloaded game model.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import unittest


PARSER = argparse.ArgumentParser()
PARSER.add_argument("--runner", required=True)
PARSER.add_argument("--vision", action="store_true")
PARSER.add_argument("--gpu-device", type=int, default=None)
OPTIONS, REST = PARSER.parse_known_args()
RUNNER = str(Path(OPTIONS.runner).resolve())


def write_json(path, value):
    """Write a UTF-8 configuration without changing fixture text encoding."""
    Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def write_bmp(path, width=64, height=48, crop=None):
    """Create repeatable textured pixels and a matching crop using no GUI APIs."""
    x0, y0, w, h = crop or (0, 0, width, height)
    rows = bytearray()
    for y in range(h - 1, -1, -1):
        for x in range(w):
            xx, yy = x + x0, y + y0
            value = ((xx * 73 + yy * 31) ^ (xx * yy * 17)) & 255
            rows.extend((value, (value * 3) & 255, (value * 7) & 255))
        rows.extend(b"\0" * ((-w * 3) % 4))
    size = len(rows) + 54
    header = struct.pack("<2sIHHI", b"BM", size, 0, 0, 54)
    header += struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(rows), 0, 0, 0, 0)
    Path(path).write_bytes(header + rows)


class RunnerTests(unittest.TestCase):
    """Validate externally observable behavior through the public CLI."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="游戏框架-")
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def package(self, script, name="sample", game="demo", **updates):
        """Create an independent game package for a business or failure scenario."""
        path = self.root / (name + ".gcase")
        path.mkdir()
        manifest = dict(schemaVersion=1, engineApiVersion=1, capabilityVersion=1,
                        id=name, gameId=game, name=name, entry="main.ac",
                        timeouts=dict(startup=5000, entry=3000, attempt=10000, cancelGrace=100))
        manifest.update(updates)
        write_json(path / "manifest.json", manifest)
        write_json(path / "case.json", dict(source=dict(type="none"), params={}))
        (path / "main.ac").write_text(script, encoding="utf-8")
        return path

    def run_case(self, path, code=0, extra=()):
        """Run a fresh parent and parse both protocol and durable summary."""
        process = subprocess.run([RUNNER, "--run", str(path), "--output",
                                  str(self.root / "results"), *extra],
                                 capture_output=True, text=True, encoding="utf-8", timeout=60)
        self.assertEqual(process.returncode, code, process.stdout + process.stderr)
        events = [json.loads(line) for line in process.stdout.splitlines()]
        summaries = [event for event in events if event["type"] == "summary"]
        self.assertEqual(len(summaries), 1, process.stdout)
        summary = summaries[0]
        stored = json.loads((Path(summary["resultDirectory"]) / "summary.json").read_text("utf-8"))
        self.assertEqual(stored["exitCode"], code)
        return stored

    def test_finally_preserves_pending_control_and_error(self):
        """Finally runs across return, break, continue and nested function failures."""
        script = '''
let count:Number=0;
function result():Number {
  try { return 7; } finally { count += 1; }
}
function thrown():Number { throw "from function"; }
function nested():Number {
  try { try { return 5; } finally { count += 10; } }
  finally { count += 100; }
}
function finalResult():Number { try { return 1; } finally { return 2; } }
call("game","assert",{condition:result()==7});
call("game","assert",{condition:nested()==5});
call("game","assert",{condition:finalResult()==2});
for(let i=0;i<3;i++) {
  try { if(i==0) { continue; } break; } finally { count += 1000; }
}
let caught:String="";
try { try { thrown(); } finally { count += 10000; } } catch(e) { caught=e; }
call("game","assert",{condition:count==12111});
call("game","assert",{condition:caught!=""});
try { try { throw "first"; } catch(e) { throw "second"; } finally { count += 1; } }
catch(e) { call("game","assert",{condition:e!=""}); }
call("game","assert",{condition:count==12112});
'''
        path = self.package(script)
        for extra in ((), ("--vm",)):
            with self.subTest(extra=extra):
                self.run_case(path, extra=extra)

    @unittest.skipUnless(OPTIONS.vision, "Requires vision build")
    def test_persistent_probe_refreshes_configuration(self):
        """Same session reloads thresholds and changed template bytes without stale cache."""
        import sys
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
        from probe_client import ProbeClient
        path = self.package('call("game","echo",{});')
        write_bmp(path / "scene.bmp")
        write_bmp(path / "target.bmp", crop=(11, 9, 9, 7))
        config = dict(source=dict(type="none"), params={}, templates=dict(
            target=dict(path="target.bmp", threshold=.9)))
        write_json(path / "case.json", config)
        with ProbeClient(RUNNER, path, timeout=10) as client:
            first = client.probe(path / "scene.bmp", "template", dict(name="target"))
            self.assertTrue(first["result"]["found"])
            self.assertEqual(first["result"]["name"], "target")
            self.assertFalse(first["sessionReused"])
            config["rois"] = dict(excluded=dict(x=0, y=0, w=9, h=7))
            config["templates"]["target"]["roi"] = "excluded"
            write_json(path / "case.json", config)
            second = client.probe(path / "scene.bmp", "template", dict(name="target"))
            self.assertTrue(second["sessionReused"])
            self.assertFalse(second["result"]["found"])

    def test_imported_runtime_diagnostics_survive_finally(self):
        """Report original source positions after catch/finally in both execution modes."""
        path = self.package('import { fail } from "library.ac";' + chr(10) +
            'try { throw "handled"; } catch(e) {}' + chr(10) +
            'try { fail(); } finally { printLog("cleanup"); }')
        (path / "library.ac").write_text('export function fail():Number {' + chr(10) +
            'throw "from library";' + chr(10) + '}', "utf-8")
        for extra in ((), ("--vm",), ("--vm",)):
            with self.subTest(extra=extra):
                report = self.run_case(path, 2, extra)
                failure = report["attempts"][0]["failure"]
                self.assertEqual(failure["message"], "from library")
                self.assertEqual(Path(failure["file"]).resolve(), (path / "library.ac").resolve())
                self.assertEqual(failure["line"], 2)

    @unittest.skipUnless(OPTIONS.vision, "Requires vision build")
    def test_explicit_profiles_select_assets_and_reject_wrong_size(self):
        """Profile selection replaces calibrated sections instead of guessing a scale."""
        path = self.package('call("game","capture",{});')
        write_bmp(path / "scene.bmp")
        config = dict(source=dict(type="image", path="scene.bmp"), profile="native",
            profiles=dict(native=dict(w=64,h=48,dpiScale=1,uiScale=1),
                          larger=dict(w=128,h=96,dpiScale=1,uiScale=1)))
        write_json(path / "case.json", config)
        self.run_case(path)
        config["profile"] = "larger"
        write_json(path / "case.json", config)
        self.run_case(path, 5)
        config["profile"] = "unknown"
        write_json(path / "case.json", config)
        self.run_case(path, 4)

    def test_vm_keeps_package_read_only(self):
        """Worker VM execution never creates an engine disk cache in the source package."""
        path = self.package('call("game","assert",{condition:true});')
        before = {file.relative_to(path): file.read_bytes() for file in path.rglob("*") if file.is_file()}
        self.run_case(path, extra=("--vm",))
        after = {file.relative_to(path): file.read_bytes() for file in path.rglob("*") if file.is_file()}
        self.assertEqual(before, after)
        self.assertFalse((path / ".ac_cache").exists())

    def test_case_insensitive_identity_never_overwrites_results(self):
        """Windows case aliases are rejected before they can reuse an attempt path."""
        self.package('throw "first";', "first", "Demo", id="same")
        self.package('printLog("second");', "second", "demo", id="same")
        report = self.run_case(self.root, 4)
        self.assertEqual([row["status"] for row in report["attempts"]], ["error", "error"])
        paths = [Path(row["resultDirectory"]) / "result.json" for row in report["attempts"]]
        self.assertFalse(os.path.samefile(*paths))
        self.assertEqual(json.loads(paths[0].read_text("utf-8"))["failure"]["message"], "first")
        self.assertIn("Duplicate case identity", json.loads(paths[1].read_text("utf-8"))["failure"]["message"])

    def test_invalid_package_placeholder_cannot_alias_a_real_case(self):
        broken = self.package('printLog("broken");', "a_broken")
        (broken / "main.ac").unlink()
        self.package('printLog("valid");', "b_valid", game="invalid", id="package-1")
        report = self.run_case(self.root, 4)
        self.assertEqual([row["status"] for row in report["attempts"]], ["error", "passed"])
        self.assertFalse(os.path.samefile(*[
            Path(row["resultDirectory"]) / "result.json" for row in report["attempts"]]))
        self.assertEqual(report["flakyCases"], [])

    def test_windows_device_identity_is_a_package_error(self):
        path = self.package('printLog("unused");', game="CON")
        self.run_case(path, 4)

    def test_unread_stdout_does_not_block_cancellation_or_deadline(self):
        """The parent must terminate without a caller draining its output pipe."""
        for cancel in (False, True):
            path = self.package('for(let i=0;i<2000;i++){printLog("' + "x"*4000 +
                                '");} call("game","sleep",{ms:10000});', "blocked_" + str(cancel),
                                timeouts=dict(startup=1000, entry=10000 if cancel else 600,
                                              attempt=15000 if cancel else 1600, cancelGrace=100))
            output = self.root / ("output-" + str(cancel))
            process = subprocess.Popen([RUNNER, "--run", str(path), "--output", str(output)],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            started = time.monotonic()
            try:
                time.sleep(.3)
                if cancel:
                    process.stdin.write(json.dumps(dict(type="cancel")).encode() + bytes([10]))
                    process.stdin.flush()
                process.wait(timeout=4)
                self.assertLess(time.monotonic() - started, 4.3)
                self.assertEqual(process.returncode, 7 if cancel else 3)
                summaries = list(output.glob("*/summary.json"))
                self.assertEqual(len(summaries), 1)
                report = json.loads(summaries[0].read_text("utf-8"))
                self.assertEqual(report["exitCode"], process.returncode)
                self.assertGreater(report["stdout"]["droppedEvents"], 0)
                self.assertLessEqual(report["stdout"]["peakQueuedBytes"], 1024*1024)
            finally:
                if process.poll() is None: process.kill()
                process.communicate(timeout=5)

    def test_versions_and_core_dependencies(self):
        """Capability output is usable without a GUI application or model."""
        data = json.loads(subprocess.check_output([RUNNER, "--version", "--json"]))
        self.assertEqual(data["engineApiVersion"], 1)
        self.assertIn("assert", data["functions"])

    def test_two_games_and_repeated_suite(self):
        """Stable identities separate games without branches in framework code."""
        self.package('call("game", "assert", {condition:true, message:"ok"});', "first", "game_one")
        self.package('printLog("中文日志"); call("game","echo",{value:3});', "second", "game_two")
        summary = self.run_case(self.root, extra=("--repeat", "2"))
        self.assertEqual(len(summary["attempts"]), 4)
        self.assertEqual({item["gameId"] for item in summary["attempts"]}, {"game_one", "game_two"})
        self.assertTrue((Path(summary["resultDirectory"]) / "report.html").is_file())

    def test_twenty_cases_ten_rounds(self):
        """Exercise the planned batch size without overflowing summary events."""
        for index in range(20):
            self.package('call("game","assert",{condition:true});',
                         "case_%02d" % index, "game_%d" % (index % 2))
        summary = self.run_case(self.root, extra=("--repeat", "10"))
        self.assertEqual(len(summary["attempts"]), 200)
        self.assertEqual(summary["counts"]["passed"], 200)

    def test_invalid_case_does_not_hide_valid_case(self):
        """Invalid packages are durable failures while unrelated cases still run."""
        broken = self.package('call("game","echo",{});', "a_bad")
        (broken / "main.ac").unlink()
        self.package('call("game","assert",{condition:true});', "b_good")
        summary = self.run_case(self.root, 4)
        self.assertEqual([x["status"] for x in summary["attempts"]], ["error", "passed"])

    def test_large_log_bursts_do_not_fill_pipe(self):
        """Many valid lines in one read are distinct from a single oversized line."""
        self.package('for(let i=0;i<2100;i++){printLog("' + ("x" * 1024) + '");}')
        summary = self.run_case(self.root)
        self.assertEqual(summary["attempts"][0]["status"], "passed")

    def test_argument_array_and_vm(self):
        """Object argument reaches args[0] in both execution engines."""
        package = self.package('let x = call("game","echo",{answer:42}); '
                               'call("game","assert",{condition:x.answer == 42});')
        self.run_case(package)
        self.run_case(package, extra=("--vm",))

    def test_caught_assertion_is_still_failed(self):
        """Business assertions cannot be hidden by script catch."""
        package = self.package('try { call("game","assert",{condition:false,message:"expected"}); } '
                               'catch(e) { printLog(e); }')
        result = self.run_case(package, 1)["attempts"][0]
        self.assertEqual(result["failure"]["kind"], "assertion")

    def test_caught_parameter_error_does_not_poison_later_script_error(self):
        """Handled script mistakes never become stale capability classifications."""
        package = self.package('try { call("game","sleep",{ms:-1}); } catch(e) {} '
                               'throw "later script error";')
        result = self.run_case(package, 2)["attempts"][0]
        self.assertEqual(result["failure"]["kind"], "script")
        self.assertEqual(result["failure"]["message"], "later script error")
        self.assertEqual(result["failure"]["line"], 1)
        self.assertEqual(Path(result["failure"]["file"]).resolve(), (package / "main.ac").resolve())

    def test_lifecycle_and_cleanup_failure(self):
        """Setup state reaches entry through package parameters, cleanup errors stay visible."""
        package = self.package('call("game","assert",{condition:true});',
                               setup="setup.ac", teardown="teardown.ac")
        (package / "setup.ac").write_text('printLog("setup");', encoding="utf-8")
        (package / "teardown.ac").write_text('throw "cleanup failed";', encoding="utf-8")
        result = self.run_case(package, 2)["attempts"][0]
        self.assertEqual(result["cleanupFailure"]["phase"], "teardown")

    def test_clean_teardown_does_not_repeat_original_failure(self):
        """Sticky business failure must not be reported again as a cleanup failure."""
        package = self.package('call("game","assert",{condition:false,message:"business"});',
                               teardown="teardown.ac")
        (package / "teardown.ac").write_text('printLog("clean");', encoding="utf-8")
        result = self.run_case(package, 1)["attempts"][0]
        self.assertIsNone(result["cleanupFailure"])
        self.assertEqual(result["failure"]["message"], "business")

    def test_cleanup_timeout_preserves_business_failure(self):
        """Forced cleanup termination cannot erase the original assertion."""
        package = self.package('call("game","assert",{condition:false,message:"original"});',
            teardown="teardown.ac", timeouts=dict(entry=1000, teardown=100, attempt=3000, cancelGrace=50))
        (package / "teardown.ac").write_text('while(true){}', encoding="utf-8")
        result = self.run_case(package, 3)["attempts"][0]
        self.assertEqual(result["failure"]["message"], "original")
        self.assertIsNotNone(result["cleanupFailure"])

    def test_setup_failure_skips_entry_but_runs_cleanup(self):
        """A broken baseline cannot be reported as a business pass."""
        package = self.package('call("game","assert",{condition:false,message:"must not run"});',
                               setup="setup.ac", teardown="teardown.ac")
        (package / "setup.ac").write_text('throw "setup failed";', encoding="utf-8")
        (package / "teardown.ac").write_text('printLog("cleanup");', encoding="utf-8")
        result = self.run_case(package, 2)["attempts"][0]
        self.assertEqual(result["failure"]["phase"], "setup")
        self.assertIsNone(result["cleanupFailure"])

    def test_timeout_isolated_from_next_case(self):
        """Uncooperative loops terminate and leave the next worker runnable."""
        self.package('while(true) {}', "a_timeout",
                     timeouts=dict(entry=100, startup=5000, attempt=2000, cancelGrace=100))
        self.package('call("game","assert",{condition:true});', "b_pass")
        summary = self.run_case(self.root, 3)
        self.assertEqual([x["status"] for x in summary["attempts"]], ["timeout", "passed"])

    def test_worker_crash_gets_synthesized_result(self):
        """Kill an actual worker externally; production API has no crash hook."""
        package = self.package('call("game","sleep",{ms:5000});')
        process = subprocess.Popen([RUNNER, "--run", str(package), "--output",
            str(self.root / "results")], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="utf-8")
        started = json.loads(process.stdout.readline())
        if started["type"] != "workerStarted":
            process.communicate(timeout=10)
        self.assertEqual(started["type"], "workerStarted")
        os.kill(started["pid"], 9)
        stdout, stderr = process.communicate(timeout=10)
        self.assertEqual(process.returncode, 6, stdout + stderr)
        summary = [json.loads(line) for line in stdout.splitlines()
                   if json.loads(line)["type"] == "summary"][0]
        stored = json.loads(Path(summary["summaryPath"]).read_text("utf-8"))
        self.assertEqual(stored["attempts"][0]["failure"]["kind"], "worker_crash")

    def test_parent_control_cancellation(self):
        """GUI-compatible stdin cancellation preserves a final report."""
        package = self.package('call("game","sleep",{ms:5000});')
        process = subprocess.Popen([RUNNER, "--run", str(package), "--output",
            str(self.root / "results")], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="utf-8")
        process.stdout.readline()
        stdout, stderr = process.communicate('{"type":"cancel"}\n', timeout=10)
        self.assertEqual(process.returncode, 7, stdout + stderr)
        self.assertTrue(any(json.loads(line)["type"] == "summary" for line in stdout.splitlines()))

    def test_cancel_after_failure_preserves_original_exit_code(self):
        """Cancelling cleanup cannot turn a known business failure into plain cancellation."""
        package = self.package('call("game","assert",{condition:false,message:"original"});',
                               teardown="teardown.ac")
        (package / "teardown.ac").write_text('call("game","sleep",{ms:5000});', encoding="utf-8")
        process = subprocess.Popen([RUNNER, "--run", str(package), "--output",
            str(self.root / "results")], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="utf-8")
        began = time.monotonic()
        for line in process.stdout:
            event = json.loads(line)
            if event.get("event", {}).get("name") == "teardown":
                break
        stdout, stderr = process.communicate(json.dumps({"type": "cancel"}) + chr(10), timeout=10)
        self.assertEqual(process.returncode, 1, stdout + stderr)
        self.assertLess(time.monotonic() - began, 2)

    def test_retry_preserves_first_failure(self):
        """A flaky second pass keeps strict nonzero summary and both attempts."""
        flag = self.root / "first-attempt.txt"
        escaped = str(flag).replace("\\", "/")
        script = ('if (!fileExists("' + escaped + '")) { writeFile("' + escaped +
                  '","created"); call("game","assert",{condition:false,message:"first"}); }')
        package = self.package(script, retry=dict(count=1, reasons=["assertion"]))
        summary = self.run_case(package, 1)
        self.assertEqual([x["status"] for x in summary["attempts"]], ["failed", "passed"])

    def test_invalid_package_rejected(self):
        """Untrusted paths and incompatible versions fail before child startup."""
        package = self.package('printLog("unused");')
        manifest = json.loads((package / "manifest.json").read_text("utf-8"))
        manifest["entry"] = "../outside.ac"
        (self.root / "outside.ac").write_text('printLog("outside");', encoding="utf-8")
        write_json(package / "manifest.json", manifest)
        process = subprocess.run([RUNNER, "--run", str(package)], capture_output=True)
        self.assertEqual(process.returncode, 4)
        self.assertNotIn(b"workerStarted", process.stdout)

    @unittest.skipUnless(OPTIONS.vision, "vision build required")
    def test_image_matching_unicode_evidence_and_roi(self):
        """An actual BMP, cropped template and ROI map to the same client coordinates."""
        package = self.package('let r=call("game","findTemplate",{name:"target"}); '
            'call("game","assert",{condition:r.found && r.x == 11 && r.y == 9}); '
            'call("game","saveEvidence",{tag:"中文证据"});')
        write_bmp(package / "scene.bmp")
        write_bmp(package / "template.bmp", crop=(11, 9, 9, 7))
        write_json(package / "case.json", dict(source=dict(type="image", path="scene.bmp"),
            rois=dict(hud=dict(x=5, y=4, w=40, h=30)),
            templates=dict(target=dict(path="template.bmp", roi="hud", threshold=0.99))))
        result = self.run_case(package)["attempts"][0]
        evidence = Path(result["resultDirectory"]) / result["artifacts"][0]["path"]
        self.assertEqual(evidence.read_bytes()[:8], b"\x89PNG\r\n\x1a\n")

    @unittest.skipUnless(OPTIONS.vision, "vision build required")
    def test_visual_failure_has_linked_evidence(self):
        """Failure screenshot survives and is directly linked from the HTML report."""
        package = self.package('call("game","assert",{condition:false,message:"visual failure"});')
        write_bmp(package / "scene.bmp")
        write_json(package / "case.json", dict(source=dict(type="image", path="scene.bmp")))
        summary = self.run_case(package, 1)
        result = summary["attempts"][0]
        evidence = Path(result["resultDirectory"]) / result["failure"]["screenshot"]
        self.assertTrue(evidence.is_file())
        report = (Path(summary["resultDirectory"]) / "report.html").read_text("utf-8")
        self.assertIn("<img", report)
        self.assertIn("visual failure", report)

    @unittest.skipUnless(OPTIONS.vision, "vision build required")
    def test_onnx_decode_and_coordinate_mapping(self):
        """Generated input-dependent models test real ORT execution and coordinate mapping."""
        for output_format in ("xyxy_score_class", "yolo_v8"):
            with self.subTest(output_format=output_format):
                self.onnx_fixture(output_format)

    def onnx_fixture(self, output_format):
        """Check two decoder contracts, class filtering, NMS and letterbox coordinates."""
        import numpy as np
        import onnx
        from onnx import TensorProto, helper, numpy_helper
        package = self.package('let r=call("game","detect",{maxAgeMs:10000,classes:["unit"]}); '
            'call("game","assert",{condition:r.items.length == 1}); '
            'call("game","assert",{condition:r.items[0].cls == "unit"}); '
            'call("game","assert",{condition:r.items[0].x >= 16 && r.items[0].x < 16.1});',
            name="model_" + output_format)
        write_bmp(package / "scene.bmp", 64, 32)
        models = self.root / "models"
        model_id = "fixture-" + output_format
        model_dir = models / model_id
        model_dir.mkdir(parents=True)
        boxes = np.array([[[8,12,24,20,.95,0], [8,12,24,20,.90,0],
                           [2,9,6,13,.98,1]]], dtype=np.float32)
        mask = np.array([[[.01,.01,.01,.01,0,0]]], dtype=np.float32)
        if output_format == "yolo_v8":
            boxes = np.array([[[16,16,4], [16,16,11], [16,16,4], [8,8,4],
                               [.95,.90,.01], [.01,.02,.98]]], dtype=np.float32)
            mask = np.array([[[.01],[.01],[.01],[.01],[0],[0]]], dtype=np.float32)
        graph = helper.make_graph(
            [helper.make_node("ReduceMean", ["images"], ["mean"], axes=[1,2,3], keepdims=0),
             helper.make_node("Constant", [], ["base"], value=numpy_helper.from_array(boxes)),
             helper.make_node("Constant", [], ["mask"], value=numpy_helper.from_array(
                 mask)),
             helper.make_node("Mul", ["mean","mask"], ["offset"]),
             helper.make_node("Add", ["base","offset"], ["boxes"])],
            "fixture", [helper.make_tensor_value_info("images", TensorProto.FLOAT, [1, 3, 32, 32])],
            [helper.make_tensor_value_info("boxes", TensorProto.FLOAT, list(boxes.shape))])
        model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)])
        model.ir_version = 9
        onnx.save(model, model_dir / "model.onnx")
        digest = hashlib.sha256((model_dir / "model.onnx").read_bytes()).hexdigest()
        write_json(model_dir / "meta.json", dict(contractVersion=1, modelVersion="test-v1",
            inputLayout="NCHW", inputType="float32", color="RGB", normalization="0_1",
            letterbox="center_114", inputSize=32, outputFormat=output_format, classes=["unit","other"]))
        manifest = json.loads((package / "manifest.json").read_text("utf-8"))
        manifest["models"] = dict(detector=dict(id=model_id, hash=digest, contractVersion=1))
        write_json(package / "manifest.json", manifest)
        write_json(package / "case.json", dict(source=dict(type="image", path="scene.bmp"),
            detector=dict(model="detector", ep="directml" if OPTIONS.gpu_device is not None else "cpu",
                          deviceId=OPTIONS.gpu_device or 0, conf=.5)))
        self.run_case(package, extra=("--models-root", str(models)))
        import sys
        from types import SimpleNamespace
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
        from probe_client import ProbeClient
        from evaluate_model import evaluate
        with ProbeClient(RUNNER, package, models) as client:
            first = client.probe(package / "scene.bmp")
            second = client.probe(package / "scene.bmp", args=dict(conf=.9999))
            self.assertFalse(first["sessionReused"])
            if OPTIONS.gpu_device is not None:
                self.assertEqual(first["result"]["device"]["deviceId"], OPTIONS.gpu_device)
                print("Actual DirectML adapter:", first["result"]["device"], flush=True)
            self.assertTrue(second["sessionReused"])
            self.assertEqual(len(second["result"]["items"]), 0)
        config = json.loads((package / "case.json").read_text("utf-8"))
        config["detector"]["classes"] = ["other"]
        write_json(package / "case.json", config)
        with ProbeClient(RUNNER, package, models) as client:
            configured = client.probe(package / "scene.bmp")["result"]
            self.assertEqual([box["cls"] for box in configured["items"]], ["other"])
            self.assertEqual(configured["effectiveConfig"]["classes"], ["other"])
            overridden = client.probe(package / "scene.bmp", args=dict(classes=["unit"]))["result"]
            self.assertEqual([box["cls"] for box in overridden["items"]], ["unit"])
            all_classes = client.probe(package / "scene.bmp", args=dict(classes=[]))["result"]
            self.assertEqual(len(all_classes["items"]), 2)
            with self.assertRaises(RuntimeError):
                client.probe(package / "scene.bmp", args=dict(classes=["unknown"]))
        config["detector"]["classes"] = ["unknown"]
        write_json(package / "case.json", config)
        self.run_case(package, 4, extra=("--models-root", str(models)))
        del config["detector"]["classes"]
        write_json(package / "case.json", config)
        dataset = self.root / ("dataset-" + output_format)
        (dataset / "images/test").mkdir(parents=True)
        (dataset / "labels/test").mkdir(parents=True)
        import shutil
        shutil.copyfile(package / "scene.bmp", dataset / "images/test/scene.bmp")
        (dataset / "labels/test/scene.txt").write_text(
            "0 0.5 0.5 0.5 0.5" + chr(10) + "1 0.125 0.1875 0.125 0.25" + chr(10), "utf-8")
        write_json(dataset / "classes.json", ["unit", "other"])
        report = evaluate(SimpleNamespace(dataset=dataset, runner=RUNNER, package=package,
            models_root=models, split="test", collect_conf=.001, operating_conf=.25,
            baseline=None, min_map=.75, min_recall=.7, max_drop=.02,
            output=dataset / "precision.json"))
        self.assertTrue(report["passed"], report)
        self.assertAlmostEqual(report["map50"], 1)
        self.assertEqual(report["schemaVersion"], 2)
        self.assertEqual(report["pipelineConfig"]["roi"], dict(mode="fullFrame"))
        self.assertEqual(report["pipelineConfig"]["preprocess"]["inputSize"], 32)
        self.assertEqual(report["pipelineConfig"]["classes"], ["unit", "other"])
        self.assertEqual(len(report["model"]["modelMetadataHash"]), 64)
        self.assertEqual(len(report["pipelineConfigHash"]), 64)
        baseline_path = dataset / "precision.json"
        config = json.loads((package / "case.json").read_text("utf-8"))
        config["detector"]["iou"] = .65
        write_json(package / "case.json", config)
        options = SimpleNamespace(dataset=dataset, runner=RUNNER, package=package, models_root=models,
            split="test", collect_conf=.001, operating_conf=.25, baseline=baseline_path,
            min_map=.75, min_recall=.7, max_drop=.02, output=dataset / "retuned.json",
            allow_config_change=False)
        retuned = evaluate(options)
        self.assertFalse(retuned["passed"])
        self.assertIn("nmsIou", retuned["baseline"]["configurationChanges"])
        self.assertEqual(retuned["baseline"]["pipelineConfig"]["nmsIou"], .45)
        self.assertEqual(retuned["pipelineConfig"]["nmsIou"], .65)
        self.assertEqual(len(retuned["baseline"]["sourceReportHash"]), 64)
        options.allow_config_change = True
        self.assertTrue(evaluate(options)["passed"])
        del config["detector"]["iou"]
        write_json(package / "case.json", config)
        config = json.loads((package / "case.json").read_text("utf-8"))
        manifest["target"] = dict(title="offline override only")
        write_json(package / "manifest.json", manifest)
        config["source"] = dict(type="window")
        write_json(package / "case.json", config)
        self.run_case(package, extra=("--models-root", str(models), "--image", str(package / "scene.bmp")))
        config["source"] = dict(type="image", path="scene.bmp")
        write_json(package / "case.json", config)
        if OPTIONS.gpu_device is not None:
            config["detector"]["deviceName"] = "__missing_gpu__"
            write_json(package / "case.json", config)
            self.run_case(package, 5, extra=("--models-root", str(models)))
            del config["detector"]["deviceName"]
            write_json(package / "case.json", config)
        # Even an unused external initializer must be rejected before ORT loads any sidecar.
        tensor = model.graph.initializer.add()
        tensor.name = "external"
        tensor.data_type = TensorProto.FLOAT
        tensor.dims.append(1)
        tensor.data_location = TensorProto.EXTERNAL
        entry = tensor.external_data.add()
        entry.key, entry.value = "location", "weights.bin"
        (model_dir / "model.onnx").write_bytes(model.SerializeToString())
        manifest["models"]["detector"]["hash"] = hashlib.sha256(
            (model_dir / "model.onnx").read_bytes()).hexdigest()
        write_json(package / "manifest.json", manifest)
        self.run_case(package, 4, extra=("--models-root", str(models)))



if __name__ == "__main__":
    unittest.main(argv=[__file__, *REST], verbosity=2)
