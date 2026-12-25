"""Blender entry point for the Grenville offline GLB build. See ASSET_IMPORT.md."""

import contextlib
import io
import json
import math
import re
import struct
import sys
from functools import lru_cache
from pathlib import Path

import bpy
import numpy as np
from mathutils import Matrix, Quaternion
from PIL import Image

source, output = [Path(arg).resolve() for arg in sys.argv[sys.argv.index("--") + 1 :]]
files = {}
for filename in source.rglob("*"):
    if filename.suffix.lower() in {".obj", ".fbx", ".png"}:
        files.setdefault(filename.name, []).append(filename)


def path(name):
    matches = files.get(name, [])
    if len(matches) != 1:
        raise ValueError(f"Expected one {name}, found {matches}")
    return str(matches[0])


def load(name, animated=False):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    # Some source materials have empty FBX texture paths. The catalog below
    # resolves those atlases explicitly. Keep all other diagnostics visible.
    log = io.StringIO()
    try:
        with contextlib.redirect_stdout(log):
            result = bpy.ops.import_scene.fbx(
                filepath=path(name + ".fbx"), use_anim=animated, use_image_search=False
            )
        if "FINISHED" not in result:
            raise ValueError(f"Could not load {name}")
    finally:
        for line in log.getvalue().splitlines():
            if line.startswith("Error, could not find any file path in  FBXElem(id=b'Texture'"):
                print(f"{name}: empty texture reference, using the Grenville atlas table")
            elif not line.startswith("FBX version:"):
                print(line)
    bpy.context.view_layer.update()
    return [ob for ob in bpy.context.scene.objects if ob.type == "MESH"]


class Glb:
    def __init__(self):
        self.data = bytearray()
        self.doc = {
            "asset": {"version": "2.0"},
            "scene": 0,
            "scenes": [{"nodes": []}],
            "nodes": [],
            "meshes": [],
            "accessors": [],
            "bufferViews": [],
            "materials": [],
            "textures": [],
            "images": [],
        }
        self.materials = {}

    def view(self, data):
        table = self.doc["bufferViews"]
        table.append({"buffer": 0, "byteOffset": len(self.data), "byteLength": len(data)})
        self.data.extend(data)
        self.data.extend(bytes(-len(self.data) % 4))
        return len(table) - 1

    def acc(self, values, kind, component=5126):
        dtype = {5126: "<f4", 5125: "<u4", 5123: "<u2"}[component]
        values = np.ascontiguousarray(values, dtype=dtype)
        if not len(values) or not np.isfinite(values).all():
            raise ValueError(f"Invalid {kind} array")
        entry = {
            "bufferView": self.view(values.tobytes()),
            "componentType": component,
            "count": len(values),
            "type": kind,
        }
        if kind in ("VEC3", "SCALAR"):
            entry.update(
                min=np.atleast_1d(values.min(axis=0)).tolist(),
                max=np.atleast_1d(values.max(axis=0)).tolist(),
            )
        self.doc["accessors"].append(entry)
        return len(self.doc["accessors"]) - 1

    def material(self, name):
        if name not in self.materials:
            i = len(self.doc["images"])
            self.doc["images"].append({"bufferView": self.view(palette(name)), "mimeType": "image/png"})
            self.doc["textures"].append({"source": i})
            self.materials[name] = len(self.doc["materials"])
            self.doc["materials"].append(
                {
                    "pbrMetallicRoughness": {
                        "baseColorTexture": {"index": i},
                        "metallicFactor": 0.03,
                        "roughnessFactor": 0.73,
                    }
                }
            )
        return self.materials[name]

    def save(self, name):
        self.doc["buffers"] = [{"byteLength": len(self.data)}]
        doc = json.dumps(self.doc, separators=(",", ":"), allow_nan=False).encode()
        doc += b" " * (-len(doc) % 4)
        with (output / name).open("wb") as file:
            file.write(struct.pack("<III", 0x46546C67, 2, 28 + len(doc) + len(self.data)))
            file.write(struct.pack("<I4s", len(doc), b"JSON") + doc)
            file.write(struct.pack("<I4s", len(self.data), b"BIN\0") + self.data)
        print(
            f"Converted {name}: {len(self.doc['meshes'])} meshes, {len(self.doc.get('animations', []))} clips",
            flush=True,
        )


