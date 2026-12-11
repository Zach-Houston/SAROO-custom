"""
vhs_blender: build a VHS tape in Blender and render it turning, for the main menu's Video Player
tile. Run by hometool.py (--model vhs), or by hand:

  blender -b --factory-startup -P vhs_blender.py -- --out <folder> [--frames 44] [--size 40x32]
          [--preview] [--style saturn|flat|smooth] [--tilt 50] [--turn0 -20]

Writes <folder>/f00.png ... (RGBA, transparent background): one turn about the tape's own
upright axis, lying with its top tilted toward the camera, as the Boot Menu's chip turns. The
menu floats it up and down (home.c FLOAT_PX), so it doesn't move here. --preview and --style as
pad_blender.py's; --tilt 0 --turn0 0 looks straight down on it (to compare with a photo).

The top as a real tape's (Wikipedia's "top view of a VHS videocassette"): black, the window
across nearly all of it with rounded ends, clear at both ends and a dark panel in the middle;
through the left end the full reel's wound tape round its white hub, through the right the empty
reel, light; the flap along the front edge; a white label on the spine, the back edge.
2026-10-27: until then the tape stood on its edge and spun in the air, edge-on in a picture
in five and its blank back for half the turn; and its face was laid out like an audio
cassette's (a big label, a small window).
Sizes are a real tape's in decimetres (187 x 103 x 25 mm).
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
FRAMES = int(arg("--frames", "44"))
W, H = (int(v) for v in arg("--size", "40x32").split("x"))
PREVIEW = "--preview" in args
STYLE = arg("--style", "saturn")
RETRO = STYLE in ("saturn", "flat")
TILT = float(arg("--tilt", "50"))                       # degrees: lying, tilted toward the camera
TURN0 = float(arg("--turn0", "-20"))                    # ... turned a little to show its left end

TW, TD, TH = 1.87, 1.03, 0.25                           # the tape: long, deep (front to back), thick
TOP = TH/2
FLAP = 0.13                                             # the flap's band along the front (+y) edge
WY0, WY1 = -0.28, 0.21                                  # the window, back to front ...
WX = 0.905                                              # ... and out to its rounded ends
PANEL = 0.40                                            # the dark panel across its middle, +-x
REEL_X, REEL_Y = 0.47, (WY0+WY1)/2                      # the reels' centres (94 mm apart)

# --- scene ----------------------------------------------------------------------------------

scene = bpy.context.scene
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)

root = bpy.data.objects.new("tape", None)             # tilts; `turn` in it turns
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


BODY = material("body", (0.030, 0.031, 0.036), 0.5, 0.3)
FLAPM = material("flap", (0.020, 0.020, 0.024), 0.5, 0.3)
# Each part of the window a step of grey of its own: at 40x32 near-blacks merged into one, and
# only the empty reel and a hub read (2026-10-27).
RIM = material("rim", (0.16, 0.16, 0.17), 0.4)                  # the window's raised edge
WINDOW = material("window", (0.17, 0.17, 0.19), 0.2, 0.5)       # clear: the reels' flanges seen through
PANELM = material("panel", (0.055, 0.055, 0.062), 0.3, 0.5)     # the window's dark middle
TAPE = material("tape", (0.016, 0.011, 0.008), 0.6)             # the wound tape, near black
REEL = material("reel", (0.34, 0.34, 0.36), 0.4)                # the empty reel's flange, light
HUB = material("hub", (0.72, 0.72, 0.72), 0.6)
LABEL = material("label", (0.62, 0.62, 0.58), 0.9)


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


def circle(cx, cy, r, n, a0=0.0, a1=2*math.pi):
    return [(cx + r*math.cos(a0 + (a1-a0)*i/n), cy + r*math.sin(a0 + (a1-a0)*i/n)) for i in range(n)]


def clip(poly, edge):
    """poly cut by the convex polygon edge (both counter-clockwise; Sutherland-Hodgman)."""
    out = poly
    for i in range(len(edge)):
        (ax, ay), (bx, by) = edge[i], edge[(i+1) % len(edge)]
        def inside(p):
            return (bx-ax)*(p[1]-ay) - (by-ay)*(p[0]-ax) >= 0
        def cut(p, q):
            d1 = (bx-ax)*(p[1]-ay) - (by-ay)*(p[0]-ax)
            d2 = (bx-ax)*(q[1]-ay) - (by-ay)*(q[0]-ax)
            t = d1/(d1-d2)
            return (p[0]+(q[0]-p[0])*t, p[1]+(q[1]-p[1])*t)
        pts, out = out, []
        for j in range(len(pts)):
            p, q = pts[j], pts[(j+1) % len(pts)]
            if inside(q):
                if not inside(p):
                    out.append(cut(p, q))
                out.append(q)
            elif inside(p):
                out.append(cut(p, q))
        if not out:
            break
    return out


def plate(name, poly, z, mat):
    """A flat shape on the top, z above it (each layer a little above the one under it)."""
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bm.faces.new([bm.verts.new((x, y, TOP+z)) for x, y in poly])
    bm.to_mesh(me)
    bm.free()
    return add(bpy.data.objects.new(name, me), mat)


SEGS = 12 if RETRO else 48
R_END = (WY1-WY0)/2                                     # the window's ends are half-discs


def clear(s):
    """The window's clear part at end s (-1 left, 1 right), counter-clockwise: square at the
    panel, a half-disc out at the end."""
    cx = s*(WX-R_END)
    if s > 0:
        return ([(PANEL, WY0), (cx, WY0)] + circle(cx, REEL_Y, R_END, SEGS, -math.pi/2, math.pi/2)[1:]
                + [(cx, WY1), (PANEL, WY1)])
    return ([(-PANEL, WY1), (cx, WY1)] + circle(cx, REEL_Y, R_END, SEGS, math.pi/2, 3*math.pi/2)[1:]
            + [(cx, WY0), (-PANEL, WY0)])


CLEAR = {s: clear(s) for s in (-1, 1)}

# The shell and the flap along the front edge, a little narrower (the shell's front corners
# are stepped round it).
box("shell", -TW/2, TW/2, -TD/2, TD/2-FLAP, -TH/2, TOP, BODY)
box("flap", -TW/2+0.03, TW/2-0.03, TD/2-FLAP, TD/2, -TH/2, TOP, FLAPM)
# The window: its rim (the whole outline a little larger), its clear ends, what shows through
# them, the dark panel between.
RW = 0.05
plate("rim", [(-PANEL, WY0-RW), (PANEL, WY0-RW)]
      + circle(WX-R_END, REEL_Y, R_END+RW, SEGS, -math.pi/2, math.pi/2)[1:]
      + [(WX-R_END, WY1+RW), (-(WX-R_END), WY1+RW)]
      + circle(-(WX-R_END), REEL_Y, R_END+RW, SEGS, math.pi/2, 3*math.pi/2)[1:]
      + [(-(WX-R_END), WY0-RW)], 0.001, RIM)
for s in (-1, 1):
    plate("window", CLEAR[s], 0.002, WINDOW)
    plate("pack" if s < 0 else "reel", clip(circle(s*REEL_X, REEL_Y, 0.40, SEGS*2), CLEAR[s]),
          0.004, TAPE if s < 0 else REEL)
    plate("hub", clip(circle(s*REEL_X, REEL_Y, 0.10, SEGS), CLEAR[s]), 0.006, HUB)
plate("panel", [(-PANEL, WY0), (PANEL, WY0), (PANEL, WY1), (-PANEL, WY1)], 0.008, PANELM)
# The spine's white label, along the back edge.
box("spine label", -0.80, 0.80, -TD/2-0.004, -TD/2, -0.075, 0.075, LABEL)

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
cam.location = Vector((0, -1, 0))*float(arg("--dist", "5.6"))
cam.rotation_mode = "QUATERNION"
cam.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(-cam.location)
scene.camera = cam

r = scene.render
r.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 1024                    # (64 left the black faces speckled)
scene.cycles.use_denoising = not RETRO
r.film_transparent = True
r.filter_size = 0.01 if RETRO else 1.2                  # retro: every pixel all in or all out
scene.view_settings.view_transform = "Standard"
r.image_settings.file_format = "PNG"
r.image_settings.color_mode = "RGBA"
r.resolution_x, r.resolution_y = (W*4, H*4) if PREVIEW else (W, H)
r.resolution_percentage = 100

# Lying with its top toward the camera, tilted back TILT degrees from face on, the spine nearest,
# turning about its own upright axis the same way as the pad and the chip.
root.rotation_mode = "XYZ"
root.rotation_euler = (math.radians(90 - TILT), 0, 0)
shots = [0, FRAMES//8, FRAMES//4, 3*FRAMES//8] if PREVIEW else range(FRAMES)
for i in shots:
    turn.rotation_euler = (0, 0, math.radians(TURN0) + 2*math.pi*i/FRAMES)
    r.filepath = "%s/f%02d.png" % (OUT, i)
    bpy.ops.render.render(write_still=True)
