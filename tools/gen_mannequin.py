#!/usr/bin/env python3
"""Writes the Demo's placeholder character: a blocky dummy rigged to the Unreal mannequin's bone names and
hierarchy (engine/anim/Mannequin.hpp), with a few clips made here. No dependencies.

    python3 tools/gen_mannequin.py   -> projects/Demo/assets/models/Dummy.glb      (mesh + skeleton + Idle, Walk, Wave)
                                        projects/Demo/assets/models/DummyMoves.glb (an animation pack: a taller skeleton
                                                                                    + Jump, no mesh: retargeting by name)

glTF conventions: Y up, meters, facing +Z (its left side is +X). Bones rest unrotated (only offsets), an A-pose.
RigTools will replace this with a real mesh and auto-rigging; the names are what keep clips compatible.
"""
import json
import math
import struct
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "projects/Demo/assets/models"

# ---- the skeleton: (name, parent, model-space position) --------------------------------------------------
def arm(side, s):  # s: +1 left (+X), -1 right
    x = lambda v: v * s
    down = math.radians(50)  # A-pose: arms 50 degrees below horizontal
    d = (math.cos(down) * s, -math.sin(down), 0.0)
    def along(p, t): return (p[0] + d[0] * t, p[1] + d[1] * t, p[2] + d[2] * t)
    up = (x(0.18), 1.42, 0.0)
    lo = along(up, 0.28)
    hand = along(lo, 0.26)
    b = [(f"clavicle_{side}", "spine_05", (x(0.03), 1.42, 0.02)), (f"upperarm_{side}", f"clavicle_{side}", up),
         (f"lowerarm_{side}", f"upperarm_{side}", lo), (f"hand_{side}", f"lowerarm_{side}", hand)]
    for i, (finger, z) in enumerate([("index", 0.03), ("middle", 0.01), ("pinky", -0.03), ("ring", -0.01)]):
        meta = along(hand, 0.03)
        meta = (meta[0], meta[1], meta[2] + z)
        b.append((f"{finger}_metacarpal_{side}", f"hand_{side}", meta))
        prev, name = meta, f"{finger}_metacarpal_{side}"
        for k in range(1, 4):
            p = along(prev, 0.035 if k > 1 else 0.06)
            b.append((f"{finger}_0{k}_{side}", name, p))
            prev, name = p, f"{finger}_0{k}_{side}"
    prev, name = (hand[0], hand[1], hand[2] + 0.04), f"hand_{side}"
    for k in range(1, 4):
        p = along(prev, 0.03) if k > 1 else prev
        b.append((f"thumb_0{k}_{side}", name, p))
        prev, name = p, f"thumb_0{k}_{side}"
    for k, t in ((1, 0.33), (2, 0.66)):
        b.append((f"lowerarm_twist_0{k}_{side}", f"lowerarm_{side}", along(lo, 0.26 * t)))
    for k, t in ((1, 0.33), (2, 0.66)):
        b.append((f"upperarm_twist_0{k}_{side}", f"upperarm_{side}", along(up, 0.28 * t)))
    return b


def leg(side, s):
    x = 0.1 * s
    thigh, calf, foot, ball = (x, 0.92, 0.0), (x, 0.5, 0.0), (x, 0.09, 0.0), (x, 0.02, 0.13)
    lerp = lambda a, b, t: tuple(a[i] + (b[i] - a[i]) * t for i in range(3))
    return [(f"thigh_{side}", "pelvis", thigh), (f"calf_{side}", f"thigh_{side}", calf), (f"foot_{side}", f"calf_{side}", foot),
            (f"ball_{side}", f"foot_{side}", ball),
            (f"calf_twist_01_{side}", f"calf_{side}", lerp(calf, foot, 0.33)), (f"calf_twist_02_{side}", f"calf_{side}", lerp(calf, foot, 0.66)),
            (f"thigh_twist_01_{side}", f"thigh_{side}", lerp(thigh, calf, 0.33)), (f"thigh_twist_02_{side}", f"thigh_{side}", lerp(thigh, calf, 0.66))]


