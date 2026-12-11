"""
pad_blender: build Sega's 3D Control Pad (the US model: black) in Blender and render it turning
on a turntable, for the main menu's Game tile. Run by hometool.py, or by hand:

  blender -b --factory-startup -P pad_blender.py -- --out <folder> [--frames 64] [--size 176x144]
          [--preview] [--elev 40] [--tilt 15] [--lean back|side] [--spin own|upright]
          [--style smooth|saturn|flat]

Writes <folder>/f00.png ... (RGBA, transparent background, a soft shadow under the pad).
--preview renders four big frames (0, a quarter, a half, three quarters) to look at the model;
--elev sets the camera's height in degrees (72 looks down on it as Sega Retro's photo does).
--tilt leans the pad, degrees: back toward the camera (--lean back), as on a display stand, or to
its left (--lean side). --spin own turns it about its own tilted axis, so its face stays angled
up toward you all the way round (a record turning); --spin upright turns the leaning pad about
the upright axis, as a coin spinning on its edge: its face, an edge, its back go past in turn.
--style: smooth (a photo-like render: fine geometry, soft lights, a soft shadow), saturn (as a
Saturn game would draw it: a low-poly model, Gouraud shading, one hard light and an even ambient,
no shadow, no anti-aliasing), flat (the same with flat-shaded facets).

The pad lies face up (+Z), its grips and Start toward -Y (the player, and the camera at frame
0). Sizes are in pad radii (the round body is 1). Positions on the face come from photos of the
pad (Sega Retro, "3D Control Pad").
"""

import math
import sys

import bmesh
import bpy
from mathutils import Vector

args = sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else []
def arg(name, default):
    return args[args.index(name)+1] if name in args else default

OUT = arg("--out", "frames")
FRAMES = int(arg("--frames", "64"))
W, H = (int(v) for v in arg("--size", "176x144").split("x"))
PREVIEW = "--preview" in args

ELEV = math.radians(float(arg("--elev", "40")))        # the camera's height, degrees above the table
TILT = math.radians(float(arg("--tilt", "15")))        # the pad leaning back toward the camera
LEAN = (TILT, 0, 0) if arg("--lean", "back") == "back" else (0, -TILT, 0)
UPRIGHT = arg("--spin", "own") == "upright"
STYLE = arg("--style", "smooth")
RETRO = STYLE in ("saturn", "flat")                     # a Saturn game's look (see the docstring)
SEGS = 16 if RETRO else 96                              # steps round a turned shape

# The body's profile, revolved: (radius, height) from the middle underneath round to the top. A
# nearly flat face with a firm rounded edge and an upright side.
PROFILE = [(0.0, -0.12), (0.82, -0.12), (0.93, -0.09), (0.985, -0.03), (1.0, 0.05), (0.995, 0.13),
           (0.978, 0.185), (0.945, 0.212), (0.88, 0.225), (0.5, 0.236), (0.0, 0.24)]
TOP = [p for p in PROFILE if p[1] > 0.2][::-1]          # the face, from the middle outward
TABLE = -0.42                                           # where the feet stand

# --- scene ----------------------------------------------------------------------------------

scene = bpy.context.scene
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)

root = bpy.data.objects.new("pad", None)                # turns about its own Z ...
scene.collection.objects.link(root)
stand = bpy.data.objects.new("stand", None)             # ... which leans toward the camera
scene.collection.objects.link(stand)
root.parent = stand
if UPRIGHT:                                             # (or the stand turns, the pad leaning on it)
    root.rotation_euler = LEAN
else:
    stand.rotation_euler = LEAN                         # back: the face's normal tips toward -Y
spinner = stand if UPRIGHT else root


def material(name, rgb, rough, emit=0.0, spec=0.35):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    p = m.node_tree.nodes["Principled BSDF"]
    p.inputs["Base Color"].default_value = (*rgb, 1)
    p.inputs["Roughness"].default_value = rough
    p.inputs["Specular IOR Level"].default_value = spec
    if emit:
        p.inputs["Emission Color"].default_value = (*rgb, 1)
        p.inputs["Emission Strength"].default_value = emit
    return m


if RETRO:                                              # matte: Gouraud shading has no highlights
    BODY = material("body", (0.030, 0.031, 0.036), 1.0, spec=0.0)
    KEYS = material("keys", (0.018, 0.018, 0.021), 1.0, spec=0.0)
    DARK = material("well", (0.006, 0.006, 0.007), 1.0, spec=0.0)
    LOGO = material("logo", (0.70, 0.70, 0.74), 1.0, 0.15, spec=0.0)
