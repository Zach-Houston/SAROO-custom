#!/usr/bin/env python3
"""
videotool: convert a video (an episode, a film) for the SAROO menu's video player.

  python videotool.py "Lain 01.mkv" --out E:/SAROO/video                  # name from the file
  python videotool.py "Lain 01.mkv" --out E:/SAROO/video --name "Lain 01" --title "Layer:01 Weird"
  python videotool.py film.mp4 --out E:/SAROO/video --subs film.en.srt --fps 15
  python videotool.py film.mkv --out E:/SAROO/video --subs none
  python videotool.py "Lain 01.mkv" --out E:/SAROO/video --avi       # one AVI, decoded by the MCU

--avi (2026-10-25) makes one .avi in --out instead of the format below: motion JPEG at 320x240
(--quality, default 4), IMA ADPCM sound at 44.1 kHz, the same subtitles. The cartridge's MCU
decodes it (devdocs/10 phase 3): ~300-400 MB an episode, each frame whole, with a palette of
its own.

The Saturn draws 320x240 (240 lines, progressive: what its own games use on a CRT; 480 lines
don't fit its video memory twice over). The picture is scaled to fit 320x240 keeping its
shape: a 4:3 source fills it, a 16:9 one is stored 320x180 and shown letterboxed (the bars
aren't stored, so it streams faster).

Subtitles are burnt into the picture (the player has none of its own):
  --subs auto      (default) the source's first subtitle stream, or the one in --sub-lang
  --subs none      none
  --subs FILE      an .srt/.ass/.ssa file
  --subs N         subtitle stream N of the source (0 = the first)
Text subtitles (SRT, ASS) are drawn after scaling, at the Saturn's resolution, so they stay
sharp: every style is scaled so the dialogue is --sub-size pixels tall on the 240-line screen
(default 22; signs and songs keep their size relative to it), SRT bold and outlined, the
source's attached fonts used. Picture subtitles (PGS, VobSub) are laid over the source picture
before it's scaled, so they shrink with it.

The picture is 8-bit, but only what changed is stored (the Saturn can't decode H.264 or the
like: two 28 MHz SH-2s): a key frame (a palette of 255 colours for the scene, the whole
picture) at the start, at scene changes and at least every --key seconds; in between, only the
4x4 blocks whose colours changed visibly (--skip). The player keeps the picture and patches
them in. Anime changes little from frame to frame, so this is ~4-5x smaller than storing every
frame (a Lain episode: ~0.6 GB instead of ~3), and looks the same. Colour 0 is never used, so
the player can show it as transparent: the letterbox bars. The frame rate is the source's
(23.976 for most anime and film), halved while above 30; --fps sets another. Sound is IMA
ADPCM (4 bits a sample, a quarter the size of 16-bit PCM; the player decodes it), or 16-bit PCM
with --pcm; --rate Hz (default 44100, CD quality), stereo unless --mono. ADPCM adds a little
hiss under quiet passages, 32 dB down on anime; it was half of an episode as PCM.

Output: --out/<name>/ (one folder per video), and --out/index.txt, the list the player shows
(rewritten from every folder there). Version 2 (version 1 stored every frame whole):
  video.idx   2048 bytes, big-endian:
     0 'SVPL'   4 u16 version (2)   6 u16 width   8 u16 height   10 u16 fps numerator
     12 u16 fps denominator   14 u16 sample rate   16 u8 channels   17 u8 bits (16: PCM, 4: ADPCM)
     18 u16 block size (4)   20 u32 frames   24 u32 largest record   28 u32 frames between
     forced key frames   32 u32 segments   36 u32 most samples in one record (per channel)
     40..63 reserved   64 title, UTF-8, NUL-terminated (128 bytes)
  frames.idx  per frame, 8 bytes: u32 segment<<24 | offset in it; u32 record bytes, bit 31 set
     for a key frame
  000.bin, 001.bin, ...  segments of up to 16 MB (the MCU seeks from the start of a file on
     every read, so big files get slower to read near their end), each a run of records:
     0 u16 samples (per channel)   2 u16 flags (1: palette, 2: key frame)   4 u16 blocks sent
     6 u16 reserved   8 u32 offset of the samples in the record   12 u32 reserved
     16 the picture: a key frame: palette (256 x u32 0x00BBGGRR, VDP2 colour RAM's 24-bit
        format; entry 0 unused) then width*height palette indices (1-255), rows top to bottom;
        otherwise: a bitmap of the 4x4 blocks sent (1 bit per block, rows of blocks top to
        bottom, MSB first, padded to 4 bytes), then each block sent, 16 bytes (4 rows of 4)
     then the samples: channel 0's, then channel 1's: PCM, s16 each; ADPCM, each channel
        s16 predictor, u8 step index (0-88), u8 0 (the decoder's state at the frame's start)
        then (samples+1)/2 bytes of 4-bit IMA codes, the low nibble first;
     the record padded to 4 bytes
  index.txt   one line per video: folder<TAB>title<TAB>seconds

Needs ffmpeg and ffprobe on PATH.
"""

