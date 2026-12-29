"""Exercise a fresh Grenville archive with an empty system font configuration."""
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

from offscreen import environment, preferences

fixture = Path(__file__).resolve().parent / "fixtures/solo-v10.fwm"
with tempfile.TemporaryDirectory(prefix="grenville-package-") as tmp:
    root = Path(tmp)
    with tarfile.open(sys.argv[1]) as archive:
        archive.extractall(root, filter="data")
    game = root / "Grenville"
    fonts = game / "assets/ui/names"
    expected = {"names.fwn", "LICENSE-color-emoji.txt", "LICENSE-core.txt"}
    if (fonts / "cjk.fwn").exists():
        expected.update(("cjk.fwn", "LICENSE-cjk.txt"))
        with (fonts / "cjk.fwn").open("rb") as asset:
            assert asset.read(8) == b"FWN3CJK "
    assert {p.name for p in fonts.iterdir()} == expected
    with (fonts / "names.fwn").open("rb") as asset:
        assert asset.read(8) == b"FWN3BASE"
    assert all(p.stat().st_size for p in fonts.iterdir())
    for name in ("unicode.txt", "utf8proc.md", "harfbuzz.txt", "freetype.txt"):
        assert (game / "licenses" / name).stat().st_size > 0
    inspect = ["otool", "-L"] if sys.platform == "darwin" else ["readelf", "-d"]
    imports = subprocess.check_output([*inspect, game / "grenville"], text=True).lower()
    for lib in ("pango", "cairo", "freetype", "fontconfig", "harfbuzz", "fribidi", "utf8proc"):
        assert "lib" + lib not in imports, imports
    config = root / "fonts.conf"
    config.write_text("<fontconfig></fontconfig>")
    profile = root / "profile"
    env = environment(profile)
    env.update(FONTCONFIG_FILE=str(config), FONTCONFIG_PATH=str(root))
    saved = preferences(profile) / "player-name.txt"

    def run(*args):
        subprocess.run([game / "grenville", "--threaded", *args], cwd=game, env=env, check=True, timeout=90)

    name = "山田🔥 André 👩🏽‍🚀"
    run("--solo", "--name", name, "--ticks", "55")
    assert saved.read_text() == name
    match, = saved.parent.glob("solo-v17-*.fwm")
    saved.write_text("Later profile")
    run("--review", match, "--ticks", "30")
    # The original release-10 fixture needs its original map. The world
    # contract checks its legacy roster without bypassing map compatibility.
    rejected = subprocess.run([game / "grenville", "--threaded", "--review", fixture, "--ticks", "30"],
                              cwd=game, env=env, capture_output=True, text=True, timeout=90)
    assert rejected.returncode == 1 and "Cannot review match" in rejected.stdout + rejected.stderr
    assert saved.read_text() == "Later profile"
    print("PASS extracted game, bundled fonts, static text libraries, notices, Unicode solo, current review and incompatible map rejection")