@lru_cache(None)
def palette(name):
    out = io.BytesIO()
    with Image.open(path(name + ".png")) as im:
        rgb = im.convert("RGB")
        rgb.thumbnail((512, 512))
        rgb.save(out, format="PNG")
    return out.getvalue()


def primitive(glb, triangles, material, skin=None):
    # Split vertices at UV and hard normal seams. Retain source vertex IDs
    # until after splitting so weights cannot bleed across a seam.
    a = np.array(triangles)
    normals = np.cross(a[:, 1, :3] - a[:, 0, :3], a[:, 2, :3] - a[:, 0, :3])
    lengths = np.linalg.norm(normals, axis=1)
    ok = lengths > 1e-12
    a = a[ok].reshape((-1, a.shape[2]))
    normals = np.repeat(normals[ok] / lengths[ok, None], 3, axis=0)
    data, ind = np.unique(np.round(np.column_stack((a, normals)), 6), axis=0, return_inverse=True)
    attrs = {
        "POSITION": glb.acc(data[:, :3], "VEC3"),
        "TEXCOORD_0": glb.acc(data[:, 3:5], "VEC2"),
        "NORMAL": glb.acc(data[:, -3:], "VEC3"),
    }
    if skin is not None:
        ids = data[:, 5].astype(int)
        joints, weights = skin
        attrs.update(JOINTS_0=glb.acc(joints[ids], "VEC4", 5123), WEIGHTS_0=glb.acc(weights[ids], "VEC4"))
    return {"attributes": attrs, "indices": glb.acc(ind.reshape(-1), "SCALAR", 5125), "material": material}


def mesh(o, skinned=False):
    m = o.data
    m.calc_loop_triangles()
    pts = [o.matrix_world @ x.co for x in m.vertices]
    uv = m.uv_layers[0].data if m.uv_layers else None
    return np.array(
        [
            [
                (*pts[j], uv[k].uv.x if uv else 0, 1 - uv[k].uv.y if uv else 0, *([j] if skinned else []))
                for j, k in zip(f.vertices, f.loops)
            ]
            for f in m.loop_triangles
        ]
    )


# Stable part numbers are referenced by the inventory and lodge renderer.
guns = [
    "M1911",
    "SM_Wep_Pistol_02",
    "SM_Wep_Revolver_Snub_01",
    "Uzi",
    "AK74",
    "M4_8",
    "M249",
    "M107",
    "SM_Wep_Rifle_01",
    "Bennelli_M4",
    "SM_Wep_Shotgun_UnderOver_01",
    "SM_Wep_Shotgun_Semi_01",
    "SM_Wep_Hunting_Hatchet_02",
]
extras = ["SM_Gen_Env_Tree_Pine_0" + str(i) for i in range(1, 4)] + [
    "SM_Gen_Env_Rock_01",
    "SM_Gen_Prop_Chair_01",
    "SM_Gen_Prop_Table_01",
    "SM_Gen_Prop_Barrel_Wood_01",
    "SM_Gen_Prop_Crate_03",
    "SM_Veh_QuadBike_01",
    "SM_Gen_Prop_Shelf_01",
    "SM_Prop_Couch_01",
    "SM_Prop_Canoe_01",
    "SM_Prop_Kitchen_Stove_Oven_01",
    "SM_Prop_Kitchen_Sink_01",
    "SM_Gen_Env_Fern_01",
    "SM_Prop_Wood_Pile_01",
    "SM_Env_MountainRange_01",
    "SM_Prop_Lantern_01",
    "SM_Icon_Food_Apple_01",
    "SM_Icon_Grenade_Frag_01",
    "SM_Icon_Grenade_Smoke_01",
]


