"""Local Grenville integration tests. Uses Fieldwork's UDP impairment fixture."""
import argparse
from contextlib import ExitStack
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(os.environ.get("GRENVILLE_BIN", ROOT / "zig-out/bin")).resolve()
sys.path.insert(0, str(BUILD.parent / "tests"))


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def trial(args, tmp, stack):
    processes = []
    links = []

    def spawn(name, command):
        log = tmp / name
        with log.open("wb") as output:
            from offscreen import environment
            child = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT, cwd=BUILD,
                                     env=environment(tmp / ("home-" + name)))
        processes.append((name, child, log))
        def stop():
            if child.poll() is None:
                child.terminate()
            child.wait(timeout=5)
        stack.callback(stop)
        return log

    def wait_line(log, pattern):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if match := re.search(pattern, log.read_text()):
                return match[1]
            if any(p.poll() is not None for _, p, _ in processes):
                break
            time.sleep(.03)
        raise RuntimeError(f"Waiting for {pattern} in {log.name}: {log.read_text()}")

    mode = "--playtest" if args.playtest else "--coop-test"
    if args.continuity:
        mode = "--continuity-test"
    elif args.interactions:
        mode = "--interaction-test"
    common = [str(BUILD / "grenville"), "--headless", mode, "--clients", str(args.guests)]
    if args.threaded:
        common += ["--threaded"]
    port = free_port()
    # The Zig SDK ships no development keys. Keep the test credentials in
    # this trial's private temporary directory, including for direct games.
    cert, key = tmp / "directory.pem", tmp / "directory.key"
    name = "directory.test" if args.relay else "localhost"
    names = f"DNS:{name}" if args.relay else "DNS:localhost,IP:127.0.0.1"
    # Match Fieldwork's fixture. macOS LibreSSL defaults to explicit EC
    # parameters, which the SDK's Mbed TLS root loader cannot read.
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-pkeyopt", "ec_param_enc:named_curve",
                    "-nodes", "-days", "1",
                    "-subj", f"/CN={name}", "-addext", f"subjectAltName={names}",
                    "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
    host_args = ["--host", "--name", "山田🔥", "--history-base", str(tmp / "host-match")]
    if args.relay:
        # No service installation, public listing, shared keys or persistent settings.
        cfg = tmp / "directory.toml"
        cfg.write_text(f'listen="127.0.0.1:{port}"\nroom_limit=1\ncertificate="directory.pem"\nprivate_key="directory.key"\n')
        directory = Path(os.environ.get("ROOM_DIRECTORY", ROOT.parent / "RoomDirectory/target/release/room-directory"))
        spawn("directory", [directory.resolve(), cfg])
        time.sleep(.25)
        common += ["--local-directory", str(port), "--ca", str(cert)]
        host = spawn("host", common + host_args)
        code = wait_line(host, r"Room (\w+)")
        guest = common + ["--join", code, "--relay"]
    else:
        host = spawn("host", common + host_args + ["--port", str(port), "--cert", cert, "--key", key])
        time.sleep(.25)
        guest = common + ["--connect", "127.0.0.1", "--ca", cert]
    if args.continuity:
        wait_line(host, r"Waiting for (late player)")
    for i in range(1 if args.continuity else args.guests):
        connect = list(guest)
        if not args.relay:
            endpoint = port
            if args.impaired or args.continuity or args.interactions:
                from net_proxy import Link
                sock = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                sock.bind(("127.0.0.1", 0))
                endpoint = sock.getsockname()[1]
                links.append(Link(sock, port, 200, 0, 0) if args.interactions else Link(sock, port, 100, 15, .04))
            connect += ["--port", str(endpoint)]
        spawn(f"guest{i+1}", connect + ["--net-stats", "--name", f"André👩🏽‍🚀{i+1}"])

    deadline = time.monotonic() + (960 if args.playtest else 410)
    last = ""
    started_second = False
    while time.monotonic() < deadline:
        for name, proc, log in processes:
            if proc.poll() or (name == "directory" and proc.poll() is not None):
                raise RuntimeError(f"{name} exited {proc.returncode}: {log.read_text()[-900:]}")
        if all(p.poll() is not None for name, p, _ in processes if name != "directory"):
            break
        output = host.read_text()
        if output != last:
            print(output[len(last):], end="", flush=True)
            last = output
        if links:
            blackout = False
            if args.continuity:
                blackout = output.count("Interrupt ") > output.count("Reservation ")
                if "Waiting for intermission player" in output and not started_second:
                    spawn("guest2", guest + ["--port", str(port), "--net-stats", "--name", "Ольга🎮2"])
                    started_second = True
            for link in links:
                link.pump(args.impaired, blackout, max_wait=0)
            time.sleep(.0005)
        else:
            time.sleep(.03)
    else:
        raise TimeoutError("Co-op trial did not finish")
    expected = re.findall(r"^Result .+$", host.read_text(), re.M)
    if args.continuity:
        assert started_second and len(expected) == 1 and "resumed=1" in expected[0]
        assert host.read_text().count("Reservation ") == 2 and links[0].dropped > 0
    elif args.interactions:
        assert expected == ["Result interactions revive=1 shop=1 rejected-shove=1 throw=1"]
        assert links[0].sent > 0
    elif args.playtest:
        assert len(expected) == 1 and "wave=5" in expected[0] and "victory" in expected[0], expected
        assert host.read_text().count("Intermission complete after 3600 ticks") == 4
    else:
        assert len(expected) == 2 and "wave=5" in expected[0] and "run=2" in expected[1], expected
    # A headless authority produces one visual recording per run, including
    # the last published tick if this driver exits during the match.
    matches = list(tmp.glob("host-match-*.fwm"))
    assert len(matches) == len(expected) and all(m.stat().st_size for m in matches), matches
    from offscreen import environment
    for match in matches:
        # The full playtest reviews seven minutes, including every intermission.
        subprocess.run([BUILD / "grenville", "--threaded", "--headless", "--review", match],
                       cwd=BUILD, timeout=120 if args.playtest else 45, check=True, env=environment(tmp / "viewer"))
    if not args.playtest:
        names = {"山田🔥", *(f"André👩🏽‍🚀{i+1}" for i in range(args.guests))}
        if args.continuity:
            names = {"山田🔥", "André👩🏽‍🚀1", "Ольга🎮2"}
        def roster(log):
            rows = re.findall(r"^Test roster (\d+) (\d+) (\d+) (.+)$", log.read_text(), re.M)
            ids = {(slot, pid, text) for _, slot, pid, text in rows}
            assert len(ids) == len(names) and {text for _, _, text in ids} == names, (log, ids)
            assert len({pid for _, pid, _ in ids}) == len(names)
            if not args.continuity and not args.interactions:
                for run in ("1", "2"):
                    assert {text for n, _, _, text in rows if n == run} == names, (log, run, ids)
            return ids
        original = roster(host)
        for name, _, log in processes:
            if name.startswith("guest"):
                assert roster(log) == original, name
        print("PASS exact UTF-8 roster and player IDs on all peers")
    path = "relay" if args.relay else "direct"
    assert host.read_text().count("path=" + path) >= args.guests
    for name, _, log in processes:
        if name.startswith("guest"):
            out = log.read_text()
            assert "Peer 0 path=" + path in out, out[-600:]
            assert re.findall(r"^Result .+$", out, re.M) == expected, out[-600:]
            stats = [line for line in out.splitlines() if line.startswith("Net ")]
            if args.continuity:
                continue
            assert stats and all("rejected=0 " in line for line in stats), out[-600:]
            if args.interactions:
                # Verify the link actually delayed the guest's traffic.
                assert any(float(ms) >= 150 for ms in re.findall(r"rtt=([\d.]+)ms", out)), stats
            print(name, stats[-1])
    if args.impaired:
        assert all(l.dropped and l.duplicates and l.reorder for l in links)
        print("Dropped", sum(l.dropped for l in links), "of", sum(l.sent for l in links), "UDP packets")
    scenario = "five full waves" if args.playtest else "restart"
    if args.continuity:
        scenario = "late joins and two automatic resumes"
    elif args.interactions:
        scenario = "stale interaction prompts at 200 ms RTT"
    print(f"PASS {args.guests+1} players, {path}, matching results, {scenario}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("guests", type=int, choices=range(1, 10))
    route = cli.add_mutually_exclusive_group()
    route.add_argument("--playtest", action="store_true", help="normal five-wave direct game with earned supplies")
    route.add_argument("--continuity", action="store_true", help="two late arrivals and two outages")
    route.add_argument("--interactions", action="store_true", help="stale shop and ATV prompts at 200 ms RTT")
    route.add_argument("--relay", action="store_true")
    route.add_argument("--impaired", action="store_true")
    cli.add_argument("--threaded", action="store_true")
    args = cli.parse_args()
    if args.interactions and args.guests != 1:
        cli.error("--interactions uses one guest")
    if args.continuity and args.guests != 2:
        cli.error("--continuity uses two guests")
    with tempfile.TemporaryDirectory(prefix="grenville-") as folder, ExitStack() as stack:
        trial(args, Path(folder), stack)
