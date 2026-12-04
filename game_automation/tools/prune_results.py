"""Preview or apply retention only to completed, recognized runner result trees."""
import argparse
import json
from pathlib import Path
import shutil
import time


def candidates(root):
    """Active runs lack summary.json; symlinks and unknown directories are preserved."""
    root = Path(root).resolve(strict=True)
    records = []
    for directory in root.iterdir():
        if not directory.is_dir() or directory.is_symlink() or directory.is_junction():
            continue
        summary = directory / "summary.json"
        try:
            report = json.loads(summary.read_text("utf-8"))
            if (report.get("resultSchemaVersion") != 2 or report.get("runId") != directory.name
                    or not isinstance(report.get("attempts"), list)
                    or not isinstance(report.get("tasks"), list)):
                continue
            # Never traverse a reparse point, even inside an otherwise recognized run.
            pending = [directory]
            size = 0
            contains_link = False
            while pending and not contains_link:
                for path in pending.pop().iterdir():
                    if path.is_symlink() or path.is_junction():
                        contains_link = True
                        break
                    if path.is_dir():
                        pending.append(path)
                    elif path.is_file():
                        size += path.stat().st_size
            if contains_link:
                continue
            records.append(dict(path=str(directory), bytes=size, modified=summary.stat().st_mtime))
        except (OSError, ValueError):
            continue
    return sorted(records, key=lambda row: row["modified"])


def plan(root, days, max_bytes, now=None):
    """Expire by age first, then evict oldest completed runs to meet the byte budget."""
    records = candidates(root)
    now = time.time() if now is None else now
    total = sum(record["bytes"] for record in records)
    removed = []
    for record in records:
        expired = days is not None and record["modified"] < now - days * 86400
        if expired or (max_bytes is not None and total > max_bytes):
            removed.append(record)
            total -= record["bytes"]
    return dict(remove=removed, remainingCompletedBytes=total,
                preservedUnrecognized=True, activeRunsExcluded=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--days", type=float)
    parser.add_argument("--max-bytes", type=int)
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    if ((args.days is None and args.max_bytes is None) or
            (args.days is not None and args.days < 0) or
            (args.max_bytes is not None and args.max_bytes < 0)):
        parser.error("Specify a nonnegative age or byte budget")
    report = plan(args.root, args.days, args.max_bytes)
    report["applied"] = args.apply
    if args.apply:
        root = Path(args.root).resolve(strict=True)
        # Recheck each immediate child and its summary before recursive removal.
        allowed = {row["path"] for row in candidates(root)}
        for row in report["remove"]:
            target = Path(row["path"])
            if target.resolve().parent != root or str(target) not in allowed:
                raise RuntimeError("Retention target changed during planning")
            shutil.rmtree(target)
    print(json.dumps(report, ensure_ascii=False, indent=2))
