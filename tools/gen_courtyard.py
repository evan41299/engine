#!/usr/bin/env python3
"""python3 tools/gen_courtyard.py projects/Demo/assets/scenes/Courtyard.scene.json
Generates Courtyard.scene.json: a two-storey arcaded atrium (Sponza-style GI test) from cubes.
Units metres, +Y up. Open court x[-6,6] z[-12,12]; covered walkways 3 m deep on all sides;
gallery floor at 4.4 m, roof at 8.4 m. A ramp along the east wall climbs to the gallery."""
import json, math, sys

S = 0.6            # pillar size
GROUND, GALLERY, ROOF = 4.0, 4.4, 8.4
CX, CZ, D = 6.0, 12.0, 3.0      # court half extents, walkway depth
OX, OZ = CX + D, CZ + D         # outer wall inner faces
WALL = 0.6
SAND, LIGHT, DARK = [235, 225, 205, 255], [255, 250, 240, 255], [180, 170, 155, 255]

ents = []
def box(tag, lo, hi, mat="materials/Sandstone.mat.json", tint=SAND, static=True, collide=True, rot=None, center=None, scale=None):
    if center is None:
        center = [(a + b) / 2 for a, b in zip(lo, hi)]
        scale = [b - a for a, b in zip(lo, hi)]
    e = {"Tag": tag,
         "Transform": {"position": [round(v, 4) for v in center], "rotation": rot or [0, 0, 0, 1],
                       "scale": [round(v, 4) for v in scale]},
         "MeshRenderer": {"material": mat, "model": "builtin:cube", "tint": tint, **({"static": True} if static else {})}}
    if collide:
        e["Collider"] = {"halfExtents": [0.5, 0.5, 0.5], "radius": 0.5, "shape": "box", "trigger": False}
        e["RigidBody"] = {"density": 1.0, "friction": 0.6, "lockRotation": False, "restitution": 0.0,
                          "type": "static" if static else "dynamic"}
    ents.append(e)
    return e

# --- shell: floor, outer walls with parapet, gallery and roof slabs (ring of 4, no overlaps)
box("Floor", [-OX - WALL, -0.5, -OZ - WALL], [OX + WALL, 0, OZ + WALL], tint=DARK)
box("Court", [-CX, 0, -CZ], [CX, 0.05, CZ], "materials/Tiles.mat.json", [255, 255, 255, 255])
H = ROOF + 0.8
for s in (-1, 1):
    box("WallEast" if s > 0 else "WallWest", [s * OX if s > 0 else -OX - WALL, 0, -OZ - WALL],
        [OX + WALL if s > 0 else -OX, H, OZ + WALL], tint=LIGHT)
    box("WallNorth" if s < 0 else "WallSouth", [-OX, 0, -OZ - WALL if s < 0 else OZ],
        [OX, H, -OZ if s < 0 else OZ + WALL], tint=LIGHT)

RAMP_X, RAMP_Z0, RAMP_Z1 = 7.5, 1.0, 11.0      # ramp lane x[7.5,9], climbs toward +z
def ring(tag, y0, y1, hole=False, overhang=0.0):
    o = overhang
    box(tag + "W", [-OX, y0, -OZ], [-CX + o, y1, OZ])
    if hole:   # east side split around the ramp opening
        box(tag + "E", [CX - o, y0, -OZ], [RAMP_X, y1, OZ])
        box(tag + "E", [RAMP_X, y0, -OZ], [OX, y1, RAMP_Z0])
        box(tag + "E", [RAMP_X, y0, RAMP_Z1], [OX, y1, OZ])
    else:
        box(tag + "E", [CX - o, y0, -OZ], [OX, y1, OZ])
    box(tag + "N", [-CX + o, y0, -OZ], [CX - o, y1, -CZ + o])
    box(tag + "S", [-CX + o, y0, CZ - o], [CX - o, y1, OZ])
ring("Gallery", GROUND, GALLERY, hole=True)
ring("Roof", ROOF, ROOF + 0.4, overhang=0.6)

# --- arcade: piers every 3 m around the court edge, lintel beams, upper balustrade
def edge_points():
    pts = []
    for z in range(-12, 13, 3): pts += [(-CX, z), (CX, z)]
    for x in range(-3, 4, 3):  pts += [(x, -CZ), (x, CZ)]
    return pts
for (x, z) in edge_points():
    box("Pier", [x - S / 2, 0, z - S / 2], [x + S / 2, GROUND, z + S / 2], tint=LIGHT)
    box("Column", [x - S / 2 + 0.05, GALLERY, z - S / 2 + 0.05], [x + S / 2 - 0.05, ROOF, z + S / 2 - 0.05], tint=LIGHT)

def spans():   # (start, end) segments between piers along each side: (axis-fixed, fixed value, a, b)
    out = []
    for s in (-1, 1):
        for z in range(-12, 12, 3): out.append(("x", s * CX, z + S / 2, z + 3 - S / 2))
        for x in range(-6, 6, 3):   out.append(("z", s * CZ, x + S / 2, x + 3 - S / 2))
    return out
