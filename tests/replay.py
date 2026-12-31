"""Verify the built-in Fieldwork console with real, private checkpoint slots."""
import os
from pathlib import Path
import resource
import shutil
import zipfile
import signal
import subprocess
import tempfile
import sys

from offscreen import environment, preferences

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from character_glb import read_glb, write_glb

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
case_timeout = int(os.environ.get("GREN_TEST_TIMEOUT", "60"))
with tempfile.TemporaryDirectory(prefix="grenville-replay-") as tmp:
    root = Path(tmp).resolve()
    exe = root / "editor_test"
    shutil.copy2(build / exe.name, exe)
    shutil.copy2(build / "assets.zip", root / "assets.zip")
    for folder in ("assets", "shaders"):
        (root / folder).symlink_to(build / folder, target_is_directory=True)
    (root / "maps").mkdir()
    lodge = root / "maps/grenville.glb"
    shutil.copy2(Path(__file__).resolve().parents[1] / "maps/grenville.glb", lodge)
    shutil.copy2(Path(__file__).resolve().parents[1] / "maps/grenville.rooms", lodge.with_suffix(".rooms"))
    slot = preferences(root) / "quicksave-v20.bin"
    disk = slot.with_name("solo-v20.replay")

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
        result = subprocess.run(args, cwd=tmp, env=env, timeout=case_timeout)
        expected = -signal.SIGABRT if mode == "crash" else 0
        assert result.returncode == expected, (mode, result.returncode)

    run("history", solo=False)
    slot.with_name("history.txt").write_text("off")
    run("opted-out", solo=False)
    slot.with_name("history.txt").unlink()
    assert slot.with_name("solo-v20.clip.replay").stat().st_size
    run("solo-results", solo=False)
    assert len(list(slot.parent.glob("solo-v20-*.fwm"))) == 3
    run("solo-results")
    run("solo-verify", solo=False)
    assert len(list(slot.parent.glob("solo-v20-*.fwm"))) == 6
    run("solo-rewind")
    assert len(list(slot.parent.glob("solo-v20-*.fwm"))) == 9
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
    # Only survivor physics contributes to the authoritative simulation.
    actors = root / "character-source"
    actors.mkdir()
    with zipfile.ZipFile(root / "assets.zip") as archive:
        for name in archive.namelist():
            if name.startswith("assets/actor") and name.endswith(".glb"):
                (actors / Path(name).name).write_bytes(archive.read(name))
    for name, mode in (("actor10.glb", "play"), ("actor09.glb", "reject")):
        actor = actors / name
        doc, skin, tail = read_glb(actor)
        skin["extras"]["fieldwork"]["ragdoll"]["parts"][0]["density"] += 1
        write_glb(actor, doc, tail)
        run(mode, solo=mode != "play")
    shutil.rmtree(actors)
    disk.write_bytes(saved[:-15])
    run("reject")
    disk.write_bytes(saved)
    layout = lodge.read_bytes()
    assert b"Chair 01" in layout
    # A different cosmetic node name is still a valid GLB with a different revision.
    lodge.write_bytes(layout.replace(b"Chair 01", b"Seat 001", 1))
    run("reject")
    lodge.write_bytes(layout)
    run("crash", solo=False)
    crash, = slot.parent.glob("solo-v20.crash.*")
    assert crash.stat().st_size and disk.read_bytes() == saved
    run("recover", solo=False)
    assert disk.read_bytes() == saved
    print("PASS console recording, relocation, playback, damaged file and crash recovery")
