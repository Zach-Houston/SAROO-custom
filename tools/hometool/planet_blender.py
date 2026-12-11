"""
planet_blender: build the Sega Saturn logo's planet as a trophy in Blender and render it
turning, for the main menu's Achievements tile. Run by hometool.py (--model planet), or by hand:

  blender -b --factory-startup -P planet_blender.py -- --out <folder> [--frames 40] [--size 40x32]
          [--preview] [--style saturn|flat|smooth]

Writes <folder>/f00.png ... (RGBA, transparent background): one turn about the trophy's upright
axis, the first picture the logo's view. The menu floats it up and down (home.c FLOAT_PX), so
it doesn't move here. --preview and --style as pad_blender.py's.

The planet from the Saturn logo (Japan and Europe): a sphere with a tube spiralling about 1 1/3
turns round it, both ends rounded, fitted to a 750 px copy of the logo (the user's avatar
picture). All gold (the ring a lighter gold, so it shows across the planet), on a gold stem
and an all-black square plinth with a step (the user's choice). The gold is a deep one with one
hard highlight (--shine, its --rough): the Saturn styles have no highlights otherwise, and a
flat gold read as yellow; a metallic gold went patchy at this size. --gold, --ring set the
colours.
Sizes are in the sphere's radius.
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
ELEV = math.radians(float(arg("--elev", "10")))         # the camera, above the planet's middle

RING_R = 1.46                                           # the tube's middle, from the planet's axis
TUBE = float(arg("--tube", "0.12"))                     # the tube's radius (the logo's: 0.105)
# The spiral, as measured on the logo: its height on the picture at each angle round the planet
# (0 at the right, 90 at the back, 270 in front), from the end behind the planet's top right,
# behind it to its upper left, down round the left, across the front rising to the right, down
# round the right and behind again, to the end behind its bottom left. Both ends level.
RING = [(31, 0.82), (68, 0.82), (128, 0.43), (150, 0.21), (180, -0.12), (200, -0.22), (227, -0.24),
        (270, 0.03), (313, 0.33), (360, 0.36), (385, 0.07), (407, -0.43), (476, -0.76), (504, -0.76)]
BASE_W, BASE_B, BASE_T = 1.40, -1.72, -1.30             # the plinth: its side, bottom and top
STEP_W, STEP_T = 1.00, -1.20                            # ... the step on it
STEM_R = 0.16

# --- scene ----------------------------------------------------------------------------------

scene = bpy.context.scene
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)

turn = bpy.data.objects.new("turn", None)               # turns about its upright axis
scene.collection.objects.link(turn)


SHINE = float(arg("--shine", "1.0"))     # the Saturn styles: the gold's one hard highlight (0 none)


def material(name, rgb, rough=1.0, spec=0.0, gold=False):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    p = m.node_tree.nodes["Principled BSDF"]
    p.inputs["Base Color"].default_value = (*rgb, 1)
    p.inputs["Roughness"].default_value = rough
    p.inputs["Specular IOR Level"].default_value = spec if not RETRO else SHINE if gold else 0.0
    if gold and RETRO and SHINE:
        p.inputs["Roughness"].default_value = float(arg("--rough", "0.2"))
    return m


def rgb(name, default):
    return tuple(float(v) for v in arg(name, default).split(","))


GOLD = material("gold", rgb("--gold", "0.34,0.19,0.025"), 0.35, 0.5, gold=True)
RING_GOLD = material("ring", rgb("--ring", "0.44,0.27,0.04"), 0.35, 0.5, gold=True)
BLACK = material("plinth", rgb("--black", "0.018,0.018,0.020"), 0.6, 0.3)


def add(name, bm, mat, smooth=True):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    obj = bpy.data.objects.new(name, me)
    scene.collection.objects.link(obj)
    obj.parent = turn
    obj.data.materials.append(mat)
    for f in me.polygons:
        f.use_smooth = smooth and STYLE != "flat"
    return obj


def box(name, x0, x1, y0, y1, z0, z1, mat):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=(x1-x0, y1-y0, z1-z0), verts=bm.verts)
    bmesh.ops.translate(bm, verts=bm.verts, vec=((x0+x1)/2, (y0+y1)/2, (z0+z1)/2))
    return add(name, bm, mat, smooth=False)


def ball(name, at, r, mat, segs, rings):
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=segs, v_segments=rings, radius=r)
    bmesh.ops.translate(bm, verts=bm.verts, vec=at)
    return add(name, bm, mat)


def cylinder(name, r, z0, z1, mat, segs):
    """Upright, from z0 to z1."""
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=r, radius2=r, depth=z1-z0)
    bmesh.ops.translate(bm, verts=bm.verts, vec=(0, 0, (z0+z1)/2))
    obj = add(name, bm, mat)
    for f in obj.data.polygons:                    # flat caps, smooth sides
        f.use_smooth = f.use_smooth and abs(f.normal.z) < 0.5
    return obj


def height(a):
    """The spiral's height at angle a (degrees): a cubic through RING's points."""
    k = max(i for i in range(len(RING)-1) if RING[i][0] <= a) if a > RING[0][0] else 0
    (a0, z0), (a1, z1) = RING[k], RING[k+1]
    def slope(i):
        lo, hi = RING[max(i-1, 0)], RING[min(i+1, len(RING)-1)]
        return (hi[1]-lo[1]) / (hi[0]-lo[0])
    t, d = (a-a0)/(a1-a0), a1-a0
    m0, m1 = slope(k)*d, slope(k+1)*d
    return ((2*t**3 - 3*t**2 + 1)*z0 + (t**3 - 2*t**2 + t)*m0 + (-2*t**3 + 3*t**2)*z1
            + (t**3 - t**2)*m1)


def spiral(name, mat, step, sides):
    """The ring: a tube along the spiral, its sections kept from twisting (each frame carried
    along from the last), and a ball on each end."""
    a0, a1 = RING[0][0], RING[-1][0]
    n = int((a1-a0)/step) + 1
    pts = []
    for i in range(n+1):
        a = a0 + (a1-a0)*i/n
        t = math.radians(a)
        y = RING_R*math.sin(t)                     # (lowered behind, raised in front by the
        pts.append(Vector((RING_R*math.cos(t), y,  # camera's tilt: the first picture is the logo)
                           height(a)/math.cos(ELEV) - y*math.tan(ELEV))))
    bm = bmesh.new()
    rings, normal = [], None
    for i, p in enumerate(pts):
        tan = (pts[min(i+1, n)] - pts[max(i-1, 0)]).normalized()
        if normal is None:
            normal = tan.cross(Vector((0, 0, 1))).normalized()
        normal = (normal - tan*normal.dot(tan)).normalized()
        side = tan.cross(normal)
        rings.append([bm.verts.new(p + TUBE*(math.cos(2*math.pi*j/sides)*normal +
                                             math.sin(2*math.pi*j/sides)*side))
                      for j in range(sides)])
    for r0, r1 in zip(rings, rings[1:]):
        for j in range(sides):
            bm.faces.new((r0[j], r0[(j+1) % sides], r1[(j+1) % sides], r1[j]))
    add(name, bm, mat)
    for e in (pts[0], pts[-1]):
        ball(name + " end", e, TUBE, mat, sides, sides//2 + 1)


# The planet, the ring round it, the stem under it, the plinth with its step.
ball("planet", (0, 0, 0), 1.0, GOLD, 16 if RETRO else 64, 10 if RETRO else 32)
spiral("ring", RING_GOLD, 12 if RETRO else 3, 6 if RETRO else 24)
cylinder("stem", STEM_R, STEP_T, -0.92, GOLD, 10 if RETRO else 48)
box("plinth", -BASE_W/2, BASE_W/2, -BASE_W/2, BASE_W/2, BASE_B, BASE_T, BLACK)
box("step", -STEP_W/2, STEP_W/2, -STEP_W/2, STEP_W/2, BASE_T, STEP_T, BLACK)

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
sun.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(Vector((1.0, 1.4, -2.2)))
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.30, 0.32, 0.40, 1)

cam = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
cam.data.lens = 85
scene.collection.objects.link(cam)
target = Vector((0, 0, (1.0 + BASE_B)/2))                # the middle, the planet's top to the plinth's foot
cam.location = target + Vector((0, -math.cos(ELEV), math.sin(ELEV)))*float(arg("--dist", "8.8"))
cam.rotation_mode = "QUATERNION"
cam.rotation_quaternion = Vector((0, 0, -1)).rotation_difference(target-cam.location)
scene.camera = cam

r = scene.render
r.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 1024                    # (the plinth's flat faces speckled at 256)
scene.cycles.use_denoising = not RETRO
r.film_transparent = True
r.filter_size = 0.01 if RETRO else 1.2                  # retro: every pixel all in or all out
scene.view_settings.view_transform = "Standard"
r.image_settings.file_format = "PNG"
r.image_settings.color_mode = "RGBA"
r.resolution_x, r.resolution_y = (W*4, H*4) if PREVIEW else (W, H)
r.resolution_percentage = 100

# From the logo's view, turning the same way as the pad.
shots = [0, FRAMES//8, FRAMES//4, 3*FRAMES//8] if PREVIEW else range(FRAMES)
for i in shots:
    turn.rotation_euler = (0, 0, 2*math.pi*i/FRAMES)
    r.filepath = "%s/f%02d.png" % (OUT, i)
    bpy.ops.render.render(write_still=True)
