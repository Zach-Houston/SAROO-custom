#!/usr/bin/env python3
"""
manualtool: convert game manuals (PDF scans) into the pages the SAROO menu's manual reader shows.

  python manualtool.py --games E:/SAROO/ISO --us "<Game Manuals-USA folder>" \\
                       --jp "<Game Manuals-Japan part1.rar>"            # write E:/SAROO/box/manual
  python manualtool.py --games E:/SAROO/ISO --us <...> --jp <...> --dry-run   # only report matches

--us and --jp each take a zip, a RAR (the first part of a set; read with 7-Zip) or a folder of
PDFs. Needs pypdfium2 and Pillow. Games are grouped as the menu groups them (boxtool's rules:
the alias from aliases.txt, cut off at " (Disc "), and each game gets at most one US and one
Japanese manual.

Matching: a game matches its own region's set by boxtool's rules (exact, "starts with" at a tag
boundary, trailing tags removed, punctuation ignored, then the title without its subtitle). The
other region's set must match the title itself: a subtitle-only match across regions is too
often another game (Clockwork Knight's US release would get the Japanese manual for the second
game). European games have no set of their own, so both sets need a title match.

Pages: a scan wider than one page (a spread, or a fold-out) is cut into as many pages as fit its
width, a US page being 0.6 as wide as tall and a Japanese one square. US manuals read left to
right; Japanese ones right to left, so a spread's right page comes first and the reader turns
pages with Left. Each page is stored at these sizes:
  .ov  overview: fitted into the 320x224 screen
  .z0  320 px wide: the screen's width, so only up and down to scroll
  .z1  512 px wide (body text reads well, English or Japanese)
  .z2  768 px wide, Japanese only (furigana, small print)
A page that is grey (a US scan, usually) keeps 255 grey levels; else it gets its own 255-colour
palette (made at 512 wide), without dithering so text stays crisp, shared by all its sizes (the reader swaps an
enlarged overview for the sharp page without changing colours). Colour 0 is never used: the
reader shows it as transparent, around a page that doesn't fill the screen.

Output, next to the ISO folder (or --out):
  box/manual/<game>/us/manual.idx, p001.ov, p001.z0, p001.z1, p002.ov, ...
  box/manual/<game>/jp/manual.idx, p001.ov, p001.z0, p001.z1, p001.z2, ...
A manual whose manual.idx exists is skipped (it's written last), unless --force.

manual.idx (big-endian):
  0  'SMAN'   4 u16 version (2)   6 u16 pages   8 u8 direction (0 left to right, 1 right to left)
  9  u8 sizes, the overview included (3 US, 4 Japanese)
  10 u16 widths of the zoomed sizes, smallest first: .z0, .z1, .z2 (0 = none)   16..31 reserved
  32 + 16*i, one per page: u16 scan page (1-based)   u8 piece (1.. from the reading start)
     u8 pieces   u16 .ov width   then the heights: .ov, .z0, .z1, .z2 (u16 each; 0 = none)
     (so size n's height is at 6 + 2n)
Page files (.ov .z0 .z1 .z2):
  0  'SPAG'   4 u16 version (1)   6 u16 width (multiple of 8)   8 u16 height
  10 u16 format (2 = 8-bit indexed)   12 u16 colours used   14..31 reserved
  32 palette: 256 x u16 RGB555 (entry 0 unused: 0x0000; the rest have bit 15 set)
  544 pixels: width*height bytes 1..255, row by row
"""

import argparse
import multiprocessing
import os
import struct
import sys
import time

from PIL import Image, ImageStat

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'boxtool'))
from boxtool import (Source, disc_no, find_games, group_name, load_aliases, match,   # noqa: E402
                     regions)

PDF_EXT = ('.pdf',)
GREY_SATURATION = 12          # mean HSV saturation (0..255) below which a page is kept grey
SCREEN_W, SCREEN_H = 320, 224
PAGE_ASPECT = {'us': 0.6, 'jp': 1.0}          # one page's width/height
SIZES = {'us': (320, 512), 'jp': (320, 512, 768)}     # zoomed widths, smallest first
EXT = {320: '.z0', 512: '.z1', 768: '.z2'}
PALETTE_WIDTH = 512                                 # the size each page's palette is made at


