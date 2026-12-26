"""Loopback host, guest and credential-free verification on private profiles."""
import os
from pathlib import Path
import socket
import resource
import signal
import subprocess
import tempfile
import time
from offscreen import environment, preferences

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
with tempfile.TemporaryDirectory(prefix="grenville-recording-") as tmp:
    root = Path(tmp)
    host = environment(root / "server")
    host.pop("FW_REPLAY_MIB", None)
    guest = dict(environment(root / "guest"), FW_REPLAY_MIB="4096")
    cert, key = root / "local.pem", root / "local.key"
    # Apple's system LibreSSL can issue a certificate without a usable IP SAN.
    brewed = Path("/opt/homebrew/opt/openssl@3/bin/openssl")
    openssl = os.environ.get("OPENSSL", str(brewed) if brewed.is_file() else "openssl")
    subprocess.run([openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-nodes", "-days", "1",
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
                        client_env = dict(guest, GREN_REPLAY_TEST="host-guest", GREN_DOWNLOAD_DONE=env["GREN_DOWNLOAD_DONE"])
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
            if not shared:
                assert not list(preferences(root / "guest").glob("*.fwm"))
            for pattern in ("*replay*", "host-v*", "solo-v*", "*.part"):
                assert not list(preferences(root / "guest").glob(pattern))
            return log

    serve = ["--host", "--loopback", "--port", port, "--cert", cert, "--key", key]
    join = ["--connect", "127.0.0.1", "--ca", cert, "--port", port]
    log = pair(exe + serve + ["--ticks", "180", "--record"], host, exe + join + ["--ticks", "81"])
    assert "automatic=1 manual=1 limit=134217728" in log
    folder = preferences(root / "server")
    recording = folder / "host-v1.replay"
    assert recording.stat().st_size
    run(exe + ["--host-replay", recording], environment(root / "viewer"))
    bad = root / "truncated.replay"
    bad.write_bytes(recording.read_bytes()[:-40])
    run(exe + ["--host-replay", bad], host, False)
    print("PASS host capture, guest exclusion, offline verification and damaged replay rejection")
    driver = [str(build / "editor_test"), "--threaded"]
    graphics = dict(host, GREN_REPLAY_TEST="host-live")
    pair(driver + serve + ["--record", "--record-matches"], graphics, exe + join + ["--autoplay"])
    offline = dict(host, GREN_REPLAY_TEST="host-verify")
    assert "phase=4" in run(driver + ["--host-replay", recording], offline)
    clip = run(driver + ["--host-replay", "clip"], offline)
    assert "Offline host verified" in clip and "Restored pending purchase" in clip
    match, = folder.glob("host-v1-*.fwm")
    assert "Match viewer verified" in run(driver + ["--review", match], offline)
    run(exe + ["--review", "latest"], host)
    shared = dict(graphics, GREN_DOWNLOAD_DONE=str(root / "downloaded"))
    pair(driver + serve + ["--record", "--share-matches"], shared, driver + join, True)
    downloaded, = preferences(root / "guest").glob("download-*.fwm")
    new_match, = set(folder.glob("host-v1-*.fwm")) - {match}
    assert downloaded.read_bytes() == new_match.read_bytes()
    assert "Match viewer verified" in run(driver + ["--review", "downloaded"], dict(guest, GREN_REPLAY_TEST="host-verify"))
    assert "Offline host verified" in run(driver + ["--host-replay", recording], offline)
    print("PASS independent shared review, cancelled and retried download, offline copy and private verification")
    failed = subprocess.run(driver + serve, cwd=build, timeout=30, env=dict(host, GREN_REPLAY_TEST="host-fault"))
    assert failed.returncode == -signal.SIGABRT
    assert "Offline host verified" in run(driver + ["--host-crash"], offline)
    print("PASS host actions, rolling clip, seeks, match review and safe crash recovery")
