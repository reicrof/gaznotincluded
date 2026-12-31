"""Exercise F12 with isolated source, package and preference directories."""
import json
import os
import struct
import shutil
import zipfile
import subprocess
import sys
import tempfile
from pathlib import Path

from offscreen import environment, preferences

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from character_glb import read_glb, write_glb
from reimport import install_assets
from rigs import reference_robot

build = Path(os.environ.get("GRENVILLE_BIN", "zig-out/bin")).resolve()


def decode(data):
    magic, version, length, size, kind = struct.unpack_from("<4sIII4s", data)
    assert magic == b"glTF" and version == 2 and length == len(data) and kind == b"JSON"
    return json.loads(data[20:20 + size]), data[20 + size:]


def encode(doc, tail):
    raw = json.dumps(doc, sort_keys=True).encode()
    raw += b" " * (-len(raw) % 4)
    return struct.pack("<4sIII4s", b"glTF", 2, len(raw) + len(tail) + 20, len(raw), b"JSON") + raw + tail


def components(node):
    return node["extras"]["fieldwork"]["components"]


def position(node):
    return node["translation"] if "translation" in node else node["matrix"][12:15]


def modify(data, name, fn):
    doc, tail = decode(data)
    node, = [n for n in doc["nodes"] if n.get("name") == name]
    fn(node)
    return encode(doc, tail)


def reimport_test(root, edited):
    # Simulate fresh Blender output without requiring source art or writing
    # to the checkout. Run the real merge, native validation and installer.
    destination = root / "installed"
    stage = root / "stage"
    destination.mkdir()
    stage.mkdir()
    for asset in (root / "assets").glob("*.glb"):
        if asset.name == "equipment.glb":
            continue
        shutil.copy2(asset, destination)
        shutil.copy2(asset, stage)
    robot = destination / edited.name
    shutil.copy2(edited, robot)
    _, old, _ = read_glb(robot)
    settings = old["extras"]["fieldwork"]["ragdoll"]
    for actor in stage.glob("actor??.glb"):
        doc, skin, tail = read_glb(actor)
        del skin["extras"]
        if actor.name == robot.name:
            skin["extras"] = {"fieldwork": {"artRevision": 2}}
            doc["materials"][0]["name"] = "Updated art"
        write_glb(actor, doc, tail)
    binary = build / "grenville"
    install_assets(stage, destination, binary, check=False)
    doc, skin, tail = read_glb(robot)
    assert doc["materials"][0]["name"] == "Updated art"
    assert skin["extras"]["fieldwork"] == {"artRevision": 2, "ragdoll": settings}
    for actor in destination.glob("actor0?.glb"):
        assert actor.read_bytes() == (root / "assets" / actor.name).read_bytes()
    saved = robot.read_bytes()
    del skin["extras"]["fieldwork"]["ragdoll"]
    write_glb(stage / robot.name, doc, tail)
    install_assets(stage, destination, binary, check=True)
    assert robot.read_bytes() == saved
    head, = [node for node in doc["nodes"] if node.get("name") == "Head"]
    head["name"] = "RenamedHead"
    write_glb(stage / robot.name, doc, tail)
    try:
        install_assets(stage, destination, binary, check=False)
    except ValueError as error:
        assert "Head" in str(error)
    else:
        raise AssertionError("Reimport accepted a missing physical bone")
    assert robot.read_bytes() == saved
    print("Saved GLB survived new art, repeat import and a rejected skeleton change")


