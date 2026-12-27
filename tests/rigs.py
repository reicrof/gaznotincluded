"""Validate authored assets, then measure drops against a fixed tuning."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from character_glb import read_glb, write_glb


def reference_robot():
    return json.loads(Path(__file__).with_name("robot_ragdoll.json").read_text())


if __name__ == "__main__":
    binary = Path(sys.argv[1]).resolve()
    assets = binary.parent / "assets"
    subprocess.run([binary, "--check-import", assets], check=True)
    with tempfile.TemporaryDirectory(prefix="grenville-rigs-") as temp:
        for src in assets.glob("*.glb"):
            dest = Path(temp) / src.name
            if src.name == "actor10.glb":
                doc, skin, tail = read_glb(src)
                skin["extras"]["fieldwork"]["ragdoll"] = reference_robot()
                write_glb(dest, doc, tail)
            else:
                dest.symlink_to(src)
        subprocess.run([binary, "--check-assets", temp], check=True)