else:
    BODY = material("body", (0.007, 0.007, 0.008), 0.55, spec=0.3)
    KEYS = material("keys", (0.006, 0.006, 0.007), 0.40, spec=0.3)
    DARK = material("well", (0.004, 0.004, 0.005), 0.65)
    LOGO = material("logo", (0.70, 0.70, 0.74), 0.4, 0.15)


def add(obj, mat, smooth=True, subsurf=0, bevel=0.0):
    scene.collection.objects.link(obj)
    obj.parent = root
    obj.data.materials.append(mat)
    if smooth and hasattr(obj.data, "polygons"):
        for f in obj.data.polygons:
            f.use_smooth = True
    if bevel and not RETRO:
        b = obj.modifiers.new("bevel", "BEVEL")
        b.width = bevel
        b.segments = 3
    if subsurf:
        s = obj.modifiers.new("subsurf", "SUBSURF")
        s.levels = s.render_levels = subsurf
    return obj


def mesh_obj(name, build):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    build(bm)
    bm.to_mesh(me)
    bm.free()
    return bpy.data.objects.new(name, me)


def face_z(r):
    """The face's height at radius r, and its slope."""
    for (r0, z0), (r1, z1) in zip(TOP, TOP[1:]):
        if r <= r1:
            t = (r-r0)/(r1-r0)
            return z0 + t*(z1-z0), (z1-z0)/(r1-r0)
    return TOP[-1][1], 0.0


def place(obj, x, y, lift=0.0):
    """Stand obj on the face at (x, y), upright to the surface there."""
    r = math.hypot(x, y)
    z, slope = face_z(r)
    n = Vector((-slope*x/r, -slope*y/r, 1)) if r > 1e-6 else Vector((0, 0, 1))
    obj.location = (x, y, z+lift)
    obj.rotation_mode = "QUATERNION"
    obj.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(n.normalized()) @ \
        obj.rotation_quaternion
    return obj


def cylinder(name, r, depth, mat, bevel=0.0, segs=10 if RETRO else 48):
    def b(bm):
        bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=r, radius2=r, depth=depth)
        bmesh.ops.translate(bm, verts=bm.verts, vec=(0, 0, depth/2))
    o = mesh_obj(name, b)
    add(o, mat, bevel=bevel)
    for f in o.data.polygons:                  # flat caps, smooth sides
        f.use_smooth = abs(f.normal.z) < 0.5
    return o


def torus(name, major, minor, mat):
    n, m = (12, 4) if RETRO else (48, 16)
    def b(bm):
        rings = []
        for i in range(n):
            a = 2*math.pi*i/n
            ring = []
            for j in range(m):
                c = 2*math.pi*j/m
                rr = major + minor*math.cos(c)
                ring.append(bm.verts.new((rr*math.cos(a), rr*math.sin(a), minor*math.sin(c))))
            rings.append(ring)
        for i in range(n):
            r0, r1 = rings[i], rings[(i+1) % n]
            for j in range(m):
                bm.faces.new((r0[j], r1[j], r1[(j+1) % m], r0[(j+1) % m]))
    return add(mesh_obj(name, b), mat)


def lathe(bm, profile, closed=False, at=(0, 0)):
    """A solid of revolution about an upright axis through `at`: profile (r, z) from the axis
    round to the axis, or a closed loop (a ring)."""
    vs = [bm.verts.new((at[0]+r, at[1], z)) for r, z in profile]
    es = [bm.edges.new((a, b)) for a, b in zip(vs, vs[1:] + (vs[:1] if closed else []))]
    bmesh.ops.spin(bm, geom=vs+es, axis=(0, 0, 1), cent=(at[0], at[1], 0), steps=SEGS,
                   angle=2*math.pi)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)


# The shell: the round body and its two legs as one moulding. The legs are the body's lower part
# flaring out toward the table, kept only either side of an arch at the front (toward the player,
# either side of Start) and ending in flat feet; so their outsides curve round as the body does.
# The whole is made into one surface (voxel remesh) and smoothed below the face. (The underside
# isn't modelled: from the camera it's never seen. A rebuild from photos of the back, for a turn
# that showed it, was dropped on 2026-10-25.)
SX, SY = -0.65, 0.39                                    # the analog stick
STICK_R = 0.305                                         # its collar's outside
LEG_BACK, LEG_FRONT = 197, 243                          # a leg's ends, degrees round from +X (the left one)
LEG_SOLE = 222                                          # ... on the table from here to the front


def skirt_r(z):
    """The flared skirt's radius at height z: the body's side, widening toward the table."""
    return 0.99 + 0.22*(z/TABLE)**1.5 if z < 0 else 0.99


