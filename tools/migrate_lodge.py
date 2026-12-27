"""Convert a pre-entity Grenville lodge to a new GLB. Never overwrite a file."""
import argparse
import json
from pathlib import Path
import struct
import uuid

# Original save and glass indices, independent of GLB node order.
LAMPS = (
    "Hall_north", "Hall_center", "Hall_south", "West_wing_north", "West_wing_south",
    "East_wing_north", "East_wing_south", "North_porch_W2", "South_porch_W2",
    "North_porch_W1", "South_porch_W1", "North_porch_E1", "South_porch_E1",
    "North_porch_E2", "South_porch_E2", "Dispenser", "Wave_button", "Generator_shed",
)
CONTROLS = {"button": [4.45, 1.1, 1], "store": [5.2, 1.3, -1],
            "breaker": [2, 1.5, -14.5], "generator": [3, 1, -23]}
# Stable action IDs and the Use binding from grenville.h. Existing maps are edited in F12.
ACTIONS = {"button": (1, 2.01, .37), "store": (4, 2.23, .72),
           "breaker": (2, 2.01, .55), "generator": (3, 2.63, .94)}
SOLIDS = {"Solid_172": "store", "Solid_173": "button", "Solid_174": "breaker", "Solid_175": "generator"}


def interaction(role):
    action, reach, radius = ACTIONS[role]
    return dict(action=action, binding=6, range=reach, radius=radius)


TILES = ("concrete", "panel", "hazard", "signal")
KINDS = ("chair", "table", "barrel", "crate", "shelf", "couch", "canoe", "woodpile", "log")

# The first tag is the hierarchy badge. Keep the original namespaced tags for
# game queries, and share broader categories across related kinds of object.
TAGS = {
    "group": ["Group"], "surface": ["Geometry"], "collider": ["Collider"],
    "scenery": ["Scenery", "Prop"], "furniture": ["Furniture", "Prop"],
    "control": ["Control", "Interaction"], "spawn": ["Spawn"],
    "lamp": ["Light", "Lighting"], "sky": ["Environment", "Lighting"],
    "moon": ["Environment", "Lighting"], "fog": ["Environment"],
}


def uid(name):
    # Bootstrap once. The game reads the stored ID after any subsequent rename.
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "grenville/lodge/1/" + name))


def entity(node, role, data, native=None):
    extra = node.setdefault("extras", {})
    if "fieldwork" in extra:
        raise ValueError(f"{node['name']} already has an entity")
    key = "grenville." + role
    components = dict(native or {})
    components[key] = data
    extra["fieldwork"] = {
        "version": 1, "id": uid(node["name"]), "tags": [*TAGS[role], key],
        "components": {k: dict(version=1, **v) for k, v in components.items()},
    }


def vector(text):
    x, y, z = map(float, text.split())
    return [x, y, z]


def choice(labels, index):
    if not 0 <= index < len(labels):
        raise ValueError(f"Invalid legacy index {index}")
    return labels[index]


def convert_node(group, node):
    name, meta = node["name"], node["extras"]
    if group == "Geometry":
        data = dict(layouts=int(meta.pop("layouts")), tile=choice(TILES, int(meta.pop("tile"))),
                    tint=vector(meta.pop("tint")))
        fixture = int(meta.pop("fixture"))
        if fixture == -1:
            data["breaker"] = True
        elif fixture != -2:
            data["lamp"] = uid(choice(LAMPS, fixture))
        entity(node, "surface", data)
    elif group == "Colliders":
        collider = dict(layouts=int(meta.pop("layouts")))
        if name in SOLIDS:
            collider["control"] = SOLIDS[name]
        entity(node, "collider", collider)
    elif group == "Props" and "part" in meta:
        entity(node, "scenery", dict(part=int(meta.pop("part"))))
    elif group == "Props":
        entity(node, "furniture", dict(kind=choice(KINDS, int(meta.pop("kind"))),
                                       slot=int(meta.pop("slot"))))
    elif group == "SpawnPoints":
        entity(node, "spawn", dict(slot=int(meta.pop("slot"))))
    elif group == "Lighting":
        flag = {"0": False, "1": True}
        light = dict(type=meta.pop("grenville_light"), color=vector(meta.pop("light_color")),
                     intensity=float(meta.pop("intensity")), radius=float(meta.pop("radius")),
                     cast_shadows=flag[meta.pop("shadows")])
        drive = dict(slot=LAMPS.index(name), circuit=meta.pop("circuit"), flicker=flag[meta.pop("flicker")])
        for key in ("pulse", "frequency", "phase", "sway", "sway_frequency"):
            drive[key] = float(meta.pop(key))
        entity(node, "lamp", drive, {"fieldwork.light": light})
    elif name == "Moonlight":
        entity(node, "moon", dict(intensity=float(meta.pop("intensity")), color=vector(meta.pop("light_color")),
                                  direction=vector(meta.pop("direction"))))
    elif name == "Fog":
        entity(node, "fog", dict(density=float(meta.pop("density"))))
    elif name in ("Powered", "Blackout"):
        env = dict(fog_color=vector(meta.pop("fog_color")), night=True)
        entity(node, "sky", dict(mode=name.lower(), ambient=float(meta.pop("ambient"))),
               {"fieldwork.environment": env})
    else:
        raise ValueError(f"Unknown environment marker {name}")


def convert(source):
    magic, version, length, size, kind = struct.unpack_from("<4sIII4s", source)
    if (magic, version, length, kind) != (b"glTF", 2, len(source), b"JSON"):
        raise ValueError("Expected a GLB 2.0 lodge")
    doc = json.loads(source[20:20 + size])
    tail = source[20 + size:]
    scene, = doc["scenes"]
    nodes = doc["nodes"]
    groups = {"Geometry", "Colliders", "Props", "SpawnPoints", "Lighting", "Environment"}
    remaining = groups.copy()
    for i in scene["nodes"]:
        root = nodes[i]
        group = root.get("name")
        if group not in groups:
            continue
        remaining.remove(group)
        entity(root, "group", dict(role=group))
        for child in root["children"]:
            convert_node(group, nodes[child])
    if remaining:
        raise ValueError(f"Missing groups {sorted(remaining)}")
    root = dict(name="Controls", children=[])
    scene["nodes"].append(len(nodes))
    nodes.append(root)
    entity(root, "group", dict(role="Controls"))
    for role, pos in CONTROLS.items():
        node = dict(name="Control_" + role, translation=pos)
        root["children"].append(len(nodes))
        nodes.append(node)
        entity(node, "control", dict(role=role), {"fieldwork.interaction": interaction(role)})
    ids = [n["extras"]["fieldwork"]["id"] for n in nodes if "fieldwork" in n.get("extras", {})]
    if len(set(ids)) != len(ids):
        raise ValueError("Legacy lodge needs unique node names to assign stable IDs")
    raw = json.dumps(doc, separators=(",", ":"), allow_nan=False).encode()
    raw += b" " * (-len(raw) % 4)
    return struct.pack("<4sIII4s", b"glTF", 2, 20 + len(raw) + len(tail), len(raw), b"JSON") + raw + tail


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        result = convert(args.source.read_bytes())
        with args.destination.open("xb") as output:
            output.write(result)
    except (ValueError, IndexError, KeyError, TypeError, OSError, struct.error) as error:
        parser.error(str(error))
