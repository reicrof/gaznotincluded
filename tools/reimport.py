"""Stage all FBX conversions. Install GLBs only after Fieldwork accepts every rig."""

import argparse
import os
import subprocess
import tempfile
from pathlib import Path

from character_glb import preserve_ragdoll


def install_assets(stage, destination, binary, check):
    actors = sorted(stage.glob("actor[0-9][0-9].glb"))
    originals = {p: (destination / p.name).read_bytes() for p in actors}
    for actor in actors:
        preserve_ragdoll(destination / actor.name, actor)
    subprocess.run([binary, "--check-import", stage], check=True)
    files = sorted(stage.glob("*.glb"))
    for actor, original in originals.items():
        if (destination / actor.name).read_bytes() != original:
            raise SystemExit(f"{actor.name} changed during conversion. Reimport again.")
    changed = []
    for file in files:
        target = destination / file.name
        if not target.exists() or file.read_bytes() != target.read_bytes():
            changed.append(file)
    if check and changed:
        raise SystemExit("Reimport differs for " + ", ".join(file.name for file in changed))
    for file in changed:
        file.replace(destination / file.name)
    print(f"{len(files)} validated GLBs, {len(changed)} updated")


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="BatteriesNotInvited/Assets")
    parser.add_argument("--blender", default="blender")
    parser.add_argument(
        "--check", action="store_true", help="compare output to installed assets without writing them"
    )
    args = parser.parse_args()
    source = args.source.resolve(strict=True)
    if not (source / "Synty").is_dir():
        parser.error(f"Expected the Assets directory, got {source}")

    binary = Path(os.environ.get("GRENVILLE_BIN", root / "zig-out/bin")) / "grenville"
    (root / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root / "build", prefix="fbx-") as tmp:
        stage = Path(tmp)
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        deps = root / "build/blender-python"
        if deps.is_dir():
            env["PYTHONPATH"] = os.pathsep.join(filter(None, [str(deps), env.get("PYTHONPATH")]))
        subprocess.run(
            [
                args.blender,
                "-b",
                "--factory-startup",
                "--disable-autoexec",
                "--python-use-system-env",
                "-t",
                "6",
                "-noaudio",
                "--python-exit-code",
                "1",
                "--python",
                root / "tools/import_assets.py",
                "--",
                source,
                stage,
            ],
            check=True,
            env=env,
        )
        install_assets(stage, root / "assets", binary, args.check)
