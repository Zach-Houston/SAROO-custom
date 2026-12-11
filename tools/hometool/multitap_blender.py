"""
multitap_blender: build Sega's 6Player multitap (MK-80303) in Blender and render it turning, for
the main menu's Users tile (six ports: several players). Run by hometool.py (--model multitap),
or by hand:

  blender -b --factory-startup -P multitap_blender.py -- --out <folder> [--frames 40] [--size 40x32]
          [--preview] [--style saturn|flat|smooth]

Writes <folder>/f00.png ... (RGBA, transparent background): one turn about the multitap's own
upright axis, lying tilted toward the camera as the chip does (rom_blender.py). The menu floats
it up and down (home.c FLOAT_PX), so it doesn't move here. --preview and --style as
pad_blender.py's.

From the user's photos (2026-10-26): a black, nearly square box (about 120 x 110 x 30 mm) with
bevelled sides up to a raised top panel ribbed across, the SEGA logo raised in the middle of
the ribs and "SEGA SATURN" printed small under it; two controller ports on the front and two
on each side (grey bezels round dark sockets); the cable out of the back through a channel in
the top. Here in the chip's units, the body 4.0 wide.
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
FRAMES = int(arg("--frames", "40"))
W, H = (int(v) for v in arg("--size", "40x32").split("x"))
PREVIEW = "--preview" in args
STYLE = arg("--style", "saturn")
RETRO = STYLE in ("saturn", "flat")

BL, BW, BH = 4.00, 3.70, 1.00                           # the body: across (X), deep (Y), high
TOP = BH/2
PW, PH = 0.90, 0.36                                     # a port's bezel; the socket inside it
TILT = 50                                               # degrees: lying, tilted toward the camera

# --- scene ----------------------------------------------------------------------------------

scene = bpy.context.scene
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)

root = bpy.data.objects.new("multitap", None)         # tilts; `turn` in it turns
scene.collection.objects.link(root)
turn = bpy.data.objects.new("turn", None)
scene.collection.objects.link(turn)
turn.parent = root


def material(name, rgb, rough=1.0, spec=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    p = m.node_tree.nodes["Principled BSDF"]
    p.inputs["Base Color"].default_value = (*rgb, 1)
    p.inputs["Roughness"].default_value = rough
    p.inputs["Specular IOR Level"].default_value = spec if not RETRO else 0.0
    return m


BODY = material("body", (0.020, 0.020, 0.025), 0.6, 0.3)      # black plastic, as the pad's
BEVEL = material("bevel", (0.034, 0.034, 0.041), 0.6, 0.3)    # the sloped frame, catching light
PANEL = material("panel", (0.015, 0.015, 0.019), 0.7)         # the sunken ribbed top
RIB = material("rib", (0.030, 0.030, 0.036), 0.7)             # a rib's crest
LOGO = material("logo", (0.050, 0.050, 0.058), 0.6, 0.3)      # SEGA, raised
BEZEL = material("bezel", (0.085, 0.085, 0.098), 0.7, 0.2)    # round a port: dark grey (0.40 came
SOCKET = material("socket", (0.010, 0.010, 0.013), 0.8)       # out white in 15 colours)
CABLE = material("cable", (0.028, 0.028, 0.034), 0.6, 0.3)
WHITE = material("print", (0.82, 0.82, 0.80), 0.8)


def add(obj, mat):
    scene.collection.objects.link(obj)
    obj.parent = turn
    obj.data.materials.append(mat)
    return obj


def box(name, x0, x1, y0, y1, z0, z1, mat):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=(x1-x0, y1-y0, z1-z0), verts=bm.verts)
    bmesh.ops.translate(bm, verts=bm.verts, vec=((x0+x1)/2, (y0+y1)/2, (z0+z1)/2))
    bm.to_mesh(me)
    bm.free()
    return add(bpy.data.objects.new(name, me), mat)


def frustum(name, x0, x1, y0, y1, z0, z1, inset, mat):
    """A box whose top face is `inset` smaller on each side: a bevelled step."""
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=(x1-x0, y1-y0, z1-z0), verts=bm.verts)
    bmesh.ops.translate(bm, verts=bm.verts, vec=((x0+x1)/2, (y0+y1)/2, (z0+z1)/2))
    for v in bm.verts:
        if v.co.z > (z0+z1)/2:
            v.co.x -= inset if v.co.x > (x0+x1)/2 else -inset
            v.co.y -= inset if v.co.y > (y0+y1)/2 else -inset
    bm.to_mesh(me)
    bm.free()
    return add(bpy.data.objects.new(name, me), mat)


def tube(name, p0, p1, r, mat, segs=8 if RETRO else 24):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    d = Vector(p1) - Vector(p0)
    bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=r, radius2=r, depth=d.length)
    bm.to_mesh(me)
    bm.free()
    o = add(bpy.data.objects.new(name, me), mat)
    o.rotation_mode = "QUATERNION"
    o.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(d)
    o.location = (Vector(p0) + Vector(p1))/2
    return o


def wedge(name, outer, inner, mat):
    """One wall of the top's tray: its outer edge (two points, at TOP) and its inner edge (two
    points, at FLOOR, the panel's corners), a thin slab under: the four walls meet on the
    corners' diagonals, with no overlap (overlapping slabs drew hard lines there)."""
    (ax, ay), (bx, by) = outer
    (cx, cy), (dx, dy) = inner
    lo = FLOOR-0.02
    verts = [(ax, ay, TOP), (bx, by, TOP), (cx, cy, FLOOR), (dx, dy, FLOOR),
             (ax, ay, lo), (bx, by, lo), (cx, cy, lo), (dx, dy, lo)]
    faces = [(0, 1, 2, 3), (4, 7, 6, 5), (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)]
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], faces)
    me.update()
    return add(bpy.data.objects.new(name, me), mat)