# The original M1911 is ASCII FBX. This small reader is specific to that
# model's rigid X rotations and per-corner UVs. Blender handles binary FBX.
def pistol():
    t = Path(path("M1911.fbx")).read_text()
    for geom in t.split("\n\tGeometry: ")[1:]:
        key = geom.split(",")[0]
        model = re.search('C: "OO",' + key + ",(\\d+)", t)[1]
        value = t.split("Model: " + model + ",")[1].split("\n\t}")[0]

        def prop(n, value=value):
            line = re.search('P: "Lcl ' + n + '".*', value)
            return [float(x) for x in line[0].split(",")[-3:]] if line else [0] * 3

        def array(n, d, geom=geom):
            return np.fromstring(
                re.search(r"\s" + n + r": \*\d+\s*\{\s*a:([^}]+)", geom)[1].replace("\n", ""),
                sep=",",
                dtype=d,
            )

        p = array("Vertices", float).reshape(-1, 3)
        f = array("PolygonVertexIndex", int)
        u = array("UV", float).reshape(-1, 2)
        ind = array("UVIndex", int)
        a = prop("Rotation")[0] * math.pi / 180
        p = p @ np.array([[1, 0, 0], [0, math.cos(a), math.sin(a)], [0, -math.sin(a), math.cos(a)]]) + prop(
            "Translation"
        )
        p = p[:, [0, 2, 1]]
        p[:, 1] *= -1
        tri = []
        poly = []
        for i, k in enumerate(f):
            poly.append((*p[k if k >= 0 else -k - 1], u[ind[i], 0], 1 - u[ind[i], 1]))
            if k < 0:
                for j in range(2, len(poly)):
                    tri.append([poly[0], poly[j - 1], poly[j]])
                poly = []
        yield value.split("::")[1].split('"')[0], np.array(tri)


def frame(data, idx):
    p = data[:, :, :3]
    lo = p.min(axis=(0, 1))
    hi = p.max(axis=(0, 1))
    p -= (lo + hi) / 2
    if idx < 13:
        p /= np.max(hi - lo)
        if idx in [1, 2, 8, 10, 11, 12]:
            p[:, :, :2] *= -1
        p[:, :, 1] += 0.5
        p[:, :, 2] -= (hi[2] - lo[2]) * 0.5 / np.max(hi - lo)

    else:
        p /= hi - lo
    data[:, :, [1, 2]] = data[:, :, [2, 1]]
    data[:, :, 2] *= -1


def atlas(name):
    if name in guns and not name.startswith("SM"):
        return "Textures_Guns"
    if "SM_Wep" in name or "Kitchen" in name:
        return "PolygonShops_Texture_01_A"
    if "Gen_" in name:
        return "Generic_01_A"
    if "Quad" in name:
        return "PolygonQuadBike_01"
    if "Couch" in name:
        return "PolygonCity_01_A"
    if "Lantern" in name:
        return "PolygonVikingRealm_01_A"
    if "Icon" in name:
        return "PolygonIcons_01_A"
    return "PolygonNatureBiomesS2_Alpine_Texture_01"


def static_parts():
    glb = Glb()
    g = glb.doc

    def write(idx, tri, mat):
        geom = primitive(glb, tri, glb.material(mat))
        g["scenes"][0]["nodes"].append(len(g["nodes"]))
        g["nodes"].append({"name": "part" + str(idx), "mesh": len(g["meshes"])})
        g["meshes"].append({"primitives": [geom]})

    gen = "Generic_01_A"
    for i, n in enumerate(guns + extras):
        parts = list(pistol()) if not i else [(o.name, mesh(o)) for o in load(n) if "Cargo" not in o.name]
        parts = [(name, m) for name, m in parts if len(m)]
        a = np.concatenate([m for name, m in parts])
        frame(a, i)
        mat = atlas(n)
        if i >= 13:
            write(i + 1, a, mat)
            continue
        groups = [[], [], []]
        k = 0
        for name, m in parts:
            ii = (
                1
                if "Mag" in name
                else 2
                if any(s in name for s in ["Slide", "Bolt", "Pump", "Cylinder", "Barrels"])
                else 0
            )
            groups[ii].append(a[k : k + len(m)])
            k += len(m)
        for j, group in enumerate(groups):
            if group:
                write(i + 1 + (0, 50, 66)[j], np.concatenate(group), mat)
    a = mesh(load("SM_Gen_Prop_Bottle_04")[0])
    frame(a, 14)
    write(49, a, gen)
    for j, n in enumerate(["BeveledArmor", "OpenFanDuct", "ThreeBladeRotor", "FacetedCore"]):
        vertices = []
        a = []
        for line in Path(path(n + ".obj")).read_text().splitlines():
            row = line.split()
            if not row:
                continue
            if row[0] == "v":
                vertices.append([*map(float, row[1:4]), 0.5, 0.5])
            if row[0] == "f":
                idx = [int(k.split("/")[0]) - 1 for k in row[1:]]
                for k in range(2, len(idx)):
                    a.append([vertices[i] for i in (idx[0], idx[k - 1], idx[k])])
        write(80 + j, a, gen)
        mat = {
            "pbrMetallicRoughness": {
                "baseColorFactor": [
                    [0.7, 0.75, 0.78, 1],
                    [0.08, 0.09, 0.12, 1],
                    [0.64, 0.23, 0.08, 1],
                    [0.97, 0.42, 0.04, 1],
                ][j],
                "roughnessFactor": 0.59,
                "metallicFactor": 0.22,
            }
        }
        g["meshes"][-1]["primitives"][0]["material"] = len(g["materials"])
        g["materials"].append(mat)
    expected = {*range(1, 35), 49, 51, 52, *range(54, 60), *range(67, 79), *range(80, 84)}
    if {node["name"] for node in g["nodes"]} != {f"part{i}" for i in expected}:
        raise ValueError("Missing or unexpected rigid parts, check the weapon groups")
    glb.save("grenville.glb")


