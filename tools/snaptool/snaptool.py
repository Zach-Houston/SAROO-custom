#!/usr/bin/env python3
"""
snaptool: convert gameplay video snaps (e.g. MP4 "video snaps") into SAROO .vid files that
the menu streams behind the carousel.

  python snaptool.py --snaps E:/SAROO/snaps --games E:/SAROO/ISO            # convert
  python snaptool.py --snaps E:/SAROO/snaps --games E:/SAROO/ISO --dry-run  # only report matches

Each game folder in --games is matched to a clip in --snaps, and written to --out (default:
the --snaps folder) as "<game folder>.vid", which is the exact name the menu looks for.
Without --games every clip is converted under its own name; the menu then also tries the
game's name with trailing "(...)" tags removed, one at a time.

A folder listed in aliases.txt (next to the --games folder; see load_aliases) is matched
under its alias instead, but its .vid is still named after the folder.

Matching (case-insensitive), first rule that finds something wins. "Starts with" only counts
at a tag boundary, so "Layer Section" never matches "Layer Section II (Japan)".
  1. clip name == game folder name
  2. the clip name is the start of the game name ("Astal (USA)" for "Astal (USA) (Rev A)"); longest wins
  3. the game name is the start of the clip name ("Astal (USA) (1S)" for "Astal (USA)")
  4. 1-3 again with the game's trailing tags removed one at a time
  5. same title ignoring case, spaces and punctuation ("Sega Ages Out Run" = "Sega Ages - OutRun")
  Among several clips, prefer the game's disc number, then its region, then the shortest name.

.vid format (big-endian):
  0  'SVID'           4  u16 version (1)    6  u16 width       8  u16 height
  10 u16 fps          12 u32 frames         16 u32 frame bytes (width*height)
  20 u32 data offset  24..31 reserved
  32 palette: 256 x u16 RGB555 (bit 15 set)
  data offset (2048): frames, width*height palette indices each

Needs ffmpeg and ffprobe on PATH.
"""

import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile

VIDEO_EXT = ('.mp4', '.mkv', '.avi', '.mov', '.webm')
IMAGE_EXT = ('.cue', '.iso', '.bin', '.chd')
TAG_RE = re.compile(r'\s*[\(\[][^\(\)\[\]]*[\)\]]\s*$')
DATA_OFFSET = 2048


def load_aliases(games_dir, path=None):
    """{game folder: name to match it as}, from aliases.txt next to the ISO folder (or path).

    One "folder<TAB>match as" per line, '#' comments. For folders whose name says nothing
    useful ("GRANDIA_1") or that should borrow another release's clip and data (a hack).
    The menu doesn't read this file; it only steers snaptool and gameinfo.
    """
    path = path or os.path.join(os.path.dirname(os.path.abspath(games_dir)), 'aliases.txt')
    aliases = {}
    if os.path.exists(path):
        with open(path, encoding='utf-8-sig') as f:
            for line in f:
                line = line.rstrip('\r\n')
                if not line.strip() or line.lstrip().startswith('#') or '\t' not in line:
                    continue
                folder, alias = line.split('\t', 1)
                if folder.strip() and alias.strip():
                    aliases[folder.strip()] = alias.strip()
    return aliases


def strip_last_tag(name):
    """'Astal (USA) (Rev A)' -> 'Astal (USA)'; None when there is no trailing tag."""
    m = TAG_RE.search(name)
    if not m or m.start()==0:
        return None
    return name[:m.start()]


def tags(name):
    return [t.lower() for t in re.findall(r'\(([^()]*)\)', name)]


def find_games(games_dir):
    """Game folders: directories holding a disc image. Folders without images are categories."""
    games = []
    for entry in sorted(os.listdir(games_dir)):
        path = os.path.join(games_dir, entry)
        if not os.path.isdir(path):
            continue
        files = os.listdir(path)
        if any(f.lower().endswith(IMAGE_EXT) for f in files):
            games.append(entry)
        else:
            for sub in sorted(files):
                if os.path.isdir(os.path.join(path, sub)):
                    games.append(sub)
    return games


def title_key(name):
    """Title before the first tag, lower-case letters and digits only.

    'The X' and 'X, The' compare equal, and so do the numerals 2-9 and II-IX.
    """
    title = re.split(r'\s[\(\[]', name, maxsplit=1)[0].lower()
    title = re.sub(r'^the\s+|,\s*the\b', ' ', title)
    roman = {'ii': '2', 'iii': '3', 'iv': '4', 'v': '5', 'vi': '6', 'vii': '7', 'viii': '8', 'ix': '9'}
    title = re.sub(r'\b(ii|iii|iv|v|vi|vii|viii|ix)\b', lambda m: roman[m.group(1)], title)
    return re.sub(r'[^0-9a-z]', '', title)


def disc(name):
    m = re.search(r'\(disc (\d+)\)', name.lower())
    return m.group(1) if m else None


def starts_at_tag(name, prefix):
    """name starts with prefix, followed by a tag: 'Astal (USA) (1S)' starts with 'Astal (USA)'."""
    return name.startswith(prefix + ' (') or name.startswith(prefix + ' [') or name.startswith(prefix + '[')


def best(game, cands):
    """Prefer the game's disc number, then its region, then the shortest name."""
    want_disc, want_region = disc(game), set(tags(game)[:1])
    return min(cands, key=lambda c: (disc(c)!=want_disc, not (want_region & set(tags(c)[:1])), len(c), c))


