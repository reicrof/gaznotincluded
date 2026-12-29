"""Loopback host, guest and credential-free verification on private profiles."""
import os
from pathlib import Path
import socket
import shutil
import resource
import signal
import subprocess
import tempfile
import time
from offscreen import environment, preferences

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
with tempfile.TemporaryDirectory(prefix="grenville-recording-") as tmp:
    root = Path(tmp).resolve()
    # Private checkpoint identity includes the executable. A simultaneous
    # editor build must not replace the driver between a crash and recovery.
    source, build = build, root / "bin"
    build.mkdir()
    for name in ("grenville", "editor_test"):
        shutil.copy2(source / name, build / name)
    for name in ("assets", "shaders"):
        (build / name).symlink_to(source / name, target_is_directory=True)
    (build / "maps").mkdir()
    shutil.copy2(Path(__file__).resolve().parents[1] / "maps/grenville.glb", build / "maps/grenville.glb")
    shutil.copy2(Path(__file__).resolve().parents[1] / "maps/grenville.rooms", build / "maps/grenville.rooms")
    host = environment(root / "server")
    host.pop("FW_REPLAY_MIB", None)
    guest = dict(environment(root / "guest"), FW_REPLAY_MIB="4096")
    cert, key = root / "local.pem", root / "local.key"
    # Apple's system LibreSSL can issue a certificate without a usable IP SAN.
    brewed = Path("/opt/homebrew/opt/openssl@3/bin/openssl")
    openssl = os.environ.get("OPENSSL", str(brewed) if brewed.is_file() else "openssl")
    subprocess.run([openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-pkeyopt", "ec_param_enc:named_curve",
                    "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                    "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        port = str(sock.getsockname()[1])

    exe = [str(build / "grenville"), "--threaded", "--headless"]
    def run(args, env, ok=True):
        result = subprocess.run(args, cwd=build, env=env, timeout=35, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True)
        print(result.stdout, flush=True)
        assert (result.returncode == 0 if ok else result.returncode > 0), result.returncode
        return result.stdout

    def pair(args, env, client, shared=False):
        with subprocess.Popen(args, cwd=build, env=env, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True) as server:
            try:
                time.sleep(.45)
                if server.poll() is None:
                    if shared:
                        client_env = dict(guest, GREN_REPLAY_TEST="host-guest", GREN_REVIEW_DONE=env["GREN_REVIEW_DONE"])
                        assert "Guest returned to live results" in run(client, client_env)
                    else:
                        run(client, guest)
                log = server.communicate(timeout=40)[0]
            except BaseException:
                if server.poll() is None:
                    server.terminate()
                print(server.communicate(timeout=5)[0], flush=True)
                raise
            print(log, flush=True)
            assert server.returncode == 0, server.returncode
            assert "path=direct" in log
            assert not list(preferences(root / "guest").glob("*.fwm"))
            for pattern in ("*replay*", "host-v*", "solo-v*", "*.part"):
                assert not list(preferences(root / "guest").glob(pattern))
            return log

    serve = ["--host", "--name", "山田🔥", "--loopback", "--port", port, "--cert", cert, "--key", key]
    join = ["--name", "André👩🏽‍🚀", "--connect", "127.0.0.1", "--ca", cert, "--port", port]
    log = pair(exe + serve + ["--ticks", "360", "--record"], host, exe + join + ["--ticks", "81"])
    assert "automatic=1 manual=1 limit=134217728" in log
    folder = preferences(root / "server")
    recording = folder / "host-v15.replay"
    assert recording.stat().st_size
    run(exe + ["--host-replay", recording], environment(root / "viewer"))
    bad = root / "truncated.replay"
    bad.write_bytes(recording.read_bytes()[:-40])
    run(exe + ["--host-replay", bad], host, False)
    print("PASS host capture, guest exclusion, offline verification and damaged replay rejection")

    # An idle peer cannot start a run. A single Ready on an ordinary headless
    # server must start one without F12, a host pawn or a scripted server.
    assert not list(folder.glob("host-v15-*.fwm"))
    dedicated = environment(root / "dedicated")
    pair(exe + serve + ["--ticks", "240", "--record"], dedicated,
         exe + join + ["--autoplay", "--ticks", "120"])
    recordings = preferences(root / "dedicated")
    match, = recordings.glob("host-v15-*.fwm")
    driver = [str(build / "editor_test"), "--threaded"]
    viewer = dict(environment(root / "viewer"), GREN_REPLAY_TEST="host-dedicated")
    assert "Dedicated replay follows the only participant" in run(driver + ["--review", match], viewer)
    run(exe + ["--host-replay", recordings / "host-v15.replay"], environment(root / "viewer"))
    print("PASS dedicated Ready, match capture and deterministic host playback")

    graphics = dict(host, GREN_REPLAY_TEST="host-live")
    pair(driver + serve + ["--record"], graphics, exe + join + ["--autoplay"])
    offline = dict(host, GREN_REPLAY_TEST="host-verify")
    assert "phase=4" in run(driver + ["--host-replay", recording], offline)
    clip = run(driver + ["--host-replay", "clip"], offline)
    assert "Offline host verified" in clip and "Restored pending purchase" in clip
    match, = folder.glob("host-v15-*.fwm")
    review = run(driver + ["--review", match], offline)
    assert "Match viewer verified" in review and "Recovered solved survivor pose" in review
    print("PASS survivor bones, isolated hosted playback, robot fall seek and current match layout")
    run(exe + ["--review", "latest"], host)
    damaged = root / "bad.fwm"
    damaged.write_bytes(match.read_bytes()[:-16])
    run(exe + ["--review", damaged], host, False)
    for name in ("history.txt", "match-review.txt", "share-matches.txt"):
        (folder / name).write_text("off")
    # The guest uses Ocean while the host keeps the default Orange.
    guest_folder = preferences(root / "guest")
    guest_folder.mkdir(parents=True, exist_ok=True)
    (guest_folder / "settings.txt").write_text("2 0 0.0024 0.7 1 1 1 0")
    shared = dict(graphics, GREN_REVIEW_DONE=str(root / "reviewed"))
    pair(driver + serve + ["--record"], shared, driver + join, True)
    assert len(list(folder.glob("host-v15-*.fwm"))) == 2
    assert "Offline host verified" in run(driver + ["--host-replay", recording], offline)
    print("PASS shared review from results, independent cameras, seek and private verification")
    results = dict(host, GREN_REPLAY_TEST="host-results")
    for extra in ([], ["--no-history"]):
        assert "Verified manual end" in run(driver + serve + extra, results)
    assert len(list(folder.glob("host-v15-*.fwm"))) == 6
    run(exe + ["--review", "latest"], host)
    interrupted = dict(host, GREN_REPLAY_TEST="host-interrupted", FW_REPLAY_MIB="0")
    assert "Verified offline review" in run(driver + serve, interrupted)
    failed = subprocess.run(driver + serve, cwd=build, timeout=30, env=dict(host, GREN_REPLAY_TEST="host-fault"))
    assert failed.returncode == -signal.SIGABRT
    assert "Offline host verified" in run(driver + ["--host-crash"], offline)
    print("PASS host actions, rolling clip, seeks, match review and safe crash recovery")
