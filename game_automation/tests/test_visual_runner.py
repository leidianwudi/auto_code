"""Visual authoring and device-session contracts through the real runner, without a game."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import time
import unittest

import test_runner as base


class VisualRunnerTests(unittest.TestCase):
    setUp = base.RunnerTests.setUp
    tearDown = base.RunnerTests.tearDown
    package = base.RunnerTests.package
    run_case = base.RunnerTests.run_case

    def visual(self, steps, variables=None, **options):
        path = self.package("", **options)
        (path / "main.ac").unlink()
        manifest = json.loads((path / "manifest.json").read_text("utf-8"))
        manifest.pop("entry")
        manifest["authoring"] = dict(mode="visual", flow="flow.json")
        base.write_json(path / "manifest.json", manifest)
        base.write_json(path / "flow.json", dict(schemaVersion=1, id="example",
            variables=variables or {}, steps=steps))
        return path

    def test_flow_variables_branches_loops_and_vm(self):
        path = self.visual([
            dict(id="repeat", type="repeat", count=3, children=[
                dict(id="set",type="setVariable",args=dict(name="count",value=1))]),
            dict(id="condition",type="if",condition=dict(variable="count",op="eq",value=1),
                 children=[dict(id="good",type="assertVariable",condition=dict(variable="count",op="eq",value=1))],
                 elseSteps=[dict(id="wrong",type="assertVariable",condition=dict(variable="count",op="eq",value=99))]),
            dict(id="until",type="until",count=1,condition=dict(variable="done",op="eq",value=True),
                 children=[dict(id="done",type="setVariable",args=dict(name="done",value=True))])],
            dict(count=0,done=False))
        before = {file.name: file.read_bytes() for file in path.iterdir()}
        for extra in ((), ("--vm",)):
            report = self.run_case(path, extra=extra)
            attempt = report["attempts"][0]
            self.assertEqual(attempt["assertions"]["failed"],0)
            self.assertTrue(attempt["executed"])
            snapshot = next((Path(report["resultDirectory"])/"snapshots").iterdir())
            self.assertTrue((snapshot/"__visual_entry.ac").exists())
            self.assertTrue((snapshot/"flow-source-map.json").exists())
        self.assertEqual(before,{file.name:file.read_bytes() for file in path.iterdir()})

    def test_check_package_returns_selected_step_locations_without_writing(self):
        """O07: the read-only report retains independent flow/step/field locations."""
        path = self.visual([
            dict(id="one", type="assertTemplate", target="missingOne"),
            dict(id="two", type="assertTemplate", target="missingTwo")])
        before = {file.name: file.read_bytes() for file in path.iterdir()}
        process = subprocess.run([base.RUNNER, "--check-package", str(path)],
                                 capture_output=True, text=True, encoding="utf-8", timeout=30)
        self.assertEqual(process.returncode, 4, process.stdout + process.stderr)
        report = json.loads(process.stdout)
        self.assertFalse(report["ok"])
        locations = [error.get("details", {}) for error in report["packages"][0]["errors"]]
        self.assertTrue({"one", "two"}.issubset({item.get("stepId") for item in locations}))
        second = next(item for item in locations if item.get("stepId") == "two")
        self.assertEqual(second["flow"], "flow.json")
        self.assertEqual(second["field"], "target")
        self.assertEqual(before, {file.name: file.read_bytes() for file in path.iterdir()})

    def test_flow_snapshot_script_dependency_and_failure_step(self):
        path = self.visual([dict(id="helper",type="script",args=dict(file="helpers.ac",function="value"),saveAs="result"),
            dict(id="verify",type="assertVariable",condition=dict(variable="result",op="eq",value=7))],dict(result=0))
        (path/"helpers.ac").write_text('export function value(vars:Object):Number { return 7; }',"utf-8")
        report = self.run_case(path)
        frozen = next((Path(report["resultDirectory"])/"snapshots").iterdir())
        self.assertTrue((frozen/"helpers.ac").exists())
        flow=json.loads((path/"flow.json").read_text("utf-8"));flow["steps"][1]["condition"]["value"]=8
        base.write_json(path/"flow.json",flow)
        failed=self.run_case(path,1)
        self.assertEqual(failed["attempts"][0]["failure"]["flowStepId"],"verify")
        (frozen/"flow.json").write_text('{}',"utf-8")
        changed=self.run_case(frozen,4)
        self.assertIn("changed",changed["attempts"][0]["failure"]["message"])

    def test_invalid_flow_fails_before_worker(self):
        invalids=[
            [dict(id="same",type="sleep",args=dict(ms=0)),dict(id="same",type="sleep",args=dict(ms=0))],
            [dict(id="one",type="repeat",count=1001)],
            [dict(id="one",type="unknown")],
            [dict(id="one",type="assertVariable",condition=dict(variable="missing",op="eq",value=0))],
            [dict(id="one",type="sleep",typo=True,args=dict(ms=1))]]
        for index, steps in enumerate(invalids):
            path=self.visual(steps,name="invalid"+str(index))
            process=subprocess.run([base.RUNNER,"--run",str(path),"--output",str(self.root/"out")],capture_output=True,timeout=10)
            self.assertEqual(process.returncode,4,process.stdout+process.stderr)
            self.assertNotIn(b'"type":"workerStarted"',process.stdout)

    def test_debug_steps_pause_budget_variables_and_cancel(self):
        path=self.visual([dict(id="set",type="setVariable",args=dict(name="count",value=1)),
                          dict(id="verify",type="assertVariable",condition=dict(variable="count",op="eq",value=1))],
                         dict(count=0),timeouts=dict(startup=5000,entry=300,attempt=1500,cancelGrace=200))
        process=subprocess.Popen([base.RUNNER,"--run",str(path),"--output",str(self.root/"debug"),
                                  "--debug-flow","--control-stdin"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        def paused():
            while True:
                event=base.read_event(process,"worker")["event"]
                if event.get("type")=="debugState" and event.get("state")=="paused": return event
        try:
            first=paused();self.assertEqual(first["stepId"],"set")
            time.sleep(.5)
            process.stdin.write(b'{"type":"flowDebug","command":"next"}\n');process.stdin.flush()
            second=paused();self.assertEqual(second["stepId"],"verify")
            self.assertEqual(second["variables"]["count"],1)
            process.stdin.write(b'{"type":"flowDebug","command":"continue"}\n');process.stdin.flush()
            summary=base.read_event(process,"summary")
            process.communicate(timeout=5)
            self.assertEqual(process.returncode,0)
            self.assertEqual(summary["exitCode"],0)
        finally:
            if process.poll() is None: process.kill();process.communicate(timeout=5)
        process=subprocess.Popen([base.RUNNER,"--run",str(path),"--output",str(self.root/"cancel"),
                                  "--debug-flow","--control-stdin"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        try:
            paused()
            output,errors=process.communicate(b'{"type":"cancel"}\n',timeout=5)
            self.assertEqual(process.returncode,7,output+errors)
        finally:
            if process.poll() is None: process.kill();process.communicate(timeout=5)

    def test_subflows_parameters_snapshot_scope_and_vm(self):
        path = self.visual([
            dict(id="childA",type="subflow",args=dict(file="child.json",inputs=dict(value={"var":"count"})),saveAs="output"),
            dict(id="verifyA",type="assertVariable",condition=dict(variable="output.value",op="eq",value=7)),
            dict(id="childB",type="subflow",args=dict(file="child.json",inputs=dict(value=9)),saveAs="output"),
            dict(id="verifyB",type="assertVariable",condition=dict(variable="output.value",op="eq",value=9)),
            dict(id="parent",type="assertVariable",condition=dict(variable="count",op="eq",value=7))],
            dict(count=0,output={}))
        base.write_json(path/"child.json",dict(schemaVersion=1,id="child",variables=dict(value=0),
            steps=[dict(id="inspect",type="sleep",args=dict(ms={"var":"value"}))]))
        parameters=self.root/"params.json";base.write_json(parameters,dict(count=7))
        for mode in ((),("--vm",)):
            report=self.run_case(path,extra=(*mode,"--params",str(parameters)))
            frozen=next((Path(report["resultDirectory"])/"snapshots").iterdir())
            self.assertTrue((frozen/"child.json").exists())
            mapping=json.loads((frozen/"flow-source-map.json").read_text("utf-8"))
            if isinstance(mapping,dict): mapping=mapping["steps"]
            children=[item for item in mapping if item["sourceStepId"]=="inspect"]
            self.assertEqual(len(children),2);self.assertNotEqual(children[0]["stepId"],children[1]["stepId"])
            self.assertEqual(json.loads((frozen/"case.json").read_text("utf-8"))["params"]["count"],7)
        self.assertEqual(json.loads((path/"case.json").read_text("utf-8"))["params"],{})
        base.write_json(parameters,dict(count="wrong"))
        report=self.run_case(path,4,("--params",str(parameters)))
        self.assertIn("type mismatch",report["attempts"][0]["failure"]["message"])
        base.write_json(path/"child.json",dict(schemaVersion=1,id="child",variables=dict(value=0),
            steps=[dict(id="cycle",type="subflow",args=dict(file="child.json"))]))
        self.run_case(path,4)

    def test_disabled_actions_argument_validation_and_missing_breakpoint(self):
        path=self.visual([dict(id="disabled",type="tapTarget",target="missing",enabled=False),
                          dict(id="wait",type="sleep",args=dict(ms=0))])
        self.run_case(path)
        self.run_case(path,4,("--debug-flow","--control-stdin","--debug-until","disabled"))
        flow=json.loads((path/"flow.json").read_text("utf-8"))
        for invalid in (dict(ms=-1),dict(ms=1,typo=True),dict(ms="bad")):
            flow["steps"][1]["args"]=invalid;base.write_json(path/"flow.json",flow)
            self.run_case(path,4)

    def test_retry_rejects_business_inputs_and_subflows(self):
        for index,step in enumerate((
            dict(id="click",type="click",args=dict(x=1,y=2),retry=1),
            dict(id="verify",type="assertVariable",condition=dict(variable="count",op="eq",value=0),retry=1),
            dict(id="child",type="subflow",args=dict(file="missing.json"),retry=1))):
            path=self.visual([step],dict(count=0),name="retry"+str(index))
            report=self.run_case(path,4)
            self.assertIn("cannot be retried safely",report["attempts"][0]["failure"]["message"])

    @unittest.skipUnless(base.OPTIONS.vision and base.OPTIONS.backend_fixture,"Visual backend fixture required")
    def test_match_uses_requested_frame_and_rejects_expired_ring_slot(self):
        path=self.package('call("game","assert",{condition:true});')
        base.write_bmp(path/"target.bmp")
        base.write_json(path/"case.json",dict(source=dict(type="none"),templates=dict(button=dict(path="target.bmp",threshold=.9))))
        configuration=self.root/"matching.json"
        base.write_json(configuration,dict(source=dict(type="adb",resourceId=self.root.name,
            adb=dict(path=str(Path(base.OPTIONS.backend_fixture).resolve()),serial="test-device"))))
        messages=[dict(requestId="1",action="connect"),dict(requestId="2",action="capture"),
                  dict(requestId="3",action="match",frameId="1",args=dict(caseDirectory=str(path),name="button")),
                  dict(requestId="4",action="capture"),dict(requestId="5",action="capture"),
                  dict(requestId="6",action="match",frameId="1",args=dict(caseDirectory=str(path),name="button")),
                  dict(action="shutdown")]
        process=subprocess.run([base.RUNNER,"--device-session",str(configuration),"--output",str(self.root/"frames"),
            "--control-stdin"],input=b"".join(json.dumps(v).encode()+b"\n" for v in messages),capture_output=True,timeout=15)
        self.assertEqual(process.returncode,0,process.stdout+process.stderr)
        replies={event["requestId"]:event for line in process.stdout.splitlines()
                 if (event:=json.loads(line))["type"]=="deviceResult"}
        self.assertEqual(replies["3"]["result"]["frameId"],"1")
        self.assertEqual(replies["6"]["kind"],"stale_frame")

    def test_source_override_keeps_case_configuration_read_only(self):
        path=self.visual([dict(id="click",type="click",args=dict(x=1,y=2))])
        if not base.OPTIONS.backend_fixture: self.skipTest("Backend fixture required")
        source=self.root/"source.json"
        base.write_json(source,dict(type="adb",resourceId=self.root.name,
            adb=dict(path=str(Path(base.OPTIONS.backend_fixture).resolve()),serial="test-device")))
        original=(path/"case.json").read_bytes()
        report=self.run_case(path,extra=("--source",str(source),"--allow-input"))
        self.assertTrue(report["attempts"][0]["executed"])
        self.assertEqual(original,(path/"case.json").read_bytes())

    @unittest.skipUnless(base.OPTIONS.backend_fixture,"Backend fixture required")
    def test_action_acknowledgement_survives_preview_failure(self):
        configuration=self.root/"action.json"
        base.write_json(configuration,dict(source=dict(type="adb",resourceId=self.root.name,
            adb=dict(path=str(Path(base.OPTIONS.backend_fixture).resolve()),serial="test-device"))))
        flag=self.root/"capture-failure";log=self.root/"commands"
        env=os.environ.copy();env["GAME_BACKEND_FIXTURE_FAIL_AFTER_INPUT"]=str(flag);env["GAME_BACKEND_FIXTURE_LOG"]=str(log)
        messages=[dict(requestId="1",action="connect"),dict(requestId="2",action="click",frameId="1",args=dict(x=4,y=5)),
                  dict(requestId="3",action="click",frameId="1",args=dict(x=4,y=5)),dict(action="shutdown")]
        process=subprocess.run([base.RUNNER,"--device-session",str(configuration),"--output",str(self.root/"frames"),
            "--control-stdin","--allow-input"],env=env,input=b"".join(json.dumps(v).encode()+b"\n" for v in messages),capture_output=True,timeout=15)
        self.assertEqual(process.returncode,0,process.stdout+process.stderr)
        replies={e["requestId"]:e for line in process.stdout.splitlines() if (e:=json.loads(line))["type"]=="deviceResult"}
        self.assertEqual(replies["2"]["exitCode"],0)
        self.assertEqual(replies["2"]["result"]["actionState"],"applied")
        self.assertIn("previewError",replies["2"]["result"])
        self.assertEqual(replies["3"]["kind"],"stale_frame")
        commands=[json.loads(line) for line in (log/"commands.jsonl").read_text("utf-8").splitlines()]
        self.assertEqual(sum("input" in command for command in commands),1)

    def test_target_parameters_override_global_without_editing_source(self):
        path=self.visual([dict(id="check",type="assertVariable",condition=dict(variable="number",op="ge",value=3))],
                         dict(number=0))
        targets=self.root/"targets.json";parameters=self.root/"params.json"
        base.write_json(parameters,dict(number=3))
        base.write_json(targets,dict(targets=[dict(id="one",type="none"),dict(id="two",type="none",params=dict(number=4))]))
        for mode in ("isolated_workers","in_process_lanes"):
            document=json.loads(targets.read_text("utf-8"));document["executionMode"]=mode;base.write_json(targets,document)
            report=self.run_case(path,extra=("--multi","--targets",str(targets),"--params",str(parameters)))
            self.assertEqual(len(report["attempts"]),2)
            self.assertTrue(all(item["executed"] for item in report["attempts"]))

    @unittest.skipUnless(base.OPTIONS.backend_fixture,"Fake backend required")
    def test_ldplayer_discovery_uses_real_serial_and_unicode_name(self):
        root=self.root/"雷电";root.mkdir()
        fixture=Path(base.OPTIONS.backend_fixture).resolve()
        for name in ("ldconsole.exe","adb.exe"): shutil.copy2(fixture,root/name)
        env=os.environ.copy();env["PATH"]=str(fixture.parent)+os.pathsep+env.get("PATH","")
        process=subprocess.run([base.RUNNER,"--devices",str(root)],env=env,capture_output=True,timeout=15)
        self.assertEqual(process.returncode,0,process.stdout+process.stderr)
        result=json.loads(process.stdout)["result"]
        self.assertEqual(result["instances"][0]["name"],"测试,游戏")
        self.assertEqual(result["instances"][0]["serial"],"test-device")
        self.assertFalse(result["instances"][1].get("serial"))
        self.assertEqual(result["devices"][1]["state"],"offline")

    @unittest.skipUnless(base.OPTIONS.backend_fixture,"Fake backend required")
    def test_device_session_read_only_and_apps(self):
        configuration=self.root/"read-only.json"
        base.write_json(configuration,dict(source=dict(type="adb",resourceId=self.root.name,
            adb=dict(path=str(Path(base.OPTIONS.backend_fixture).resolve()),serial="test-device"))))
        messages=[dict(requestId="1",action="connect"),dict(requestId="2",action="apps"),
                  dict(requestId="3",action="click",args=dict(x=1,y=1)),dict(action="shutdown")]
        process=subprocess.run([base.RUNNER,"--device-session",str(configuration),"--output",str(self.root/"frames"),
                                "--control-stdin"],input=b"".join(json.dumps(v).encode()+b"\n" for v in messages),
                               capture_output=True,timeout=15)
        self.assertEqual(process.returncode,0,process.stdout+process.stderr)
        events=[json.loads(line) for line in process.stdout.splitlines()]
        results=[e for e in events if e["type"]=="deviceResult"]
        self.assertEqual(results[1]["result"]["apps"],["com.example.game"])
        self.assertEqual(results[2]["kind"],"input_disabled")

    @unittest.skipUnless(base.OPTIONS.backend_fixture,"Fake backend required")
    def test_device_session_actions_freshness_and_lease(self):
        source=dict(type="adb",resourceId="visual-"+self.root.name,adb=dict(
            path=str(Path(base.OPTIONS.backend_fixture).resolve()),serial="test-device"))
        configuration=self.root/"device.json";base.write_json(configuration,dict(source=source,sessionId="session"))
        log=self.root/"commands";env=os.environ.copy();env["GAME_BACKEND_FIXTURE_LOG"]=str(log)
        process=subprocess.Popen([base.RUNNER,"--device-session",str(configuration),"--output",str(self.root/"preview"),
                                  "--control-stdin","--allow-input"],env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        sequence=0;frame=None
        def request(action,args=None,expected=0,stale=False):
            nonlocal sequence,frame
            sequence+=1
            message=dict(requestId=str(sequence),action=action,args=args or {},frameId="stale" if stale else (frame or {}).get("frameId"))
            process.stdin.write(json.dumps(message).encode()+b'\n');process.stdin.flush()
            event=base.read_event(process,"deviceResult")
            self.assertEqual(event["exitCode"],expected,event)
            if expected==0 and "frame" in event["result"]: frame=event["result"]["frame"]
            return event
        try:
            base.read_event(process,"deviceReady");request("connect")
            self.assertEqual((frame["w"],frame["h"]),(64,48));self.assertTrue(Path(frame["image"]).exists())
            path=self.package('call("game","assert",{condition:true});');base.write_json(path/"case.json",dict(source=source))
            busy=self.run_case(path,5);self.assertIn("owns this device",busy["attempts"][0]["failure"]["message"])
            request("click",dict(x=4,y=5));request("swipe",dict(x1=1,y1=2,x2=30,y2=40,durationMs=100))
            request("longPress",dict(x=4,y=5,durationMs=100));request("key",dict(code="BACK"))
            request("text",dict(text="hello world"));request("launchApp",dict(package="com.example.game"))
            request("click",dict(x=1,y=1),5,True)
            request("text",dict(text="hello;bad"),2)
            process.stdin.write(b'{"action":"shutdown"}\n');process.stdin.flush();process.communicate(timeout=5)
            self.assertEqual(process.returncode,0)
            self.run_case(path)
            commands=[json.loads(line) for line in (log/"commands.jsonl").read_text("utf-8").splitlines()]
            self.assertTrue(any("swipe" in command for command in commands))
            self.assertTrue(any("hello%sworld" in command for command in commands))
            self.assertFalse(any("hello;bad" in command for command in commands))
        finally:
            if process.poll() is None: process.kill();process.communicate(timeout=5)


if __name__=="__main__":
    unittest.main(argv=[__file__,*base.REST],verbosity=2)
