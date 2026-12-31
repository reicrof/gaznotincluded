"""Shared-F12 integration. A real dedicated server, two game clients and a map author."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import re
import shutil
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


def check(work, stack, room):
    game_port, edit_port = port(), port()
    while game_port == edit_port:
        edit_port = port()
    cert, key = work / "cert.pem", work / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-pkeyopt", "ec_param_enc:named_curve",
                    "-nodes", "-days", "1", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=DNS:localhost,DNS:directory.test,IP:127.0.0.1", "-keyout", key, "-out", cert],
                   check=True, stderr=subprocess.DEVNULL)
    original = (root / "maps/grenville.glb").read_bytes()
    path = work / "lodge.glb"
    path.write_bytes(original)
    access = work / "access"
    access.mkdir()
    native = tools / "fieldwork-f12"
    running = {}
    directory = Path(os.environ.get("ROOM_DIRECTORY", root.parent / "RoomDirectory/target/release/room-directory"))
    listed = room and directory.is_file()
    if room:
        # Resolve the server map relative to a disposable executable. The
        # installed development map-source link points at the actual project.
        shutil.copy2(bin_dir / "grenville", work / "grenville")
        shutil.copy2(bin_dir / "assets.zip", work / "assets.zip")
        for name in ("assets", "shaders", "character-source"):
            if (bin_dir / name).exists():
                (work / name).symlink_to(bin_dir / name, target_is_directory=True)
        path = work / "map-source/grenville.glb"
        path.parent.mkdir()
        original = moved(original, "Hall north light", 1.25)
        path.write_bytes(original)
        if listed:
            config = work / "directory.toml"
            config.write_text(f'listen="127.0.0.1:{game_port}"\nroom_limit=1\n'
                              'certificate="cert.pem"\nprivate_key="key.pem"\n')
            service = stack.enter_context(subprocess.Popen([directory.resolve(), config], cwd=work))
            stack.callback(service.terminate)
            time.sleep(.3)
    else:
        subprocess.run([native, "init", access, path, str(edit_port), cert, key,
                        "host:host", "player:guest", "player:visitor", "agent:builder"], check=True)

    nodes = json.loads(original[20:20 + struct.unpack_from("<I", original, 12)[0]])["nodes"]
    reward_id = next(n["extras"]["fieldwork"]["id"] for n in nodes if n["name"] == "Eye reward")

    def spawn(role):
        server = role == "server"
        home = work / role
        home.mkdir()
        env = dict(os.environ, HOME=str(home), XDG_DATA_HOME=str(home), CFFIXED_USER_HOME=str(home),
                   DHOP="0", SDL_AUDIO_DRIVER="dummy", FW_TEST_OFFSCREEN="1", GREN_SHARED_TEST=str(home))
        for k in ("FW_F12_SERVER", "FW_SHARED_F12"):
            env.pop(k, None)
        env.pop("GREN_SHARED_CAPTURE", None)
        if room and role == "host" and os.environ.get("GREN_SHARED_CAPTURE"):
            env["GREN_SHARED_CAPTURE"] = str(work / "shared.png")
        if room:
            env["GREN_TEST_REWARD"] = reward_id
        if not room:
            env["FW_F12_SERVER" if server else "FW_SHARED_F12"] = str(access / (role + ".f12"))
        folder = work if server and room else bin_dir
        args = [folder / "grenville", "--dedicated"] if server else [bin_dir / "editor_test", "--name", role + "🔥"]
        if server and room:
            args.append("--editor")
        if listed:
            args += ["--local-directory", str(game_port), "--ca", cert]
            if not server:
                args += ["--join", code]
        else:
            args += ["--port", str(game_port)]
            args += (["--loopback", "--cert", cert, "--key", key] if server
                     else ["--connect", "127.0.0.1", "--ca", cert])
        with (home / "log").open("wb") as log:
            p = subprocess.Popen(args, env=env, cwd=folder,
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
            for role, process in running.items():
                status = process.poll()
                if status is not None:
                    raise RuntimeError(f"{role} exited with status {status} while waiting for {label}")
            result = fn()
            if result:
                return result
            time.sleep(.05)
        raise RuntimeError(f"Timed out after 30 seconds waiting for {label}")

    def tap(key, role="host"):
        target = work / role / "key"
        assert not target.exists()
        tmp = target.with_suffix(".tmp")
        tmp.write_text(key)
        tmp.replace(target)
        wait(lambda: not target.exists(), "key " + key)

    spawn("server")
    wait(lambda: "Grenville loaded" in log("server"), "server")
    if listed:
        code = wait(lambda: re.search(r"Room code: (\w+)", log("server")), "room registration")[1]
        assert "./grenville --join " + code in log("server")
    clients = ("host", "guest")
    for role in clients:
        spawn(role)
        wait(lambda: "PLAY 0" in log(role), role + " lobby")
    if room:
        def leave(role):
            process = running.pop(role)
            tap("q", role)
            assert process.wait(timeout=15) == 0

        def phase(key, role, target):
            start = len(log("server"))
            transition = {"edit": "enter", "ask": "drain", "play": "prepare"}[target]
            for _ in range(5):
                tap(key, role)
                for _ in range(15):
                    events = log("server")[start:]
                    if f"F12 {target} r" in events:
                        return
                    if f"F12 {transition} r" in events:
                        # The server received the command. Allow a full draft
                        # transfer without sending a second F12 on arrival.
                        wait(lambda: f"F12 {target} r" in log("server")[start:], target)
                        return
                    time.sleep(.05)
            raise RuntimeError(f"{role} did not reach {target}")

        wait(lambda: "F12 host control granted" in log("host"), "first controller")
        assert "F12 host control granted" not in log("guest")
        tap("f", "guest")
        time.sleep(.4)
        assert "F12 enter" not in log("server")
        phase("f", "host", "edit")
        wait(lambda: "EDITING" in log("guest"), "guest editor")
        tap("m", "guest")
        time.sleep(.2)
        tap("n", "guest")
        wait(lambda: "DRAFT UPDATED" in log("guest"), "accepted guest lamp edit")

        peer = re.search(r"EDITOR NAME (.+)", log("host"))[1]

        def graph(line):
            wait(lambda: "GRAPH " + line in log("host"), line)

        for role in clients:
            tap("g", role)
        time.sleep(.25)
        tap("w", "guest")
        graph(f"reward r1 viewing {peer}")
        tap("i", "guest")
        graph(f"reward r1 editing {peer}")
        assert path.read_bytes() == original
        tap("e", "guest")
        graph(f"reward r2 viewing {peer} edit {peer} r2")
        tap("z", "guest")
        graph(f"reward r3 viewing {peer} undo {peer} r3")
        tap("y", "guest")
        graph(f"reward r4 viewing {peer} redo {peer} r4")
        tap("b", "guest")
        graph(f"eye r4 viewing {peer}")
        graph(f"reward r4 clear - redo {peer} r4")
        if capture := os.environ.get("GREN_SHARED_CAPTURE"):
            wait(lambda: (work / "shared.png").is_file(), "shared graph screenshot")
        tap("g", "guest")
        time.sleep(.25)
        tap("d", "guest")
        graph(f"reward r5 clear - redo {peer} r4")
        tap("z", "guest")
        graph(f"reward r6 clear - redo {peer} r4")
        tap("y", "guest")
        graph(f"reward r7 clear - redo {peer} r4")
        print("PASS live node focus, private edit, accepted change, protected undo and redo", flush=True)
        phase("f", "host", "ask")
        tap("u", "guest")
        time.sleep(.3)
        assert "F12 play" not in log("server")
        phase("u", "host", "play")
        spawn("resumed")
        wait(lambda: "PLAY 0" in log("resumed"), "join after unsaved resume")
        assert "lamp 1.25" in log("resumed") and path.read_bytes() == original
        leave("resumed")
        phase("f", "host", "edit")
        phase("f", "host", "ask")
        tap("s", "guest")
        time.sleep(.4)
        assert "F12 prepare" not in log("server") and path.read_bytes() == original
        leave("host")
        wait(lambda: "F12 host control granted" in log("guest"), "promoted controller")
        assert log("server").count("F12 edit r") >= 2
        spawn("late")
        wait(lambda: "EDITING" in log("late"), "join during F12")
        wait(lambda: f"GRAPH reward r7 clear - redo {peer} r4" in log("late"), "last edit on late join")
        assert "F12 host control granted" not in log("late")
        phase("f", "guest", "ask")
        phase("p", "guest", "play")
        for role in ("guest", "late"):
            wait(lambda: "PLAY 1 player" in log(role), role + " restart")
            assert "lamp 1.50" in log(role)
        assert path.read_bytes() == original
        leave("guest")
        wait(lambda: "F12 host control granted" in log("late"), "second transfer")
        phase("f", "late", "edit")
        phase("f", "late", "ask")
        phase("s", "late", "play")
        wait(lambda: "PLAY 2 player" in log("late"), "saved restart")
        saved = path.read_bytes()
        assert saved != original
        doc = json.loads(saved[20:20 + struct.unpack_from("<I", saved, 12)[0]])
        lamp = next(n for n in doc["nodes"] if n["name"] == "Hall north light")
        assert (lamp["translation"][0] if "translation" in lamp else lamp["matrix"][12]) == 1.5
        reward = next(n for n in doc["nodes"] if n["name"] == "Eye reward")
        assert reward["extras"]["fieldwork"]["components"]["grenville.reward"]["velocity"] == [.5, 1, -.25]
        index = {n["name"]: n["extras"]["fieldwork"] for n in doc["nodes"] if n.get("name")}
        chain = ["IMN1 golden eye", "Eye reward", "Eye captured", "Eye celebration"]
        for i, name in enumerate(chain):
            copy = index[name + " copy"]
            step = copy["components"]["fieldwork.flow"]
            assert copy["id"] != index[name]["id"] and step["quest"] == 5
            if i + 1 < len(chain):
                assert step["next"] == index[chain[i + 1] + " copy"]["id"]
        if capture:
            shutil.copy2(work / "shared.png", capture)
        print("PASS one shared duplicate, undo, redo and save preserve independent graph links", flush=True)
        leave("late")
        spawn("next")
        wait(lambda: "F12 host control granted" in log("next"), "new host in empty room")
        print("PASS first player controls F12, unauthorized keys ignored, automatic handoff, "
              "join during editing, unsaved and saved play, empty room" + (" by room code" if listed else ""), flush=True)
        return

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
        try:
            wait(lambda: author.call()["phase"] == value, value)
        except RuntimeError as error:
            last = getattr(author, "state", {}).get("phase", "unknown")
            raise RuntimeError(f"{error} (last observed phase {last})") from error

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

    def enter():
        starts = {role: len(log(role)) for role in clients}
        advance("play", "f")
        phase("edit")
        for role in clients:
            wait(lambda: "EDITING" in log(role)[starts[role]:], role + " reopened F12")

    phase("play")
    frames = {role: 0 for role in clients}
    for run, choice in enumerate(("p", "p", "s"), 1):
        enter()
        if run == 1:
            author.call("edit", moved(author.data, "Hall north light", 1.25))
            finish("c")
            phase("edit")
            wait(lambda: "VIEW 1 run 1" in log("guest"), "guest in Map")
            # The authority can return from the confirmation before the
            # guest receives the new phase. The active button is idempotent.
            for _ in range(6):
                tap("v", "guest")
                time.sleep(.35)
                if "VIEW 2 run 1" in log("guest"):
                    break
            assert "VIEW 2 run 1" in log("guest")
            assert "VIEW 2 run 1" not in log("host")
            finish("u")
            phase("play")
            for role in clients:
                wait(lambda: "VIEW 0 run 1" in log(role), role + " resumed the original match")
                wait(lambda: "RESUMED 1 " in log(role), role + " resumed original run")
                assert "Grenville activated" not in log(role)
            assert path.read_bytes() == original
            enter()
            size = struct.unpack_from("<I", author.data, 12)[0]
            nodes = json.loads(author.data[20:20 + size])["nodes"]
            lamp = next(n for n in nodes if n["name"] == "Hall north light")
            assert lamp["translation"][0] == 1.25
        if run == 2:
            # This GLB is well formed, but a body outside the routing grid
            # must fail preparation without replacing the running world.
            author.call("edit", moved(author.data, "Table 02", 60))
            finish("p")
            phase("edit")
            assert path.read_bytes() == original
            for role in ("server", *clients):
                assert log(role).count("Grenville activated") == 1
            # A new game must boot the published map even if the current
            # editor draft cannot start a match. It should still see F12.
            spawn("visitor")
            wait(lambda: "EDITING" in log("visitor"), "join during an invalid draft")
            published = re.search(r"Grenville activated map ([0-9a-f]+)", log("server"))[1]
            assert "Grenville loaded map " + published in log("visitor")
            # A participant leaving at confirmation invalidates the vote.
            # Wait for the server to return to edit before the next change.
            advance("edit", "f")
            phase("ask")
            visitor = running.pop("visitor")
            tap("q", "visitor")
            assert visitor.wait(timeout=15) == 0
            phase("edit")
            assert "Lost visitor" in log("server")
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
    print("PASS shared F12, cancel, Live resume, reopen after restart, invalid map rollback, "
          "repeated play without saving, save and play, connected clients")

    # Reject a guest's mismatched map after activation, then retry in the same
    # room. A failed load cannot publish gameplay or reuse the previous votes.
    enter()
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
    enter()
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


def run(room):
    with tempfile.TemporaryDirectory() as tmp, ExitStack() as stack:
        work = Path(tmp)
        try:
            check(work, stack, room)
        except Exception:
            for log in work.glob("*/log"):
                print(log.parent.name, log.read_text(errors="replace")[-2400:], file=sys.stderr)
            raise


if __name__ == "__main__":
    help_text = subprocess.check_output([bin_dir / "grenville", "-h"], text=True)
    assert "--editor" in help_text and "--dedicated" in help_text
    for args in (["--editor"], ["--host", "--editor"], ["--dedicated", "--editor", "--record"]):
        assert subprocess.run([bin_dir / "grenville", *args], timeout=5, stderr=subprocess.PIPE).returncode == 2
    run(True)
    run(False)
