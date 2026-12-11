#!/usr/bin/env python3
"""
boxtool: convert box and disc scans into the images the SAROO menu draws.

  python boxtool.py --games E:/SAROO/ISO --fronts <Boxes-2D zip> --backs <Boxes-Back part1.rar> \\
                    --discs <Game Media-2D part1.rar>                 # write E:/SAROO/box/{front,back,disc}
  python boxtool.py --games E:/SAROO/ISO --fronts <...> --dry-run     # only report matches

Each of --fronts, --backs, --spines, --discs, --shots is optional and takes a zip, a RAR (the first part of a
multi-part set; read with 7-Zip) or a folder of images. Nothing is unpacked into the output:
RAR members the games need go to a temporary folder for the run. Each can be given more than
once, best set first: an exact name in any set wins, then a near match of the game's region
(the first set with one), then any near match. A set that numbers a game's discs from 1 where
the game's own start at 0 (Enemy Zero's opening disc) is read one disc on.

  python boxtool.py --games E:/SAROO/ISO --force --discs "<USA set>" --discs "<Japan set>" \\
                    --discs "<Europe set>" --discs "<old set>"

Games are grouped the way the menu groups them: by name (the alias from aliases.txt if there
is one, else the folder name) cut off at " (Disc ". Output, next to the ISO folder:
  box/front/<game>.img        one per game, from its lowest disc's scan (the carousel)
  box/back/<game>.img         one per game (the open-box view's back)
  box/spine/<game>.img        one per game (the carousel's case edges, the open-box view's flip)
  box/disc/<disc title>.img   one per disc, named by the disc's own name, e.g.
                              "Panzer Dragoon Saga (USA) (Disc 3).img", "Astal (USA).img"
  box/shot/<game>.img         one per game, a gameplay screenshot (EmuMovies' "Snaps-Gameplay"),
                              from its lowest disc's: the grid view shows it until the video
                              plays. 128x96, 8-bit (format 2, below), 12.8 KB
With --zoom, also the zoom images the open-box view shows with X, from the full-size scans, in
manualtool's page format (a one-page document: manual.idx, p001.ov, p001.z0, .z1, .z2):
  box/zoom/<game>/front/, back/     320, 512 and 768 wide (narrower for a tall image: the
                                    reader's buffer is 0xCC000 bytes); the overview the case's
                                    size on screen, 176 tall (144 for a square case)
  box/zoom/<disc title>/disc/       224 (the screen's height), 448 and 768 across; overview 112

Matching: snaptool's rules (exact, "starts with" at a tag boundary, trailing tags removed,
title ignoring punctuation), then the title without its subtitle when that's unique, preferring
the same disc number.

--match "GAME=NAME" looks a game up under another name (it keeps its own for the files), for a
game a set has only under another release's name, e.g.
  --match "Shinobi-X - Shin Shinobi Den (Europe)=Shin Shinobi Den (Japan)"
A disc is looked up by its own name, then, if no set has it, by a --match given for that name:
a one-disc game's --match covers its disc too (a game of several discs needs one per disc,
"Game (Disc 2)=...").
A front from Robin55's USA "2D Boxes" set (rendered in a plastic case) is cut out of the case
first (uncase()). Without --force only missing images are written, so a set given after a run
fills just the gaps.

With --thumbs, box/thumbs.bin: every box/front/<game>.img (in the output folder) shrunk for the
grid view, in one file the menu reads whole:
  0  'STHM'   4 u16 version (1)   6 u16 count   8..15 reserved
  16 + 8*i, sorted by hash: u32 FNV-1a 32 of the game's name (the .img's, UTF-8)   u32 offset
  at each offset: u16 width, u16 height, then width*height u16 RGB555 (bit 15 set)
A tall case (a US long box) is 32x50, a square one (a Japanese jewel case) 40x40.

.img format (big-endian):
  0  'SIMG'          4  u16 version (1)    6  u16 width (multiple of 8)    8  u16 height
  10 u16 format (1 = RGB555, 2 = 8-bit)    12 u32 tint of the top half, 0xRRGGBB
  16 u32 tint of the bottom half           20 u16 spines: the scan's width/height * 4096
  22..31 reserved
  32 pixels: width*height u16, bit 15 set = opaque, 0x0000 = transparent
     (format 2: a palette of 256 u16 RGB555, then width*height u8; no tints)
Fronts and backs fit the menu's 48 KB texture slot (a US front is 120x185, a Japanese one
152x152). Discs are 96x96 with a transparent surround and centre hole. Spines are 176 high
and as wide as their shape (a multiple of 8: 16 for a US long box, 8 for a jewel case); the
true shape is in the header, for the case's thickness.
"""