def skeleton(height=1.0):
    bones = [("root", None, (0, 0, 0)), ("pelvis", "root", (0, 0.95, 0))]
    for i, y in enumerate((1.0, 1.08, 1.16, 1.24, 1.32), 1):
        bones.append((f"spine_0{i}", "pelvis" if i == 1 else f"spine_0{i - 1}", (0, y, 0)))
    bones += [("neck_01", "spine_05", (0, 1.45, 0)), ("neck_02", "neck_01", (0, 1.5, 0)), ("head", "neck_02", (0, 1.56, 0.01))]
    bones += arm("l", 1) + arm("r", -1) + leg("l", 1) + leg("r", -1)
    pos = {n: p for n, _, p in bones}
    bones += [("ik_foot_root", "root", (0, 0, 0)), ("ik_foot_l", "ik_foot_root", pos["foot_l"]), ("ik_foot_r", "ik_foot_root", pos["foot_r"]),
              ("ik_hand_root", "root", (0, 0, 0)), ("ik_hand_gun", "ik_hand_root", pos["hand_r"]),
              ("ik_hand_l", "ik_hand_gun", pos["hand_l"]), ("ik_hand_r", "ik_hand_gun", pos["hand_r"]),
              ("interaction", "root", (0, 0, 0)), ("center_of_mass", "root", (0, 0.95, 0))]
    return [(n, p, tuple(c * height for c in xyz)) for n, p, xyz in bones]


# ---- the mesh: a box per body part ----------------------------------------------------------------------
PARTS = [  # bone, from -> to (bone names or a point), half-thickness (x, z), blend: how much the near end follows the parent
    ("pelvis", "pelvis", (0, 1.0, 0), (0.15, 0.1), 0.0),
    ("spine_02", "spine_01", "spine_04", (0.15, 0.09), 0.4),
    ("spine_05", "spine_04", "neck_01", (0.18, 0.11), 0.4),
    ("neck_01", "neck_01", "head", (0.05, 0.05), 0.4),
    ("head", "head", (0, 1.78, 0.01), (0.1, 0.11), 0.0),
]
for s in "lr":
    PARTS += [(f"upperarm_{s}", f"upperarm_{s}", f"lowerarm_{s}", (0.05, 0.05), 0.3),
              (f"lowerarm_{s}", f"lowerarm_{s}", f"hand_{s}", (0.04, 0.04), 0.4),
              (f"hand_{s}", f"hand_{s}", f"middle_03_{s}", (0.045, 0.02), 0.3),
              (f"thigh_{s}", f"thigh_{s}", f"calf_{s}", (0.075, 0.075), 0.3),
              (f"calf_{s}", f"calf_{s}", f"foot_{s}", (0.055, 0.055), 0.4),
              (f"foot_{s}", f"foot_{s}", f"ball_{s}", (0.05, 0.04), 0.3),
              (f"ball_{s}", f"ball_{s}", "toe", (0.05, 0.025), 0.3)]


def norm(v):
    l = math.sqrt(sum(c * c for c in v)) or 1
    return tuple(c / l for c in v)


def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def build_mesh(bones):
    index = {n: i for i, (n, _, _) in enumerate(bones)}
    parent = {n: p for n, p, _ in bones}
    pos = {n: p for n, _, p in bones}
    P, N, J, W, I = [], [], [], [], []
    for bone, a, b, (hx, hz), blend in PARTS:
        pa = pos[a]
        pb = (pos[bone][0], pos[bone][1], pos[bone][2] + 0.09) if b == "toe" else (pos[b] if isinstance(b, str) else b)
        axis = norm(tuple(pb[i] - pa[i] for i in range(3)))
        side = norm(cross((0, 0, 1), axis)) if abs(axis[2]) < 0.9 else (1, 0, 0)
        front = norm(cross(axis, side))
        me, up = index[bone], index.get(parent[bone], index[bone])
        def corner(end, sx, sz):
            base = pa if end == 0 else pb
            return tuple(base[i] + side[i] * hx * sx + front[i] * hz * sz for i in range(3))
        # 6 faces, 4 verts each (flat normals)
        faces = [((0, 1, 1), (0, 1, -1), (1, 1, -1), (1, 1, 1), side), ((0, -1, -1), (0, -1, 1), (1, -1, 1), (1, -1, -1), tuple(-c for c in side)),
                 ((0, 1, 1), (1, 1, 1), (1, -1, 1), (0, -1, 1), front), ((0, -1, -1), (1, -1, -1), (1, 1, -1), (0, 1, -1), tuple(-c for c in front)),
                 ((1, 1, 1), (1, 1, -1), (1, -1, -1), (1, -1, 1), axis), ((0, -1, 1), (0, -1, -1), (0, 1, -1), (0, 1, 1), tuple(-c for c in axis))]
        for *quad, n in faces:
            base = len(P)
            for end, sx, sz in quad:
                P.append(corner(end, sx, sz))
                N.append(n)
                if end == 0 and blend > 0:
                    J.append((me, up, 0, 0)), W.append((1 - blend, blend, 0, 0))
                else:
                    J.append((me, 0, 0, 0)), W.append((1, 0, 0, 0))
            a0, a1 = (base, base + 1, base + 2), (base, base + 2, base + 3)
            # wind counter-clockwise seen from outside
            v0, v1, v2 = P[base], P[base + 1], P[base + 2]
            if sum(c * m for c, m in zip(cross(tuple(v1[i] - v0[i] for i in range(3)), tuple(v2[i] - v0[i] for i in range(3))), n)) < 0:
                a0, a1 = (base, base + 2, base + 1), (base, base + 3, base + 2)
            I += [*a0, *a1]
    return P, N, J, W, I