def shell(bm):
    lathe(bm, PROFILE)
    # Under the stick the body juts out of the circle: an upright housing from the bottom up to
    # the face, as wide as the collar on it, so the collar's outside runs straight down the side.
    lathe(bm, [(0.0, -0.12), (STICK_R-0.035, -0.12), (STICK_R-0.006, -0.09), (STICK_R, -0.04),
               (STICK_R, 0.20), (0.0, 0.20)], at=(SX, SY))
    for side in (-1, 1):
        pts = []
        for k in range(13):
            deg = LEG_BACK + (LEG_FRONT-LEG_BACK)*k/12
            u = min(1.0, (deg-LEG_BACK)/(LEG_SOLE-LEG_BACK))
            bottom = -0.12 + (TABLE+0.12)*(u*u*(3-2*u))      # rising into the body toward the back
            a = math.radians(deg)
            cx, cy = math.cos(a)*(-side), math.sin(a)        # the right leg mirrored
            for j in range(7):
                z = bottom + (0.0-bottom)*j/6
                r = skirt_r(z)
                pts.append(bm.verts.new((cx*r, cy*r, z)))
            for z in (bottom, 0.0):                          # inside the body: the leg's inner side
                pts.append(bm.verts.new((cx*0.5, cy*0.5, z)))
        bmesh.ops.convex_hull(bm, input=pts)
sh = add(mesh_obj("shell", shell), BODY)
rm = sh.modifiers.new("fuse", "REMESH")
rm.mode = "VOXEL"
rm.voxel_size = 0.012

# The fused shell as a mesh of its own, smoothed hard below the face's edge (the legs, their
# joins, the underside) and not at all above it, so the face keeps its firm edge.
dg = bpy.context.evaluated_depsgraph_get()
me = bpy.data.meshes.new_from_object(sh.evaluated_get(dg))
sh.modifiers.clear()
sh.data = me
me.materials.append(BODY)
for f in me.polygons:
    f.use_smooth = True
vg = sh.vertex_groups.new(name="low")
for v in me.vertices:
    w = min(1.0, max(0.0, (0.06 - v.co.z)/0.12))
    if w > 0:
        vg.add([v.index], w, "REPLACE")
sm = sh.modifiers.new("soften", "SMOOTH")
sm.factor = 1.0
sm.iterations = 60
sm.vertex_group = "low"
if RETRO:
    # A model a Saturn game could draw: the smoothed shell cut down to a few hundred faces.
    me = bpy.data.meshes.new_from_object(sh.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    sh.modifiers.clear()
    sh.data = me
    dec = sh.modifiers.new("low-poly", "DECIMATE")
    dec.ratio = 360/len(me.polygons)

# The analog stick, upper left: a low collar (a ring standing on the face) and in it the thumb
# pad, a dish with a raised ring.
def collar(bm):
    lathe(bm, [(0.215, -0.03), (0.215, 0.055), (0.228, 0.072), (0.255, 0.078), (0.282, 0.068),
               (0.295, 0.045), (0.305, -0.03)], closed=True)
place(add(mesh_obj("stick collar", collar), BODY), SX, SY)
place(cylinder("stick well", 0.22, 0.03, DARK), SX, SY)
def thumb(bm):
    lathe(bm, [(0.0, 0.0), (0.19, 0.0), (0.19, 0.058), (0.176, 0.074), (0.158, 0.070),
               (0.12, 0.056), (0.06, 0.050), (0.03, 0.054), (0.0, 0.053)])
place(add(mesh_obj("thumb pad", thumb), KEYS), SX, SY)

# The d-pad, lower left, in a round well with a thin rim.
DX, DY = -0.54, -0.22
place(torus("d-pad rim", 0.25, 0.016, BODY), DX, DY, 0.002)
place(cylinder("d-pad well", 0.24, 0.01, DARK), DX, DY, -0.004)
for sx, sy in ((0.20, 0.072), (0.072, 0.20)):
    def bar(bm, sx=sx, sy=sy):
        bmesh.ops.create_cube(bm, size=1)
        bmesh.ops.scale(bm, vec=(2*sx, 2*sy, 0.07), verts=bm.verts)
        bmesh.ops.translate(bm, verts=bm.verts, vec=(0, 0, 0.02))
    place(add(mesh_obj("d-pad", bar), KEYS, smooth=False, bevel=0.016), DX, DY)

# Six buttons in two rows rising to the right (X Y Z above A B C), slightly domed, each in a
# shallow well.
for x, y in ((0.14, 0.03), (0.36, 0.09), (0.59, 0.11), (0.16, -0.23), (0.39, -0.16), (0.63, -0.12)):
    place(cylinder("button well", 0.108, 0.01, DARK), x, y, -0.004)
    place(cylinder("button", 0.094, 0.06, KEYS, bevel=0.026), x, y, -0.02)

# Start, and the analog/digital switch below it.
place(cylinder("start", 0.105, 0.055, KEYS, bevel=0.024), -0.17, -0.53, -0.02)
def slot(bm):
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=(0.22, 0.08, 0.01), verts=bm.verts)
place(add(mesh_obj("switch slot", slot), DARK, smooth=False), -0.17, -0.77)
def knob(bm):
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=(0.08, 0.06, 0.035), verts=bm.verts)
place(add(mesh_obj("switch", knob), KEYS, smooth=False, bevel=0.012), -0.21, -0.77, 0.01)

