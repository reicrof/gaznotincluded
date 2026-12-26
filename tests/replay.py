"""Verify the built-in Fieldwork console with real, private checkpoint slots."""
import os
from pathlib import Path
import resource
import shutil
import signal
import subprocess
import tempfile

from offscreen import environment, preferences

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
with tempfile.TemporaryDirectory(prefix="grenville-replay-") as tmp:
    root = Path(tmp).resolve()
    exe = root / "editor_test"
    shutil.copy2(build / exe.name, exe)
    for folder in ("assets", "shaders"):
        (root / folder).symlink_to(build / folder, target_is_directory=True)
    (root / "maps").mkdir()
    lodge = root / "maps/grenville.glb"
    shutil.copy2("maps/grenville.glb", lodge)
    slot = preferences(root) / "quicksave-v6.bin"
    disk = slot.with_name("solo-v6.replay")

    def run(mode, solo=True):
        env = dict(environment(root), FW_REPLAY_MIB="256" if mode == "crash" else "0", GREN_REPLAY_TEST=mode)
        if mode in ("history", "opted-out", "rewind", "rewind-play", "rewind-clip"):
            env.pop("FW_REPLAY_MIB")
        args = [exe, "--threaded"]
        if mode == "solo-results" and solo:
            env.pop("FW_REPLAY_MIB")
            args.append("--record")
        if mode.startswith("rewind") or mode == "solo-rewind":
            args.append("--rewind")
        if solo:
            args.append("--solo")
        result = subprocess.run(args, cwd=tmp, env=env, timeout=60)
        expected = -signal.SIGABRT if mode == "crash" else 0
        assert result.returncode == expected, (mode, result.returncode)

    run("history", solo=False)
    slot.with_name("history.txt").write_text("off")
    run("opted-out", solo=False)
    slot.with_name("history.txt").unlink()
    assert slot.with_name("solo-v6.clip.replay").stat().st_size
    run("solo-results", solo=False)
    assert len(list(slot.parent.glob("solo-v6-*.fwm"))) == 3
    run("solo-results")
    run("solo-verify", solo=False)
    assert len(list(slot.parent.glob("solo-v6-*.fwm"))) == 6
    run("solo-rewind")
    assert len(list(slot.parent.glob("solo-v6-*.fwm"))) == 9
    run("switch", solo=False)
    run("bindings", solo=False)
    run("rewind")
    slot.with_name("grenville-controls.txt").unlink()
    run("rewind-play")
    run("rewind-clip")
    run("record")
    saved = disk.read_bytes()
    assert slot.stat().st_size and len(saved) > slot.stat().st_size
    run("play", solo=False)
    disk.write_bytes(saved[:-15])
    run("reject")
    disk.write_bytes(saved)
    layout = lodge.read_bytes()
    assert b"Chair_1" in layout
    # A different cosmetic node name is still a valid GLB with a different revision.
    lodge.write_bytes(layout.replace(b"Chair_1", b"Seat__1", 1))
    run("reject")
    lodge.write_bytes(layout)
    run("crash", solo=False)
    crash, = slot.parent.glob("solo-v6.crash.*")
    assert crash.stat().st_size and disk.read_bytes() == saved
    run("recover", solo=False)
    assert disk.read_bytes() == saved
    print("PASS console recording, relocation, playback, damaged file and crash recovery")
