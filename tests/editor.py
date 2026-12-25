"""Exercise F12 with isolated source, package and preference directories."""
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()
with tempfile.TemporaryDirectory(prefix="gren-lights-") as tmp:
    root = Path(tmp)
    checkout, package = root / "build", root / "Grenville"
    for app in (checkout, package):
        app.mkdir()
        shutil.copy2(build / "editor_test", app / "editor_test")
        for folder in ("assets", "shaders"):
            (app / folder).symlink_to(build / folder, target_is_directory=True)
    (root / "maps").mkdir()
    (checkout / "map-source").symlink_to("../maps", target_is_directory=True)
    source = root / "maps/grenville.lighting"
    home = root / "profile"
    path = home / "Grenville/GazNotIncluded/lighting.txt"

    def run(mode, app=checkout, profile=home):
        env = dict(os.environ, XDG_DATA_HOME=str(profile), SDL_AUDIO_DRIVER="dummy", SDL_VIDEO_DRIVER="offscreen",
                   GREN_EDITOR_TEST=mode, GREN_EDITOR_ROOT=str(root))
        args = {"characters": ["--characters"], "survivors": ["--preview", "9"],
                "robots": ["--preview", "26"]}.get(mode, ["--solo"])
        subprocess.run([app / "editor_test", *args, "--threaded"],
                       env=env, timeout=45, check=True)

    def validate(file, expected=True):
        res = subprocess.run([build / "grenville", "--check-lighting", file], capture_output=True)
        assert res.returncode == (0 if expected else 1), res.stderr

    validate("maps/grenville.lighting")
    run("hands")
    run("characters")
    run("survivors")
    run("robots")
    run("edit")
    saved = path.read_text()
    first = source.read_text()
    assert "revision 1\n" in first and "moon 1\n" in first
    assert "Hall center =" in saved and "moon 2\n" in saved
    assert not list(home.rglob("*.markers"))
    run("restart")
    assert saved == path.read_text()
    path.write_text(saved.replace("moon 2", "moon nan"))
    run("invalid")
    assert "moon nan" in path.read_text()

    # The pre-map editor wrote unversioned personal preferences.
    body = saved.split("\n", 2)[2]
    legacy = "Grenville lighting v1\n" + body
    path.write_text(legacy)
    run("publish")
    assert path.read_text() == legacy
    published = source.read_text()
    assert published == "Grenville lighting v2\nrevision 2\n" + body.replace("ambient 2 2", "ambient 2 3")
    validate(source)
    validate(path, False)
    (package / "maps").mkdir()
    shipped = package / "maps/grenville.lighting"
    shutil.copy2(source, shipped)
    run("fresh", package, root / "new-player")
    path.write_text(saved)
    run("upgrade", package)
    assert path.read_text() == saved and shipped.read_text() == published
    shipped.write_text(published.replace("moon 2", "moon nan"))
    validate(shipped, False)
    print("Published settings, fresh installs, upgrades and packaging validation passed")
