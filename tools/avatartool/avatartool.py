#!/usr/bin/env python3
"""Make user avatars for the SAROO menu's profiles: /SAROO/users/avatars/<name>.img and avatars.txt.

  python tools/avatartool/avatartool.py <pictures or a folder>... --out E:/SAROO/users/avatars
  python tools/avatartool/avatartool.py my-icons --out out/SAROO/users/avatars --size 96

Each PNG/JPG (any size) becomes a square .img (boxtool's format, RGB555; transparent where the
picture is, bit 15 clear): cropped to the middle square and scaled to --size (96). The name is
the file's, lower-case, letters, digits, - and _ only (what profiles.txt stores). avatars.txt
lists the names, one a line: the profiles app can't list a folder, so it reads this.

Each also gets a <name>.ico: the main menu's small round user icon (home.c), 32x32 at 4 bits a
pixel, 15 colours and transparent, cut to a circle with a thin light ring, so VDP1 draws it as
one 16-colour sprite (512 bytes of its VRAM: all the main menu has left).
  .ico (big-endian): 0 'SICO'   4 u16 width (32)   6 u16 height (32)
  8  16 x u16 RGB555 (entry 0 unused: pixel 0 is transparent)
  40 width*height/2 bytes, two pixels a byte, the left one in the high nibble
"""

import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'boxtool'))
from PIL import Image, ImageDraw
from boxtool import write_img

ICO_SIZE = 32


def write_ico(dst, img):
    """img RGBA (any size) -> the round 16-colour icon."""
    s = ICO_SIZE
    im = img.resize((s, s), Image.LANCZOS)
    # the ring and the cut: drawn 4x and scaled down for smooth edges
    big = s*4
    mask = Image.new('L', (big, big), 0)
    ImageDraw.Draw(mask).ellipse((2, 2, big-3, big-3), fill=255)
    ring = Image.new('L', (big, big), 0)
    ImageDraw.Draw(ring).ellipse((2, 2, big-3, big-3), outline=255, width=6)
    mask = mask.resize((s, s), Image.LANCZOS)
    ring = ring.resize((s, s), Image.LANCZOS)
    rgb = Image.new('RGB', (s, s), (16, 18, 34))        # under a see-through picture
    rgb.paste(im, (0, 0), im)
    rgb.paste(Image.new('RGB', (s, s), (214, 220, 236)), (0, 0), ring)
    q = rgb.quantize(colors=15, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = q.getpalette()[:45]
    px = q.load()
    mk = mask.load()
    pix = bytearray()
    for y in range(s):
        for x in range(0, s, 2):
            a = px[x, y]+1 if mk[x, y] >= 128 else 0
            b = px[x+1, y]+1 if mk[x+1, y] >= 128 else 0
            pix.append((a << 4) | b)
    entries = [0] + [0x8000 | ((pal[i*3+2] >> 3) << 10) | ((pal[i*3+1] >> 3) << 5) | (pal[i*3] >> 3)
                     for i in range(15)]
    with open(dst + '.part', 'wb') as f:
        f.write(b'SICO' + struct.pack('>HH', s, s) + struct.pack('>16H', *entries) + pix)
    os.replace(dst + '.part', dst)


def clean_name(path):
    stem = os.path.splitext(os.path.basename(path))[0].lower()
    return re.sub(r'[^a-z0-9_-]+', '_', stem).strip('_')[:11] or 'avatar'


def convert(src, dst, size):
    im = Image.open(src).convert('RGBA')
    w, h = im.size
    s = min(w, h)
    im = im.crop(((w-s)//2, (h-s)//2, (w-s)//2+s, (h-s)//2+s))
    write_ico(os.path.splitext(dst)[0] + '.ico', im)
    if s != size:
        im = im.resize((size, size), Image.LANCZOS)
    write_img(dst, im, alpha=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('inputs', nargs='+', help='picture files or folders of them')
    ap.add_argument('--out', required=True, help='the avatars folder (made if missing)')
    ap.add_argument('--size', type=int, default=96, help='the square size (default 96; a multiple of 8)')
    args = ap.parse_args()
    if args.size % 8 or args.size < 16:
        sys.exit('--size must be a multiple of 8')

    files = []
    for inp in args.inputs:
        if os.path.isdir(inp):
            files += sorted(os.path.join(inp, f) for f in os.listdir(inp)
                            if f.lower().endswith(('.png', '.jpg', '.jpeg', '.bmp', '.gif', '.webp')))
        else:
            files.append(inp)
    if not files:
        sys.exit('no pictures')
    os.makedirs(args.out, exist_ok=True)

    names = []
    for f in files:
        name = clean_name(f)
        k = 2
        while name in names:
            name = f'{clean_name(f)[:9]}{k}'
            k += 1
        convert(f, os.path.join(args.out, name + '.img'), args.size)
        names.append(name)
        print(f'{name}.img, {name}.ico  <- {f}')
    with open(os.path.join(args.out, 'avatars.txt'), 'w', newline='\n') as fp:
        fp.write('# SAROO user avatars: one name a line, <name>.img in this folder\n')
        fp.write(''.join(n + '\n' for n in names))
    print(f'{len(names)} avatars, {args.size}x{args.size}, in {args.out}')


if __name__ == '__main__':
    main()