def page_count(pdf):
    import pypdfium2 as pdfium
    return len(pdfium.PdfDocument(pdf))


def render_page(pdf, index, width):
    """Page `index` of the PDF (bytes) as an RGB image `width` px wide. Rendered at about twice
    the size and filtered down: the pages are scans, and that keeps small text smooth."""
    import pypdfium2 as pdfium
    page = pdfium.PdfDocument(pdf)[index]
    pw, ph = page.get_size()
    img = page.render(scale=2 * width / pw).to_pil().convert('RGB')
    return img.resize((width, max(1, round(width * ph / pw))), Image.LANCZOS)


def is_grey(img):
    return ImageStat.Stat(img.convert('HSV')).mean[1] < GREY_SATURATION


GREY_INDEX = bytes(1 + v * 254 // 255 for v in range(256))    # grey level -> colour 1..255
SHIFT_INDEX = bytes(range(1, 256)) + bytes([255])              # colour 0..254 -> 1..255


def to_8bit(img, grey=None, palette=None):
    """The page as the Saturn shows it: 255 grey levels for a grey page, else 255 colours (no
    dithering, so text stays crisp): its own, or those of `palette` (a 'P' image from
    shared_palette()). Returns an 'L' or 'P' image."""
    if grey if grey is not None else is_grey(img):
        return img.convert('L')
    if palette is not None:
        return img.quantize(palette=palette, dither=Image.Dither.NONE)
    return img.quantize(255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)


def shared_palette(img8):
    """A palette image with img8's 255 colours, for mapping the page's other sizes onto them.
    Entry 255 repeats entry 254, so a pixel matched to it still shows that colour (the page
    format moves colours up by one and has no room for a 256th)."""
    pal = img8.getpalette()[:765]
    pal += [0] * (765 - len(pal))
    p = Image.new('P', (1, 1))
    p.putpalette(pal + pal[-3:])
    return p


def page_bytes(img8):
    """An 'L' or 'P' image as a page file, its colours moved to 1..255."""
    w, h = img8.size
    if img8.mode == 'L':
        rgb = [(0, 0, 0)] + [((i - 1) * 255 // 254,) * 3 for i in range(1, 256)]
        pixels = img8.tobytes().translate(GREY_INDEX)
        used = 255
    else:
        pal = img8.getpalette()[:765]
        pal += [0] * (765 - len(pal))
        rgb = [(0, 0, 0)] + [tuple(pal[i * 3:i * 3 + 3]) for i in range(255)]
        pixels = img8.tobytes().translate(SHIFT_INDEX)
        used = len(img8.getcolors(256) or []) or 255
    palette = struct.pack('>H', 0) + b''.join(
        struct.pack('>H', 0x8000 | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)) for r, g, b in rgb[1:])
    hdr = b'SPAG' + struct.pack('>HHHHH', 1, w, h, 2, used) + bytes(18)
    return hdr + palette + pixels


def write(path, data):
    with open(path + '.part', 'wb') as f:
        f.write(data)
    os.replace(path + '.part', path)


def fit8(w, h, box_w, box_h):
    """Size of a w x h image fitted into box_w x box_h, its width a multiple of 8."""
    k = min(box_w / w, box_h / h)
    fw = max(8, min(box_w // 8 * 8, round(w * k / 8) * 8))
    return fw, max(1, min(box_h, round(fw * h / w)))


def convert_manual(job):
    """One manual: (pdf bytes, output folder, 'us' or 'jp'). Returns (pages, bytes written)."""
    import pypdfium2 as pdfium
    pdf, out, lang = job
    os.makedirs(out, exist_ok=True)
    doc = pdfium.PdfDocument(pdf)
    sizes = SIZES[lang]
    rtl = (lang == 'jp')
    entries, total = [], 0
    for si in range(len(doc)):
        pw, ph = doc[si].get_size()
        pieces = max(1, round((pw / ph) / PAGE_ASPECT[lang]))
        # Render once, two pixels per pixel of the largest size, and cut it into its pages.
        big = doc[si].render(scale=2 * max(sizes) * pieces / pw).to_pil().convert('RGB')
        order = range(pieces - 1, -1, -1) if rtl else range(pieces)
        for k, piece in enumerate(order):
            x0, x1 = big.width * piece // pieces, big.width * (piece + 1) // pieces
            img = big.crop((x0, 0, x1, big.height))
            n = len(entries) + 1
            base = os.path.join(out, 'p%03d' % n)
            ref = img.resize((PALETTE_WIDTH, max(1, round(PALETTE_WIDTH * img.height / img.width))), Image.LANCZOS)
            grey = is_grey(ref)
            ref_8 = to_8bit(ref, grey)
            pal = None if grey else shared_palette(ref_8)
            ow, oh = fit8(img.width, img.height, SCREEN_W, SCREEN_H)
            heights = []
            for ext, (w, h) in [('.ov', (ow, oh))] + [(EXT[s], (s, round(s * img.height / img.width))) for s in sizes]:
                data = page_bytes(ref_8 if w == PALETTE_WIDTH and ext != '.ov' else
                                  to_8bit(img.resize((w, h), Image.LANCZOS), grey, pal))
                write(base + ext, data)
                total += len(data)
                heights.append(h)
            heights += [0] * (4 - len(heights))
            entries.append(struct.pack('>HBBHHHHHH', si + 1, k + 1, pieces, ow, *heights, 0))
    widths = list(sizes) + [0] * (3 - len(sizes))
    idx = b'SMAN' + struct.pack('>HHBBHHH', 2, len(entries), 1 if rtl else 0, 1 + len(sizes), *widths) + \
        bytes(16) + b''.join(entries)
    write(os.path.join(out, 'manual.idx'), idx)
    return len(entries), total + len(idx)


# The reader reads a zoomed page into 0xCC000 bytes (manual.c MAN_Z_MAX), header and palette
# included; a tall image's largest size is narrowed to fit.
Z_MAX_BYTES = 0xcc000 - 544


def write_image_doc(img, out, widths=(320, 512, 768), ov_h=None):
    """One image (a box's back, front or a disc: PIL image) as a one-page document in `out`, in
    the manual format: manual.idx, p001.ov and p001.z0/.z1/.z2 at `widths` (the last narrowed so
    it fits the reader's buffer). Transparent pixels (alpha < 128) become colour 0, which the
    reader shows as see-through. Returns the bytes written.
    ov_h: the overview's height, about the size the menu draws the image at (its zoom starts
    from there): the case's 176 px, 144 for a square case. NBG1's bitmap is 256 rows and wraps,
    so an overview shrunk on screen would show its top again under itself. Default: fitted to
    the screen."""
    os.makedirs(out, exist_ok=True)
    alpha = img.mode in ('RGBA', 'LA') or (img.mode == 'P' and 'transparency' in img.info)
    if alpha:
        img = img.convert('RGBA')
        mask_src = img.getchannel('A')
    img = img.convert('RGB')
    sizes = []
    for w in widths:
        if w * round(w * img.height / img.width) > Z_MAX_BYTES:
            w = int((Z_MAX_BYTES * img.width / img.height) ** 0.5) // 8 * 8
            while w * round(w * img.height / img.width) > Z_MAX_BYTES:
                w -= 8
        sizes.append(w)
    ref = img.resize((PALETTE_WIDTH, max(1, round(PALETTE_WIDTH * img.height / img.width))), Image.LANCZOS)
    grey = is_grey(ref)
    ref_8 = to_8bit(ref, grey)
    pal = None if grey else shared_palette(ref_8)
    ow, oh = fit8(img.width, img.height, SCREEN_W, ov_h or SCREEN_H)
    heights, total = [], 0
    for ext, (w, h) in [('.ov', (ow, oh))] + [(e, (s, round(s * img.height / img.width)))
                                               for e, s in zip(('.z0', '.z1', '.z2'), sizes)]:
        img8 = to_8bit(img.resize((w, h), Image.LANCZOS), grey, pal)
        data = bytearray(page_bytes(img8))
        if alpha:
            mask = mask_src.resize((w, h), Image.LANCZOS).tobytes()
            for i, a in enumerate(mask):
                if a < 128:
                    data[544 + i] = 0
        write(os.path.join(out, 'p001' + ext), bytes(data))
        total += len(data)
        heights.append(h)
    heights += [0] * (4 - len(heights))
    widths3 = sizes + [0] * (3 - len(sizes))
    idx = b'SMAN' + struct.pack('>HHBBHHH', 2, 1, 0, 1 + len(sizes), *widths3) + bytes(16) + \
        struct.pack('>HBBHHHHHH', 1, 1, 1, ow, *heights, 0)
    write(os.path.join(out, 'manual.idx'), idx)
    return total + len(idx)


def home_set(title):
    """'us' or 'jp': the set of the game's own region; None for other regions."""
    r = regions(title)
    if 'Japan' in r:
        return 'jp'
    if r & {'USA', 'Brazil'}:
        return 'us'
    return None


def find_manual(src, group, title, home):
    """The manual's name in src, or None. home: src is the game's own region's set."""
    if home:
        return src.find(group) or src.find(title)
    names = list(src.items)
    return match(group, names) or match(title, names)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--games', required=True, help='SAROO ISO folder')
    ap.add_argument('--us', help='US manuals: zip, RAR (first part) or folder of PDFs')
    ap.add_argument('--jp', help='Japanese manuals (as --us)')
    ap.add_argument('--out', help='output folder (default: box/manual next to the ISO folder)')
    ap.add_argument('--aliases', help='alias file (default: aliases.txt next to the --games folder)')
    ap.add_argument('--force', action='store_true', help='convert even if the manual is there')
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1), help='parallel conversions')
    ap.add_argument('--dry-run', action='store_true', help='only report the matches')
    args = ap.parse_args()
    if not (args.us or args.jp):
        ap.error('give --us, --jp or both')

    aliases = load_aliases(args.games, args.aliases)
    groups = {}
    for game in find_games(args.games):
        title = aliases.get(game, game)
        groups.setdefault(group_name(title), []).append(title)

    sets = {k: Source(p, PDF_EXT) for k, p in (('us', args.us), ('jp', args.jp)) if p}
    found = {}                            # group -> {'us': name, 'jp': name}
    cross = []
    for g, ts in sorted(groups.items()):
        title = min(ts, key=lambda x: (disc_no(x) or 0, x))
        home = home_set(title)
        found[g] = {}
        for k, src in sets.items():
            m = find_manual(src, g, title, k == home)
            if m:
                found[g][k] = m
                if k != home:
                    cross.append((g, k, m))

    n = len(found)
    has = {k: sum(1 for f in found.values() if k in f) for k in ('us', 'jp')}
    print('%d games: US manual %d, Japanese %d, both %d, none %d' % (
        n, has['us'], has['jp'], sum(1 for f in found.values() if len(f) == 2),
        sum(1 for f in found.values() if not f)))
    for g, f in found.items():
        print('  %-5s %s' % ('+'.join(k.upper() for k in ('us', 'jp') if k in f) or '-', g))
        for k in ('us', 'jp'):
            if k in f and f[k] != g:
                print('          %s: %s' % (k.upper(), f[k]))
    if cross:
        print('\nFrom the other region (check these are the same game):')
        for g, k, m in cross:
            print('  %s  ->  %s: %s' % (g, k.upper(), m))
    if args.dry_run:
        return

    out = args.out or os.path.join(os.path.dirname(os.path.abspath(args.games)), 'box', 'manual')
    todo = [(g, k, m) for g, f in found.items() for k, m in f.items()
            if args.force or not os.path.exists(os.path.join(out, g, k, 'manual.idx'))]
    print('\nconverting %d manuals (%d already there) with %d jobs' % (
        len(todo), sum(len(f) for f in found.values()) - len(todo), args.jobs))
    for k, src in sets.items():
        src.fetch({m for _, kk, m in todo if kk == k})
    jobs = [(sets[k].data(m), os.path.join(out, g, k), k) for g, k, m in todo]
    for src in sets.values():
        src.close()
    start, pages, size = time.time(), 0, 0
    with multiprocessing.Pool(args.jobs) as pool:
        for (g, k, m), (p, b) in zip(todo, pool.imap(convert_manual, jobs)):
            pages, size = pages + p, size + b
            print('  %s %s: %d pages, %.1f MB' % (k.upper(), g, p, b / 1e6), flush=True)
    print('wrote %d pages, %.0f MB, in %.0f s, to %s' % (pages, size / 1e6, time.time() - start, out))


if __name__ == '__main__':
    main()