# Synty uses Z-up and faces -Y in Blender. Use metre offsets in one
# right-handed, Y-up, -Z forward rest frame, with identity rest rotations.
AXES = Matrix(((-1, 0, 0), (0, 0, 1), (0, 1, 0)))
BASIS = AXES.to_quaternion()
AVATARS = [
    ("SM_Gen_Chr_Peasent_Female_01", "F"),
    ("SM_Gen_Chr_Street_Female_01", "F"),
    ("SM_Gen_Chr_Street_Male_01", "M"),
    ("SM_Gen_Chr_Prisoner_Male_01", "M"),
    ("SM_Gen_Chr_Jumpsuit_Male_01", "M"),
    ("SM_Chr_Attendant_Female_01", "F"),
    ("SM_Chr_Clerk_Male_01", "M"),
    ("SM_Chr_Musician_Female_01", "F"),
    ("SM_Chr_Santa_01", "M"),
    ("SM_Chr_Shopper_Male_01", "M"),
    ("SM_Gen_Chr_Robot_01", "M"),
]

# Synty joint -> Kevin Iglesias joint. The second through fifth fingers
# share a single articulated strip on the low-poly models.
MAPPING = {"Hips": "hips", "Spine_01": "spine", "Spine_02": "chest", "Neck": "neck", "Head": "head"}
for side in "RL":
    limbs = {
        "Clavicle": "shoulder",
        "Shoulder": "upperArm",
        "Elbow": "forearm",
        "Hand": "hand",
        "UpperLeg": "thigh",
        "LowerLeg": "shin",
        "Ankle": "foot",
        "Ball": "toe",
    }
    for finger, src in [("Thumb", "thumb"), ("IndexFinger", "indexFinger"), ("Finger", "middleFinger")]:
        for i in range(1, 4):
            limbs[f"{finger}_0{i}"] = f"{src}0{i}"
    for dest, src in limbs.items():
        MAPPING[dest + "_" + side] = src + "." + side

CLIPS = {
    "Idle": "Idle01",
    "Walk": "Walk01_Forward",
    "Back": "Walk01_Backward",
    "Left": "Walk01_Left",
    "Right": "Walk01_Right",
    "Run": "Run01_Forward",
    "RunBack": "Run01_Backward",
    "RunLeft": "Run01_Left",
    "RunRight": "Run01_Right",
    "Jump": "Jump01 - Begin",
    "Fall": "Fall01",
    "Land": "Jump01 - Land",
    "Down": "Death01",
    "Hit": "Damage01",
    "Punch": "Attack1H01_R",
    "Swing": "Attack2H01",
    "Throw": "ThrowBall01_R",
    "Fist": "HandsClosed01",
    "Grip": "ObjectGripHands01",
    "AxeGrip": "WeaponHold2H01",
    "AutoGrip": "WeaponHold_AssaultRifle01",
    "LongGrip": "WeaponHold_Rifle01",
}
for suit, source_name in [("Pistol", "Gun"), ("Auto", "AssaultRifle"), ("Long", "Rifle")]:
    for action, file_action in [("Aim", "Aim01"), ("Shoot", "Aim01_Shoot01"), ("Reload", "Reload01")]:
        CLIPS[suit + action] = source_name + "_" + file_action


