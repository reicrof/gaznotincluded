"""Verify the built-in Fieldwork console with real, private checkpoint slots."""
import os
from pathlib import Path
import resource
import shutil
import signal
import subprocess
import tempfile

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
with tempfile.TemporaryDirectory(prefix="grenville-replay-") as tmp:
    root = Path(tmp)
    exe = root / "editor_test"
    shutil.copy2(build / exe.name, exe)
    for folder in ("assets", "shaders"):
        (root / folder).symlink_to(build / folder, target_is_directory=True)
    (root / "maps").mkdir()
    lodge = root / "maps/grenville.glb"
    shutil.copy2("maps/grenville.glb", lodge)
    slot = root / "Grenville/GazNotIncluded/quicksave.bin"
    disk = slot.with_suffix(".bin.replay")
    crash = slot.with_suffix(".bin.crash.replay")

    def run(mode, solo=True):
        env = dict(os.environ, XDG_DATA_HOME=tmp, SDL_AUDIO_DRIVER="dummy", SDL_VIDEO_DRIVER="offscreen",
                   FW_TEST_OFFSCREEN="1", FW_REPLAY_MIB="256" if mode == "crash" else "0",
                   DHOP="0", GREN_REPLAY_TEST=mode)
        args = [exe, "--threaded"]
        if solo:
            args.append("--solo")
        result = subprocess.run(args, cwd=tmp, env=env, timeout=60)
        expected = -signal.SIGABRT if mode == "crash" else 0
        assert result.returncode == expected, (mode, result.returncode)

    run("switch", solo=False)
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
    assert crash.stat().st_size and disk.read_bytes() == saved
    run("recover", solo=False)
    assert disk.read_bytes() == saved
    print("PASS console recording, relocation, playback, damaged file and crash recovery")