def match(game, clips):
    """Return the clip name (without extension) for a game folder name, or None."""
    lower = {c.lower(): c for c in clips}
    name = game
    while name:
        key = name.lower()
        if key in lower:
            return lower[key]
        # clip is the start of the game name
        pre = [c for c in clips if starts_at_tag(key, c.lower())]
        if pre:
            return max(pre, key=len)
        # game name is the start of the clip name
        post = [c for c in clips if starts_at_tag(c.lower(), key)]
        if post:
            return best(game, post)
        name = strip_last_tag(name)

    tkey = title_key(game)
    same = [c for c in clips if title_key(c)==tkey]
    return best(game, same) if same else None


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def convert(src, dst, width, height, fps, seconds):
    """Convert one clip to .vid. Returns the frame count."""
    trim = ['-t', str(seconds)] if seconds else []
    vf = 'fps=%d,scale=%d:%d:flags=area' % (fps, width, height)
    with tempfile.TemporaryDirectory() as tmp:
        pal = os.path.join(tmp, 'pal.png')
        run(['ffmpeg', '-v', 'error', '-y'] + trim + ['-i', src, '-vf',
             vf + ',palettegen=max_colors=256:stats_mode=full', pal])
        raw = run(['ffmpeg', '-v', 'error'] + trim + ['-i', src, '-i', pal, '-lavfi',
                   '[0:v]' + vf + '[v];[v][1:v]paletteuse=dither=bayer:bayer_scale=4',
                   '-f', 'rawvideo', '-pix_fmt', 'pal8', '-'], stdout=subprocess.PIPE).stdout

    # ffmpeg's pal8 rawvideo: each frame is width*height indices followed by a 1024-byte
    # palette of native-endian (little-endian here) 0xAARRGGBB entries.
    fsize = width*height
    step = fsize + 1024
    if len(raw)<step or len(raw)%step:
        raise RuntimeError('unexpected ffmpeg output size %d' % len(raw))
    frames = len(raw)//step

    pal = raw[fsize:fsize+1024]
    rgb555 = b''.join(struct.pack('>H', 0x8000 | ((pal[i*4+0]>>3)<<10) | ((pal[i*4+1]>>3)<<5) | (pal[i*4+2]>>3))
                      for i in range(256))

    header = (b'SVID' + struct.pack('>HHHH', 1, width, height, fps)
              + struct.pack('>III', frames, fsize, DATA_OFFSET) + bytes(8))
    out = bytearray(header + rgb555)
    out += bytes(DATA_OFFSET-len(out))
    for i in range(frames):
        out += raw[i*step:i*step+fsize]

    tmp_dst = dst + '.part'
    with open(tmp_dst, 'wb') as f:
        f.write(out)
    os.replace(tmp_dst, dst)
    return frames


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--snaps', required=True, help='folder with the source video clips')
    ap.add_argument('--games', help='SAROO ISO folder; convert only clips for these games')
    ap.add_argument('--out', help='output folder (default: --snaps)')
    ap.add_argument('--size', default='160x120', help='frame size, width a multiple of 8 (default 160x120)')
    ap.add_argument('--fps', type=int, default=15, help='frames per second (default 15)')
    ap.add_argument('--seconds', type=float, default=0, help='keep only the first N seconds (default: all)')
    ap.add_argument('--force', action='store_true', help='convert even if the .vid exists')
    ap.add_argument('--dry-run', action='store_true', help='only report the matches')
    ap.add_argument('--aliases', help='alias file (default: aliases.txt next to the --games folder)')
    args = ap.parse_args()

    width, height = (int(v) for v in args.size.lower().split('x'))
    if width%8 or width>160 or height>120:
        sys.exit('--size: width must be a multiple of 8, at most 160x120')
    out_dir = args.out or args.snaps

    clips = {}
    for f in os.listdir(args.snaps):
        base, ext = os.path.splitext(f)
        if ext.lower() in VIDEO_EXT:
            clips[base] = os.path.join(args.snaps, f)

    if args.games:
        jobs, missing = [], []
        aliases = load_aliases(args.games, args.aliases)
        for game in find_games(args.games):
            clip = match(aliases.get(game, game), list(clips))
            if clip:
                jobs.append((game, clip))
            else:
                missing.append(game)
    else:
        jobs, missing = [(c, c) for c in sorted(clips)], []

    print('%d matched, %d without a clip' % (len(jobs), len(missing)))
    for game, clip in jobs:
        note = '' if game==clip else '   <- ' + clip
        print('  [match] %s%s' % (game, note))
    for game in missing:
        print('  [none]  %s' % game)
    if args.dry_run:
        return

    os.makedirs(out_dir, exist_ok=True)
    done = skipped = failed = 0
    for n, (game, clip) in enumerate(jobs, 1):
        dst = os.path.join(out_dir, game + '.vid')
        src = clips[clip]
        if not args.force and os.path.exists(dst) and os.path.getmtime(dst)>=os.path.getmtime(src):
            skipped += 1
            continue
        try:
            frames = convert(src, dst, width, height, args.fps, args.seconds)
            done += 1
            print('[%d/%d] %s: %d frames, %.1f MB' % (n, len(jobs), game, frames, os.path.getsize(dst)/1e6))
        except (subprocess.CalledProcessError, RuntimeError) as e:
            failed += 1
            print('[%d/%d] %s: FAILED (%s)' % (n, len(jobs), game, e))
    print('converted %d, up to date %d, failed %d' % (done, skipped, failed))


if __name__=='__main__':
    main()
