#!/usr/bin/env python3
"""
hometool: the main menu's tile art. The Game tile shows Sega's 3D Control Pad turning while it's
highlighted, the Video Player tile a VHS tape turning in place, the Boot Menu tile a ROM chip
(an EPROM, its window showing the die) turning: frames rendered in Blender (pad_blender.py,
vhs_blender.py, rom_blender.py), packed into one file each that the menu reads.

  python hometool.py E:/SAROO/home/game.spin                 # render with Blender, then pack
  python hometool.py --model vhs E:/SAROO/home/video.spin    # the tape
  python hometool.py --model rom E:/SAROO/home/boot.spin     # the chip
  python hometool.py --model multitap E:/SAROO/home/users.spin   # the 6Player (the Users tile)
  python hometool.py --model planet E:/SAROO/home/achievements.spin   # the Saturn planet
                                                             # trophy (the Achievements tile)
  python hometool.py --frames-from <folder> out.spin         # pack frames already rendered
  python hometool.py --keep <folder> out.spin                # render, and keep the PNGs there

The files the card has are kept in the repository too, in sd/SAROO/home/ (sd/README.md): a new
tile's art, or a change to one, is written there as well as to the card.

Options: --model pad|vhs|rom (MODELS below: what's rendered, the frame's size, the pictures, how
long each shows, its colours' place in the palette, 8 or 4 bits a pixel), --blender <blender.exe> (default: Blender
5.0's usual place), --count (pictures in a turn: 48 for the pad, 44 for the tape), --style saturn|flat|smooth (pad_blender.py's: drawn as a Saturn game would, Gouraud or
flat shaded, or a photo-like render), --pixel 2|1 (the Saturn styles: render at half the size
and double the pixels, or at the size), --colors 32 (colours in the palette). The defaults are
what the card has (2026-10-25: the user's choice, "chunky", over the smooth render, which looked
too high-res next to the menu on a Saturn).

The files share the sprite palettes (home.c): the pad has colours 1-127 (at most 127,
--colors), the tape 129-143 (4 bits a pixel: 15 colours and see-through), the chip 145-159,
the 6Player 161-175, the planet 177-191; the next 4-bit file would take 193-207. Since
2026-10-26 the menu keeps
the files in SDRAM and VDP1 VRAM holds each tile's first picture and one slot for the
highlighted tile's set (the largest, the pad's 48 pictures, 304 KB), so a file's size only has
to fit SDRAM (320 KB at most, home.c SPIN_MAX); before, every set sat in VRAM and three files
filled it (the pad's 48 pictures were cut from 64 for the chip's).

The file (big-endian, like the box art's):
  0   'SSPN'
  4   u16 version (1)
  6   u16 frames
  8   u16 width (a multiple of 8), u16 height
  12  u16 the first colour used (0 or 1: the pad's; 128: the tape's): the menu copies the
      file's own colours from there (16 for a 4-bit file; to 127 for an 8-bit one below 128;
      to 255 until 2026-10-27), so the files share the palettes in any order
  14  u16 frames (1/60 s) a picture shows (0: 3, as the first files)
  16  u16 bits a pixel: 8 (or 0, as the first files), or 4: then the colours are first+1 to
      first+15 (first a multiple of 16) and a pixel is 1-15 of them, the left one in the high bits
  18  14 bytes reserved
  32   256 x u32 0x00BBGGRR (as VDP2's CRAM holds them): the palette, for the tile highlighted
  1056 256 x u32: the same blended toward the tile's colour, for the others
  2080 frames x width x height pixels (0 = transparent: the tile shows)

The frames are made on the tile's colour (home.c TILE_RGB), so their soft edges and the pad's
shadow blend into it; what's left of the tile is colour 0. A smooth frame is rendered at twice
the size and shrunk, for clean edges; the Saturn styles' are rendered at the size (or a half,
--pixel 2) and kept as they are: hard edges, every pixel the pad's or the tile's.
"""

import argparse
import os
import struct
import subprocess
import sys
import tempfile

from PIL import Image

# What each tile's file holds: the Blender script, a frame's size on the Saturn (the tiles are
# 96 px when highlighted), pictures in a turn, frames each shows, the first colour, bits a pixel.
MODELS = {
    "pad": ("pad_blender.py", 88, 72, 48, 4, 1, 8),     # a turn in ~3.2 s (64 x 3 until 2026-10-26)
    "vhs": ("vhs_blender.py", 80, 64, 44, 4, 128, 4),   # ~2.9 s; it floats twice in one
    "rom": ("rom_blender.py", 80, 64, 40, 4, 144, 4),   # ~2.7 s; the Boot Menu tile's
    "multitap": ("multitap_blender.py", 80, 64, 40, 4, 160, 4),   # the Users tile's 6Player (2026-10-26)
    "planet": ("planet_blender.py", 80, 64, 40, 4, 176, 4),   # the Achievements tile's trophy (2026-10-27)
}
# The palette's quantizer, by model: median cut, but for the chip max coverage (median cut spent
# its 15 colours on near-identical greys and dropped the die's few gold pixels), and for the
# planet (median cut made its silver ring gold), and for the tape (its hubs and its window's
# rim crisper).
QUANTIZE = {"rom": Image.Quantize.MAXCOVERAGE, "planet": Image.Quantize.MAXCOVERAGE,
            "vhs": Image.Quantize.MAXCOVERAGE}