def canonical(bone):
    name = bone.name
    if name.startswith(("Thumb", "IndexFinger", "Finger")) and not name.endswith(("_R", "_L")):
        # Polygon Shops uses Blender duplicate suffixes for the right hand.
        name = name.removesuffix(".001") + ("_R" if name.endswith(".001") else "_L")
    return name


def skeleton(arm):
    bones = list(arm.data.bones)
    names = [canonical(b) for b in bones]
    if len(names) != len(set(names)) or not set(MAPPING).issubset(names):
        raise ValueError(f"Unrecognised target rig: {names}")
    points = {name: AXES @ (arm.matrix_world @ b.head_local) for name, b in zip(names, bones)}
    parents = {name: canonical(b.parent) if b.parent else None for name, b in zip(names, bones)}
    return points, parents


def influences(obj, names):
    rig = obj.find_armature()
    ids = np.zeros((len(obj.data.vertices), 4), dtype=np.uint16)
    weights = np.zeros(ids.shape, dtype=np.float32)
    for v in obj.data.vertices:
        groups = []
        for link in v.groups:
            if link.weight <= 0:
                continue
            bone = rig.data.bones.get(obj.vertex_groups[link.group].name)
            if bone:
                groups.append((link.weight, names.index(canonical(bone))))
        if not groups:
            raise ValueError(f"{obj.name} vertex {v.index} has no skin weights")
        for lane, (weight, index) in enumerate(sorted(groups, reverse=True)[:4]):
            ids[v.index, lane] = index
            weights[v.index, lane] = weight
    return ids, weights / weights.sum(axis=1, keepdims=True)


def sample_clip(gender, clip, filename, points, parents):
    prefix = "Human" if clip in ("Fist", "Grip") else "Human" + gender
    load(prefix + "@" + filename, animated=True)
    scene = bpy.context.scene
    (arm,) = [ob for ob in scene.objects if ob.type == "ARMATURE"]
    action = arm.animation_data.action
    start, end = action.frame_range
    duration = (end - start) * scene.render.fps_base / scene.render.fps
    if not 0 < duration < 30:
        raise ValueError(f"Unexpected duration of {action.name}: {duration}")
    count = max(2, round(duration * 30) + 1)
    times = np.linspace(0, duration, count)
    # These FBXs contain an animated 100x root and different bone rolls.
    # Transfer world rotation deltas, not raw channel values. Never copy scale.
    bones = {name: arm.pose.bones["B-" + src] for name, src in MAPPING.items()}
    inverse = {name: bone.bone.matrix_local.to_quaternion().inverted() for name, bone in bones.items()}
    tracks = {name: [] for name in bones}
    hips = []
    for frame in np.linspace(start, end, count):
        scene.frame_set(int(frame), subframe=float(frame % 1))
        world = {}
        positions = {}
        for name, parent in parents.items():
            base = world.get(parent, Quaternion())
            world[name] = base
            positions[name] = (
                points[name] if not parent else positions[parent] + base @ (points[name] - points[parent])
            )
            if name not in bones:
                continue
            orientation = (arm.matrix_world @ bones[name].matrix).to_quaternion()
            rotation = (BASIS @ orientation @ inverse[name] @ BASIS.inverted()).normalized()
            world[name] = rotation
            local = (base.inverted() @ rotation).normalized()
            samples = tracks[name]
            value = np.array([local.x, local.y, local.z, local.w])
            if samples and samples[-1] @ value < 0:
                value = -value
            samples.append(value)
        # Keep simulation-owned travel out of the palette. Preserve hip
        # compression and compensate for the target's shorter legs at stance.
        hip = points["Hips"].copy()
        if clip == "Down":
            hip.y = max(0.115, (arm.matrix_world @ bones["Hips"].head).z * 0.01)
        elif clip not in ("Jump", "Fall"):
            floor = min(
                positions[b].y - points[b].y
                for b in ("Ankle_L", "Ankle_R", "Ball_L", "Ball_R", "Toes_L", "Toes_R")
            )
            hip.y -= floor
        hips.append(tuple(hip))
    return times, tracks, hips