import argparse
import io
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'snaptool'))
from snaptool import find_games, load_aliases, match, title_key   # noqa: E402

SLOT_PIXELS = 0xc000 // 2       # the menu's VDP1 texture slot, in RGB555 pixels
DISC_SIZE = 96
SPINE_H = 176
IMAGE_EXT = ('.jpg', '.jpeg', '.png')
SEVENZIP = shutil.which('7z') or r'C:\Program Files\7-Zip\7z.exe'


def group_name(title):
    """The menu's grouping key: the name cut off at " (Disc "."""
    i = title.find(' (Disc ')
    return title[:i].rstrip() if i >= 0 else title


REGIONS = {'USA', 'Japan', 'Europe', 'Brazil', 'Korea', 'Asia', 'Taiwan', 'Germany', 'France', 'Spain',
           'Italy', 'UK', 'Australia'}


def disc_no(name):
    """The (Disc N) number, or None."""
    m = re.search(r'\(Disc (\d+)\)', name)
    return int(m.group(1)) if m else None


def renumber(name, d):
    return re.sub(r'\(Disc \d+\)', '(Disc %d)' % d, name, count=1)


def regions(name):
    """The regions in the first region tag, e.g. {'USA', 'Brazil'}; empty if none."""
    for tag in re.findall(r'\(([^()]*)\)', name):
        r = {t.strip() for t in tag.split(',')} & REGIONS
        if r:
            return r
    return set()


def short_key(name):
    title = re.split(r'\s[\(\[]', name, maxsplit=1)[0]
    return title_key(re.split(r'\s+-\s+|:\s*', title, maxsplit=1)[0])


