"""Measure warmed frame intervals with GTAO continuously enabled or alternating on and off."""
import argparse
import csv
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile

from offscreen import environment


def run(scene, setting, height, capture=None):
    with tempfile.TemporaryDirectory() as home:
        env = environment(home)
        env["GREN_GTAO_BENCH"] = setting
        env.pop("GREN_GTAO_CAPTURE", None)
        env.pop("GREN_GTAO_1080", None)
        if height == 1080:
            env["GREN_GTAO_1080"] = "1"
        if capture:
            env["GREN_GTAO_CAPTURE"] = str(capture)
        args = ["./editor_test", "--preview", str(scene), "--threaded"]
        continuous = setting in ("exterior", "sweep")
        if continuous:
            args.extend(["--ticks", "700"])
        result = subprocess.run(args,
                                cwd=Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve(),
                                env=env, text=True, stdout=subprocess.PIPE, check=True, timeout=120)
        rows = [tuple(map(int, line.split(",")[1:])) for line in result.stdout.splitlines()
                if line.startswith("GTAO,")]
        if capture:
            if not capture.is_file():
                raise RuntimeError("Missing capture")
        elif any(row[1:3] != (height*16//9, height) for row in rows):
            raise RuntimeError("Unexpected target dimensions")
        elif len(rows) != (600 if continuous else 200):
            raise RuntimeError(f"Only {len(rows)} timed frames")
        return rows


def stats(ms):
    return f"{median(ms):.3f} ms median, {sorted(ms)[len(ms)*95//100-1]:.3f} ms p95"


def exterior_stats(times):
    ms = sorted(ns / 1e6 for ns in times)
    late = sum(ns * 60 > 1_000_000_000 for ns in times)
    return (f"{stats(ms)}, {ms[len(ms)*99//100-1]:.3f} ms p99, {ms[-1]:.3f} ms max, "
            f"{late}/{len(ms)} over 16.67 ms")


def exterior(args, out, writer):
    mode = "sweep" if args.exterior == "sweep" else "exterior"
    times = []
    for i in range(args.rounds):
        rows = run(27, mode, args.height)
        for expected, (active, w, h, frame, draws, volumes, ns) in enumerate(rows, 61):
            if not active or frame != expected or not volumes:
                raise RuntimeError(f"Unexpected exterior frame {frame}, GTAO {active}, volumes {volumes}")
            writer.writerow((mode, i+1, "on", w, h, frame, draws, volumes, ns))
            times.append(ns)
        print(f"{mode} {i+1} ({w}x{h}) {exterior_stats(times[-len(rows):])}", flush=True)
    print(f"All exterior frames {exterior_stats(times)}", flush=True)
    if args.capture:
        run(27, mode, args.height, out / f"{mode}-on.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rounds", type=int, default=4)
    parser.add_argument("--height", type=int, choices=[720, 1080], default=720)
    parser.add_argument("--output", type=Path, default=Path("build/gtao"))
    parser.add_argument("--capture", action="store_true", help="Save separate untimed PNGs")
    parser.add_argument("--exterior", choices=["fixed", "sweep"], nargs="?", const="fixed",
                        help="Time 600 consecutive exterior frames with GTAO on, optionally turning 360 degrees")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("Use at least one round")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    scenes = {"lodge": 28, "outside": 27, "combat": 26}
    results = {name: {"off": [], "on": [], "delta": []} for name in scenes}
    with (out / "frames.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["scene", "round", "gtao", "width", "height", "frame", "draws", "volumes", "ns"])
        if args.exterior:
            return exterior(args, out, writer)
        for i in range(args.rounds):
            for name in (reversed(scenes) if i % 2 else scenes):
                # Complementary runs give both settings at exactly the same ticks.
                pair = {"off": {}, "on": {}}
                for first in (("on", "off") if i % 2 else ("off", "on")):
                    for active, *row in run(scenes[name], first, args.height):
                        mode = "on" if active else "off"
                        pair[mode][row[2]] = row
                        writer.writerow((name, i+1, mode, *row))
                        results[name][mode].append(row[-1] / 1e6)
                    stream.flush()
                if len(pair["off"]) != 200 or pair["off"].keys() != pair["on"].keys():
                    raise RuntimeError("Missing paired frames")
                for tick, a in pair["off"].items():
                    b = pair["on"][tick]
                    if a[:3] != b[:3] or a[3]+2 != b[3] or a[4] != b[4]:
                        raise RuntimeError(f"Unmatched render counts for {name}: {a} vs {b}")
                    results[name]["delta"].append((b[-1]-a[-1])/1e6)
                print(f"{name} {i+1} ({a[0]}x{a[1]}) paired median {median(results[name]['delta'][-200:]):+.3f} ms",
                      flush=True)
    for name, data in results.items():
        print(f"{name} off {stats(data['off'])}, on {stats(data['on'])}, paired median {median(data['delta']):+.3f} ms")
    if args.capture:
        for name, scene in scenes.items():
            for mode in ("off", "on"):
                run(scene, mode, args.height, out / f"{name}-{mode}.png")


if __name__ == "__main__":
    main()