for axis, f, a, b in spans():
    def seg(tag, y0, y1, t, tint=SAND, mat="materials/Sandstone.mat.json"):
        if axis == "x": box(tag, [f - t / 2, y0, a], [f + t / 2, y1, b], mat, tint)
        else:           box(tag, [a, y0, f - t / 2], [b, y1, f + t / 2], mat, tint)
    seg("Lintel", GROUND - 0.7, GROUND, S)               # ground arch head: 3.3 m clear openings
    seg("Lintel", ROOF - 0.6, ROOF, S - 0.1)             # upper arch head
    seg("Balustrade", GALLERY, GALLERY + 0.95, 0.25, DARK)

# --- ramp to the gallery, with a rail on the gallery side of the opening
rise, run = GALLERY, RAMP_Z1 - RAMP_Z0
th = math.atan2(rise, run); L = math.hypot(rise, run) + 0.4; T = 0.3
q = [math.sin(-th / 2), 0, 0, math.cos(-th / 2)]
cz, cy = (RAMP_Z0 + RAMP_Z1) / 2, rise / 2
box("Ramp", None, None, tint=DARK, rot=[round(v, 6) for v in q],
    center=[(RAMP_X + OX) / 2, cy - T / 2 * math.cos(th), cz + T / 2 * math.sin(th)], scale=[OX - RAMP_X, T, L])
box("RampRail", [RAMP_X - 0.2, GALLERY, RAMP_Z0], [RAMP_X, GALLERY + 0.95, RAMP_Z1], tint=DARK)
# walls off the space under the ramp, with a doorway into it (a dark pocket: only bounce light gets in)
box("RampWall", [RAMP_X - 0.2, 0, RAMP_Z0 + 2], [RAMP_X, GROUND, 6.0], tint=LIGHT)
box("RampWall", [RAMP_X - 0.2, 0, 7.2], [RAMP_X, GROUND, RAMP_Z1], tint=LIGHT)
box("RampDoorHead", [RAMP_X - 0.2, 1.9, 6.0], [RAMP_X, GROUND, 7.2], tint=LIGHT)

