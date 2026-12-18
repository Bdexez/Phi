"""Measure steady-state Sanctuary throughput with stat unit and stat gpu."""
import argparse
import collections
import json
from pathlib import Path
import re
import statistics
import subprocess


def summarize(log, warmup):
    rows = []
    times = []
    groups = collections.defaultdict(list)
    for line in log.splitlines():
        if "stat: unit frame=" in line:
            row = {k: float(v) for k, v in re.findall(r"(\w+)=([0-9.]+)", line)}
            frame = int(row["frame"])
            if frame != len(times):
                raise ValueError(f"Missing frame near {frame}")
            times.append(float(line.split("]")[0].strip("[ ")))
            if frame > warmup:
                row["outside_waits"] = row["render"] - sum(row[k] for k in ("fence", "acquire", "present"))
                rows.append(row)
        elif "stat: gpu " in line and len(times) > warmup + 1:
            name, value = line.split("stat: gpu ", 1)[1].rsplit(" ", 1)
            groups[name].append(float(value))
    if not rows or times[-1] <= times[warmup]:
        raise ValueError("No complete timed interval. Enable stat.log, stat unit and stat gpu.")
    # Simulation delta can be forced or capped. Measure elapsed log time instead.
    elapsed = times[-1] - times[warmup]
    keys = ("render", "fence", "acquire", "present", "outside_waits", "gpu", "draws",
            "triangles", "bytes", "sets")
    return {"frames": len(rows), "seconds": elapsed, "fps": len(rows) / elapsed,
            "mean": {k: statistics.fmean(r[k] for r in rows) for k in keys},
            "median_outside_waits_ms": statistics.median(r["outside_waits"] for r in rows),
            "gpu_ms_per_frame": {k: sum(v) / len(rows) for k, v in groups.items()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/bin/sanctuary"))
    parser.add_argument("--read", type=Path, help="Summarize an existing stat.log file")
    parser.add_argument("--warmup", type=int, default=60)
    parser.add_argument("--frames", type=int, default=600)
    parser.add_argument("--width", type=int, default=1600)
    parser.add_argument("--height", type=int, default=900)
    parser.add_argument("--shadow", type=int, default=2048)
    parser.add_argument("--window", action="store_true", help="Include acquire/present")
    parser.add_argument("--set", action="append", default=[], help="Extra engine setting")
    args = parser.parse_args()
    if args.warmup < 0 or args.frames < 1:
        parser.error("Use a nonnegative warmup and at least one measured frame.")
    if args.read:
        log = args.read.read_text()
    else:
        cmd = [str(args.binary.resolve()), "--strict", "--frames", str(args.frames + args.warmup + 1),
               "--exec", "stat unit; stat gpu"]
        if not args.window:
            cmd.append("--headless")
        for config in ["jobs.threads=2", f"window.width={args.width}", f"window.height={args.height}",
                       f"renderer.shadow_map_size={args.shadow}", "rhi.validation=false", "renderer.vsync=false",
                       "sanctuary.orbit=false", "sanctuary.hud=false", "stat.log=true",
                       "engine.forced_delta=0.016666666666667", *args.set]:
            cmd.extend(["--set", config])
        run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if run.returncode:
            raise SystemExit(run.stdout[-2000:] or f"Sanctuary exited with {run.returncode}")
        log = run.stdout
    print(json.dumps(summarize(log, args.warmup), indent=2))


if __name__ == "__main__":
    main()