def export_character(index, actor, points, parents, clips):
    name, triangles, texture, skin = actor
    glb = Glb()
    doc = glb.doc
    names = list(points)
    doc["meshes"].append({"primitives": [primitive(glb, triangles, glb.material(texture), skin)]})
    inverse = []
    for bone, p in points.items():
        parent = parents[bone]
        offset = p - points[parent] if parent else p
        node = {"name": bone, "translation": list(offset)}
        children = [i for i, child in enumerate(names) if parents[child] == bone]
        if children:
            node["children"] = children
        doc["nodes"].append(node)
        inverse.append(np.array(Matrix.Translation(-p)).T.reshape(16))
    doc["nodes"].append({"name": name, "mesh": 0, "skin": 0})
    doc["scenes"][0]["nodes"] = [names.index("Root"), len(names)]
    doc["skins"] = [
        {
            "joints": list(range(len(names))),
            "skeleton": names.index("Root"),
            "inverseBindMatrices": glb.acc(inverse, "MAT4"),
        }
    ]
    doc["animations"] = []
    for clip, (seconds, tracks, hips) in clips.items():
        anim = {"name": clip, "channels": [], "samplers": []}
        doc["animations"].append(anim)
        clock = glb.acc(seconds, "SCALAR")

        def channel(joint, kind, values, clock=clock, anim=anim):
            sampler = {
                "input": clock,
                "output": glb.acc(values, "VEC3" if kind == "translation" else "VEC4"),
                "interpolation": "LINEAR",
            }
            anim["channels"].append(
                {"sampler": len(anim["samplers"]), "target": {"node": names.index(joint), "path": kind}}
            )
            anim["samplers"].append(sampler)

        channel("Hips", "translation", hips)
        for joint, values in tracks.items():
            channel(joint, "rotation", values)
    glb.save(f"actor{index:02}.glb")


# Accessories are separate, head-local FBXs sharing the body atlas. Merge
# before vertex splitting and give them one full influence on the Head joint.
def attach_head(actor, accessory, points):
    name, body, texture, (joints, weights) = actor
    (piece,) = load(accessory)
    tri = mesh(piece, skinned=True)
    tri[:, :, :3] = tri[:, :, :3] @ np.array(AXES).T + np.array(points["Head"])
    tri[:, :, 5] += len(joints)
    ids = np.zeros((len(piece.data.vertices), 4), dtype=joints.dtype)
    ids[:, 0] = list(points).index("Head")
    influence = np.zeros(ids.shape, dtype=weights.dtype)
    influence[:, 0] = 1
    skin = np.concatenate((joints, ids)), np.concatenate((weights, influence))
    return name, np.concatenate((body, tri)), texture, skin


def characters():
    actors = {}
    for filename, texture in [
        ("Generic_Characters", "Generic_01_A"),
        ("Characters", "PolygonShops_Texture_01_A"),
    ]:
        objects = {o.name: o for o in load(filename)}
        for index, (name, _) in enumerate(AVATARS):
            if name not in objects:
                continue
            ob = objects[name]
            points, parents = skeleton(ob.find_armature())
            if not actors:
                reference, tree = points, parents
            if tree != parents or any((p - reference[n]).length > 0.001 for n, p in points.items()):
                raise ValueError(f"{name}: requires a different bind profile")
            tri = mesh(ob, skinned=True)
            tri[:, :, :3] = tri[:, :, :3] @ np.array(AXES).T
            actors[index] = (name, tri, texture, influences(ob, list(reference)))
    for index, attachment in enumerate(["Hair_05", "Beanie_01", "Hair_09", "Hair_10", "Hat_01"]):
        actors[index] = attach_head(actors[index], "SM_Gen_Chr_Attach_" + attachment, reference)
    for index, hair in [(5, "Styled"), (6, "Short"), (7, "Styled"), (9, "Short"), (9, "Beard")]:
        actors[index] = attach_head(actors[index], "SM_Chr_Hair_" + hair + "_01", reference)
    for gender in "FM":
        clips = {
            name: sample_clip(gender, name, filename, reference, tree) for name, filename in CLIPS.items()
        }
        for i, (_, sex) in enumerate(AVATARS):
            if gender == sex:
                export_character(i, actors[i], reference, tree, clips)


static_parts()
characters()
