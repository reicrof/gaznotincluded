"""Carry the authored physics of a character into its staged art conversion."""

import json
import struct


def read_glb(path):
    data = path.read_bytes()
    magic, version, length, n, kind = struct.unpack_from("<4sIII4s", data)
    if (magic, version, length, kind) != (b"glTF", 2, len(data), b"JSON") or n % 4 or n + 20 > length:
        raise ValueError(f"Invalid character GLB: {path}")
    doc = json.loads(data[20:20 + n])
    mesh, = (node for node in doc["nodes"] if "mesh" in node)
    return doc, doc["skins"][mesh["skin"]], data[20 + n:]


def write_glb(path, doc, tail):
    raw = json.dumps(doc, separators=(",", ":"), allow_nan=False).encode()
    raw += b" " * (-len(raw) % 4)
    path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 20 + len(raw) + len(tail), len(raw), b"JSON") + raw + tail)


def preserve_ragdoll(source, staged):
    # The checked-in asset owns physics. A missing, invalid or incompatible
    # source must stop the conversion before any files are installed.
    _, old, _ = read_glb(source)
    ragdoll = old.get("extras", {}).get("fieldwork", {}).get("ragdoll")
    if not isinstance(ragdoll, dict) or ragdoll.get("version") != 1 or not ragdoll.get("parts"):
        raise ValueError(f"Missing or unsupported ragdoll in {source}")
    doc, skin, tail = read_glb(staged)
    names = {doc["nodes"][i]["name"] for i in skin["joints"]}
    for part in ragdoll["parts"]:
        for bone in (part["bone"], part.get("parent"), part.get("pivot"), part["shape"].get("end")):
            if bone is not None and bone not in names:
                raise ValueError(f"Reimport of {source.name} would lose ragdoll joint {bone}")
    skin.setdefault("extras", {}).setdefault("fieldwork", {})["ragdoll"] = ragdoll
    write_glb(staged, doc, tail)
