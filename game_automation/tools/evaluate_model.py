"""Evaluate the runner's actual ONNX path against a fixed YOLO holdout split."""
import argparse
import hashlib
import json
from pathlib import Path

from probe_client import ProbeClient
from validate_dataset import validate


def iou(first, second):
    """Boxes use client pixels, with half-open edges and no added border pixel."""
    x = max(0, min(first[0] + first[2], second[0] + second[2]) - max(first[0], second[0]))
    y = max(0, min(first[1] + first[3], second[1] + second[3]) - max(first[1], second[1]))
    intersection = x * y
    union = first[2] * first[3] + second[2] * second[3] - intersection
    return intersection / union if union > 0 else 0


def score(samples, classes, operating_conf=0.25):
    """Classwise greedy IoU50 matching and 101-point interpolated AP50."""
    metrics = []
    for category, name in enumerate(classes):
        truth = {key: [box for cls, box in item["truth"] if cls == category]
                 for key, item in samples.items()}
        total = sum(map(len, truth.values()))
        predictions = sorted(((confidence, key, box) for key, item in samples.items()
                              for cls, confidence, box in item["predictions"] if cls == category),
                             key=lambda item: -item[0])
        matched = set()
        tp = fp = operating_tp = operating_fp = 0
        points = []
        for confidence, key, box in predictions:
            candidates = [(iou(box, target), index) for index, target in enumerate(truth[key])
                          if (key, index) not in matched]
            overlap, index = max(candidates, default=(0, -1))
            hit = overlap >= 0.5
            if hit:
                matched.add((key, index))
                tp += 1
            else:
                fp += 1
            if confidence >= operating_conf:
                operating_tp += int(hit)
                operating_fp += int(not hit)
            points.append((tp / total if total else 0, tp / (tp + fp)))
        ap = (sum(max((precision for recall, precision in points if recall >= level / 100),
                      default=0) for level in range(101)) / 101 if total else None)
        metrics.append(dict(name=name, groundTruth=total, predictions=len(predictions), ap50=ap,
                            recall=operating_tp / total if total else None,
                            precision=operating_tp / (operating_tp + operating_fp)
                            if operating_tp + operating_fp else 0,
                            falsePositives=operating_fp, falseNegatives=total - operating_tp))
    supported = [row["ap50"] for row in metrics if row["ap50"] is not None]
    return dict(map50=sum(supported) / len(supported) if supported else None, perClass=metrics,
                iou=0.5, apInterpolation="101-point", operatingConfidence=operating_conf)


def configuration_hash(config):
    """Hash the effective pipeline using sorted UTF-8 JSON, independent of formatting."""
    content = json.dumps(config, sort_keys=True, separators=(",", ":"), ensure_ascii=False,
                         allow_nan=False).encode("utf-8")
    return hashlib.sha256(content).hexdigest()


def configuration_changes(before, after, prefix=""):
    """List changed paths so explicitly accepted retuning remains reviewable."""
    if isinstance(before, dict) and isinstance(after, dict):
        result = []
        for key in sorted(before.keys() | after.keys()):
            path = prefix + "." + key if prefix else key
            if key not in before or key not in after:
                result.append(path)
            else:
                result.extend(configuration_changes(before[key], after[key], path))
        return result
    return [] if before == after else [prefix or "$"]


def gate(report, baseline=None, min_map=0.75, min_recall=0.70, max_drop=0.02,
         allow_config_change=False):
    """Reject incomparable datasets and missing key classes instead of hiding them."""
    failures = []
    if report["map50"] is None or report["map50"] < min_map:
        failures.append("mAP50 below minimum")
    for row in report["perClass"]:
        if row["recall"] is None or row["recall"] < min_recall:
            failures.append("Missing holdout examples or low recall: " + row["name"])
    if baseline:
        for name, source in (("current", report), ("baseline", baseline)):
            config = source.get("pipelineConfig")
            if not isinstance(config, dict) or source.get("pipelineConfigHash") != configuration_hash(config):
                failures.append("Missing or invalid effective pipeline configuration: " + name)
        if report.get("pipelineConfigHash") != baseline.get("pipelineConfigHash") and not allow_config_change:
            failures.append("Baseline is incomparable: pipelineConfigHash (explicitly allow retuning to compare)")
        for field in ("datasetHash", "split", "classes", "operatingConfidence", "apInterpolation", "iou", "collectionConfidence"):
            if report[field] != baseline.get(field):
                failures.append("Baseline is incomparable: " + field)
        if baseline.get("map50") is None or report["map50"] is None:
            failures.append("Baseline comparison requires valid mAP50")
        elif baseline["map50"] - report["map50"] > max_drop + 1e-9:
            failures.append("mAP50 regression exceeds allowed absolute drop")
    return failures


