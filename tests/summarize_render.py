"""Summarize one Measure-Render.ps1 output tree. No third-party dependencies."""

import argparse
import csv
import math
import re
from pathlib import Path
from statistics import median


def trace(path):
    with path.open(encoding="utf-8-sig") as file:
        rows = []
        for line, row in enumerate(csv.DictReader(file), 2):
            try:
                values = {k: float(v) for k, v in row.items()}
                if not all(map(math.isfinite, values.values())):
                    raise ValueError
            except (TypeError, ValueError) as error:
                raise ValueError(f"{path}:{line}: incomplete or invalid sample") from error
            rows.append(values)
        return rows


def values(path):
    data = [float(x) for x in path.read_text(encoding="utf-8-sig").strip().split(",")]
    if not all(map(math.isfinite, data)):
        raise ValueError(f"{path}: nonfinite value")
    return data


def directions(views, steps=None):
    """Use recorded destinations, or infer the first two axis moves in legacy traces."""
    if steps is not None:
        by_id = {v["view"]: v for v in views}
        start, right, down = (by_id[i] for i in steps)
        pairs = [(start, right), (right, down)]
    else:
        pairs = zip(views, views[1:])
    result = {}
    for a, b in pairs:
        dx, dy = b["x"] - a["x"], b["y"] - a["y"]
        if dx > 0.01 and abs(dy) <= 0.01 and "down" not in result:
            result.setdefault("right", (b["complete"], dx))
        elif dy > 0.01 and abs(dx) <= 0.01:
            result.setdefault("down", (b["complete"], dy))
    return result


def summarize(run):
    samples = trace(run / "views.csv")
    jobs = trace(run / "jobs.csv")
    if not samples or not jobs:
        raise ValueError(f"{run}: no samples or jobs")
    # Keep the last observation of every destination, including superseded
    # views. Missing times stay negative instead of entering latency medians.
    views = list({row["view"]: row for row in samples}.values())
    first, last = views[0], views[-1]
    result = {"id": run.name}
    for key in ("dpi", "zoom", "w", "h", "tileW", "tileH", "ring", "overlap",
                "firstPage", "firstTile", "complete", "tiles"):
        result[key] = first[key]
    for key in ("cache", "pendingPage", "pendingTile", "lists", "active", "pool", "ws", "private"):
        result[key] = max(row[key] for row in samples)
    # Older traces do not distinguish bitmap sources retained outside the LRU.
    if "uncachedSlotBytes" in first and "uncachedTileBytes" in first:
        for key in ("uncachedSlotBytes", "uncachedTileBytes"):
            result[key] = max(row[key] for row in samples)
        result["liveBitmapBytes"] = max(
            row["cache"] + row["uncachedSlotBytes"] + row["uncachedTileBytes"] for row in samples)
    for key in ("hits", "misses", "rejected", "evictions", "interrupted", "partialSwaps",
                "missingPages", "missingTiles", "busy", "book"):
        result[key] = last[key]
    result["lastComplete"] = last["complete"]
    if "slotReuses" in last:
        result["slotReuses"] = last["slotReuses"]
    result["lastX"], result["lastY"] = last["x"], last["y"]
    result["attachMs"] = sum(row["attachMs"] for row in samples)
    for key in ("queueMs", "renderMs", "copyMs", "list", "outsidePixels"):
        result[key] = sum(job[key] for job in jobs)
    result["target"] = jobs[0]["canonical"]
    result["base"] = jobs[0]["actual"]
    tiles = [j for j in jobs if j["kind"] == 2 and j["w"] > 0]
    result["detail"] = tiles[0]["actual"] if tiles else -1
    result["renderedTiles"] = len(tiles)
    result["discarded"] = sum(j["status"] == 1 for j in jobs)
    result["errors"] = sum(j["status"] == 2 for j in jobs)
    result["tilePixels"] = sum(j["w"] * j["h"] for j in tiles)
    if (run / "memory.csv").exists():
        _, _, result["ws1500"], result["private1500"], result["peakWs"] = values(run / "memory.csv")
    if (run / "route.csv").exists():
        start, result["routeMs"], _, _, begin, end = values(run / "route.csv")
        # A final sample for the same view can arrive just after the script
        # marks the sweep start. Include that view, but no later destinations.
        ids = {v["view"] for v in samples if start <= v["ms"] <= begin}
        moves = [v for v in views if v["book"] == last["book"] and v["view"] in ids]
        steps = run / "steps.csv"
        axes = directions(moves, values(steps) if steps.exists() else None)
        if moves:
            begin = max(begin, moves[-1]["ms"])
        result["right"], result["stepX"] = axes.get("right", (-1, 0))
        result["down"], result["stepY"] = axes.get("down", (-1, 0))
        frames = [r["ms"] for r in trace(run / "frames.csv") if begin <= r["ms"] <= end]
        gaps = sorted(b-a for a, b in zip(frames, frames[1:]))
        result["frames"] = len(frames)
        result["p95"] = gaps[math.ceil(.95 * len(gaps))-1] if gaps else -1
        result["longFrames"] = sum(gap > 33.333 for gap in gaps)
        moving = [v for v in views if begin < v["ms"] <= end]
        result["incompleteMoves"] = sum(v["complete"] < 0 for v in moving)
        result["moves"] = len(moving)
        result["maxMissingPixels"] = max((v["missingPixels"] for v in moving), default=0)
    return {k: round(v, 5) if isinstance(v, float) else v for k, v in result.items()}


def write(path, rows):
    with path.open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, fieldnames=list(dict.fromkeys(k for row in rows for k in row)))
        writer.writeheader()
        writer.writerows(rows)


def main(root):
    runs = []
    for path in sorted(root.iterdir()):
        if not path.is_dir() or not any((path / name).exists() for name in ("views.csv", "jobs.csv", "frames.csv")):
            continue
        try:
            runs.append(summarize(path))
        except (OSError, KeyError, ValueError) as error:
            raise ValueError(f"{path}: invalid render trace ({error})") from error
    if not runs:
        raise ValueError("No runs")
    write(root / "runs.csv", runs)
    groups = {}
    for run in runs:
        groups.setdefault(re.sub(r"-\d+$", "", run["id"]), []).append(run)
    rows = []
    for name, group in groups.items():
        row = {"case": name, "runs": len(group),
               "unfinished": sum(r["complete"] < 0 or r["lastComplete"] < 0 or bool(r["busy"]) for r in group)}
        for key in dict.fromkeys(k for run in group for k in run):
            if key == "id":
                continue
            data = [run[key] for run in group if key in run and run[key] >= 0]
            if data:
                row[key + "Median"] = median(data)
                row[key + "Max"] = max(data)
        rows.append(row)
    write(root / "summary.csv", rows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    args = parser.parse_args()
    try:
        main(args.root)
    except (OSError, ValueError) as error:
        parser.error(str(error))