# The body: straight sides up to the outer edge of the top, which is a tray on three sides:
# from the front, left and right edges the frame slopes down inward to the sunken ribbed panel
# (grooves along X, one after another along Y) with the logo in its middle; on the cord side
# the panel runs out to the back edge, no frame there (the user's photos).
FLOOR = TOP-0.16                                        # the tray's floor; the outer edge at TOP
box("body", -BL/2, BL/2, -BW/2, BW/2, -BH/2, FLOOR, BODY)
PX0, PX1, PY0, PY1 = -BL/2+0.46, BL/2-0.46, -BW/2+0.46, BW/2
wedge("slope_f", ((-BL/2, -BW/2), (BL/2, -BW/2)), ((PX1, PY0), (PX0, PY0)), BEVEL)
wedge("slope_l", ((-BL/2, BW/2), (-BL/2, -BW/2)), ((PX0, PY0), (PX0, PY1)), BEVEL)
wedge("slope_r", ((BL/2, -BW/2), (BL/2, BW/2)), ((PX1, PY1), (PX1, PY0)), BEVEL)
box("panel", PX0, PX1, PY0, PY1, FLOOR-0.02, FLOOR+0.01, PANEL)
y = PY0+0.10
while y < PY1-0.06:
    box("rib", PX0+0.06, PX1-0.06, y, y+0.07, FLOOR+0.01, FLOOR+0.04, RIB)
    y += 0.16

# SEGA raised in the middle of the ribs, "SEGA SATURN" small under it.
FONT = arg("--font", "C:/Windows/Fonts/ariblk.ttf")
def text(name, body, size, mat, z, y):
    t = bpy.data.curves.new(name, "FONT")
    t.body = body
    try:
        t.font = bpy.data.fonts.load(FONT)
    except RuntimeError:
        pass
    t.size = size
    t.align_x, t.align_y = "CENTER", "CENTER"
    t.extrude = 0.015
    o = add(bpy.data.objects.new(name, t), mat)
    o.location = (0, y, z)
    return o