# The logo: the Saturn ring above SEGA SATURN, light grey, flat on the face.
cu = bpy.data.curves.new("logo", "FONT")
cu.body = "SEGA SATURN"
cu.size = 0.075
cu.align_x = "CENTER"
cu.align_y = "CENTER"
cu.extrude = 0.004
txt = bpy.data.objects.new("logo", cu)
add(txt, LOGO, smooth=False)
txt.scale = (1.0, 1.25, 1)
place(txt, 0.02, 0.57, 0.004)
place(cylinder("planet", 0.035, 0.008, LOGO), 0.02, 0.68)
ring = torus("ring", 0.07, 0.008, LOGO)
ring.scale = (1, 0.38, 1)
place(ring, 0.02, 0.68, 0.008)

# --- the shadow, lights, camera ---------------------------------------------------------------

bpy.context.view_layer.update()
if STYLE == "flat":
    for o in root.children:
        if o.type == "MESH":
            for f in o.data.polygons:
                f.use_smooth = False
if not RETRO:
    low = min((o.matrix_world @ Vector(c)).z for o in root.children for c in o.bound_box)
    bpy.ops.mesh.primitive_plane_add(size=12, location=(0, 0, low))
    bpy.context.object.is_shadow_catcher = True

def light(name, loc, energy, rgb, size):
    l = bpy.data.lights.new(name, "AREA")
    l.energy = energy
    l.color = rgb
    l.size = size
    o = bpy.data.objects.new(name, l)
    scene.collection.objects.link(o)
    o.location = loc
    o.rotation_mode = "QUATERNION"
    o.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(-Vector(loc).normalized())

world = bpy.data.worlds.new("world")
world.use_nodes = True
scene.world = world
if RETRO:
    # one light from above left and an even ambient, as a Saturn game lights a model
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
    sun.data.energy = 4.0
    sun.data.angle = 0.0
    scene.collection.objects.link(sun)
    sun.rotation_mode = "QUATERNION"
    sun.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(Vector((1.0, 1.4, -2.2)))
    world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.30, 0.32, 0.40, 1)
else:
    light("key", (-1.4, -2.2, 5.0), 560, (1.0, 0.95, 0.88), 2.5)   # high: the shadow stays under the pad
    light("rim", (1.8, 3.6, 1.6), 1800, (0.50, 0.68, 1.0), 1.2)
    light("fill", (3.2, -2.2, 1.4), 110, (1.0, 1.0, 1.0), 3.0)
    world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.035, 0.04, 0.06, 1)

cam = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
cam.data.lens = 85
scene.collection.objects.link(cam)
target = Vector((0, -0.15, -0.08))                 # a little in front and low: the legs reach there
cam.location = target + Vector((0, -math.cos(ELEV), math.sin(ELEV)))*7.4
cam.rotation_mode = "QUATERNION"
cam.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(target-cam.location)
scene.camera = cam

r = scene.render
r.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 128
scene.cycles.use_denoising = not RETRO
r.film_transparent = True
r.filter_size = 0.01 if RETRO else 1.2                  # retro: every pixel all in or all out
scene.view_settings.view_transform = "Standard"
r.image_settings.file_format = "PNG"
r.image_settings.color_mode = "RGBA"
r.resolution_x, r.resolution_y = (W*4, H*4) if PREVIEW else (W, H)
r.resolution_percentage = 100

shots = [0, FRAMES//4, FRAMES//2, 3*FRAMES//4] if PREVIEW else range(FRAMES)
for i in shots:
    spinner.rotation_euler = (0, 0, 2*math.pi*i/FRAMES)
    r.filepath = "%s/f%02d.png" % (OUT, i)
    bpy.ops.render.render(write_still=True)
