"""Local Grenville integration tests. Uses the pinned SDK's UDP impairment fixture."""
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
BUILD = ROOT / "build"
sys.path.insert(0, str(BUILD / "fw/tests"))
from net_proxy import Link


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
            child = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT, cwd=BUILD)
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

    common = [str(BUILD / "grenville"), "--headless", "--coop-test", "--clients", str(args.guests)]
    if args.threaded:
        common += ["--threaded"]
    port = free_port()
    if args.relay:
        # No service installation, public listing, shared keys or persistent settings.
        cert, key = tmp / "directory.pem", tmp / "directory.key"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                        "ec_paramgen_curve:prime256v1", "-nodes", "-days", "1",
                        "-subj", "/CN=directory.test", "-addext", "subjectAltName=DNS:directory.test",
                        "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
        cfg = tmp / "directory.toml"
        cfg.write_text(f'listen="127.0.0.1:{port}"\nroom_limit=1\ncertificate="directory.pem"\nprivate_key="directory.key"\n')
        directory = Path(os.environ.get("ROOM_DIRECTORY", ROOT.parent / "RoomDirectory/target/release/room-directory"))
        spawn("directory", [directory.resolve(), cfg])
        time.sleep(.25)
        common += ["--local-directory", str(port), "--ca", str(cert)]
        host = spawn("host", common + ["--host"])
        code = wait_line(host, r"Room (\w+)")
        guest = common + ["--join", code, "--relay"]
    else:
        certs = Path(os.environ.get("FIELDWORK", ROOT.parent / "Fieldwork")) / "build/release/local-net"
        host = spawn("host", common + ["--host", "--port", str(port), "--cert", certs / "cert.pem",
                                       "--key", certs / "key.pem"])
        time.sleep(.25)
        guest = common + ["--connect", "127.0.0.1", "--ca", certs / "cert.pem"]
    for i in range(args.guests):
        connect = list(guest)
        if not args.relay:
            endpoint = port
            if args.impaired:
                sock = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                sock.bind(("127.0.0.1", 0))
                endpoint = sock.getsockname()[1]
                links.append(Link(sock, port, 100, 15, .04))
            connect += ["--port", str(endpoint)]
        spawn(f"guest{i+1}", connect + ["--net-stats"])

    deadline = time.monotonic() + 410
    last = ""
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
            for link in links:
                link.pump(True, False, max_wait=0)
            time.sleep(.0005)
        else:
            time.sleep(.03)
    else:
        raise TimeoutError("Co-op trial did not finish")
    expected = re.findall(r"^Result .+$", host.read_text(), re.M)
    assert len(expected) == 2 and "wave=5" in expected[0] and "run=2" in expected[1], expected
    path = "relay" if args.relay else "direct"
    assert host.read_text().count("path=" + path) >= args.guests
    for name, _, log in processes:
        if name.startswith("guest"):
            out = log.read_text()
            assert "Peer 0 path=" + path in out, out[-600:]
            assert re.findall(r"^Result .+$", out, re.M) == expected, out[-600:]
            stats = [line for line in out.splitlines() if line.startswith("Net ")]
            assert stats and all("rejected=0 " in line for line in stats), out[-600:]
            print(name, stats[-1])
    if links:
        assert all(l.dropped and l.duplicates and l.reorder for l in links)
        print("Dropped", sum(l.dropped for l in links), "of", sum(l.sent for l in links), "UDP packets")
    print(f"PASS {args.guests+1} players, {path}, matching results and restart")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("guests", type=int, choices=range(1, 10))
    route = cli.add_mutually_exclusive_group()
    route.add_argument("--relay", action="store_true")
    route.add_argument("--impaired", action="store_true")
    cli.add_argument("--threaded", action="store_true")
    args = cli.parse_args()
    with tempfile.TemporaryDirectory(prefix="grenville-") as folder, ExitStack() as stack:
        trial(args, Path(folder), stack)