QUANT = Image.Quantize.MEDIANCUT
W, H = 88, 72
TILE = (4, 5, 11)                   # home.c TILE_RGB, 5 bits a channel
DIM = 0.45                          # the dimmed palette: this much of the tile's colour
FADE = 8                            # px: the shadow fades out toward the frame's edges
BLENDER = "C:/Program Files/Blender Foundation/Blender 5.0/blender.exe"
HERE = os.path.dirname(os.path.abspath(__file__))


def render(blender, script, folder, count, style, pixel):
    size = (W*2, H*2) if style == "smooth" else (W//pixel, H//pixel)
    cmd = [blender, "-b", "--factory-startup", "-P", os.path.join(HERE, script), "--",
           "--out", os.path.abspath(folder).replace("\\", "/"), "--frames", str(count),
           "--size", "%dx%d" % size, "--style", style]
    print("rendering %d frames with Blender..." % count)
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)


def cram(c):                        # 5 bits a channel, as the Saturn shows them
    return ((c[2] >> 3) << 19) | ((c[1] >> 3) << 11) | ((c[0] >> 3) << 3)


def pack(folder, count, out, style, colors, ticks, first, bits):
    tile = tuple(v << 3 for v in TILE)
    how = Image.LANCZOS if style == "smooth" else Image.NEAREST
    solid = 8 if style == "smooth" else 128          # alpha from which a pixel is the pad's
    rgb, mask = [], []
    for i in range(count):
        im = Image.open(os.path.join(folder, "f%02d.png" % i)).convert("RGBA")
        bg = Image.new("RGBA", im.size, tile + (255,))
        rgb.append(Image.alpha_composite(bg, im).convert("RGB").resize((W, H), how))
        mask.append(im.getchannel("A").resize((W, H), how))

    # One palette for every frame: the frames stacked, up to 255 colours (no dithering: it would
    # shimmer from frame to frame), from colour `first` up (at least 1: 0 is see-through).
    strip = Image.new("RGB", (W, H*count))
    for i, im in enumerate(rgb):
        strip.paste(im, (0, i*H))
    # The files share the palettes: the pad keeps below 128, the tape from there.
    # 4 bits a pixel: 15 colours after `first`.
    base = first+1 if bits == 4 else max(1, first)
    colors = min(colors, 15 if bits == 4 else (128 if base < 128 else 256) - base)
    q = strip.quantize(colors=colors, method=QUANT, dither=Image.Dither.NONE)
    pal = q.getpalette()[:colors*3]
    pal = [tile]*base + [tuple(pal[i*3:i*3+3]) for i in range(len(pal)//3)]
    used = range(base, len(pal))
    pal += [tile]*(256-len(pal))
    dim = [tuple(round(c*(1-DIM) + t*DIM) for c, t in zip(p, tile)) for p in pal]

    # Near the frame's edges the shadow fades out, so it never ends in a straight line.
    px = bytearray(q.tobytes())
    alpha = b"".join(m.tobytes() for m in mask)
    for i in range(len(px)):
        x, y = i % W, i // W % H
        edge = min(x, W-1-x, y, H-1-y)
        if alpha[i] < solid:
            px[i] = 0
        elif edge < FADE and alpha[i] < 160:
            c = rgb[i // (W*H)].getpixel((x, y))
            k = (edge+1) / (FADE+1)
            c = tuple(round(v*k + t*(1-k)) for v, t in zip(c, tile))
            px[i] = min(used, key=lambda j: sum((a-b)**2 for a, b in zip(pal[j], c)))
        else:
            px[i] += base

    if bits == 4:                                    # the colours' numbers in the bank, two a byte
        px = bytes(((a-first if a else 0) << 4) | (b-first if b else 0) for a, b in zip(px[::2], px[1::2]))
    with open(out, "wb") as f:
        f.write(b"SSPN" + struct.pack(">HHHHHHH", 1, count, W, H, first, ticks, bits) + bytes(14))
        f.write(b"".join(struct.pack(">I", cram(c)) for c in pal))
        f.write(b"".join(struct.pack(">I", cram(c)) for c in dim))
        f.write(px)
    print("%s: %d frames of %dx%d, %d bytes" % (out, count, W, H, os.path.getsize(out)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("out")
    ap.add_argument("--model", default="pad", choices=sorted(MODELS))
    ap.add_argument("--frames-from")
    ap.add_argument("--keep")
    ap.add_argument("--blender", default=BLENDER)
    ap.add_argument("--count", type=int)
    ap.add_argument("--style", default="saturn", choices=("saturn", "flat", "smooth"))
    ap.add_argument("--pixel", type=int, default=2, choices=(1, 2))
    ap.add_argument("--colors", type=int, default=32)
    a = ap.parse_args()
    global W, H, QUANT
    script, W, H, count, ticks, first, bits = MODELS[a.model]
    QUANT = QUANTIZE.get(a.model, QUANT)
    count = a.count or count

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    if a.frames_from:
        pack(a.frames_from, count, a.out, a.style, a.colors, ticks, first, bits)
    elif a.keep:
        os.makedirs(a.keep, exist_ok=True)
        render(a.blender, script, a.keep, count, a.style, a.pixel)
        pack(a.keep, count, a.out, a.style, a.colors, ticks, first, bits)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            render(a.blender, script, tmp, count, a.style, a.pixel)
            pack(tmp, count, a.out, a.style, a.colors, ticks, first, bits)


if __name__ == "__main__":
    sys.exit(main())