class Source:
    """Images (or files with other extensions) by name without extension, from a zip, a RAR or
    a folder."""
    def __init__(self, path, exts=IMAGE_EXT):
        self.path = path
        self.exts = exts
        self.kind = 'zip' if zipfile.is_zipfile(path) else 'rar' if path.lower().endswith('.rar') else 'dir'
        self.items = {}
        self.tmp = None
        if self.kind == 'zip':
            self.zip = zipfile.ZipFile(path)
            for info in self.zip.infolist():
                self._add(info.filename, info)
        elif self.kind == 'rar':
            out = subprocess.run([SEVENZIP, 'l', '-ba', '-slt', '-sccUTF-8', path], capture_output=True,
                                 check=True).stdout.decode('utf-8', 'replace')
            for line in out.splitlines():
                if line.startswith('Path = '):
                    self._add(line[7:], line[7:])
        else:
            for f in os.listdir(path):
                self._add(f, os.path.join(path, f))
        self.by_short = {}
        for n in self.items:
            self.by_short.setdefault(short_key(n), []).append(n)

    def _add(self, member, ref):
        base = member.replace('\\', '/').rsplit('/', 1)[-1]
        stem, ext = os.path.splitext(base)
        if ext.lower() in self.exts:
            self.items[stem] = ref

    def fetch(self, names):
        """Unpack the RAR members for these names into a temporary folder, in one 7-Zip run."""
        if self.kind != 'rar' or not names:
            return
        self.tmp = tempfile.mkdtemp(prefix='boxtool_')
        lst = os.path.join(self.tmp, 'list.txt')
        with open(lst, 'w', encoding='utf-8') as f:
            for n in names:
                f.write(self.items[n] + '\n')
        subprocess.run([SEVENZIP, 'e', '-y', '-scsUTF-8', '-o' + os.path.join(self.tmp, 'x'), self.path, '@' + lst],
                       capture_output=True, check=True)

    def open(self, name):
        return Image.open(io.BytesIO(self.data(name)))

    def data(self, name):
        item = self.items[name]
        if self.kind == 'zip':
            data = self.zip.read(item)
        elif self.kind == 'rar':
            data = open(os.path.join(self.tmp, 'x', item.replace('\\', '/').rsplit('/', 1)[-1]), 'rb').read()
        else:
            data = open(item, 'rb').read()
        return data

    def close(self):
        if self.tmp:
            shutil.rmtree(self.tmp, ignore_errors=True)

    def find(self, name, same_disc=False):
        """Best image for a game name, or None. same_disc: a scan of another disc of the game
        doesn't count (a disc must not show another disc's label)."""
        m = self._find(name)
        dn, dm = disc_no(name), (disc_no(m) if m else None)
        if m and same_disc and dn is not None and dm is not None and dm != dn:
            return None
        return m

    def _find(self, name):
        names = list(self.items)
        m = match(name, names)
        if m:
            return m
        cands = self.by_short.get(short_key(name), [])
        if not cands:
            return None
        titles = {title_key(re.split(r'\s[\(\[]', c, maxsplit=1)[0]) for c in cands}
        if len(titles) != 1:              # several different games share the short title
            return None
        d = disc_no(name)
        same = [c for c in cands if disc_no(c) == d] or [c for c in cands if disc_no(c) in (None, 0, 1)] or cands
        return min(same, key=len)


class Sources:
    """Several sets of one kind, best first. A match is (set index, image name).
    zero_games: groups whose discs are numbered from 0."""
    def __init__(self, paths, zero_games=()):
        self.srcs = [Source(p) for p in paths]
        self.zero_games = set(zero_games)

    def _wanted(self, src, name):
        """The name to look for in this set: one disc on if the set counts this game from 1."""
        d = disc_no(name)
        if d is None or group_name(name) not in self.zero_games:
            return name
        m = src.find(renumber(name, 0), same_disc=True)
        return name if m and disc_no(m) == 0 else renumber(name, d + 1)

    def find(self, name, same_disc=False):
        wanted = [self._wanted(src, name) for src in self.srcs]
        for i, src in enumerate(self.srcs):       # the exact name, in any set
            if wanted[i] in src.items:
                return (i, wanted[i])
        near = [(i, src.find(wanted[i], same_disc)) for i, src in enumerate(self.srcs)]
        near = [(i, m) for i, m in near if m]
        want = regions(name)
        same = [(i, m) for i, m in near if not want or not regions(m) or want & regions(m)]
        return (same or near or [None])[0]

    def label(self, match, wanted):
        i, m = match
        text = '' if m == wanted else '   <- ' + m
        return text + ('   [set %d]' % (i + 1) if len(self.srcs) > 1 else '')

    def fetch(self, matches):
        for i, src in enumerate(self.srcs):
            src.fetch(sorted({m for j, m in matches if j == i}))

    def open(self, match):
        return self.srcs[match[0]].open(match[1])

    def close(self):
        for src in self.srcs:
            src.close()


def fit(w, h):
    """Largest texture with the image's shape that fits a slot; width a multiple of 8."""
    best = (8, 8)
    for tw in range(8, 257, 8):
        th = round(tw * h / w)
        if 1 <= th <= 255 and tw * th <= SLOT_PIXELS and tw * th > best[0] * best[1]:
            best = (tw, th)
    return best