# ---- clips -------------------------------------------------------------------------------------------------
def quat_axis(axis, deg):
    h = math.radians(deg) / 2
    s = math.sin(h)
    a = norm(axis)
    return (a[0] * s, a[1] * s, a[2] * s, math.cos(h))


def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def clip(name, length, fps, rotations, translations=None):
    """rotations: bone -> f(t) giving a list of (axis, degrees) applied in order. translations: bone -> f(t) -> xyz offset."""
    times = [i / fps for i in range(int(length * fps) + 1)]
    ch = []
    for bone, f in rotations.items():
        vals = []
        for t in times:
            q = (0, 0, 0, 1)
            for axis, deg in f(t):
                q = qmul(quat_axis(axis, deg), q)
            vals.append(q)
        ch.append((bone, "rotation", times, vals))
    for bone, f in (translations or {}).items():
        ch.append((bone, "translation", times, [f(t) for t in times]))
    return name, ch


def clips(bones):
    pos = {n: p for n, _, p in bones}
    rest = lambda b: tuple(pos[b][i] - pos[dict((n, p) for n, p, _ in bones)[b]][i] for i in range(3))
    X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)
    tau = 2 * math.pi
    walk = lambda t, ph=0: math.sin(tau * (t + ph))
    idle = clip("Idle", 2.0, 15, {
        "spine_01": lambda t: [(X, 2 * math.sin(tau * t / 2))],
        "spine_03": lambda t: [(X, 1.5 * math.sin(tau * t / 2 + 0.5))],
        "head": lambda t: [(Y, 8 * math.sin(tau * t / 2)), (X, 3 * math.sin(tau * t))],
        "upperarm_l": lambda t: [(Z, 3 * math.sin(tau * t / 2))],
        "upperarm_r": lambda t: [(Z, -3 * math.sin(tau * t / 2))],
    })
    w = {
        "thigh_l": lambda t: [(X, -28 * walk(t))], "thigh_r": lambda t: [(X, 28 * walk(t))],
        "calf_l": lambda t: [(X, 35 * max(0.0, walk(t, 0.15)))], "calf_r": lambda t: [(X, 35 * max(0.0, -walk(t, 0.15)))],
        "foot_l": lambda t: [(X, 10 * walk(t, 0.25))], "foot_r": lambda t: [(X, -10 * walk(t, 0.25))],
        "upperarm_l": lambda t: [(X, 22 * walk(t))], "upperarm_r": lambda t: [(X, -22 * walk(t))],
        "lowerarm_l": lambda t: [(X, -12 - 8 * walk(t))], "lowerarm_r": lambda t: [(X, -12 + 8 * walk(t))],
        "spine_02": lambda t: [(Y, 6 * walk(t))], "spine_05": lambda t: [(Y, -8 * walk(t))],
    }
    walk_clip = clip("Walk", 1.0, 24, w, {"pelvis": lambda t: (rest("pelvis")[0], rest("pelvis")[1] - 0.03 * abs(math.cos(tau * t)), rest("pelvis")[2])})
    wave = clip("Wave", 1.5, 24, {
        "upperarm_r": lambda t: [(Z, 125 * min(1.0, t * 4) * (1 if t < 1.25 else max(0.0, (1.5 - t) * 4)))],
        "lowerarm_r": lambda t: [(Z, 30 + 25 * math.sin(tau * t * 2.5)) if 0.25 < t < 1.25 else (Z, 30 * min(1.0, t * 4) * (1 if t < 1.25 else max(0.0, (1.5 - t) * 4)))],
        "head": lambda t: [(Y, -12 * min(1.0, t * 4))],
    })
    return [idle, walk_clip, wave]


def jump_clip(bones):
    pos = {n: p for n, _, p in bones}
    X = (1, 0, 0)
    squat = lambda t: math.sin(math.pi * min(1.0, t / 0.9))
    return [clip("Jump", 0.9, 24, {
        "thigh_l": lambda t: [(X, -40 * squat(t))], "thigh_r": lambda t: [(X, -40 * squat(t))],
        "calf_l": lambda t: [(X, 70 * squat(t))], "calf_r": lambda t: [(X, 70 * squat(t))],
        "upperarm_l": lambda t: [(X, -60 * squat(t))], "upperarm_r": lambda t: [(X, -60 * squat(t))],
    }, {"pelvis": lambda t: (0.0, pos["pelvis"][1] + 0.5 * math.sin(math.pi * min(1.0, t / 0.9)), 0.0)})]


