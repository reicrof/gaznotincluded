"""Check the lodge probe with matched cameras, optionally capturing paired PNGs."""
import argparse
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile

from offscreen import environment


def run(mode, output, height=720):
    with tempfile.TemporaryDirectory() as home:
        env = environment(home)
        env["GREN_PROBES"] = mode
        env.pop("GREN_PROBE_1080", None)
        if height == 1080:
            env["GREN_PROBE_1080"] = "1"
        if output:
            env["GREN_PROBE_OUTPUT"] = str(output.resolve())
        else:
            env.pop("GREN_PROBE_OUTPUT", None)
        result = subprocess.run(["./editor_test", "--preview", "29", "--threaded", "--ticks", "700"],
                                cwd=Path(os.environ["GRENVILLE_BIN"]).resolve(), env=env,
                                text=True, stdout=subprocess.PIPE, timeout=180)
        rows = []
        for line in result.stdout.splitlines():
            if line.startswith("PROBE,"):
                _, _, interval, total, depth = line.split(",")
                rows.append((int(interval) / 1e6, int(total) - int(depth), int(depth)))
            else:
                print(line, flush=True)
        result.check_returncode()
        if not output and len(rows) != 600:
            raise RuntimeError("Missing timed frames")
        return rows


def benchmark(modes, height, runs):
    samples = {mode: [] for mode in modes}
    for i in range(runs):
        for mode in (modes if i % 2 == 0 else reversed(modes)):
            samples[mode].extend(run(mode, None, height))
    for mode, rows in samples.items():
        times, draws, shadows = zip(*rows)
        times = sorted(times)
        count = len(times)
        late = sum(t > 1000 / 60 for t in times)
        print(f"{height}p {mode}, median {median(times):.3f} ms, p95 {times[95*count//100-1]:.3f} ms, "
              f"p99 {times[99*count//100-1]:.3f} ms, {late}/{count} over 16.67 ms, "
              f"median draws {median(draws):g} plus {median(shadows):g} shadow draws", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", type=Path)
    parser.add_argument("--benchmark", action="store_true")
    parser.add_argument("--height", type=int, choices=(720, 1080), default=720, help="Timed runs only")
    parser.add_argument("--runs", type=int, default=1, help="Repeat timed runs, reversing order each time")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    if args.capture:
        args.capture.mkdir(parents=True, exist_ok=True)
        for setting in ("off", "on"):
            run(setting, args.capture)
    if not args.capture or args.benchmark:
        benchmark(("off", "on", "force") if args.benchmark else ("on",), args.height, args.runs)