def tint(img):
    """Average colour of the top and bottom halves, as 0xRRGGBB."""
    out = []
    for box in ((0, 0, img.width, img.height // 2), (0, img.height // 2, img.width, img.height)):
        r, g, b = img.crop(box).resize((1, 1), Image.BOX).getpixel((0, 0))[:3]
        out.append((r << 16) | (g << 8) | b)
    return out


def write_img(dst, img, alpha=False, aspect=0):
    """img (RGB or RGBA, final size) -> .img. With alpha, pixels under 50% become transparent.
    aspect: a spine's true width/height * 4096."""
    tw, th = img.size
    top, bot = tint(img.convert('RGB')) if not alpha else (0, 0)
    px = img.load()
    pix = bytearray()
    for y in range(th):
        for x in range(tw):
            p = px[x, y]
            if alpha and p[3] < 128:
                pix += b'\0\0'
            else:
                r, g, b = p[:3]
                pix += struct.pack('>H', 0x8000 | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3))
    hdr = b'SIMG' + struct.pack('>HHHHIIH', 1, tw, th, 1, top, bot, aspect) + bytes(10)
    with open(dst + '.part', 'wb') as f:
        f.write(hdr + pix)
    os.replace(dst + '.part', dst)


# Robin55's USA "2D Boxes" set draws each front inside a plastic long box: one template, 822x1208,
# its corners transparent, the cover at CASE_ART within it, squeezed across (compared with a flat
# scan of the same cover, a squeezed scan matches; one with an edge cut off doesn't). The menu
# draws its own case, so uncase() cuts the cover out and gives it a US cover's shape back.
CASE_SIZE = (822, 1208)
CASE_ART = (127, 30, 797, 1182)
US_COVER_ASPECT = 935 / 1440          # width/height of a flat US long-box front scan


def uncase(img):
    """A front: the cover alone, if it's one of those rendered cases; else as it is."""
    if img.size != CASE_SIZE or img.mode != 'RGBA' or img.getpixel((2, 2))[3] >= 128:
        return img
    art = img.convert('RGB').crop(CASE_ART)
    return art.resize((round(art.height * US_COVER_ASPECT), art.height), Image.LANCZOS)


def convert_box(img, dst):
    img = img.convert('RGB')
    write_img(dst, img.resize(fit(img.width, img.height), Image.LANCZOS))


def convert_spine(img, dst):
    img = img.convert('RGB')
    if img.width > img.height:            # scanned lying down
        img = img.rotate(-90, expand=True)
    aspect = img.width / img.height
    tw = min(64, max(8, round(aspect * SPINE_H / 8) * 8))
    write_img(dst, img.resize((tw, SPINE_H), Image.LANCZOS), aspect=min(65535, round(aspect * 4096)))


SHOT_SIZE = (128, 96)          # the grid view's video box; Saturn screens are 4:3 whatever their pixels


def convert_shot(img, dst):
    """A gameplay screenshot -> 8-bit .img (format 2) at SHOT_SIZE."""
    img = img.convert('RGB').resize(SHOT_SIZE, Image.LANCZOS)
    q = img.quantize(256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG)
    pal = (q.getpalette() or [])[:768]
    pal += [0] * (768 - len(pal))
    pix = b''.join(struct.pack('>H', 0x8000 | ((pal[i + 2] >> 3) << 10) | ((pal[i + 1] >> 3) << 5) | (pal[i] >> 3))
                   for i in range(0, 768, 3))
    hdr = b'SIMG' + struct.pack('>HHHHIIH', 1, SHOT_SIZE[0], SHOT_SIZE[1], 2, 0, 0, 0) + bytes(10)
    with open(dst + '.part', 'wb') as f:
        f.write(hdr + pix + q.tobytes())
    os.replace(dst + '.part', dst)


def convert_disc(img, dst):
    img = img.convert('RGBA')
    write_img(dst, img.resize((DISC_SIZE, DISC_SIZE), Image.LANCZOS), alpha=True)


# --zoom: per kind, the zoomed widths, and the overview's height (about the size the menu draws
# it at: the zoom starts from there) for a tall image and for a square one.
ZOOM_KINDS = {'front': ((320, 512, 768), 176, 144), 'back': ((320, 512, 768), 176, 144),
              'disc': ((224, 448, 768), 112, 112)}


def run(kind, src, jobs, out, force, dry_run, zoom_out=None):
    """jobs: [(output name, name to match, or a tuple of names to try in turn)]. Prints a report,
    converts unless dry_run. zoom_out: also write the zoom images under it (box/zoom), for
    ZOOM_KINDS."""
    def look(names):
        for n in names if isinstance(names, tuple) else (names,):
            m = src.find(n, same_disc=(kind == 'disc'))
            if m:
                return m
        return None
    found = [(o, look(n)) for o, n in jobs]
    hits = [(o, m) for o, m in found if m]
    print('%s: %d of %d found' % (kind, len(hits), len(jobs)))
    for o, m in found:
        print('  [%s] %s%s' % (kind if m else 'none', o, src.label(m, o) if m else ''))
    if dry_run:
        return
    os.makedirs(out, exist_ok=True)
    todo = [(o, m) for o, m in hits if force or not os.path.exists(os.path.join(out, o + '.img'))]
    ztodo = []
    if zoom_out and kind in ZOOM_KINDS:
        ztodo = [(o, m) for o, m in hits
                 if force or not os.path.exists(os.path.join(zoom_out, o, kind, 'manual.idx'))]
    src.fetch({m for _, m in todo + ztodo})
    for o, m in todo:
        conv = {'disc': convert_disc, 'spine': convert_spine, 'shot': convert_shot}.get(kind, convert_box)
        img = src.open(m)
        conv(uncase(img) if kind == 'front' else img, os.path.join(out, o + '.img'))
    if ztodo:
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'manualtool'))
        from manualtool import write_image_doc
        zbytes = 0
        widths, tall_h, square_h = ZOOM_KINDS[kind]
        for o, m in ztodo:
            img = src.open(m)
            if kind == 'front':
                img = uncase(img)
            zbytes += write_image_doc(img, os.path.join(zoom_out, o, kind), widths,
                                      ov_h=tall_h if img.height > img.width * 6 // 5 else square_h)
        print('%s zoom: wrote %d (%.1f MB), already there %d, to %s' %
              (kind, len(ztodo), zbytes / 1e6, len(hits) - len(ztodo), zoom_out))
    src.close()
    print('%s: wrote %d, already there %d, to %s' % (kind, len(todo), len(hits) - len(todo), out))


THUMB_TALL = (32, 50)          # the grid view's box: a US long box ...
THUMB_SQUARE = (40, 40)        # ... a Japanese jewel case


def fnv1a(name):
    """FNV-1a 32 of a name's UTF-8 bytes (the menu hashes the game's name the same way)."""
    h = 0x811c9dc5
    for b in name.encode('utf-8'):
        h = ((h ^ b) * 0x01000193) & 0xffffffff
    return h


def read_img(path):
    """A .img back as an RGB image."""
    with open(path, 'rb') as f:
        data = f.read()
    w, h = struct.unpack('>HH', data[6:10])
    px = struct.unpack('>%dH' % (w * h), data[32:32 + w * h * 2])
    img = Image.new('RGB', (w, h))
    img.putdata([((p & 31) << 3, ((p >> 5) & 31) << 3, ((p >> 10) & 31) << 3) for p in px])
    return img


def write_thumbs(out):
    """box/thumbs.bin from box/front/*.img (format above). Returns how many."""
    folder = os.path.join(out, 'front')
    entries = []
    for f in sorted(os.listdir(folder)):
        if not f.endswith('.img'):
            continue
        img = read_img(os.path.join(folder, f))
        size = THUMB_SQUARE if img.width * 10 >= img.height * 9 else THUMB_TALL
        t = img.resize(size, Image.LANCZOS)
        pix = b''.join(struct.pack('>H', 0x8000 | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3))
                       for r, g, b in t.getdata())
        entries.append((fnv1a(f[:-4]), f[:-4], struct.pack('>HH', *size) + pix))
    entries.sort()
    for a, b in zip(entries, entries[1:]):
        if a[0] == b[0]:
            raise SystemExit('thumbs: %r and %r have the same hash' % (a[1], b[1]))
    index, body, off = b'', b'', 16 + 8 * len(entries)
    for h, _, data in entries:
        index += struct.pack('>II', h, off + len(body))
        body += data
    dst = os.path.join(out, 'thumbs.bin')
    with open(dst + '.part', 'wb') as f:
        f.write(b'STHM' + struct.pack('>HH', 1, len(entries)) + bytes(8) + index + body)
    os.replace(dst + '.part', dst)
    print('thumbs: %d games, %d KB, to %s' % (len(entries), (16 + len(index) + len(body)) // 1024, dst))
    return len(entries)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--games', required=True, help='SAROO ISO folder')
    ap.add_argument('--fronts', action='append', help='box-front scans: zip, RAR (first part) or folder; '
                    'repeat for more sets, best first')
    ap.add_argument('--backs', action='append', help='box-back scans (as --fronts)')
    ap.add_argument('--spines', action='append', help='box-spine scans (as --fronts)')
    ap.add_argument('--discs', action='append', help='disc scans (as --fronts)')
    ap.add_argument('--shots', action='append', help='gameplay screenshots, for the grid view (as --fronts)')
    ap.add_argument('--out', help='output folder (default: box/ next to the ISO folder)')
    ap.add_argument('--aliases', help='alias file (default: aliases.txt next to the --games folder)')
    ap.add_argument('--force', action='store_true', help='convert even if the .img exists')
    ap.add_argument('--zoom', action='store_true', help='also write the zoom images (box/zoom) for '
                    'fronts, backs and discs')
    ap.add_argument('--match', action='append', default=[], metavar='GAME=NAME',
                    help='look a game (its box name) up in the scan sets as NAME instead (e.g. a game '
                    'the sets know only by another release\'s name); repeatable')
    ap.add_argument('--thumbs', action='store_true', help='also write box/thumbs.bin (the grid view\'s '
                    'boxes) from box/front, after any --fronts')
    ap.add_argument('--dry-run', action='store_true', help='only report the matches')
    args = ap.parse_args()
    if not (args.fronts or args.backs or args.spines or args.discs or args.shots or args.thumbs):
        ap.error('give at least one of --fronts, --backs, --spines, --discs, --shots, --thumbs')

    aliases = load_aliases(args.games, args.aliases)
    groups = {}                           # group name -> titles of its discs
    for game in find_games(args.games):
        title = aliases.get(game, game)
        groups.setdefault(group_name(title), []).append(title)
    print('%d games (%d folders)' % (len(groups), sum(len(t) for t in groups.values())))

    out = args.out or os.path.join(os.path.dirname(os.path.abspath(args.games)), 'box')
    per_game = [(g, min(t, key=lambda x: (disc_no(x) or 0, x))) for g, t in sorted(groups.items())]
    matches = dict(m.split('=', 1) for m in args.match)
    per_game = [(g, matches.get(g, t)) for g, t in per_game]
    zero = [g for g, t in groups.items() if any(disc_no(x) == 0 for x in t)]
    per_disc = [(t, (t, matches[t]) if t in matches else t) for t in sorted({t for ts in groups.values() for t in ts})]
    for kind, paths, jobs in (('front', args.fronts, per_game), ('back', args.backs, per_game),
                              ('spine', args.spines, per_game), ('disc', args.discs, per_disc),
                              ('shot', args.shots, per_game)):
        if paths:
            run(kind, Sources(paths, zero if kind == 'disc' else ()), jobs, os.path.join(out, kind), args.force,
                args.dry_run, os.path.join(out, 'zoom') if args.zoom else None)
    if args.thumbs and not args.dry_run:
        write_thumbs(out)


if __name__ == '__main__':
    main()
