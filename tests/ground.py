"""Capture the production surface renderer in an isolated offscreen session."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from offscreen import environment

build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
out = Path("build/ground").resolve()
out.mkdir(exist_ok=True, parents=True)
for mode in sys.argv[1:] or ("bare", "snow", "mud", "sand", "wide", "low", "busy", "cluster", "clusterdrive",
                            "busyseek", "clusterseek", "walk"):
    with tempfile.TemporaryDirectory() as root:
        shot = out / (mode + ".png")
        env = dict(environment(root), GREN_GROUND_TEST=mode, GREN_GROUND_CAPTURE=str(shot))
        subprocess.run([build / "editor_test", "--solo", "--threaded"], cwd=build, env=env, check=True, timeout=150)
        assert shot.stat().st_size > 1024
        print(shot)
