"""Exercise F12 with isolated source, package and preference directories."""
import json
import os
import struct
import shutil
import subprocess
import tempfile
from pathlib import Path

build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()


def decode(data):
    magic, version, length, size, kind = struct.unpack_from("<4sIII4s", data)
    assert magic == b"glTF" and version == 2 and length == len(data) and kind == b"JSON"
    return json.loads(data[20:20 + size]), data[20 + size:]


def encode(doc, tail):
    raw = json.dumps(doc, sort_keys=True).encode()
    raw += b" " * (-len(raw) % 4)
    return struct.pack("<4sIII4s", b"glTF", 2, len(raw) + len(tail) + 20, len(raw), b"JSON") + raw + tail


def component(node, key):
    return node["extras"]["fieldwork"]["components"][key]


def modify(data, name, fn):
    doc, tail = decode(data)
    node, = [n for n in doc["nodes"] if n.get("name") == name]
    fn(node)
    return encode(doc, tail)


with tempfile.TemporaryDirectory(prefix="gren-lights-") as tmp:
    root = Path(tmp)
    checkout, package = root / "build", root / "Grenville"
    # Restarts should see identical runtime files even if another build refreshes zig-out.
    for folder in ("assets", "shaders"):
        shutil.copytree(build / folder, root / folder)
    for app in (checkout, package):
        app.mkdir()
        shutil.copy2(build / "editor_test", app / "editor_test")
        for folder in ("assets", "shaders"):
            (app / folder).symlink_to(root / folder, target_is_directory=True)
    (root / "maps").mkdir()
    (checkout / "map-source").symlink_to("../maps", target_is_directory=True)
    source = root / "maps/grenville.glb"
    home = root / "profile"
    path = home / "Grenville/GazNotIncluded/lighting.txt"

    def run(mode, app=checkout, profile=home):
        env = dict(os.environ, XDG_DATA_HOME=str(profile), SDL_AUDIO_DRIVER="dummy", SDL_VIDEO_DRIVER="offscreen", FW_TEST_OFFSCREEN="1",
                   GREN_EDITOR_TEST=mode, GREN_EDITOR_ROOT=str(root))
        args = {"characters": ["--characters"], "survivors": ["--preview", "9"],
                "robots": ["--preview", "26"]}.get(mode, ["--solo"])
        subprocess.run([app / "editor_test", *args, "--threaded"],
                       env=env, timeout=45, check=True)

    def validate(file, expected=True):
        res = subprocess.run([build / "grenville", "--check-lighting", file], capture_output=True)
        assert res.returncode == (0 if expected else 1), res.stderr

    # Validate the real map, then give the scripted clicks predictable starting
    # values even after a designer publishes new defaults or matrix transforms.
    authored = Path("maps/grenville.glb")
    validate(authored)
    if os.environ.get("GREN_CAPTURE"):
        output = Path(os.environ["GREN_CAPTURE"]).resolve()
        output.mkdir(exist_ok=True, parents=True)
        source.write_bytes(authored.read_bytes())
        for count in ("1", "4", "10"):
            os.environ["GREN_LAYOUT"] = count
            run("layout")
        for image in root.glob("lodge-*.rgba"):
            shutil.copy2(image, output)
        assert len(list(root.glob("lodge-*.rgba"))) == 12
        print("Captured all four grid states for the three lodge layouts")
    if os.environ.get("GREN_CAPTURE_ONLY"):
        raise SystemExit(0)
    doc, tail = decode(authored.read_bytes())
    nodes = {n.get("name"): n for n in doc["nodes"]}
    sky = nodes["Lodge_sky"]
    component(sky, "fieldwork.light")["intensity"] = 1
    component(sky, "grenville.weather")["brightness"] = 1
    component(nodes["Hall_north"], "fieldwork.light").update(cast_shadows=False, intensity=0)
    component(nodes["Hall_north"], "grenville.fixture")["flicker"] = True
    center = nodes["Hall_center"]
    for field in ("matrix", "rotation", "scale"):
        center.pop(field, None)
    center["translation"] = [0, 3, 0]
    component(center, "fieldwork.light")["cast_shadows"] = True
    component(center, "grenville.fixture").update(pulse=0, phase=0)
    for node in (nodes["Hall_north"], center):
        node["extras"]["fieldwork"]["states"]["blackout"]["fieldwork.light"]["enabled"] = False
    # Unrelated metadata may push some lamp keys outside the inspector's 16 fields.
    nodes["Hall_south"]["extras"].update({f"custom_{i}": "keep" for i in range(6)})
    original = encode(doc, tail)
    source.write_bytes(original)
    run("hands")
    run("characters")
    run("survivors")
    run("robots")
    panel = root / "panel-profile"
    run("panel", profile=panel)
    assert "moon 2\n" in (panel / "Grenville/GazNotIncluded/lighting.txt").read_text()
    assert len(list(panel.rglob("*.markers"))) == 1 and source.read_bytes() == original
    run("edit")
    saved = path.read_text()
    assert source.read_bytes() == original and "Hall center =" in saved and "moon 2\n" in saved
    assert not list(home.rglob("*.markers"))
    run("restart")
    assert saved == path.read_text()
    path.write_text(saved.replace("moon 2", "moon nan"))
    run("invalid")
    assert "moon nan" in path.read_text()
    path.write_text(saved)

    # Moving furniture, changing unrelated metadata and reformatting JSON
    # must preserve a compatible local save and survive publication.
    moved = modify(original, "Chair_1", lambda n: n.update(translation=[-1.37, *n["translation"][1:]]))
    moved = modify(moved, "Hall_center", lambda n: n["extras"].update(note="keep this"))
    source.write_bytes(moved)
    run("restart")
    other = root / "other.glb"
    source.write_bytes(original)
    other.write_bytes(moved)
    run("merge")
    merged, tail = decode(source.read_bytes())
    assert tail == decode(original)[1]
    index = {n["name"]: n for n in merged["nodes"]}
    assert index["Chair_1"]["translation"][0] == -1.37
    assert index["Hall_center"]["extras"]["note"] == "keep this"
    assert component(index["Lodge_sky"], "fieldwork.light")["intensity"] == 3
    assert component(index["Lodge_sky"], "grenville.weather")["brightness"] == 1
    assert index["Hall_south"] == nodes["Hall_south"]

    changed = modify(original, "Hall_center", lambda n: component(n, "fieldwork.light").update(cast_shadows=False))
    source.write_bytes(original)
    other.write_bytes(changed)
    run("conflict")
    assert source.read_bytes() == changed
    run("stale")
    source.write_bytes(modify(original, "Hall_center", lambda n: n.update(rotation=[0, 1, 0, 0])))
    run("stale")

    # Both earlier lighting formats can be imported explicitly.
    source.write_bytes(moved)
    body = "".join(line for line in saved.splitlines(keepends=True)[2:] if not line.startswith("drive "))
    path.write_text("Grenville lighting v2\nlocal 1234\n" + body)
    run("stale")
    legacy = "Grenville lighting v1\n" + body
    path.write_text(legacy)
    run("publish")
    assert path.read_text() == legacy
    published = source.read_bytes()
    before, tail = decode(moved)
    after, new_tail = decode(published)
    assert new_tail == tail
    for a, b in zip(before["nodes"], after["nodes"], strict=True):
        if "fieldwork.light" not in a.get("extras", {}).get("fieldwork", {}).get("components", {}):
            assert a == b
    index = {n["name"]: n for n in after["nodes"]}
    assert index["Hall_center"]["matrix"][13] == 7.5
    assert index["Hall_center"]["extras"]["note"] == "keep this"
    center = index["Hall_center"]
    assert center["extras"]["fieldwork"]["states"]["blackout"]["fieldwork.light"]["enabled"]
    assert not component(center, "fieldwork.light")["cast_shadows"]
    assert component(center, "grenville.fixture")["pulse"] == .5
    assert component(index["Lodge_sky"], "grenville.weather")["brightness"] == 3
    validate(source)
    validate(path, False)
    (package / "maps").mkdir()
    shipped = package / "maps/grenville.glb"
    shutil.copy2(source, shipped)
    run("fresh", package, root / "new-player")
    path.write_text(saved)
    run("upgrade", package)
    assert path.read_text() == saved and shipped.read_bytes() == published
    for name, schema, fields in [("Lodge_sky", "fieldwork.light", {"intensity": "nan"}),
                                 ("Hall_center", "grenville.fixture", {"slot": 0}),
                                 ("Hall_center", "fieldwork.light", {"cast_shadows": 3}),
                                 ("Hall_center", "grenville.fixture", {"pulse": -1}),
                                 ("Chair_1", "grenville.furniture", {"slot": 0})]:
        shipped.write_bytes(modify(published, name, lambda n: component(n, schema).update(fields)))
        validate(shipped, False)
    shipped.write_bytes(modify(published, "Hall_center", lambda n: n["extras"]["fieldwork"]["states"].pop("blackout")))
    validate(shipped, False)
    for name, fields in [("Log_40", {"scale": [.001] * 3}), ("Log_40", {"translation": [0, 1, 99]}),
                         ("Player_0", {"translation": [999, .93, 0]})]:
        shipped.write_bytes(modify(published, name, lambda n: n.update(fields)))
        validate(shipped, False)
    shipped.write_bytes(published[:-100])
    validate(shipped, False)
    print("GLB lighting, layout preservation, local compatibility, conflicts and packaging passed")
