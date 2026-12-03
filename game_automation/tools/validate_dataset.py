"""Validate exported YOLO labels and explicit splits without training dependencies."""
import argparse
import hashlib
import json
from pathlib import Path


def validate(root, require_splits=False):
    """Check classes, normalized boxes, missing pairs and cross-split duplicates."""
    root = Path(root)
    errors = []
    counts = {}
    try:
        classes = json.loads((root / "classes.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        return {"valid": False, "errors": [str(error)], "counts": {}}
    if (not isinstance(classes, list) or not classes or
            any(not isinstance(name, str) or not name for name in classes) or
            len(set(classes)) != len(classes)):
        return {"valid": False, "errors": ["classes.json needs unique nonempty names"], "counts": {}}
    content_splits = {}
    identifier_splits = {}
    for split in ("train", "val", "test"):
        images = list((root / "images" / split).glob("*"))
        images = [path for path in images if path.suffix.lower() in (".png", ".jpg", ".jpeg", ".bmp")]
        counts[split] = len(images)
        image_names = {path.stem for path in images}
        if len(image_names) != len(images):
            errors.append("Duplicate image stem within split: " + split)
        for image in images:
            digest = hashlib.sha256(image.read_bytes()).hexdigest()
            for mapping, identity in ((content_splits, digest), (identifier_splits, image.stem)):
                if identity in mapping and mapping[identity] != split:
                    errors.append(f"Cross-split duplicate: {image}")
                mapping[identity] = split
            label = root / "labels" / split / (image.stem + ".txt")
            if not label.is_file():
                errors.append(f"Missing label: {label}")
                continue
            for number, line in enumerate(label.read_text(encoding="utf-8").splitlines(), 1):
                try:
                    values = line.split()
                    if len(values) != 5:
                        raise ValueError("expected class cx cy w h")
                    category = int(values[0])
                    cx, cy, width, height = map(float, values[1:])
                    if (not 0 <= category < len(classes) or not 0 < width <= 1 or
                            not 0 < height <= 1 or not 0 <= cx <= 1 or not 0 <= cy <= 1 or
                            cx - width / 2 < -1e-6 or cx + width / 2 > 1 + 1e-6 or
                            cy - height / 2 < -1e-6 or cy + height / 2 > 1 + 1e-6):
                        raise ValueError("class or normalized box out of range")
                except ValueError as error:
                    errors.append(f"{label}:{number}: {error}")
        for label in (root / "labels" / split).glob("*.txt"):
            if label.stem not in image_names:
                errors.append(f"Orphan label: {label}")
    if require_splits and (counts["train"] == 0 or counts["val"] == 0):
        errors.append("Training requires both train and val images")
    return {"valid": not errors, "errors": errors, "counts": counts, "classes": classes}


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory")
    parser.add_argument("--require-splits", action="store_true")
    arguments = parser.parse_args()
    report = validate(arguments.directory, arguments.require_splits)
    print(json.dumps(report, ensure_ascii=False, indent=2))
    raise SystemExit(0 if report["valid"] else 1)