text("sega", "SEGA", float(arg("--logo", "0.95")), LOGO, FLOOR+0.04, 0.05)
text("saturn", "SEGA SATURN", 0.26, WHITE, FLOOR+0.02, -0.62)

# The ports: two on the front (-Y), two on each side: a grey bezel proud of the face, the
# dark socket sunk into it.
def port(name, cx, side):
    # side: 0 front (-Y), -1 left (-X), 1 right (+X); cx along the face
    if side == 0:
        box(name+"b", cx-PW/2, cx+PW/2, -BW/2-0.05, -BW/2+0.02, -0.30, -0.30+PH+0.16, BEZEL)
        box(name+"s", cx-PW/2+0.09, cx+PW/2-0.09, -BW/2-0.06, -BW/2-0.03, -0.30+0.08, -0.30+PH+0.08, SOCKET)
    else:
        x = side*BL/2
        box(name+"b", min(x, x+side*0.05), max(x, x+side*0.05)+(0.02 if side < 0 else 0), cx-PW/2, cx+PW/2, -0.30, -0.30+PH+0.16, BEZEL)
        box(name+"s", min(x+side*0.03, x+side*0.06), max(x+side*0.03, x+side*0.06), cx-PW/2+0.09, cx+PW/2-0.09, -0.30+0.08, -0.30+PH+0.08, SOCKET)
port("p3", -0.85, 0)
port("p4", 0.85, 0)
port("p1", 0.75, -1)
port("p2", -0.75, -1)
port("p5", 0.75, 1)
port("p6", -0.75, 1)

# The cable: out of the back's middle through the slope, back a little, then curving down and
# away. (A channel block there took the back's outer edge with it.)
tube("boot", (0, BW/2-0.30, FLOOR-0.02), (0, BW/2+0.30, FLOOR-0.02), 0.16, CABLE)
tube("cable1", (0, BW/2+0.25, FLOOR-0.02), (0, BW/2+0.85, FLOOR-0.10), 0.11, CABLE)
tube("cable2", (0, BW/2+0.82, FLOOR-0.10), (0, BW/2+1.35, -0.55), 0.11, CABLE)

# --- lights, camera ---------------------------------------------------------------------------

bpy.context.view_layer.update()
world = bpy.data.worlds.new("world")
world.use_nodes = True
scene.world = world
sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
sun.data.energy = 5.0
sun.data.angle = 0.0 if RETRO else 0.2
scene.collection.objects.link(sun)
sun.rotation_mode = "QUATERNION"
sun.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(Vector((1.0, 1.6, -1.4)))
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.36, 0.38, 0.46, 1)

cam = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
cam.data.lens = 85
scene.collection.objects.link(cam)
cam.location = Vector((0, -1, 0))*float(arg("--dist", "13.0"))
cam.rotation_mode = "QUATERNION"
cam.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(-cam.location)
scene.camera = cam

r = scene.render
r.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 256
scene.cycles.use_denoising = not RETRO
r.film_transparent = True
r.filter_size = 0.01 if RETRO else 1.2                  # retro: every pixel all in or all out
scene.view_settings.view_transform = "Standard"
r.image_settings.file_format = "PNG"
r.image_settings.color_mode = "RGBA"
r.resolution_x, r.resolution_y = (W*4, H*4) if PREVIEW else (W, H)
r.resolution_percentage = 100

# Lying with its front toward the camera, tilted back TILT degrees from face on (the top with
# its ribs and logo in view), turning about its own upright axis the same way as the chip.
root.rotation_mode = "XYZ"
root.rotation_euler = (math.radians(90 - TILT), 0, 0)
shots = [0, FRAMES//8, FRAMES//4, 3*FRAMES//8] if PREVIEW else range(FRAMES)
for i in shots:
    turn.rotation_euler = (0, 0, math.radians(-20) + 2*math.pi*i/FRAMES)
    r.filepath = "%s/f%02d.png" % (OUT, i)
    bpy.ops.render.render(write_still=True)