def evaluate(options):
    """Dataset bytes and labels are hashed so a baseline has a reproducible identity."""
    root = Path(options.dataset).resolve()
    validation = validate(root)
    if not validation["valid"]:
        raise ValueError(json.dumps(validation, ensure_ascii=False))
    classes = validation["classes"]
    samples = {}
    digest = hashlib.sha256(json.dumps(classes, ensure_ascii=False).encode("utf-8"))
    images = sorted(path for path in (root / "images" / options.split).iterdir()
                    if path.suffix.lower() in (".png", ".jpg", ".jpeg", ".bmp"))
    if not images:
        raise ValueError("Holdout split is empty")
    # One worker owns the loaded model throughout the holdout evaluation.
    with ProbeClient(options.runner, options.package, options.models_root) as client:
        environment = None
        pipeline_config = None
        sample_records = []
        for image in images:
            label = root / "labels" / options.split / (image.stem + ".txt")
            for content in (image.name.encode("utf-8"), image.read_bytes(), label.read_bytes()):
                digest.update(len(content).to_bytes(8, "little"))
                digest.update(content)
            result = client.probe(image, args=dict(conf=options.collect_conf, maxCount=50))["result"]
            if result["classes"] != classes:
                raise ValueError("Dataset class mapping differs from model metadata")
            # Detection coordinates are physical image pixels; normalization uses the full frame.
            width, height = result["frameWidth"], result["frameHeight"]
            truth = []
            for line in label.read_text("utf-8").splitlines():
                category, cx, cy, w, h = map(float, line.split())
                truth.append((int(category), ((cx - w / 2) * width, (cy - h / 2) * height,
                                              w * width, h * height)))
            predictions = []
            for box in result["items"]:
                category = classes.index(box["cls"])
                predictions.append((category, box["conf"], tuple(box[key] for key in ("x", "y", "w", "h"))))
            samples[image.name] = dict(truth=truth, predictions=predictions)
            current = {key: result.get(key) for key in ("modelHash", "modelMetadataHash", "modelVersion", "ep", "device", "inputSize")}
            if environment is not None and current != environment:
                raise ValueError("Model identity changed during holdout evaluation")
            environment = current
            effective = result.get("effectiveConfig")
            if not isinstance(effective, dict):
                raise ValueError("Runner does not provide effectiveConfig; update the runner")
            if pipeline_config is not None and effective != pipeline_config:
                raise ValueError("Effective pipeline changed during holdout evaluation")
            pipeline_config = effective
            sample_records.append(dict(image=image.name, width=width, height=height,
                                       detections=len(predictions)))
    report = score(samples, classes, options.operating_conf)
    report.update(schemaVersion=2, datasetHash=digest.hexdigest(), split=options.split, classes=classes,
                  images=len(images), model=environment, collectionConfidence=options.collect_conf,
                  pipelineConfig=pipeline_config, pipelineConfigHash=configuration_hash(pipeline_config),
                  pipelineConfigHashAlgorithm="sha256-sorted-json-utf8-v1", samples=sample_records,
                  thresholds=dict(minMap50=options.min_map, minRecall=options.min_recall, maxDrop=options.max_drop))
    baseline = json.loads(Path(options.baseline).read_text("utf-8")) if options.baseline else None
    allow_change = getattr(options, "allow_config_change", False)
    report["baseline"] = None if not baseline else dict(
        sourceReportHash=configuration_hash(baseline), map50=baseline.get("map50"),
        pipelineConfig=baseline.get("pipelineConfig"), pipelineConfigHash=baseline.get("pipelineConfigHash"),
        thresholds=baseline.get("thresholds"), perClass=baseline.get("perClass"),
        configurationChanges=configuration_changes(baseline.get("pipelineConfig"), pipeline_config),
        configChangeAllowed=allow_change, model=baseline.get("model"))
    report["failures"] = gate(report, baseline, options.min_map, options.min_recall, options.max_drop,
                              allow_config_change=allow_change)
    report["passed"] = not report["failures"]
    Path(options.output).parent.mkdir(parents=True, exist_ok=True)
    Path(options.output).write_text(json.dumps(report, ensure_ascii=False, indent=2), "utf-8")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for name in ("runner", "package", "models-root", "dataset", "output"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--split", choices=("val", "test"), default="test")
    parser.add_argument("--baseline")
    parser.add_argument("--allow-config-change", action="store_true",
                        help="Explicitly compare retuned pipelines; changes remain recorded in the report")
    parser.add_argument("--collect-conf", type=float, default=0.001)
    parser.add_argument("--operating-conf", type=float, default=0.25)
    parser.add_argument("--min-map", type=float, default=0.75)
    parser.add_argument("--min-recall", type=float, default=0.70)
    parser.add_argument("--max-drop", type=float, default=0.02)
    args = parser.parse_args()
    if not 0 <= args.collect_conf <= args.operating_conf <= 1:
        parser.error("Require 0 <= collection confidence <= operating confidence <= 1")
    if any(not 0 <= value <= 1 for value in (args.min_map, args.min_recall, args.max_drop)):
        parser.error("Precision thresholds and allowed drop must be finite values within 0..1")
    result = evaluate(args)
    print(json.dumps(result, ensure_ascii=False, indent=2))
    raise SystemExit(0 if result["passed"] else 1)
