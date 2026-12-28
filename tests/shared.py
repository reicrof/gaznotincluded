"""Shared-F12 integration. A real dedicated server, two game clients and a map author."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time

root = Path(__file__).resolve().parents[1]
bin_dir = Path(os.environ["GRENVILLE_BIN"]).resolve()
tools = Path(os.environ["FIELDWORK_TOOLS"]).resolve()
sys.path.insert(0, str(tools))
from mcp import SharedClient


def port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def moved(data, name, x):
    end = 20 + struct.unpack_from("<I", data, 12)[0]
    doc = json.loads(data[20:end])
    node = next(n for n in doc["nodes"] if n["name"] == name)
    node["translation"][0] = x
    body = json.dumps(doc, separators=(",", ":")).encode()
    body += b" " * (-len(body) % 4)
    return struct.pack("<4sIII4s", b"glTF", 2, 20 + len(body) + len(data) - end,
                       len(body), b"JSON") + body + data[end:]


def check(work, stack):
    game_port, edit_port = port(), port()
    while game_port == edit_port:
        edit_port = port()
    cert, key = work / "cert.pem", work / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-pkeyopt", "ec_param_enc:named_curve",
                    "-nodes", "-days", "1", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1", "-keyout", key, "-out", cert],
                   check=True, stderr=subprocess.DEVNULL)
    original = (root / "maps/grenville.glb").read_bytes()
    path = work / "lodge.glb"
    path.write_bytes(original)
    access = work / "access"
    access.mkdir()
    native = tools / "fieldwork-f12"
    subprocess.run([native, "init", access, path, str(edit_port), cert, key,
                    "host:host", "player:guest", "agent:builder"], check=True)
    running = {}

    def spawn(role):
        server = role == "server"
        home = work / role
        home.mkdir()
        env = dict(os.environ, HOME=str(home), XDG_DATA_HOME=str(home), CFFIXED_USER_HOME=str(home),
                   DHOP="0", SDL_AUDIO_DRIVER="dummy", FW_TEST_OFFSCREEN="1", GREN_SHARED_TEST=str(home))
        for k in ("FW_F12_SERVER", "FW_SHARED_F12"):
            env.pop(k, None)
        env["FW_F12_SERVER" if server else "FW_SHARED_F12"] = str(access / (role + ".f12"))
        args = ([bin_dir / "grenville", "--dedicated", "--loopback", "--cert", cert, "--key", key]
                if server else [bin_dir / "editor_test", "--connect", "127.0.0.1", "--ca", cert])
        with (home / "log").open("wb") as log:
            p = subprocess.Popen(args + ["--threaded", "--port", str(game_port)], env=env, cwd=bin_dir,
                                 stdout=log, stderr=subprocess.STDOUT)
        running[role] = p

        def stop():
            if p.poll() is None:
                p.terminate()
            try:
                p.wait(timeout=6)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        stack.callback(stop)

    def log(role):
        return (work / role / "log").read_text(errors="replace")

    def wait(fn, label):
        until = time.monotonic() + 30
        while time.monotonic() < until:
            if any(p.poll() is not None for p in running.values()):
                break
            result = fn()
            if result:
                return result
            time.sleep(.05)
        raise RuntimeError("Waiting for " + label)

    def tap(key, role="host"):
        target = work / role / "key"
        assert not target.exists()
        tmp = target.with_suffix(".tmp")
        tmp.write_text(key)
        tmp.replace(target)
        wait(lambda: not target.exists(), "key " + key)

    spawn("server")
    wait(lambda: "Grenville loaded" in log("server"), "server")
    clients = ("host", "guest")
    for role in clients:
        spawn(role)
        wait(lambda: "PLAY 0" in log(role), role + " lobby")
    # A dedicated host has no pawn or Start button. One ready player waits
    # for the second, then both must see the same stationary reload.
    tap("r")
    wait(lambda: "READY player 1" in log("host"), "first ready vote")
    assert all("PLAY 1" not in log(role) for role in clients)
    def release_load(run):
        for role in clients:
            wait(lambda: f"LOADING {run} waiting for slot 2" in log(role), role + " loading")
        time.sleep(.3)
        assert all(f"PLAY {run} " not in log(role) for role in clients)
        tap("h", "guest")

    tap("h", "guest")
    tap("r", "guest")
    release_load(1)
    for slot, role in enumerate(clients, 1):
        wait(lambda: f"STEADY player {slot}" in log(role), role + " stationary reload")
        assert f"PLAY 1 player {slot}" in log(role)
    print("PASS dedicated ready votes, no server pawn, stable camera, local and remote reloads")
    author = SharedClient(native, access / "builder.f12")
    stack.callback(author.close)

    def phase(value):
        wait(lambda: author.call()["phase"] == value, value)

    def advance(current, key):
        # The author can see a phase before the host receives it. Never
        # send another key after the authority starts the transition.
        phase(current)
        for _ in range(6):
            tap(key)
            for _ in range(10):
                if author.call()["phase"] != current:
                    return
                time.sleep(.05)
        raise RuntimeError("Host did not advance from " + current)

    def finish(choice):
        advance("edit", "f")
        advance("ask", choice)

    phase("play")
    frames = {role: 0 for role in clients}
    for run, choice in enumerate(("p", "p", "s"), 1):
        advance("play", "f")
        phase("edit")
        if run == 1:
            author.call("edit", moved(author.data, "Hall north light", 1.25))
            finish("c")
            phase("edit")
            assert path.read_bytes() == original
        if run == 2:
            # This GLB is well formed, but a body outside the routing grid
            # must fail preparation without replacing the running world.
            author.call("edit", moved(author.data, "Table 02", 60))
            finish("p")
            phase("edit")
            assert path.read_bytes() == original
            for role in ("server", *clients):
                assert log(role).count("Grenville activated") == 1
            author.call("undo")
        table = 2.6 - run * .5
        author.call("edit", moved(author.data, "Table 02", table))
        if run == 1:
            tap("h", "guest")
        finish(choice)
        phase("play")
        if run == 1:
            release_load(run + 1)
        hashes = set()
        for role in clients:
            pattern = rf"PLAY {run + 1} player (\d+) frame (\d+) lamp 1.25 table {table:.2f} map ([0-9a-f]+)"
            match = wait(lambda: re.search(pattern, log(role)), role + " run " + str(run))
            assert int(match[2]) > frames[role]
            frames[role] = int(match[2])
            hashes.add(match[3])
        assert len(hashes) == 1 and next(iter(hashes)) in log("server")
        assert path.read_bytes() == (author.data if choice == "s" else original)
    print("PASS shared F12, cancel, invalid map rollback, repeated play without saving, save and play, connected clients")

    # Reject a guest's mismatched map after activation, then retry in the same
    # room. A failed load cannot publish gameplay or reuse the previous votes.
    advance("play", "f")
    phase("edit")
    tap("x", "guest")
    finish("p")
    phase("play")
    for role in clients:
        wait(lambda: "CANCELLED 5" in log(role), role + " failed load")
        assert "PLAY 5 " not in log(role)
    assert "Map load failed" in log("server")
    tap("x", "guest")
    for role in clients:
        tap("r", role)
    for role in clients:
        wait(lambda: "PLAY 6 " in log(role), role + " retry")
    print("PASS stalled guest at normal and F12 starts, map mismatch and retry")

    # A disconnect after the first acknowledgement must release the room.
    advance("play", "f")
    phase("edit")
    tap("h", "guest")
    finish("p")
    phase("play")
    wait(lambda: "LOADING 7 waiting for slot 2" in log("host"), "second guest pending")
    departing = running.pop("guest")
    tap("q", "guest")
    assert departing.wait(timeout=15) == 0
    wait(lambda: "CANCELLED 7" in log("host"), "cancel on departure")
    assert "Player disconnected (player 03)" in log("host") and "PLAY 7 " not in log("host")
    tap("r")
    wait(lambda: "PLAY 8 " in log("host"), "remaining player retry")
    print("PASS disconnect during loading and fresh single-player vote")

with tempfile.TemporaryDirectory() as tmp, ExitStack() as stack:
    work = Path(tmp)
    try:
        check(work, stack)
    except Exception:
        for log in work.glob("*/log"):
            print(log.parent.name, log.read_text(errors="replace")[-1800:], file=sys.stderr)
        raise
