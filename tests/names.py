"""Entry and replay contract on an isolated worker-physics profile."""
import argparse
import os
from pathlib import Path
import socket
import re
import subprocess
import tempfile
import time
from offscreen import environment, preferences

parser = argparse.ArgumentParser()
parser.add_argument("--local", action="store_true", help="Only run entry, solo and replay checks")
options = parser.parse_args()

build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
game = build / "grenville"
driver = build / "editor_test"
fixture = Path(__file__).resolve().parent / "fixtures/solo-v10.fwm"

with tempfile.TemporaryDirectory(prefix="gren-names-") as tmp:
    root = Path(tmp)
    # Prevent the host's Fontconfig rules and installed fonts from supplying
    # missing glyphs or retaining unrelated configuration after shutdown.
    fonts = root / "empty.conf"
    fonts.write_text("<fontconfig></fontconfig>")
    os.environ["FONTCONFIG_FILE"] = str(fonts)
    os.environ["FONTCONFIG_PATH"] = str(root)
    profile = root / "local"
    saved = preferences(profile) / "player-name.txt"

    def run(*args, case=None, home=profile, error=False, expect=None, incompatible=False):
        env = environment(home)
        if case:
            env["GREN_REPLAY_TEST"] = "names-" + case
            if expect:
                env["GREN_EXPECT_NAME"] = expect
            if os.environ.get("GREN_CAPTURE_DIR") and case in ("entry", "code", "roster"):
                env["GREN_NAME_CAPTURE"] = str(Path(os.environ["GREN_CAPTURE_DIR"]) / (case + ".png"))
        command = [driver if case else game, "--threaded"]
        if not case:
            command.append("--headless")
        result = subprocess.run(command + list(args), env=env, cwd=build, timeout=90,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        assert result.returncode == (1 if incompatible else 2 if error else 0), (case, result.returncode, result.stdout[-1400:])
        if incompatible:
            assert "Cannot review match" in result.stdout
        if error:
            assert "--name" in result.stdout
        print("PASS", case or args[0], flush=True)

    for args in (("--connect", "127.0.0.1"), ("--join", "ABCD", "--name", "   "),
                 ("--solo", "--name", "!!!"), ("--solo", "--name", "🔥" * 33),
                 ("--solo", "--name", "A\u202eB")):
        run(*args, error=True)
    assert not saved.exists()
    run(case="roster", home=root / "narrow")
    # A bad explicit choice must remain editable. An invalid preference
    # must never be accepted as its shorter, valid-looking prefix.
    run("--solo", "--name", "!!!", case="invalid")
    saved.parent.mkdir(parents=True, exist_ok=True)
    saved.write_bytes(b"Player\0ignored")
    run(case="entry")
    assert saved.read_text() == "山田🔥"
    for raw in (b"Player\xf0\x9f", b"A" * 129, b"Bad\nline"):
        saved.write_bytes(raw)
        run("--join", "ABCD", case="code")
        assert saved.read_bytes() == raw
    saved.write_text("山田🔥")
    run(case="prefill")
    run("--solo", "--name", "  ", "--ticks", "55")
    assert saved.read_text() == "山田🔥"
    run("--join", "ABCD", case="code", home=root / "empty")
    # The checked-in legacy recording predates the authored graph map.
    # test-world verifies its names; playback must keep requiring its map.
    run("--review", fixture, incompatible=True)
    assert saved.read_text() == "山田🔥"
    label = "🔥" * 32
    run("--solo", "--name", " " + label + " ", "--ticks", "55")
    assert saved.read_text() == label
    match = max(saved.parent.glob("solo-v17-*.fwm"), key=lambda p: p.stat().st_mtime_ns)
    saved.write_text("Changed preference")
    run("--review", match, case="review", expect=label)
    assert saved.read_text() == "Changed preference"

    if options.local:
        print("PASS local entry, solo and replay checks")
        raise SystemExit(0)

    cert, key = root / "local.pem", root / "local.key"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-pkeyopt", "ec_param_enc:named_curve",
                    "-nodes", "-days", "1", "-subj", "/CN=localhost", "-addext",
                    "subjectAltName=DNS:localhost,DNS:directory.test,IP:127.0.0.1", "-keyout", key, "-out", cert],
                   check=True, stderr=subprocess.DEVNULL)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        port = str(sock.getsockname()[1])
    host = ["--host", "--loopback", "--port", port, "--cert", cert, "--key", key]
    run(*host, case="host", home=root / "host")
    assert (preferences(root / "host") / "player-name.txt").read_text() == "Nova"
    server = subprocess.Popen([game, "--threaded", "--headless", "--coop-test", "--name", "Nova", *host],
                              env=environment(root / "server"), cwd=build)
    try:
        time.sleep(.4)
        run("--connect", "127.0.0.1", "--port", port, "--ca", cert, "--name", "NOVA", case="retry")
        assert server.poll() is None, "Direct host exited during the retry"
        assert saved.read_text() == "NOVA🔥"
    finally:
        if server.poll() is None:
            server.terminate()
        server.wait(timeout=10)
    print("PASS name entry, restart, cancellation, solo skip, incompatible map rejection, current review, host and duplicate retry")

    directory = Path(os.environ.get("ROOM_DIRECTORY", Path(__file__).resolve().parents[2] /
                                    "RoomDirectory/target/release/room-directory"))
    if directory.is_file():
        config = root / "directory.toml"
        config.write_text(f'listen="127.0.0.1:{port}"\nroom_limit=1\ncertificate="local.pem"\nprivate_key="local.key"\n')
        common = ["--local-directory", port, "--ca", cert]
        with (root / "service.log").open("wb") as service, (root / "room.log").open("wb") as room:
            listener = subprocess.Popen([directory.resolve(), config], cwd=root, stdout=service, stderr=subprocess.STDOUT)
            server = None
            try:
                time.sleep(.4)
                server = subprocess.Popen([game, "--threaded", "--headless", "--coop-test", "--host",
                                           "--name", "Nova", *common], stdout=room, stderr=subprocess.STDOUT,
                                          env=environment(root / "named-host"), cwd=build)
                deadline = time.monotonic() + 12
                while time.monotonic() < deadline:
                    match = re.search(r"^Room (\w+)", (root / "room.log").read_text(), re.M)
                    if match:
                        break
                    time.sleep(.05)
                assert match, (root / "room.log").read_text()[-600:]
                run("--join", match[1], "--name", "NOVA", *common, case="retry", home=root / "guest", expect=match[1])
                assert server.poll() is None, "Room host exited during the retry"
                assert (preferences(root / "guest") / "player-name.txt").read_text() == "NOVA🔥"
            finally:
                for child in (server, listener):
                    if child:
                        if child.poll() is None:
                            child.terminate()
                        child.wait(timeout=10)
        log = (root / "service.log").read_bytes()
        assert b"Nova" not in log and b"NOVA" not in log
        print("PASS room code preserved through real duplicate retry, no player names in directory log")
    else:
        print("SKIP room-code retry requires ROOM_DIRECTORY")