with tempfile.TemporaryDirectory(prefix="gren-lights-") as tmp:
    root = Path(tmp).resolve()
    checkout, package = root / "build", root / "Grenville"
    # Restarts should see identical runtime files even if another build refreshes zig-out.
    for folder in ("assets", "shaders"):
        shutil.copytree(build / folder, root / folder)
    shutil.copy2(build / "assets.zip", root / "assets.zip")
    with zipfile.ZipFile(root / "assets.zip") as archive:
        archive.extractall(root)
    for app in (checkout, package):
        app.mkdir()
        (app / "assets.zip").symlink_to(root / "assets.zip")
        shutil.copy2(build / "editor_test", app / "editor_test")
        for folder in ("assets", "shaders"):
            (app / folder).symlink_to(root / folder, target_is_directory=True)
    actors = root / "actors"
    actors.mkdir()
    for actor in (root / "assets").glob("actor??.glb"):
        shutil.copy2(actor, actors)
    (checkout / "character-source").symlink_to("../actors", target_is_directory=True)
    (root / "maps").mkdir()
    (checkout / "map-source").symlink_to("../maps", target_is_directory=True)
    source = root / "maps/grenville.glb"
    rooms = source.with_suffix(".rooms")
    home = root / "profile"
    path = preferences(home) / "lighting.txt"

    def run(mode, app=checkout, profile=home, pick_at=None):
        env = dict(environment(profile), GREN_EDITOR_TEST=mode, GREN_EDITOR_ROOT=str(root))
        if pick_at is not None:
            env["GREN_PICK_AT"] = " ".join(map(str, pick_at))
        args = {"characters": ["--characters"], "characters-reload": ["--characters"], "survivors": ["--preview", "9"],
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
    # Same binary, independently authored event. The private map must outlive
    # the document that provided the node arguments.
    graph, chunk = decode(authored.read_bytes())
    eye, = [n for n in graph["nodes"] if n["name"] == "IMN1 golden eye"]
    shutil.copy2(authored, source)
    shutil.copy2(authored.with_suffix(".rooms"), rooms)
    if captures := os.environ.get("GREN_CONTROL_CAPTURES"):
        Path(captures).mkdir(exist_ok=True, parents=True)
        run("control-graphs", profile=root / "graphs", pick_at=position(eye))
        for control in ("breaker", "generator", "wave"):
            assert (Path(captures) / f"{control}.png").stat().st_size
    run("collectible-edit", profile=root / "collectible", pick_at=position(eye))
    edited, saved_chunk = decode(source.read_bytes())
    by_name = {node["name"]: node for node in edited["nodes"]}
    reward = components(by_name["Eye reward"])["grenville.reward"]
    assert saved_chunk == chunk and reward["velocity"] == [.5, 1, -.25]
    clone = by_name["IMN1 golden eye copy"]
    assert position(clone) != position(by_name["IMN1 golden eye"])
    assert components(clone)["fieldwork.flow"]["quest"] == 5
    assert components(clone)["fieldwork.flow"]["next"] == by_name["Eye reward copy"]["extras"]["fieldwork"]["id"]
    assert components(by_name["Eye captured copy"])["fieldwork.flow"]["next"] == by_name["Eye celebration copy"]["extras"]["fieldwork"]["id"]
    components(clone)["fieldwork.interaction"]["hit"] = True
    components(clone)["grenville.control"]["model"] = "M4"
    reward["item"] = "M4"
    components(by_name["IMN1 golden eye"])["fieldwork.interaction"].update(
        no_input=True, hit=True, min_damage=5)
    components(by_name["Eye celebration"])["grenville.cue"]["sound"] = "Pickup"
    components(by_name["Generator - Add Cores"])["grenville.award"]["amount"] = 7
    components(by_name["Generator - Play Cue"])["grenville.cue"]["sound"] = "Heal"
    for switch in ("Circuit breaker", "Generator"):
        components(by_name[switch])["fieldwork.interaction"]["hit"] = True
    source.write_bytes(encode(edited, saved_chunk))
    run("collectible", profile=root / "collectible")

    # A second trigger must enter the same graph, even after slot one is removed.
    generator = components(by_name["Generator"])
    generator["fieldwork.interaction.2"] = dict(generator["fieldwork.interaction"], action=1)
    source.write_bytes(encode(edited, saved_chunk))
    validate(source, False)
    generator["fieldwork.interaction.2"] = generator.pop("fieldwork.interaction")
    pay = components(by_name["Generator - Add Cores"])
    cue = components(by_name["Generator - Play Cue"])
    cue["fieldwork.flow"]["operation"] = "Add Cores"
    cue["grenville.award"] = pay["grenville.award"]
    del cue["grenville.cue"]
    source.write_bytes(encode(edited, saved_chunk))
    validate(source, False)  # Never award twice on the same restoration.

    # Leave the links intact but remove both optional effects.
    for step in (pay, cue):
        step["fieldwork.flow"]["operation"] = "Sequence"
        del step["grenville.award"]
    source.write_bytes(encode(edited, saved_chunk))
    run("control-no-reward", profile=root / "no-reward")
    if os.environ.get("GREN_GRAPH_CAPTURE") and os.environ.get("GREN_CAPTURE_ONLY"):
        raise SystemExit(0)
    if output := os.environ.get("GREN_CAPTURE"):
        destination = Path(output).resolve()
        destination.mkdir(exist_ok=True, parents=True)
        shutil.copy2(authored, source)
        shutil.copy2(authored.with_suffix(".rooms"), rooms)
        run("layout")
        for players in (1, 4, 10):
            for power in range(4):
                image = root / f"lodge-{players}-{power}.rgba"
                assert image.stat().st_size
                shutil.copy2(image, destination)
        print("Captured all four grid states for the three lodge layouts")
        if os.environ.get("GREN_CAPTURE_ONLY"):
            raise SystemExit(0)
    doc, tail = decode(authored.read_bytes())
    nodes = {n.get("name"): n for n in doc["nodes"]}
    assert len(nodes) == len(doc["nodes"]) and all(nodes)
    assert not any(name.lower() == "furniture" or name.startswith(("Box_", "Solid_", "Part_")) for name in nodes)
    components(nodes["Moonlight"])["grenville.moon"]["intensity"] = 1
    components(nodes["Powered"])["grenville.sky"]["ambient"] = 1
    north = components(nodes["Hall north light"])
    north["grenville.lamp"].update(circuit="grid", flicker=True)
    north["fieldwork.light"].update(cast_shadows=False, intensity=0)
    button = components(nodes["Wave button"])
    for key in list(button):
        if key.startswith("fieldwork.interaction."):
            del button[key]
    button["fieldwork.interaction"] = dict(version=1, action=1, binding=6, range=2.01, radius=.37)
    center = nodes["Hall center light"]
    for field in ("matrix", "rotation", "scale"):
        center.pop(field, None)
    center["translation"] = [0, 3, 0]
    components(center)["grenville.lamp"].update(circuit="grid", pulse=0, phase=0)
    components(center)["fieldwork.light"].update(cast_shadows=True, notes={"author": ["keep", 12]})
    # Preserve unrelated fields both inside and outside the typed namespace.
    nodes["Hall south light"]["extras"].update({f"custom_{i}": "keep" for i in range(6)})
    original = encode(doc, tail)
    # Neither display names nor traversal order determine identity. Exercise
    # fixture references, control roles and lighting slots after rearrangement.
    reordered, chunk = decode(original)
    reordered["scenes"][0]["nodes"].reverse()
    for node in reordered["nodes"]:
        node["name"] = "Renamed " + node["name"]
        if "Lighting" in node["name"] or "Props" in node["name"]:
            node.get("children", []).reverse()
    renamed = encode(reordered, chunk)
    source.write_bytes(renamed)
    validate(source)
    panel = root / "panel"
    # The editor operates on a private document, including its save path.
    rooms.write_text("""Fieldwork acoustics 1
0 3 0 14.8 7 30 10 0.3 1 1.55 0.29 0.41 0.61 |Main hall
-12.7 2 -7.5 10.6 5 15 5 0.25 0 0.46 0.45 0.36 0.34 |Northwest room
-12.7 2 7.5 10.6 5 15 5 0.25 0 0.46 0.45 0.36 0.34 |Southwest room
12.7 2 -7.5 10.6 5 15 5 0.25 0 0.46 0.45 0.36 0.34 |Northeast room
12.7 2 7.5 10.6 5 15 5 0.25 0 0.46 0.45 0.36 0.34 |Southeast room
""")
    # Click the eye with a coincident probe and a stationary instance
    # of a shared mesh. Both clicks must follow their renamed owner's ID.
    for name in ("IMN1 golden eye", "Pine tree 01"):
        target = nodes[name]
        source.write_bytes(renamed)
        run("marker-pick", profile=root / "picking", pick_at=position(target))
        picked, _ = decode(source.read_bytes())
        marker, = [n for n in picked["nodes"] if n["name"] == "Picked marker"]
        assert marker["extras"]["fieldwork"]["id"] == target["extras"]["fieldwork"]["id"]
        assert abs(position(marker)[0] - position(target)[0] - .125) < .0001
        probe, = [n for n in picked["nodes"] if n["name"] == "Renamed Northwest gold reflection"]
        assert all(abs(a - b) < .0001 for a, b in zip(position(probe), position(nodes["Northwest gold reflection"])))
    source.write_bytes(original)
    run("map-live", profile=root / "map-live")
    assert source.read_bytes() == original
    run("tags", profile=panel)
    run("volumes", profile=panel)
    run("scenery-edit", profile=panel)
    changed, _ = decode(source.read_bytes())
    pine, = [n for n in changed["nodes"] if n.get("name") == "Trail pine"]
    assert pine["extras"]["fieldwork"] == nodes["Pine tree 01"]["extras"]["fieldwork"]
    # Exercise all three body modes on isolated markers above the forest.
    markers = {n["name"]: n for n in changed["nodes"]}
    for name, key, body, x in [("Fern bush 01", "grenville.scenery", "solid", 37),
                               ("Floorboard 01", "grenville.surface", "sensor", 38)]:
        node = markers[name]
        node.pop("matrix", None)
        node.update(translation=[x, 15, 0], scale=[1, 1, 1])
        components(node)[key]["body"] = body
    components(markers["Hall center light"])["grenville.lamp"]["body"] = "none"
    source.write_bytes(encode(changed, tail))
    run("scenery-reload", profile=panel)
    source.write_bytes(original)
    run("sound", profile=panel)
    assert "Test booth" in rooms.read_text() and source.read_bytes() == original
    run("sound-reload", profile=panel)
    shutil.copy2("maps/grenville.rooms", rooms)
    run("panel", profile=panel)
    assert (preferences(panel) / "lighting.txt").is_file() and list(panel.rglob("*.markers"))
    assert source.read_bytes() == original
    # Edit a private GLB through the actual F12 inspector and launch it again.
    run("interaction-edit", profile=panel)
    changed, _ = decode(source.read_bytes())
    button, = [n for n in changed["nodes"] if n.get("name") == "Wave button"]
    rule = components(button)["fieldwork.interaction"]
    assert rule["hit"] and not rule.get("no_input") and rule["action"] == 1
    spawn, = [n for n in changed["nodes"]
              if n.get("extras", {}).get("fieldwork", {}).get("components", {}).get("grenville.spawn", {}).get("slot") == 0]
    spawn.pop("matrix", None)
    spawn["translation"] = [3.1, .91, 1]
    source.write_bytes(encode(changed, tail))
    run("interaction-hit", profile=panel)
    source.write_bytes(original)
    run("entities")
    run("hands")
    survivor = actors / "actor00.glb"
    doc, skin, tail = read_glb(survivor)
    skin["extras"]["fieldwork"]["ragdoll"]["parts"][12]["density"] = 525
    write_glb(survivor, doc, tail)
    originals = {a: a.read_bytes() for a in actors.glob("actor0?.glb")}
    robot = actors / "actor10.glb"
    original_actor = robot.read_bytes()
    doc, tail = decode(original_actor)
    skin = doc["skins"][0]["extras"]["fieldwork"]
    skin["ragdoll"] = reference_robot()
    skin["testMetadata"] = {"values": [77, 5.125]}
    skin["ragdoll"]["futureProperty"] = [52, "preserve"]
    robot.write_bytes(encode(doc, tail))
    run("characters")
    saved_actor = robot.read_bytes()
    saved_doc, saved_tail = decode(saved_actor)
    assert saved_tail == tail
    parts = skin["ragdoll"]["parts"]
    saved_parts = saved_doc["skins"][0]["extras"]["fieldwork"]["ragdoll"]["parts"]
    assert saved_parts[4]["joint"]["softZone"] > .5 and saved_parts[4]["joint"]["drive"]["stiffness"] > 1
    assert saved_parts[4]["joint"]["drive"]["maxTorque"] > parts[4]["joint"]["drive"]["maxTorque"]
    assert saved_parts[12]["density"] > 1000
    parts[4]["joint"]["softZone"] = saved_parts[4]["joint"]["softZone"]
    parts[4]["joint"]["drive"]["stiffness"] = saved_parts[4]["joint"]["drive"]["stiffness"]
    parts[4]["joint"]["drive"]["maxTorque"] = saved_parts[4]["joint"]["drive"]["maxTorque"]
    parts[12]["density"] = saved_parts[12]["density"]
    assert doc == saved_doc
    run("characters-reload")
    assert robot.read_bytes() == saved_actor
    reimport_test(root, robot)
    assert (root / "assets" / robot.name).read_bytes() == original_actor
    for actor, data in originals.items():
        assert actor.read_bytes() == data
    assert not (preferences(home) / "ragdoll-soft-v1.txt").exists()
    run("survivors")
    run("robots")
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
    moved = modify(original, "Chair 01", lambda n: n.update(translation=[-1.37, *n["translation"][1:]]))
    moved = modify(moved, "Hall center light", lambda n: n["extras"].update(note="keep this"))
    source.write_bytes(moved)
    run("restart")
    other = root / "other.glb"
    source.write_bytes(original)
    other.write_bytes(moved)
    run("merge")
    merged, tail = decode(source.read_bytes())
    assert tail == decode(original)[1]
    index = {n["name"]: n for n in merged["nodes"]}
    assert index["Chair 01"]["translation"][0] == -1.37
    assert index["Hall center light"]["extras"]["note"] == "keep this"
    assert components(index["Moonlight"])["grenville.moon"]["intensity"] == 3
    assert components(index["Powered"])["grenville.sky"]["ambient"] == 1
    assert index["Hall south light"] == nodes["Hall south light"]

    changed = modify(original, "Hall center light", lambda n: components(n)["fieldwork.light"].update(cast_shadows=False))
    source.write_bytes(original)
    other.write_bytes(changed)
    run("conflict")
    assert source.read_bytes() == changed
    run("stale")
    source.write_bytes(modify(original, "Hall center light", lambda n: n.update(rotation=[0, 1, 0, 0])))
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
    assert len(before["nodes"]) == len(after["nodes"])
    for a, b in zip(before["nodes"], after["nodes"]):
        assert a["extras"]["fieldwork"]["id"] == b["extras"]["fieldwork"]["id"]
        if a["name"] not in {"Powered", "Blackout", "Moonlight", "Fog"} and "grenville.lamp" not in components(a):
            assert a == b
    index = {n["name"]: n for n in after["nodes"]}
    assert index["Hall center light"]["matrix"][13] == 7.5
    assert index["Hall center light"]["extras"]["note"] == "keep this"
    center = components(index["Hall center light"])
    assert center["grenville.lamp"]["circuit"] == "always" and center["grenville.lamp"]["pulse"] == .5
    assert center["grenville.lamp"]["body"] == "sensor"
    assert center["fieldwork.light"]["cast_shadows"] is False
    assert center["fieldwork.light"]["notes"] == {"author": ["keep", 12]}
    assert components(index["Powered"])["grenville.sky"]["ambient"] == 3
    validate(source)
    validate(path, False)
    (package / "maps").mkdir()
    shipped = package / "maps/grenville.glb"
    shutil.copy2(source, shipped)
    shutil.copy2("maps/grenville.rooms", shipped.with_suffix(".rooms"))
    run("fresh", package, root / "new-player")
    path.write_text(saved)
    run("upgrade", package)
    assert path.read_text() == saved and shipped.read_bytes() == published
    for material in ("none", "mud", "snow", "sand"):
        shipped.write_bytes(modify(published, "Snowfield 01", lambda n:
                                   components(n)["fieldwork.surface"].update(preset=material, thickness=.23, recovery=0)))
        validate(shipped)
    # A standalone F12 marker can replace the attached patch on a solid floor.
    doc, tail = decode(published)
    doc["scenes"][0]["nodes"].append(len(doc["nodes"]))
    patch = {"name": "Trail", "translation": [24, -.1, 4], "extras": {"fieldwork": {
        "version": 1, "id": "9f0bdd96-04b8-4f4d-a24b-0a09d7418292", "components": {
            "fieldwork.surface": {"version": 1, "preset": "sand", "grain": .3}}}}}
    doc["nodes"].append(patch)
    shipped.write_bytes(encode(doc, tail))
    validate(shipped, False)  # Two active receivers on the same layout.
    deck = next(n for n in doc["nodes"] if n.get("name") == "Snowfield 01")
    components(deck)["fieldwork.surface"]["preset"] = "none"
    shipped.write_bytes(encode(doc, tail))
    validate(shipped)
    patch["translation"][1] = .4
    shipped.write_bytes(encode(doc, tail))
    validate(shipped, False)  # Unsupported.
    for name, component, fields in [
        ("Moonlight", "grenville.moon", {"intensity": "nan"}),
        ("Snowfield 01", "fieldwork.surface", {"preset": "invalid"}),
        ("Snowfield 01", "fieldwork.surface", {"grain": 1.1}),
        ("Snowfield 01", "fieldwork.surface", {"wetness": -.5}),
        ("Snowfield 01", "fieldwork.surface", {"thickness": .42}),
        ("Snowfield 01", "fieldwork.surface", {"recovery": -4}),
        ("Snowfield 01", "fieldwork.surface", {"width": 155}),
        ("Hall center light", "grenville.lamp", {"circuit": "bad"}),
        ("Hall center light", "fieldwork.light", {"cast_shadows": 3}),
        ("Hall center light", "grenville.lamp", {"pulse": -1}),
        ("Hall center light", "grenville.lamp", {"slot": 0}),
        ("Chair 01", "grenville.furniture", {"slot": 0}),
        ("Chair 01", "grenville.furniture", {"slot": "1"}),
        ("Player spawn 01", "grenville.spawn", {"slot": 1}),
        ("Generator", "grenville.control", {"role": "breaker"}),
        ("Generator", "fieldwork.flow", {"scope": "Player"}),
        ("Generator - Add Cores", "grenville.award", {"amount": 0}),
        ("Generator - Restore Power", "fieldwork.flow", {"operation": "Start Wave"}),
        ("Circuit breaker", "fieldwork.flow", {"channel": 2}),
        ("Wave button - Can start wave?", "fieldwork.flow", {"operation": "Sequence"}),
        ("IMN1 golden eye", "fieldwork.flow", {"scope": "Global"}),
        ("IMN1 golden eye", "fieldwork.interaction", {"once": False}),
        ("Eye reward", "grenville.reward", {"item": "Missing"}),
        ("Eye reward", "grenville.reward", {"velocity": [0, 21, 0]}),
        ("Eye reward", "fieldwork.flow", {"otherwise": index["Eye captured"]["extras"]["fieldwork"]["id"]}),
        ("Eye captured", "fieldwork.flow", {"operation": "Sequence"}),
        ("Eye celebration", "fieldwork.flow", {"next": index["Eye reward"]["extras"]["fieldwork"]["id"]}),
        ("Wave button", "fieldwork.interaction", {"action": 5}),  # Runtime-only pickup
        ("Wave button", "fieldwork.interaction", {"binding": 1}),
        ("Wave button", "fieldwork.interaction", {"action": 4, "hit": True}),  # Shop requires Use
        ("Button collider 01", "grenville.collider", {"control": "store"}),
        ("Blackout", "grenville.sky", {"mode": "powered"}),
        ("Floor collider 01", "grenville.collider", {"layouts": 8}),
        ("Snowfield 01", "grenville.surface", {"lamp": index["Chair 01"]["extras"]["fieldwork"]["id"]}),
        ("Stove 01", "grenville.scenery", {"part": 32}),
        ("Pine tree 01", "grenville.scenery", {"body_size": [0, 4, .5]}),
        ("Fern bush 01", "grenville.scenery", {"body": "bad"}),
        ("Camp crate 01", "fieldwork.box", {"half_extents": [-1, 1, 1]}),
        ("Hall center light", "grenville.lamp", {"body": "bad"}),
        ("North searchlight", "grenville.fixture", {"role": "south_search"}),
        ("Campfire glow", "fieldwork.light", {"type": "spot"}),
    ]:
        shipped.write_bytes(modify(published, name, lambda n: components(n)[component].update(fields)))
        validate(shipped, False)
    duplicate = index["Chair 01"]["extras"]["fieldwork"]["id"]
    shipped.write_bytes(modify(published, "Snowfield 01", lambda n: n["extras"]["fieldwork"].update(id=duplicate)))
    validate(shipped, False)
    shipped.write_bytes(modify(published, "Hall center light", lambda n: components(n).pop("fieldwork.light")))
    validate(shipped, False)
    for name, fields in [("Log 01", {"scale": [.001] * 3}), ("Log 01", {"translation": [0, 1, 99]}),
                         ("Supply dispenser", {"translation": [0, -2, 0]}), ("Player spawn 01", {"translation": [999, .93, 0]})]:
        shipped.write_bytes(modify(published, name, lambda n: n.update(fields)))
        validate(shipped, False)
    shipped.write_bytes(published[:-100])
    validate(shipped, False)
    print("GLB lighting, layout preservation, local compatibility, conflicts and packaging passed")
