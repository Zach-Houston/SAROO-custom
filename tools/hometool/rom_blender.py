"""
rom_blender: build a ROM chip in Blender and render it turning, for the main menu's Boot Menu
tile. Run by hometool.py (--model rom), or by hand:

  blender -b --factory-startup -P rom_blender.py -- --out <folder> [--frames 40] [--size 40x32]
          [--preview] [--style saturn|flat|smooth]

Writes <folder>/f00.png ... (RGBA, transparent background): one turn about the chip's own
upright axis, lying tilted toward the camera. The menu floats it up and down (home.c FLOAT_PX),
so it doesn't move here. --preview and --style as pad_blender.py's.

A UV-erasable EPROM (a 27C-series, 24 pins): a black body, the round quartz window on top with
the gold die under it, SEGA printed beside it, the notch at one end, 12 silver legs a side bent
down. --logo sets the text's size, --font its font.
Sizes are a real chip's in decimetres (32 x 14 x 4 mm, legs 2.54 mm apart).
"""

import math
import sys

import bmesh
import bpy
from mathutils import Euler, Vector

args = sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else []
def arg(name, default):
    return args[args.index(name)+1] if name in args else default

OUT = arg("--out", "frames")
FRAMES = int(arg("--frames", "40"))
W, H = (int(v) for v in arg("--size", "40x32").split("x"))
PREVIEW = "--preview" in args
STYLE = arg("--style", "saturn")
RETRO = STYLE in ("saturn", "flat")

BL, BW, BH = 3.20, 1.40, 0.40                           # the body: long, wide, high
TOP = BH/2
PINS, PITCH = 12, 0.254                                 # a side
TILT = 50                                               # degrees: lying, tilted toward the camera

# --- scene ----------------------------------------------------------------------------------

scene = bpy.context.scene
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)

root = bpy.data.objects.new("chip", None)             # tilts; `turn` in it turns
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


BODY = material("body", (0.035, 0.035, 0.040), 0.6, 0.3)
NOTCH = material("notch", (0.012, 0.012, 0.014), 0.8)
WINDOW = material("window", (0.07, 0.075, 0.09), 0.2, 0.6)    # the quartz, a little lighter
DIE = material("die", (0.62, 0.45, 0.14), 0.4, 0.5)            # gold
CORE = material("core", (0.30, 0.30, 0.33), 0.4, 0.5)          # the die's grey middle
LEG = material("leg", (0.62, 0.62, 0.64), 0.4, 0.5)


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


def disc(name, x, y, r, z0, z1, mat, segs=12 if RETRO else 48):
    """A cylinder standing on the top (along Z), from z0 to z1."""
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=r, radius2=r, depth=z1-z0)
    bmesh.ops.translate(bm, verts=bm.verts, vec=(x, y, (z0+z1)/2))
    bm.to_mesh(me)
    bm.free()
    return add(bpy.data.objects.new(name, me), mat)


# The body; the notch at its left end (a dark half-disc on the top); the window in the middle,
# the die under it (a gold square, its grey middle), each layer a little proud of the last.
box("body", -BL/2, BL/2, -BW/2, BW/2, -BH/2, TOP, BODY)
disc("notch", -BL/2, 0, 0.16, TOP, TOP+0.004, NOTCH)
disc("window", 0, 0, 0.42, TOP, TOP+0.006, WINDOW, 16 if RETRO else 48)
box("die", -0.28, 0.28, -0.24, 0.24, TOP, TOP+0.010, DIE)
box("core", -0.12, 0.12, -0.09, 0.09, TOP, TOP+0.014, CORE)

# SEGA printed in white left of the window, along the chip, as on Sega's own chips: a thin
# text object (Arial Black, the nearest to the logo's heavy letters; Blender's own font if
# it's missing).
WHITE = material("print", (0.80, 0.80, 0.78), 0.8)
FONT = arg("--font", "C:/Windows/Fonts/ariblk.ttf")
txt = bpy.data.curves.new("sega", "FONT")
txt.body = "SEGA"
try:
    txt.font = bpy.data.fonts.load(FONT)
except RuntimeError:
    pass
txt.size = float(arg("--logo", "0.42"))
txt.align_x, txt.align_y = "CENTER", "CENTER"
txt.extrude = 0.002
logo = add(bpy.data.objects.new("sega", txt), WHITE)
logo.location = (-(0.42 + (BL/2-0.42)/2) - 0.02, 0, TOP+0.004)

# The legs: out from each long side at half height, then down past the bottom.
for side in (-1, 1):
    for i in range(PINS):
        x = (i - (PINS-1)/2)*PITCH
        y0 = side*BW/2
        box("shoulder", x-0.065, x+0.065, min(y0, y0+side*0.14), max(y0, y0+side*0.14),
            -0.02, 0.04, LEG)
        box("leg", x-0.035, x+0.035, min(y0+side*0.10, y0+side*0.14),
            max(y0+side*0.10, y0+side*0.14), -BH/2-0.30, 0.04, LEG)

# --- lights, camera ---------------------------------------------------------------------------

bpy.context.view_layer.update()
world = bpy.data.worlds.new("world")
world.use_nodes = True
scene.world = world
sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
sun.data.energy = 4.0
sun.data.angle = 0.0 if RETRO else 0.2
scene.collection.objects.link(sun)
sun.rotation_mode = "QUATERNION"
sun.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(Vector((1.0, 1.6, -1.4)))
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.30, 0.32, 0.40, 1)

cam = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
cam.data.lens = 85
scene.collection.objects.link(cam)
cam.location = Vector((0, -1, 0))*float(arg("--dist", "9.6"))
cam.rotation_mode = "QUATERNION"
cam.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(-cam.location)
scene.camera = cam

r = scene.render
r.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 256                     # (fewer left speckles that took colours)
scene.cycles.use_denoising = not RETRO
r.film_transparent = True
r.filter_size = 0.01 if RETRO else 1.2                  # retro: every pixel all in or all out
scene.view_settings.view_transform = "Standard"
r.image_settings.file_format = "PNG"
r.image_settings.color_mode = "RGBA"
r.resolution_x, r.resolution_y = (W*4, H*4) if PREVIEW else (W, H)
r.resolution_percentage = 100

# Lying with its top toward the camera, tilted back TILT degrees from face on, turning about
# its own upright axis the same way as the pad, from long side on (turned a little).
root.rotation_mode = "XYZ"
root.rotation_euler = (math.radians(90 - TILT), 0, 0)
shots = [0, FRAMES//8, FRAMES//4, 3*FRAMES//8] if PREVIEW else range(FRAMES)
for i in shots:
    turn.rotation_euler = (0, 0, math.radians(-20) + 2*math.pi*i/FRAMES)
    r.filepath = "%s/f%02d.png" % (OUT, i)
    bpy.ops.render.render(write_still=True)
