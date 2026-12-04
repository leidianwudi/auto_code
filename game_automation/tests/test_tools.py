"""Precision gates and retention tests use only standard-library fixtures."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from evaluate_model import gate, score, configuration_hash, configuration_changes
from prune_results import plan


class ToolTests(unittest.TestCase):
    def test_duplicate_detections_and_negative_images(self):
        samples = dict(positive=dict(truth=[(0, (0, 0, 10, 10))], predictions=[
            (0, 0.95, (0, 0, 10, 10)), (0, 0.9, (0, 0, 10, 10))]),
            negative=dict(truth=[], predictions=[(0, 0.99, (0, 0, 10, 10))]))
        result = score(samples, ["enemy"])
        self.assertAlmostEqual(result["map50"], 0.5)
        self.assertEqual(result["perClass"][0]["falsePositives"], 2)
        self.assertEqual(result["perClass"][0]["recall"], 1)

    def test_missing_classes_and_changed_datasets_fail_gate(self):
        result = score({}, ["enemy"])
        self.assertTrue(gate(result))
        perfect = score({"a": dict(truth=[(0, (0, 0, 10, 10))],
                                   predictions=[(0, 1, (0, 0, 10, 10))])}, ["enemy"])
        perfect.update(datasetHash="a", split="test", classes=["enemy"], collectionConfidence=.001)
        perfect.update(pipelineConfig={"nmsIou": .45}, pipelineConfigHash=configuration_hash({"nmsIou": .45}))
        baseline = dict(perfect, datasetHash="b")
        self.assertTrue(any("incomparable" in error for error in gate(perfect, baseline)))
        self.assertEqual(gate(perfect, perfect), [])

    def test_configuration_changes_require_explicit_baseline_permission(self):
        """Pipeline hashes include effective ROI/NMS/classes and detect edited report content."""
        config = dict(roi=dict(mode="named", x=10, y=20, w=30, h=40), nmsIou=.45,
                      classes=["unit"], minBoxPx=2)
        report = score({"a": dict(truth=[(0, (0, 0, 10, 10))],
                                  predictions=[(0, 1, (0, 0, 10, 10))])}, ["unit"])
        report.update(datasetHash="fixed", split="test", classes=["unit"], collectionConfidence=.001,
                      pipelineConfig=config, pipelineConfigHash=configuration_hash(config))
        changed = dict(config, nmsIou=.65)
        candidate = dict(report, pipelineConfig=changed, pipelineConfigHash=configuration_hash(changed))
        self.assertTrue(any("pipelineConfigHash" in error for error in gate(candidate, report)))
        self.assertEqual(gate(candidate, report, allow_config_change=True), [])
        self.assertEqual(configuration_changes(config, changed), ["nmsIou"])
        invalid = dict(candidate, pipelineConfigHash=report["pipelineConfigHash"])
        self.assertTrue(any("invalid effective" in error for error in gate(invalid, report)))
        legacy = dict(report)
        del legacy["pipelineConfig"]
        self.assertTrue(any("Missing" in error for error in gate(candidate, legacy, allow_config_change=True)))

    def test_retention_preserves_active_and_unrelated_directories(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name in ("active", "unrelated", "completed", "legacy"):
                (root / name).mkdir()
                (root / name / "data.txt").write_text("evidence", "utf-8")
            (root / "unrelated" / "summary.json").write_text("{}", "utf-8")
            (root / "completed" / "summary.json").write_text(json.dumps(
                dict(resultSchemaVersion=2, runId="completed", attempts=[], tasks=[])), "utf-8")
            # v1 不再识别，保留目录而不是按旧结构清理。
            (root / "legacy" / "summary.json").write_text(json.dumps(
                dict(resultSchemaVersion=1, runId="legacy", attempts=[])), "utf-8")
            report = plan(root, None, 0)
            self.assertEqual([Path(row["path"]).name for row in report["remove"]], ["completed"])
            self.assertTrue((root / "completed").exists())
            self.assertTrue((root / "legacy").exists())


if __name__ == "__main__":
    unittest.main()