import argparse
import bisect
import io
import json
import os
import re
import struct
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

VERSION = 2
BLOCK = 4                 # the picture's blocks: 4x4 pixels
FLAG_PALETTE, FLAG_KEY = 1, 2
SCREEN_W, SCREEN_H = 320, 240
SEGMENT_MAX = 16 << 20
HEADER_SIZE = 2048
RECORD_HEAD = 16
PALETTE_SIZE = 1024
TEXT_SUBS = ('subrip', 'ass', 'ssa', 'mov_text', 'webvtt', 'text')
SRT_LIKE = ('subrip', 'mov_text', 'webvtt', 'text')     # plain text: no styles of their own


def probe(path):
    out = subprocess.run(['ffprobe', '-v', 'error', '-print_format', 'json', '-show_streams',
                          '-show_format', path], capture_output=True, check=True).stdout
    return json.loads(out)


def frame_size(src_w, src_h, sar, max_w, max_h):
    """Largest width x height inside max_w x max_h with the source's display shape; width a
    multiple of 8 (VDP2 bitmap rows), height even."""
    aspect = src_w * sar / src_h
    w, h = max_w, round(max_w / aspect)
    if h > max_h:
        h = max_h
        w = round(max_h * aspect)
    return max(8, w // 8 * 8), max(4, h // 4 * 4)


def ffpath(path):
    """A path as ffmpeg's filter syntax wants it inside quotes (Windows drive colons escaped)."""
    return os.path.abspath(path).replace('\\', '/').replace(':', '\\:').replace("'", "\\'")


def ass_seconds(t):
    h, m, s = t.strip().split(':')
    return int(h) * 3600 + int(m) * 60 + float(s)


def ass_time(sec):
    cs = max(0, round(sec * 100))
    return '%d:%02d:%02d.%02d' % (cs // 360000, cs // 6000 % 60, cs // 100 % 60, cs % 100)


def fit_ass(text, out_h, target, srt_like, shift):
    """An ASS script with every style scaled by one factor, so the main dialogue style (the one
    with the most text) is `target` px tall on an out_h-line picture. Sizes in a script are in its
    own units (out of PlayResY: 288 for one made from SRT, often 720 or 1080 for anime), which is
    why a fixed font size came out tiny. Outlines, shadows and the bottom margin scale too, so
    signs and songs keep their size relative to the dialogue. SRT gets bold text and an outline
    of at least 2 px. The timing moves back `shift` seconds (--start)."""
    lines = text.splitlines()
    play_y, section, sfmt, efmt = 288, '', None, None
    styles, use = {}, {}
    for i, line in enumerate(lines):
        s = line.strip()
        if s.startswith('['):
            section = s.lower()
            continue
        key, _, val = s.partition(':')
        if section == '[script info]' and key.lower() == 'playresy':
            play_y = int(float(val)) or 288
        elif section.startswith('[v4') and key == 'Format':
            sfmt = [x.strip().lower() for x in val.split(',')]
        elif section.startswith('[v4') and key == 'Style' and sfmt:
            styles[val.split(',')[0].strip()] = i
        elif section == '[events]' and key == 'Format':
            efmt = [x.strip().lower() for x in val.split(',')]
        elif section == '[events]' and key == 'Dialogue' and efmt:
            f = val.split(',', len(efmt) - 1)
            name = f[efmt.index('style')].strip()
            use[name] = use.get(name, 0) + len(re.sub(r'\{[^}]*\}', '', f[-1]))
    if not sfmt or not styles:
        return text
    main = max(use, key=use.get) if use else next(iter(styles))
    main = main if main in styles else next(iter(styles))
    size_i = sfmt.index('fontsize')
    main_size = float(lines[styles[main]].split(':', 1)[1].split(',')[size_i]) or 20
    k = target * play_y / (main_size * out_h)
    min_outline = 2 * play_y / out_h
    for name, i in styles.items():
        f = [x.strip() for x in lines[i].split(':', 1)[1].split(',')]
        for col in ('fontsize', 'outline', 'shadow', 'marginv'):
            if col in sfmt:
                f[sfmt.index(col)] = '%g' % round(float(f[sfmt.index(col)] or 0) * k, 2)
        if srt_like:
            if 'bold' in sfmt:
                f[sfmt.index('bold')] = '-1'
            if 'outline' in sfmt:
                f[sfmt.index('outline')] = '%g' % round(max(float(f[sfmt.index('outline')]), min_outline), 2)
        lines[i] = 'Style: ' + ','.join(f)
    if shift and efmt:
        si, ei = efmt.index('start'), efmt.index('end')
        out = []
        for line in lines:
            if line.startswith('Dialogue:'):
                f = line[9:].split(',', len(efmt) - 1)
                start, end = ass_seconds(f[si]) - shift, ass_seconds(f[ei]) - shift
                if end <= 0:
                    continue
                f[si], f[ei] = ass_time(start), ass_time(end)
                line = 'Dialogue:' + ','.join(f)
            out.append(line)
        lines = out
    print('subtitles: script %d lines tall, dialogue style "%s" %g -> %d px on screen' % (
        play_y, main, main_size, target))
    return '\n'.join(lines) + '\n'


def subtitle_filter(args, info, height, tmp):
    """(filter before scaling, filter after scaling) for --subs. Text subtitles are written out
    as an ASS script fitted to the Saturn's picture (fit_ass) and drawn after scaling, so they're
    sharp at its resolution, with the source's attached fonts; picture subtitles (PGS, VobSub)
    are laid over the source picture before it's scaled."""
    subs = [s for s in info['streams'] if s['codec_type'] == 'subtitle']
    choice = args.subs
    if choice == 'none':
        return '', ''
    if os.path.isfile(choice):
        src, codec = ['-i', choice], ('subrip' if choice.lower().endswith(('.srt', '.vtt')) else 'ass')
        print('subtitles: %s' % choice)
    else:
        if choice == 'auto':
            if not subs:
                return '', ''
            pick = 0
            if args.sub_lang:
                for i, s in enumerate(subs):
                    if s.get('tags', {}).get('language', '').lower().startswith(args.sub_lang.lower()):
                        pick = i
                        break
        else:
            pick = int(choice)
            if pick >= len(subs):
                raise SystemExit('no subtitle stream %d (the source has %d)' % (pick, len(subs)))
        codec = subs[pick].get('codec_name', '')
        print('subtitles: stream %d (%s, %s)' % (pick, codec, subs[pick].get('tags', {}).get('language', '?')))
        if codec not in TEXT_SUBS:
            return '[0:v][0:s:%d]overlay' % pick, ''
        src = ['-i', args.input, '-map', '0:s:%d' % pick]
    ass = os.path.join(tmp, 'subs.ass')
    subprocess.run(['ffmpeg', '-v', 'error', '-y'] + src + ['-f', 'ass', ass], check=True)
    with open(ass, encoding='utf-8', errors='replace') as f:
        text = f.read()
    with open(ass, 'w', encoding='utf-8') as f:
        f.write(fit_ass(text, height, args.sub_size, codec in SRT_LIKE, args.start))
    extra = ''
    if not os.path.isfile(choice):
        fonts = os.path.join(tmp, 'fonts')
        os.makedirs(fonts)
        subprocess.run(['ffmpeg', '-v', 'quiet', '-dump_attachment:t', '', '-y', '-i', os.path.abspath(args.input)],
                       cwd=fonts)
        if os.listdir(fonts):
            extra = ":fontsdir='%s'" % ffpath(fonts)
    return '', ",subtitles='%s'%s" % (ffpath(ass), extra)


class Encoder:
    """Frames to version-2 picture data: a palette per scene and the 4x4 blocks that changed.

    Colours: a palette of 255 from a key frame (PIL's median cut), kept until the next key frame;
    each frame mapped to it through a 32x32x32 table, with a fixed 4x4 ordered dither (the same
    pattern every frame, so an area that doesn't change keeps the same pixels). A key frame comes
    at the start, every --key seconds, and when the palette fits the picture badly (a scene
    change: the mean error goes over --pal-err). Between key frames, a block is sent when its
    colours (as the player shows them) differ from what's on the screen by more than --skip on
    average (0-255 per channel); the screen is what was sent, so nothing drifts."""

    BAYER = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]])

    def __init__(self, width, height, skip, skip_max, pal_err):
        self.w, self.h, self.skip, self.skip_max, self.pal_err = width, height, skip, skip_max, pal_err
        d = ((self.BAYER + 0.5) / 16 - 0.5) * 8            # +-4 levels: about half a 5-bit step
        self.dither = np.tile(d, (height // 4 + 1, width // 4 + 1))[:height, :width, None].astype(np.int16)
        g = np.arange(32) * 8 + 4
        self.grid = np.stack(np.meshgrid(g, g, g, indexing='ij'), -1).reshape(-1, 3).astype(np.int32)
        self.pal = None
        self.screen = None

    GREYS = np.repeat(np.linspace(0, 255, 8).round().astype(np.int32)[:, None], 3, 1)

    def new_palette(self, rgb):
        # 247 colours from the picture, and 8 greys from black to white always there: subtitles
        # (white text, black outlines) appearing later in the scene keep their colours
        q = Image.fromarray(rgb).quantize(247, method=Image.Quantize.MEDIANCUT)
        p = np.array(q.getpalette()[:741], dtype=np.int32).reshape(-1, 3)
        if len(p) < 247:
            p = np.concatenate([p, np.repeat(p[-1:], 247 - len(p), 0)])
        self.pal = np.concatenate([np.zeros((1, 3), np.int32), self.GREYS, p[:247]])   # entry 0: unused
        dist = ((self.grid[:, None, :] - self.pal[None, 1:, :]) ** 2).sum(-1)
        self.lut = (np.argmin(dist, 1) + 1).astype(np.uint8)                   # rgb555 -> 1..255

    def map(self, rgb):
        c = np.clip(rgb.astype(np.int16) + self.dither, 0, 255) >> 3
        return self.lut[(c[..., 0].astype(np.int32) << 10) | (c[..., 1] << 5) | c[..., 2]]

    def frame(self, rgb, force_key):
        """(key frame?, picture data, blocks sent) for one RGB frame."""
        key = force_key or self.pal is None
        bw, bh = self.w // BLOCK, self.h // BLOCK
        if not key:
            # a new palette when some area has colours this one hasn't (a new object, a scene):
            # the worst 4x4 block's mean error, not the frame's (a small object hardly moves that)
            idx = self.map(rgb)
            err = np.abs(self.pal[idx] - rgb).reshape(bh, BLOCK, bw, BLOCK, 3).mean(axis=(1, 3, 4))
            key = err.max() > self.pal_err
        if key:
            self.new_palette(rgb)
            idx = self.map(rgb)
            self.screen = idx.copy()
            cram = b''.join(struct.pack('>I', (b << 16) | (g << 8) | r) for r, g, b in self.pal)
            return True, cram + idx.tobytes(), (self.w // BLOCK) * (self.h // BLOCK)
        # a block is sent when it changed on average (a fade, a gradual move), or when any pixel
        # changed a lot (a thin line or a small dot moving: the average hardly shows it, and
        # skipping it leaves a trail)
        diff = np.abs(self.pal[idx] - self.pal[self.screen]).reshape(bh, BLOCK, bw, BLOCK, 3)
        mask = (diff.mean(axis=(1, 3, 4)) > self.skip) | (diff.max(axis=(1, 3, 4)) > self.skip_max)
        blocks = idx.reshape(bh, BLOCK, bw, BLOCK).transpose(0, 2, 1, 3)
        sent = blocks[mask]                                                      # n x 4 x 4
        screen = self.screen.reshape(bh, BLOCK, bw, BLOCK).transpose(0, 2, 1, 3)
        screen[mask] = sent
        self.screen = screen.transpose(0, 2, 1, 3).reshape(self.h, self.w).copy()
        bits = np.packbits(mask.reshape(-1)).tobytes()
        bits += bytes(bitmap_bytes(self.w, self.h) - len(bits))
        return False, bits + sent.tobytes(), int(mask.sum())


def bitmap_bytes(w, h):
    """A frame's block bitmap: one bit per 4x4 block, rows of blocks top to bottom, padded to 4."""
    return ((w // BLOCK) * (h // BLOCK) + 31) // 32 * 4


def read_exact(f, n):
    data = bytearray()
    while len(data) < n:
        chunk = f.read(n - len(data))
        if not chunk:
            break
        data += chunk
    return bytes(data)


ADPCM_STEPS = np.array([
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
    88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
    3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767], dtype=np.int32)
ADPCM_INDEX = np.array([-1, -1, -1, -1, 2, 4, 6, 8], dtype=np.int32)
ADPCM_WARM = 64           # samples before a frame's the encoder starts on, to settle its step


class Sound:
    """Each frame's share of the sound as a record holds it: 16-bit PCM, or IMA ADPCM (4 bits a
    sample) with the state at the frame's start, so the player can start at any frame. ADPCM is
    sequential, so it's encoded for many frames at once (numpy, one frame a lane): each frame
    from ADPCM_WARM samples before it, which settles the step much as encoding straight through
    would."""

    CHUNK = 1024          # frames encoded at once

    def __init__(self, path, rate, channels, fps_num, fps_den, adpcm):
        self.f = open(path, 'rb')
        self.total = os.path.getsize(path) // (2 * channels)
        self.rate, self.ch, self.num, self.den, self.adpcm = rate, channels, fps_num, fps_den, adpcm
        self.base, self.cache = -1, []

    def before(self, i):
        """Samples before frame i."""
        return i * self.rate * self.den // self.num

    def pcm(self, a, b):
        """Samples a to b (zeros outside the sound), shape (b-a, channels)."""
        out = np.zeros((b - a, self.ch), np.int32)
        lo, hi = max(a, 0), min(b, self.total)
        if lo < hi:
            self.f.seek(lo * 2 * self.ch)
            raw = read_exact(self.f, (hi - lo) * 2 * self.ch)
            out[lo - a:lo - a + len(raw) // (2 * self.ch)] = np.frombuffer(raw, '>i2').reshape(-1, self.ch)
        return out

    def frame(self, i):
        """(samples per channel, the bytes) for frame i."""
        a, b = self.before(i), self.before(i + 1)
        if not self.adpcm:
            s = self.pcm(a, b).astype('>i2')
            return b - a, b''.join(s[:, c].tobytes() for c in range(self.ch))
        if not self.base <= i < self.base + len(self.cache):
            self.encode(i)
        return b - a, self.cache[i - self.base]

    def encode(self, j0):
        starts = np.array([self.before(j) for j in range(j0, j0 + self.CHUNK + 1)])
        ns = np.diff(starts)
        width = ADPCM_WARM + int(ns.max())
        a0 = int(starts[0]) - ADPCM_WARM
        snd = self.pcm(a0, int(starts[-1]) + width)
        at = (starts[:-1, None] - ADPCM_WARM - a0) + np.arange(width)
        chans = []
        for c in range(self.ch):
            x = snd[:, c][at]                               # (frames, width)
            pred, idx = x[:, 0].copy(), np.zeros(len(x), np.int32)
            codes = np.zeros((len(x), width - ADPCM_WARM + 1), np.uint8)    # (+1: an odd count's pad)
            for k in range(width):
                if k == ADPCM_WARM:
                    state = pred.copy(), idx.copy()
                step = ADPCM_STEPS[idx]
                d = x[:, k] - pred
                q = np.minimum(7, np.abs(d) * 4 // step)
                diff = (step >> 3) + np.where(q & 4, step, 0) + np.where(q & 2, step >> 1, 0) + \
                    np.where(q & 1, step >> 2, 0)
                pred = np.clip(np.where(d < 0, pred - diff, pred + diff), -32768, 32767)
                idx = np.clip(idx + ADPCM_INDEX[q], 0, 88)
                if k >= ADPCM_WARM:
                    codes[:, k - ADPCM_WARM] = q | np.where(d < 0, 8, 0)
            chans.append((state, codes))
        self.base, self.cache = j0, []
        for j, n in enumerate(ns):
            rec = b''
            for (p0, i0), codes in chans:
                cd = codes[j, :n + (n & 1)].copy()
                cd[n:] = 0
                rec += struct.pack('>hBB', p0[j], i0[j], 0) + (cd[0::2] | (cd[1::2] << 4)).tobytes()
            self.cache.append(rec)

    def close(self):
        self.f.close()


def write_index(root):
    lines = []
    for d in sorted(os.listdir(root)):
        idx = os.path.join(root, d, 'video.idx')
        if not os.path.isfile(idx):
            continue
        with open(idx, 'rb') as f:
            h = f.read(HEADER_SIZE)
        if h[:4] != b'SVPL':
            continue
        num, den = struct.unpack('>HH', h[10:14])
        frames = struct.unpack('>I', h[20:24])[0]
        title = h[64:192].split(b'\0')[0].decode('utf-8', 'replace') or d
        lines.append('%s\t%s\t%d' % (d, title.replace('\t', ' '), round(frames * den / num)))
    with open(os.path.join(root, 'index.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('# SAROO videos: folder, title, seconds (videotool)\n')
        for line in lines:
            f.write(line + '\n')
    print('index.txt: %d videos' % len(lines))


def convert(args):
    info = probe(args.input)
    video = next(s for s in info['streams'] if s['codec_type'] == 'video')
    audio = next((s for s in info['streams'] if s['codec_type'] == 'audio'), None)
    src_w, src_h = int(video['width']), int(video['height'])
    sar = video.get('sample_aspect_ratio', '1:1')
    sar = 1.0 if sar in ('0:1', 'N/A') else (lambda a, b: a / b)(*map(int, sar.split(':')))
    max_w, max_h = map(int, args.size.lower().split('x'))
    width, height = frame_size(src_w, src_h, sar, max_w, max_h)

    fps = args.fps
    if fps == 'source':
        fps = video.get('avg_frame_rate') or video.get('r_frame_rate') or '24000/1001'
        if fps in ('0/0', '0/1'):
            fps = video.get('r_frame_rate', '24000/1001')
    m = re.fullmatch(r'(\d+)(?:/(\d+))?', fps)
    fps_num, fps_den = int(m.group(1)), int(m.group(2) or 1)
    while fps_num > 30 * fps_den:                 # 50/60 fps: every other frame
        fps_den *= 2
    while fps_num > 65535 or fps_den > 65535:     # the header's u16s
        fps_num, fps_den = (fps_num + 1) // 2, (fps_den + 1) // 2
    rate, channels = args.rate, (1 if args.mono else 2)

    name = args.name or re.sub(r'[\\/:*?"<>|]', '_', os.path.splitext(os.path.basename(args.input))[0])
    title = args.title or name
    out_dir = os.path.join(args.out, name)
    os.makedirs(out_dir, exist_ok=True)

    trim = []
    if args.start:
        trim += ['-ss', str(args.start)]
    if args.seconds:
        trim += ['-t', str(args.seconds)]

    print('%s: %dx%d -> %dx%d, %d/%d fps, %s Hz %s' % (args.input, src_w, src_h, width, height,
          fps_num, fps_den, rate, 'stereo' if channels == 2 else 'mono'))

    with tempfile.TemporaryDirectory() as tmp:
        pre, post = subtitle_filter(args, info, height, tmp)
        chain = ('scale=%d:%d:flags=lanczos,setsar=1' % (width, height)) + post + (',fps=%d/%d' % (fps_num, fps_den))
        graph = ((pre + ',') if pre else '[0:v]') + chain
        pcm = os.path.join(tmp, 'audio.raw')
        if audio:
            subprocess.run(['ffmpeg', '-v', 'error', '-y'] + trim + ['-i', args.input, '-vn', '-ac', str(channels),
                            '-ar', str(rate), '-f', 's16be', pcm], check=True)
        else:
            open(pcm, 'wb').close()
        sound = Sound(pcm, rate, channels, fps_num, fps_den, not args.pcm)
        most = sound.before(1) + 1
        key_every = max(1, round(args.key * fps_num / fps_den))
        enc = Encoder(width, height, args.skip, args.skip_max, args.pal_err)
        proc = subprocess.Popen(['ffmpeg', '-v', 'error'] + trim + ['-i', args.input] +
                                ['-filter_complex', graph, '-an', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'],
                                stdout=subprocess.PIPE)
        fsize = width * height * 3
        frames, seg, seg_f, seg_len, since_key = 0, -1, None, SEGMENT_MAX, key_every
        index, largest, total_bytes, keys, changed = bytearray(), 0, 0, 0, 0
        while True:
            raw = read_exact(proc.stdout, fsize)
            if len(raw) < fsize:
                break
            rgb = np.frombuffer(raw, dtype=np.uint8).reshape(height, width, 3)
            key, video, nblocks = enc.frame(rgb, since_key >= key_every)
            since_key = 1 if key else since_key + 1             # (frames since the key frame, after this one)
            keys += key
            changed += nblocks
            n, snd = sound.frame(frames)
            head = struct.pack('>HHHHII', n, (FLAG_PALETTE | FLAG_KEY) if key else 0, nblocks, 0,
                               RECORD_HEAD + len(video), 0)
            rec = head + video + snd
            rec += bytes(-len(rec) % 4)
            if seg_len + len(rec) > SEGMENT_MAX:
                if seg_f:
                    seg_f.close()
                seg, seg_len = seg + 1, 0
                seg_f = open(os.path.join(out_dir, '%03d.bin' % seg), 'wb')
            index += struct.pack('>II', (seg << 24) | seg_len, len(rec) | (0x80000000 if key else 0))
            seg_f.write(rec)
            seg_len += len(rec)
            total_bytes += len(rec)
            largest = max(largest, len(rec))
            frames += 1
            if frames % 500 == 0:
                secs = frames * fps_den / fps_num
                print('  %d frames (%d:%02d), %.0f KB/s so far' % (frames, secs // 60, secs % 60,
                      total_bytes / 1024 / secs), flush=True)
        if seg_f:
            seg_f.close()
        proc.wait()
        sound.close()
        if proc.returncode or frames == 0:
            raise SystemExit('ffmpeg failed (exit %d, %d frames)' % (proc.returncode, frames))

    segments = seg + 1
    for f in os.listdir(out_dir):               # segments left from a longer conversion
        m2 = re.fullmatch(r'(\d{3})\.bin', f)
        if m2 and int(m2.group(1)) >= segments:
            os.remove(os.path.join(out_dir, f))
    with open(os.path.join(out_dir, 'frames.idx'), 'wb') as f:
        f.write(index)
    t = title.encode('utf-8')[:127]
    hdr = (b'SVPL' + struct.pack('>HHHHHHBBH', VERSION, width, height, fps_num, fps_den, rate, channels, 16 if args.pcm else 4, BLOCK)
           + struct.pack('>IIIII', frames, largest, key_every, segments, most) + bytes(24) + t)
    hdr += bytes(HEADER_SIZE - len(hdr))
    with open(os.path.join(out_dir, 'video.idx'), 'wb') as f:
        f.write(hdr)
    seconds = frames * fps_den / fps_num
    raw_mb = frames * (width * height + 1024 + n * 2 * channels) / 1e6
    between = (frames - keys) * (width // BLOCK) * (height // BLOCK)
    print('%s: %d frames, %d:%02d, %d key frames%s' % (out_dir, frames, seconds // 60, seconds % 60, keys,
          (', %.0f%% of blocks changed between them' % (100 * changed / between)) if between else ' (every frame)'))
    print('  %.1f MB (%.1fx smaller than uncompressed), %.0f KB/s to stream' % (
        total_bytes / 1e6, raw_mb / (total_bytes / 1e6), total_bytes / 1024 / seconds))
    write_index(args.out)


AVI_JPEG_MAX = 0xC000            # the MCU's largest frame (V_JPEG_MAX): it skips bigger ones as bad


def jpeg_under(data, limit):
    """A JPEG encoded again, at the best quality that's at most limit bytes (4:2:0, baseline,
    standard tables: what the MCU's codec takes). Kept in YCbCr: no round trip through RGB."""
    img = Image.open(io.BytesIO(data))
    img.draft('YCbCr', img.size)
    img.load()
    best, lo, hi = None, 5, 95
    while lo <= hi:
        q = (lo + hi) // 2
        b = io.BytesIO()
        img.save(b, 'JPEG', quality=q, subsampling=2)
        if b.tell() <= limit:
            best, lo = b.getvalue(), q + 1
        else:
            hi = q - 1
    if best is None:
        b = io.BytesIO()
        img.save(b, 'JPEG', quality=1, subsampling=2)
        best = b.getvalue()
    return best


def cap_avi_frames(path, limit=AVI_JPEG_MAX):
    """Frames over limit bytes in ffmpeg's AVI encoded again smaller, in place (the movi list and
    idx1 rewritten around them): the MCU skips a frame over 48 KB, which --quality 2 or a heavy
    scene can make. How many there were."""
    with open(path, 'rb') as f:
        def chunk(pos):
            f.seek(pos)
            h = f.read(12)
            return (h[:4], struct.unpack('<I', h[4:8])[0], h[8:12]) if len(h) >= 8 else (None, 0, b'')
        end = os.path.getsize(path)
        movi = idx1 = None
        pos = 12
        while pos + 8 <= end:
            cid, size, kind = chunk(pos)
            if cid == b'LIST' and kind == b'movi':
                movi = (pos, size)
            elif cid == b'idx1':
                idx1 = (pos, size)
            elif cid == b'RIFF':
                print('  (an OpenDML AVI: its frames not checked for size)')
                return 0
            pos += 8 + size + (size & 1)
        if not movi:
            return 0
        movi_end = movi[0] + 8 + movi[1]
        big, firsts = [], None                    # the frames too big: (position, id, size)
        pos = movi[0] + 12
        while pos + 8 <= movi_end:
            cid, size, _ = chunk(pos)
            if cid == b'LIST':
                print('  (an AVI with rec lists: its frames not checked for size)')
                return 0
            if firsts is None:
                firsts = pos
            if cid[2:4] in (b'dc', b'db') and size > limit:
                big.append((pos, cid, size))
            pos += 8 + size + (size & 1)
        if not big:
            return 0

        new, deltas = {}, []
        for at, cid, size in big:
            f.seek(at + 8)
            new[at] = jpeg_under(f.read(size), limit)
            deltas.append((len(new[at]) + (len(new[at]) & 1)) - (size + (size & 1)))

        index = b''
        if idx1:
            f.seek(idx1[0] + 8)
            index = bytearray(f.read(idx1[1]))
            # offsets from the file's start, or from the 'movi' fourcc (ffmpeg's)
            absolute = len(index) >= 16 and struct.unpack_from('<I', index, 8)[0] == firsts
            base = 0 if absolute else movi[0] + 8
            starts = [at for at, _, _ in big]
            shifts = [0]
            for d in deltas:
                shifts.append(shifts[-1] + d)
            for e in range(0, len(index) - 15, 16):
                off, size = struct.unpack_from('<II', index, e + 8)
                at = off + base
                n = bisect.bisect_left(starts, at)       # replaced chunks before this one
                if n < len(starts) and starts[n] == at:
                    size = len(new[at])
                struct.pack_into('<II', index, e + 8, off + shifts[n], size)

        tmp = path + '.tmp'
        with open(tmp, 'wb') as o:
            def copy(a, b):
                f.seek(a)
                while a < b:
                    piece = f.read(min(1 << 20, b - a))
                    o.write(piece)
                    a += len(piece)
            copy(0, movi[0])
            o.write(b'LIST' + struct.pack('<I', movi[1] + sum(deltas)))
            last = movi[0] + 8
            for at, cid, size in big:
                copy(last, at)
                d = new[at]
                o.write(cid + struct.pack('<I', len(d)) + d + (b'\0' if len(d) & 1 else b''))
                last = at + 8 + size + (size & 1)
            copy(last, movi_end)
            if idx1:
                copy(movi_end, idx1[0])
                o.write(b'idx1' + struct.pack('<I', len(index)) + index)
                copy(idx1[0] + 8 + idx1[1], end)
            else:
                copy(movi_end, end)
            riff = o.tell() - 8
            o.seek(4)
            o.write(struct.pack('<I', riff))
    os.replace(tmp, path)
    return len(big)


def convert_avi(args):
    """--avi: one AVI the MCU decodes (devdocs/10 phase 3): motion JPEG (quality --quality) at
    320x240, the picture fitted and the rest black (16:9: bars above and below, in the file),
    subtitles burnt in as above; sound IMA ADPCM (or 16-bit PCM with --pcm), 44.1 kHz (the MCU
    plays it as CD audio, which is 44.1 kHz). Written to --out/<name>.avi."""
    info = probe(args.input)
    video = next(s for s in info['streams'] if s['codec_type'] == 'video')
    audio = next((s for s in info['streams'] if s['codec_type'] == 'audio'), None)
    src_w, src_h = int(video['width']), int(video['height'])
    sar = video.get('sample_aspect_ratio', '1:1')
    sar = 1.0 if sar in ('0:1', 'N/A') else (lambda a, b: a / b)(*map(int, sar.split(':')))
    width, height = frame_size(src_w, src_h, sar, 320, 240)

    fps = args.fps
    if fps == 'source':
        fps = video.get('avg_frame_rate') or video.get('r_frame_rate') or '24000/1001'
        if fps in ('0/0', '0/1'):
            fps = video.get('r_frame_rate', '24000/1001')
    m = re.fullmatch(r'(\d+)(?:/(\d+))?', fps)
    fps_num, fps_den = int(m.group(1)), int(m.group(2) or 1)
    while fps_num > 30 * fps_den:                 # 50/60 fps: every other frame
        fps_den *= 2

    name = args.name or re.sub(r'[\\/:*?"<>|]', '_', os.path.splitext(os.path.basename(args.input))[0])
    os.makedirs(args.out, exist_ok=True)
    out = os.path.join(args.out, name + '.avi')
    trim = []
    if args.start:
        trim += ['-ss', str(args.start)]
    if args.seconds:
        trim += ['-t', str(args.seconds)]
    print('%s: %dx%d -> %dx%d in 320x240, %d/%d fps, MJPEG q%d -> %s' % (args.input, src_w, src_h,
          width, height, fps_num, fps_den, args.quality, out))

    with tempfile.TemporaryDirectory() as tmp:
        pre, post = subtitle_filter(args, info, height, tmp)
        chain = ('scale=%d:%d:flags=lanczos,setsar=1' % (width, height)) + post + \
                (',fps=%d/%d,pad=320:240:(ow-iw)/2:(oh-ih)/2,format=yuvj420p[v]' % (fps_num, fps_den))
        graph = ((pre + ',') if pre else '[0:v]') + chain
        cmd = ['ffmpeg', '-v', 'error', '-stats', '-y'] + trim + ['-i', args.input, '-filter_complex', graph,
               '-map', '[v]', '-c:v', 'mjpeg', '-q:v', str(args.quality)]
        if audio:
            cmd += ['-map', '0:a:0', '-ac', '1' if args.mono else '2', '-ar', '44100',
                    '-c:a', 'pcm_s16le' if args.pcm else 'adpcm_ima_wav']
        subprocess.run(cmd + [out], check=True)
    n = cap_avi_frames(out)
    if n:
        print('  %d frame%s over %d KB encoded again smaller' % (n, '' if n == 1 else 's', AVI_JPEG_MAX // 1024))
    print('%s: %.0f MB' % (out, os.path.getsize(out) / 1e6))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('input', nargs='?', help='video file')
    ap.add_argument('--out', required=True, help='the card\'s video folder, e.g. E:/SAROO/video')
    ap.add_argument('--name', help='folder name (default: the file\'s name)')
    ap.add_argument('--title', help='title the player shows (default: the folder name)')
    ap.add_argument('--size', default='320x240', help='largest frame size (default 320x240)')
    ap.add_argument('--fps', default='source', help='frame rate, e.g. 12, 15, 24000/1001 (default: the '
                    "source's, halved while above 30)")
    ap.add_argument('--rate', type=int, default=44100, help='sample rate (default 44100)')
    ap.add_argument('--mono', action='store_true', help='mono sound (default stereo)')
    ap.add_argument('--pcm', action='store_true', help='uncompressed sound, 16-bit (default: IMA ADPCM, 4 bits a '
                    'sample: 4x smaller)')
    ap.add_argument('--subs', default='auto', help='auto, none, a subtitle file, or a stream number')
    ap.add_argument('--sub-lang', default='eng', help='with --subs auto: prefer this language (default eng)')
    ap.add_argument('--sub-size', type=int, default=22, help="dialogue subtitle size in pixels on the "
                    "Saturn's 240-line screen (default 22)")
    ap.add_argument('--start', type=float, default=0, help='start N seconds in (for tests)')
    ap.add_argument('--seconds', type=float, default=0, help='convert only N seconds (for tests)')
    ap.add_argument('--skip', type=float, default=6, help='a 4x4 block is sent again when it changes by more '
                    'than this, on average per colour channel (0-255; default 6: 0 sends every change)')
    ap.add_argument('--skip-max', type=float, default=48, help='... or when any pixel in it changes by more '
                    'than this (default 48)')
    ap.add_argument('--key', type=float, default=5, help='a key frame (whole picture, new palette) at least '
                    'every N seconds: where seeking lands (default 5)')
    ap.add_argument('--pal-err', type=float, default=40, help='a new key frame when the palette fits some '
                    '4x4 block worse than this (mean error per channel; default 40)')
    ap.add_argument('--index-only', action='store_true', help='only rewrite --out/index.txt')
    ap.add_argument('--avi', action='store_true', help='an AVI the MCU decodes (motion JPEG; --out/<name>.avi), '
                    'not the version-2 folder: ~300-400 MB an episode, the first version\'s look')
    ap.add_argument('--quality', type=int, default=4, help='with --avi: JPEG quality, 2 (best, biggest) to 10 '
                    '(default 4)')
    args = ap.parse_args()
    if args.index_only:
        write_index(args.out)
        return
    if not args.input:
        ap.error('give a video file')
    if args.avi:
        convert_avi(args)
    else:
        convert(args)


if __name__ == '__main__':
    main()