# --- curtains: coloured cloth hanging in the upper openings of the long sides (colour bleed)
CLOTH = [[170, 30, 25, 255], [40, 120, 50, 255], [35, 60, 160, 255]]
for i, z in enumerate(range(-12, 12, 3)):
    for s in (-1, 1):
        if (i + (s > 0)) % 2: continue
        x = s * (CX - 0.45)
        box("Curtain", [x - 0.03, GALLERY + 1.2, z + S / 2 + 0.1], [x + 0.03, ROOF - 0.6, z + 3 - S / 2 - 0.1],
            "materials/Cloth.mat.json", CLOTH[(i // 2 + (s > 0)) % 3], collide=False)

# --- court: fountain and planters
box("FountainBase", [-1.6, 0.05, -1.6], [1.6, 0.25, 1.6], tint=DARK)
for s in (-1, 1):
    box("FountainRim", [-1.6, 0.25, s * 1.6 - (0.3 if s > 0 else 0)], [1.6, 0.8, s * 1.6 + (0 if s > 0 else 0.3)], tint=LIGHT)
    box("FountainRim", [s * 1.6 - (0.3 if s > 0 else 0), 0.25, -1.3], [s * 1.6 + (0 if s > 0 else 0.3), 0.8, 1.3], tint=LIGHT)
box("FountainColumn", [-0.3, 0.25, -0.3], [0.3, 2.2, 0.3], tint=LIGHT)
box("FountainBowl", [-0.8, 2.2, -0.8], [0.8, 2.45, 0.8], tint=LIGHT)
for (x, z) in ((-3.5, -8), (3.5, -8), (-3.5, 8), (3.5, 8)):
    box("Planter", [x - 0.7, 0.05, z - 0.7], [x + 0.7, 0.9, z + 0.7], tint=DARK)
    box("Shrub", [x - 0.55, 0.9, z - 0.55], [x + 0.55, 1.9, z + 0.55], "materials/Cloth.mat.json", [60, 110, 45, 255], collide=False)

# --- lanterns: warm emissive cubes deep in the ground walkways (light the under areas for GI)
for (x, z) in ((-8.6, -6), (-8.6, 6), (8.6, -6), (0, -14.6), (0, 14.6), (-4.5, 14.6)):
    box("Lantern", [x - 0.2, 2.4, z - 0.2], [x + 0.2, 2.9, z + 0.2], "materials/Lantern.mat.json", [255, 255, 255, 255], collide=False)

# --- a few loose crates under the arcade (dynamic)
for i, (x, z) in enumerate(((-7.5, -10), (-7.2, -9), (-7.6, -9.4), (4.5, 13.6))):
    box("Crate", [x - 0.4, 0.4 + (1.0 if i == 2 else 0), z - 0.4], [x + 0.4, 1.2 + (1.0 if i == 2 else 0), z + 0.4],
        "materials/Wood.mat.json", [216, 157, 97, 255], static=False)

# --- glowing props in the dark spots (static: GI sees them as emitters)
W = [255, 255, 255, 255]
G = lambda c: f"materials/Glow{c}.mat.json"
# crystal cluster in the north-west ground corner
for (x, z, h, w) in ((-8.4, -14.3, 1.6, 0.35), (-8.0, -14.5, 1.0, 0.3), (-8.6, -13.8, 0.7, 0.25), (-7.7, -14.2, 0.5, 0.2)):
    box("Crystal", [x - w / 2, 0, z - w / 2], [x + w / 2, h, z + w / 2], G("Cyan"), W)
# brazier in the pocket under the ramp, seen through its doorway
box("BrazierBase", [8.0, 0, 8.2], [8.8, 0.5, 9.0], tint=DARK)
box("BrazierCoals", [8.1, 0.5, 8.3], [8.7, 0.7, 8.9], G("Amber"), W)
# glowing panel on the gallery's back wall, north side
box("GlowPanel", [-1.5, GALLERY + 1.0, -OZ], [1.5, GALLERY + 2.6, -OZ + 0.08], G("Magenta"), W, collide=False)
# green floor strip along the south-east walkway
box("GlowStrip", [6.4, 0, 12.6], [8.8, 0.04, 12.9], G("Green"), W, collide=False)
# fountain water
box("FountainWater", [-1.3, 0.25, -1.3], [1.3, 0.6, 1.3], G("Cyan"), W, collide=False)

# --- animated glowing spheres (scripts/orbit.swag, scripts/patrol.swag): dynamic lights for GI
def orb(tag, pos, colour, script, args, size=0.5):
    ents.append({"Tag": tag, "Transform": {"position": pos, "rotation": [0, 0, 0, 1], "scale": [size] * 3},
                 "MeshRenderer": {"material": G(colour), "model": "builtin:sphere", "tint": W},
                 "Script": {"path": script, "args": args}})
for i, c in enumerate(("Amber", "Cyan", "Magenta")):   # three around the fountain
    orb("FountainOrb", [0, 1.6, 0], c, "orbit.swag", {"radius": 2.6, "lapSeconds": 9.0, "bob": 0.4, "phase": i / 3})
orb("WalkwayOrb", [-7.5, 2.0, -11], "Amber", "patrol.swag", {"dz": 22.0, "tripSeconds": 10.0})        # west walkway
orb("WalkwayOrb", [-5, 2.0, 13.5], "Green", "patrol.swag", {"dx": 10.0, "tripSeconds": 7.0, "phase": 0.5})  # south walkway
orb("GalleryOrb", [-5, GALLERY + 1.6, -13.5], "Magenta", "patrol.swag", {"dx": 10.0, "tripSeconds": 6.0})  # north gallery
orb("GalleryOrb", [-7.5, GALLERY + 1.8, 0], "Cyan", "orbit.swag", {"radius": 0.7, "lapSeconds": 4.0, "bob": 0.5, "reverse": True})  # west gallery
orb("TowerOrb", [0, ROOF + 2.5, 0], "Amber", "orbit.swag", {"radius": 7.0, "lapSeconds": 20.0, "bob": 1.0}, size=0.9)  # high over the court

# --- player (first person rig, same as FirstPerson.scene.json)
pi = len(ents)
ents.append({"Collider": {"halfExtents": [0.4, 0.9, 0.4], "radius": 0.4, "shape": "capsule", "trigger": False},
             "RigidBody": {"density": 1.0, "friction": 0.0, "lockRotation": True, "restitution": 0.0, "type": "dynamic"},
             "Script": {"path": "firstperson.swag"}, "Tag": "FirstPersonPlayer",
             "Transform": {"position": [0, 1.0, 9.0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}})
ents.append({"MeshRenderer": {"material": "materials/Player.mat.json", "model": "builtin:cube", "tint": [255, 255, 255, 255]},
             "Parent": pi, "Tag": "Body", "Transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [0.8, 1.8, 0.8]}})
ents.append({"Camera": {"fov": 75.0, "primary": True}, "Parent": pi, "Tag": "Camera",
             "Transform": {"position": [0, 0.7, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}})

# Scene format 2: every entity has a permanent id and parents are named by id. Ids are derived from the
# entity's position in this list, so regenerating the level keeps them (scripts may store them).
ids = [f"{0xc0a7000000000000 + i:016x}" for i in range(len(ents))]
for i, e in enumerate(ents):
    e["Id"] = ids[i]
    if "Parent" in e:
        e["Parent"] = ids[e["Parent"]]

scene = {"version": 2, "world": {"sky": {"cloudCover": 0.25, "cloudSpeed": 1.0, "date": [2026, 6, 21], "drivesLight": True,
         "enabled": True, "latitude": 37.77, "longitude": -122.42, "sunSize": 1.0, "timeOfDay": 15.5,
         "timeRunning": False, "timeScale": 60.0, "utcOffset": -7.0}}, "entities": ents}
json.dump(scene, open(sys.argv[1], "w"), indent=1)
print(len(ents), "entities")