# ---- glTF writer -------------------------------------------------------------------------------------------
class Glb:
    def __init__(self):
        self.bin, self.views, self.accessors = bytearray(), [], []

    def add(self, fmt, rows, type_, ctype, minmax=False, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        start = len(self.bin)
        for r in rows:
            self.bin += struct.pack("<" + fmt, *(r if isinstance(r, (tuple, list)) else (r,)))
        view = {"buffer": 0, "byteOffset": start, "byteLength": len(self.bin) - start}
        if target:
            view["target"] = target
        self.views.append(view)
        acc = {"bufferView": len(self.views) - 1, "componentType": ctype, "count": len(rows), "type": type_}
        if minmax:
            cols = list(zip(*[r if isinstance(r, (tuple, list)) else (r,) for r in rows]))
            acc["min"], acc["max"] = [min(c) for c in cols], [max(c) for c in cols]
        self.accessors.append(acc)
        return len(self.accessors) - 1

    def write(self, path, doc):
        doc["asset"] = {"version": "2.0", "generator": "tools/gen_mannequin.py"}
        doc["buffers"] = [{"byteLength": len(self.bin)}]
        doc["bufferViews"], doc["accessors"] = self.views, self.accessors
        js = json.dumps(doc, separators=(",", ":")).encode()
        js += b" " * (-len(js) % 4)
        while len(self.bin) % 4:
            self.bin.append(0)
        body = struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(self.bin), 0x004E4942) + bytes(self.bin)
        path.write_bytes(struct.pack("<III", 0x46546C67, 2, 12 + len(body)) + body)


def write(path, bones, anims, with_mesh):
    g = Glb()
    index = {n: i for i, (n, _, _) in enumerate(bones)}
    pos = {n: p for n, _, p in bones}
    nodes, roots = [], []
    for i, (n, p, xyz) in enumerate(bones):
        local = [xyz[k] - (pos[p][k] if p else 0) for k in range(3)]
        nodes.append({"name": n, "translation": [round(c, 6) for c in local]})
        if p:
            nodes[index[p]].setdefault("children", []).append(i)
        else:
            roots.append(i)
    ibm = g.add("16f", [(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, -z, 1) for _, _, (x, y, z) in bones], "MAT4", 5126)
    doc = {"scene": 0, "nodes": nodes, "skins": [{"name": "Mannequin", "joints": list(range(len(bones))), "inverseBindMatrices": ibm, "skeleton": roots[0]}]}
    if with_mesh:
        P, N, J, W, I = build_mesh(bones)
        prim = {"attributes": {"POSITION": g.add("3f", P, "VEC3", 5126, True, 34962), "NORMAL": g.add("3f", N, "VEC3", 5126, False, 34962),
                               "JOINTS_0": g.add("4B", J, "VEC4", 5121, False, 34962), "WEIGHTS_0": g.add("4f", W, "VEC4", 5126, False, 34962)},
                "indices": g.add("H", I, "SCALAR", 5123, False, 34963), "material": 0}
        doc["meshes"] = [{"name": "Dummy", "primitives": [prim]}]
        doc["materials"] = [{"name": "Dummy", "pbrMetallicRoughness": {"baseColorFactor": [0.55, 0.57, 0.62, 1], "metallicFactor": 0, "roughnessFactor": 0.6}}]
        nodes.append({"name": "Dummy", "mesh": 0, "skin": 0})
        roots.append(len(nodes) - 1)
    doc["scenes"] = [{"nodes": roots}]
    doc["animations"] = []
    for name, channels in anims:
        samplers, chans = [], []
        for bone, path_, times, vals in channels:
            t = g.add("f", times, "SCALAR", 5126, True)
            v = g.add("4f" if path_ == "rotation" else "3f", vals, "VEC4" if path_ == "rotation" else "VEC3", 5126)
            samplers.append({"input": t, "output": v, "interpolation": "LINEAR"})
            chans.append({"sampler": len(samplers) - 1, "target": {"node": index[bone], "path": path_}})
        doc["animations"].append({"name": name, "samplers": samplers, "channels": chans})
    g.write(path, doc)
    return path.stat().st_size


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    bones = skeleton()
    print("Dummy.glb:", len(bones), "bones,", write(OUT / "Dummy.glb", bones, clips(bones), True), "bytes")
    tall = skeleton(1.2)
    print("DummyMoves.glb:", write(OUT / "DummyMoves.glb", tall, jump_clip(tall), False), "bytes")
