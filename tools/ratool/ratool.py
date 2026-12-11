#!/usr/bin/env python3
"""ratool: RetroAchievements sets for the SAROO menu's local achievements (devdocs/12).

Reads each game's disc image the way RetroAchievements identifies a Saturn disc (the MD5 of
the first 512 bytes of track 1's user data), looks the hash up in RA's public hash library for
the Saturn, fetches the set the way an emulator does (RA's connect API, logged in with your RA
user name and password: the web API only gives a hash of each achievement's logic, never the
logic), and writes what the cartridge and the menu read:

  <out>/<game>.txt     the set: one line per achievement with its id, points, type, badge,
                       title, description and RA's condition string (the Achievements app shows
                       these; the MCU reads the .lean). <game> is the game's folder
                       name cut off at " (Disc " (no category, no alias): what the MCU can make
                       from the launch line the menu writes, and what the app makes from a
                       status key.
  <out>/<game>.lean    the set compiled for the MCU module (tools/rachk/leanc.exe, which must be
                       built: tools/rachk/build.bat): what the cartridge loads at a game's start
  <out>/<game>.bdg     its badges, 48x48 RGB555 in the set's order, then the same again in
                       their locked (greyed) form (--no-badges to skip all pictures)
  <out>/icons.bin      the matched games' icons, 48x48 RGB555, in index.txt's order
  <out>/index.txt      every set written: <game>, id, title, achievements, points
  <out>/hashes.txt     every disc's hash: md5, <game>, folder, RA game id (or -)
  <out>/unlock.pcm     the unlock jingle: raw 16-bit stereo 44.1 kHz (--jingle file.wav, else a
                       chime this makes), up to 5 seconds

  python ratool.py --games E:/SAROO/ISO --user <RA user name> [--password ...] [--out E:/SAROO/ra]
      [--jingle ding.wav] [--no-badges] [--subsets] [--force] [--dry-run]

It fetches every Saturn set RA has (186 or so) into the cache, <games>/../ra_cache, not just
the ones your games match, so a game added later gets its files from the cache at the next run
with no login (--matched-only fetches only what matches). The login happens only when a set
isn't cached yet: without --password it asks for it (not echoed); the password is sent once to
RA's login and never stored, and the token it gives is kept only for the run. Every set's
pictures are fetched too: each badge in its normal and locked forms and the game's icon
(about 18,000 small files for all the Saturn sets, an hour or so; a run picks up where the
last stopped). The hash library is refreshed weekly, and --force fetches everything again.
Needs Pillow for the pictures. It warns about a set the hook can't serve in full: more than
300 watched words, or a pointer chain deeper than two.

RA registers hashes per dump, and most Saturn sets have exactly one (a particular release and
revision, usually Redump's), so a game of yours that is a different dump of a set's game (another
region, revision or re-release) hashes to nothing even though RA has a set. The tool says so and
names the RA sets whose title matches, and that is all: only a hash RA knows gets a set, since a
set's memory addresses were written against RA's dump and may not hold for another.

File formats (text files are UTF-8, TAB-separated):
  <game>.txt   RA1
               game<TAB>id<TAB>title<TAB>achievements<TAB>points
               ach<TAB>id<TAB>points<TAB>type<TAB>badge<TAB>title<TAB>description<TAB>conditions
  <game>.bdg   'SBDG', u16 version 2, u16 count, u16 width, u16 height, 4 bytes 0 (16 in all);
               then count pictures of width*height RGB555 big-endian words
               (0x8000 | b<<10 | g<<5 | r), then the count locked forms in the same order
               (version 1 had no locked forms)
  icons.bin    'SICN', u16 version 1, u16 count, u16 width, u16 height, 4 bytes 0; then count
               pictures as above, one per index.txt line in its order
"""

import argparse
import getpass
import hashlib
import json
import math
import os
import re
import struct
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import wave

IMAGE_EXT = ('.cue', '.iso', '.bin', '.img', '.ccd', '.mdf', '.mds', '.chd')
RA_CONSOLE_SATURN = 39
RA_DOREQUEST = 'https://retroachievements.org/dorequest.php'
RA_HASHLIB = RA_DOREQUEST + '?r=hashlibrary&c=%d' % RA_CONSOLE_SATURN
RA_GAMES = RA_DOREQUEST + '?r=officialgameslist&c=%d' % RA_CONSOLE_SATURN
RA_FLAG_CORE = 3                       # an achievement's Flags: 3 official, 5 unofficial
RA_SYNTHETIC_ID = 101000000            # ids from here aren't a set's: RA's server adds
                                       # "Warning: Unknown Emulator" (101000001, true after
                                       # 300 frames) for clients it doesn't know, like this one
RA_MEDIA = 'https://media.retroachievements.org'
RA_BADGE = RA_MEDIA + '/Badge/%s.png'
RA_BADGE_LOCK = RA_MEDIA + '/Badge/%s_lock.png'
USER_AGENT = 'SAROO-ratool/1.0 (github.com/Zach-Houston/SAROO-custom)'
BADGE_SIZE = 48
API_PACE = 0.6                         # seconds between API requests
MEDIA_PACE = 0.05                      # ... between picture downloads (a static file server)
WATCH_MAX = 300
CHAIN_MAX = 2
JINGLE_SECONDS_MAX = 5.0           # the MCU's buffer, RA_JINGLE_MAX in Firm_MCU/RA/ra.h
JINGLE_RATE = 44100


# ---------------------------------------------------------------------------------------------
# Games on the card


def scan_games(games_dir):
    """[(folder name, path)] of every game folder: one holding a disc image, directly in the ISO
    folder or in a category folder (a folder without images)."""
    games = []
    for entry in sorted(os.listdir(games_dir)):
        path = os.path.join(games_dir, entry)
        if not os.path.isdir(path):
            continue
        files = os.listdir(path)
        if any(f.lower().endswith(IMAGE_EXT) for f in files):
            games.append((entry, path))
        else:
            for sub in sorted(files):
                sp = os.path.join(path, sub)
                if os.path.isdir(sp) and any(f.lower().endswith(IMAGE_EXT) for f in os.listdir(sp)):
                    games.append((sub, sp))
    return games


def group_name(folder):
    """The set's name: the folder cut off at " (Disc " (the menu's grouping; the MCU and the
    Achievements app do the same with a status key)."""
    i = folder.find(' (Disc ')
    return folder[:i] if i > 0 else folder


def disc_no(folder):
    m = re.search(r'\(Disc (\d+)\)', folder)
    return int(m.group(1)) if m else 1


def first_track_file(path):
    """The file holding track 1: from the .cue's first FILE line, else the first image file."""
    files = sorted(os.listdir(path))
    cues = [f for f in files if f.lower().endswith('.cue')]
    for cue in cues:
        try:
            with open(os.path.join(path, cue), encoding='utf-8', errors='replace') as f:
                for line in f:
                    m = re.match(r'\s*FILE\s+"?(.+?)"?\s+(BINARY|MOTOROLA|WAVE|MP3|AIFF)?\s*$', line, re.I)
                    if m:
                        name = m.group(1)
                        p = os.path.join(path, name)
                        if os.path.exists(p):
                            return p
                        # the cue names a file that isn't there: by its basename, any case
                        for f2 in files:
                            if f2.lower() == os.path.basename(name).lower():
                                return os.path.join(path, f2)
                        break
        except OSError:
            pass
    for ext in ('.iso', '.bin', '.img', '.mdf'):
        for f in files:
            if f.lower().endswith(ext):
                return os.path.join(path, f)
    return None


def disc_hash(image):
    """RA's Saturn hash: the MD5 of the first 512 bytes of track 1's user data (the IP header,
    which starts "SEGA SEGASATURN "). None if that header isn't at the sector's start."""
    with open(image, 'rb') as f:
        head = f.read(2352 * 2)
    for off in (0, 16, 24):
        if head[off:off + 16] == b'SEGA SEGASATURN ':
            return hashlib.md5(head[off:off + 512]).hexdigest()
    return None


# ---------------------------------------------------------------------------------------------
# RetroAchievements


class RA:
    def __init__(self, cache, force=False, user=None):
        self.cache = cache
        self.force = force
        self.user = user
        self.token = None
        self.last = 0.0
        os.makedirs(cache, exist_ok=True)

    def _pace(self, pace=API_PACE):
        wait = pace - (time.time() - self.last)
        if wait > 0:
            time.sleep(wait)

    def _get(self, url, binary=False, pace=API_PACE):
        self._pace(pace)
        req = urllib.request.Request(url, headers={'User-Agent': USER_AGENT})
        with urllib.request.urlopen(req, timeout=60) as r:
            data = r.read()
        self.last = time.time()
        return data if binary else data.decode('utf-8')

    def _media(self, url):
        """A picture; b'' when RA has none (a 404), which is cached too."""
        try:
            return self._get(url, binary=True, pace=MEDIA_PACE)
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return b''
            raise

    def picture(self, name, url):
        """A cached picture (b'' if RA has none); fetched if it isn't there yet."""
        path = os.path.join(self.cache, name)
        if os.path.exists(path) and not self.force:
            with open(path, 'rb') as f:
                return f.read()
        data = self._media(url)
        with open(path, 'wb') as f:
            f.write(data)
        return data

    def have_picture(self, name):
        return os.path.exists(os.path.join(self.cache, name)) and not self.force

    def badge(self, name, locked=False):
        if locked:
            return self.picture('badge_%s_lock.png' % name, RA_BADGE_LOCK % name)
        return self.picture('badge_%s.png' % name, RA_BADGE % name)

    def icon(self, image_path):
        """The game's icon: PatchData's ImageIcon, "/Images/012345.png"."""
        if not image_path:
            return b''
        return self.picture('icon_%s' % os.path.basename(image_path), RA_MEDIA + image_path)

    def _post(self, params):
        """A connect-API call (what emulators use): the parameters in the body, the reply's JSON."""
        self._pace()
        body = urllib.parse.urlencode(params).encode('utf-8')
        req = urllib.request.Request(RA_DOREQUEST, data=body, headers={
            'User-Agent': USER_AGENT, 'Content-Type': 'application/x-www-form-urlencoded'})
        with urllib.request.urlopen(req, timeout=60) as r:
            data = r.read().decode('utf-8')
        self.last = time.time()
        reply = json.loads(data)
        if not reply.get('Success', False):
            raise RuntimeError(reply.get('Error') or 'RA refused the request')
        return data

    def _cached(self, name, fetch, binary=False, days=None):
        """The file in the cache, or fetch() (a URL to GET, or a callable) stored there."""
        path = os.path.join(self.cache, name)
        if os.path.exists(path) and not self.force:
            if days is None or time.time() - os.path.getmtime(path) < days * 86400:
                with open(path, 'rb' if binary else 'r', encoding=None if binary else 'utf-8') as f:
                    return f.read()
        data = fetch() if callable(fetch) else self._get(fetch, binary)
        with open(path, 'wb' if binary else 'w', encoding=None if binary else 'utf-8') as f:
            f.write(data)
        return data

    def login(self, password):
        """The session token for the connect API. Kept for this run only."""
        reply = json.loads(self._post({'r': 'login2', 'u': self.user, 'p': password}))
        self.token = reply.get('Token')
        if not self.token:
            raise RuntimeError('RA gave no token for %s' % self.user)
        return reply.get('User') or self.user

    def cached_game(self, game_id):
        """Whether the game's patch data is in the cache (so no login is needed for it)."""
        return os.path.exists(os.path.join(self.cache, 'patch_%d.json' % game_id)) and not self.force

    def hash_library(self):
        """{md5: game id} for the Saturn (public; kept a week)."""
        data = json.loads(self._cached('hashlib%d.json' % RA_CONSOLE_SATURN, RA_HASHLIB, days=7))
        return {k.lower(): int(v) for k, v in data.get('MD5List', {}).items()}

    def games_with_sets(self):
        """{game id: title} of the Saturn games with an official set (public; kept a week)."""
        data = json.loads(self._cached('games%d.json' % RA_CONSOLE_SATURN, RA_GAMES, days=7))
        return {int(k): v for k, v in data.get('Response', {}).items()}

    def game(self, game_id):
        """The game's patch data (connect API "patch", as an emulator loads it): the title and
        the achievements with their real condition strings (MemAddr). Cached."""
        def fetch():
            if not self.token:
                raise RuntimeError('not logged in')
            return self._post({'r': 'patch', 'u': self.user, 't': self.token, 'g': game_id})
        data = json.loads(self._cached('patch_%d.json' % game_id, fetch))
        patch = data.get('PatchData') or {}
        if 'Achievements' not in patch:
            raise RuntimeError('no achievements in the reply for game %d' % game_id)
        return patch

    def pictures_of(self, patch):
        """[(cache name, url)] of every picture a set has: the icon, each official
        achievement's badge, normal and locked."""
        out = []
        icon = patch.get('ImageIcon')
        if icon:
            out.append(('icon_%s' % os.path.basename(icon), RA_MEDIA + icon))
        for a in official(patch.get('Achievements', [])):
            name = str(a.get('BadgeName') or '')
            if name and name not in ('-', '0'):
                out.append(('badge_%s.png' % name, RA_BADGE % name))
                out.append(('badge_%s_lock.png' % name, RA_BADGE_LOCK % name))
        return out


def norm_title(s):
    """A title for loose matching: the part before the first tag, lower case, 'the' dropped,
    roman numerals as digits, letters and digits only."""
    t = re.split(r'\s[\(\[]', s, maxsplit=1)[0].lower()
    t = re.sub(r'^the\s+|,\s*the\b', ' ', t)
    roman = {'ii': '2', 'iii': '3', 'iv': '4', 'v': '5', 'vi': '6', 'vii': '7', 'viii': '8', 'ix': '9'}
    t = re.sub(r'\b(ii|iii|iv|v|vi|vii|viii|ix)\b', lambda m: roman[m.group(1)], t)
    return re.sub(r'[^a-z0-9]+', '', t)


def suggest(folder, titles):
    """[(id, title)] of RA sets whose title looks like the folder's."""
    key = norm_title(folder)
    if len(key) < 4:
        return []
    out = []
    for gid, title in titles.items():
        if '[Subset' in title:
            continue
        k = norm_title(title)
        if k == key or k.startswith(key) or key.startswith(k):
            out.append((gid, title))
    return sorted(out)


# ---------------------------------------------------------------------------------------------
# The set's conditions: a look for what the cartridge's hook can't serve

MEMREF_RE = re.compile(r'(?:0x[HLUMNOPQRSTWXIJGK ]?|f[FBHIML])([0-9a-fA-F]+)')
SIZE_BYTES = {'': 2, ' ': 2, 'H': 1, 'L': 1, 'U': 1, 'M': 1, 'N': 1, 'O': 1, 'P': 1, 'Q': 1, 'R': 1,
              'S': 1, 'T': 1, 'K': 1, 'W': 3, 'X': 4, 'I': 2, 'J': 3, 'G': 4}


def official(achievements):
    """The achievements of a patch reply that belong on the card: official ones with
    conditions, without the server's synthetic warnings."""
    return [a for a in achievements
            if a.get('MemAddr') and int(a.get('Flags', RA_FLAG_CORE)) == RA_FLAG_CORE
            and int(a.get('ID', 0)) < RA_SYNTHETIC_ID]


def drop_set(out, game, log):
    """Remove a game's set and badges left by an earlier run: the MCU opens the set by the
    game's name, not through index.txt, so a stale one would still be played."""
    for ext in ('.txt', '.bdg', '.lean'):
        path = os.path.join(out, game + ext)
        if os.path.exists(path):
            os.remove(path)
            log('  %s: removed the old %s' % (game, game + ext))


def check_set(achievements):
    """[(warning)] about the set as a whole: watched words and pointer chains."""
    words = set()
    deepest = 0
    for a in achievements:
        mem = a['MemAddr']
        for group in mem.split('S'):
            run = 0
            for cond in group.split('_'):
                if cond.startswith('I:'):
                    run += 1
                    deepest = max(deepest, run)
                else:
                    run = 0
        for m in re.finditer(r'(?:0x([HLUMNOPQRSTWXIJGK ]?)|f([FBHIML]))([0-9a-fA-F]+)', mem):
            size = m.group(1) if m.group(1) is not None else 'X'
            n = SIZE_BYTES.get(size, 4)
            addr = int(m.group(3), 16)
            for w in range(addr & ~3, (addr + n - 1) & ~3 + 1, 4):
                words.add(w)
    warnings = []
    if len(words) > WATCH_MAX:
        warnings.append('%d watched words, the hook takes %d: the MCU will refuse it' % (len(words), WATCH_MAX))
    if deepest > CHAIN_MAX:
        warnings.append('pointer chains %d deep, the hook follows %d: the MCU will refuse it' % (deepest, CHAIN_MAX))
    return warnings


# ---------------------------------------------------------------------------------------------
# Output files


def clean(s):
    return re.sub(r'[\t\r\n]+', ' ', s or '').strip()


LEANC = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'out', 'rachk', 'leanc.exe')
_leanc_warned = []


def compile_set(path, log):
    """<game>.lean beside the set: what the MCU module loads (tools/rachk/leanc.exe, built by
    tools/rachk/build.bat; devdocs/15; RA_NO_RUNS=1 in the environment: no runs through a pointer,
    RA_NO_TABLES=1 no index tables as words; devdocs/12). Without it the module has nothing for the game."""
    import subprocess
    if not os.path.exists(LEANC):
        if not _leanc_warned:
            log('  (no %s: build tools/rachk first; the MCU needs each set\'s .lean)' % os.path.normpath(LEANC))
            _leanc_warned.append(1)
        return
    env = dict(os.environ, PC_RA_DIR=os.path.abspath(os.path.dirname(path)))
    r = subprocess.run([LEANC, os.path.abspath(path)], capture_output=True, text=True, encoding='utf-8', errors='replace', env=env,
                       cwd=os.path.dirname(LEANC))
    for line in r.stdout.splitlines():
        log('    ' + line.strip())
    if r.returncode != 0:
        log('  %s: leanc failed (%d)' % (os.path.basename(path), r.returncode))


def write_set(path, game, title, achievements):
    lines = ['RA1']
    points = sum(int(a.get('Points', 0)) for a in achievements)
    lines.append('game\t%d\t%s\t%d\t%d' % (game, clean(title), len(achievements), points))
    for a in achievements:
        lines.append('ach\t%d\t%d\t%s\t%s\t%s\t%s\t%s' % (
            int(a['ID']), int(a.get('Points', 0)), clean(a.get('Type') or a.get('type') or '-') or '-',
            clean(str(a.get('BadgeName') or '-')), clean(a.get('Title')), clean(a.get('Description')),
            clean(a['MemAddr'])))
    with open(path + '.part', 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    os.replace(path + '.part', path)
    return points


def rgb555(img):
    """A Pillow RGB image -> RGB555 big-endian words (the menu's .img and thumbs.bin order)."""
    px = img.load()
    out = bytearray()
    for y in range(img.size[1]):
        for x in range(img.size[0]):
            r, g, b = px[x, y][:3]
            out += struct.pack('>H', 0x8000 | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3))
    return bytes(out)


def picture_48(data, fallback=None):
    """PNG bytes -> a 48x48 RGB Pillow image; fallback (an image) or a dark square when empty."""
    from PIL import Image
    import io
    img = None
    if data:
        try:
            img = Image.open(io.BytesIO(data)).convert('RGB')
        except Exception:
            img = None
    if img is None:
        img = fallback if fallback is not None else Image.new('RGB', (BADGE_SIZE, BADGE_SIZE), (24, 24, 32))
    return img.resize((BADGE_SIZE, BADGE_SIZE), Image.LANCZOS)


def greyed(img):
    """A locked badge made from the normal one, when RA has no locked form: grey and dark."""
    from PIL import ImageOps, ImageEnhance
    return ImageEnhance.Brightness(ImageOps.grayscale(img).convert('RGB')).enhance(0.45)


def write_badges(path, ra, achievements, log):
    normal, locked = [], []
    for a in achievements:
        name = str(a.get('BadgeName') or '')
        if not name or name in ('-', '0'):
            img = picture_48(b'')
            normal.append(rgb555(img))
            locked.append(rgb555(greyed(img)))
            continue
        img = picture_48(ra.badge(name))
        lock = ra.badge(name, locked=True)
        normal.append(rgb555(img))
        locked.append(rgb555(picture_48(lock, greyed(img)) if lock else greyed(img)))
    hdr = b'SBDG' + struct.pack('>HHHH', 2, len(normal), BADGE_SIZE, BADGE_SIZE) + bytes(4)   # 16 bytes
    with open(path + '.part', 'wb') as f:
        f.write(hdr + b''.join(normal) + b''.join(locked))
    os.replace(path + '.part', path)


def write_icons(path, ra, patches):
    """icons.bin: each matched game's icon, in index.txt's order (patches: the PatchData of each)."""
    pics = [rgb555(picture_48(ra.icon(p.get('ImageIcon')))) for p in patches]
    hdr = b'SICN' + struct.pack('>HHHH', 1, len(pics), BADGE_SIZE, BADGE_SIZE) + bytes(4)   # 16 bytes
    with open(path + '.part', 'wb') as f:
        f.write(hdr + b''.join(pics))
    os.replace(path + '.part', path)


def fetch_all_pictures(ra, game_ids, titles, log):
    """Every picture of every set given, into the cache: the icon, each badge normal and locked."""
    wanted = []
    for gid in game_ids:
        try:
            patch = ra.game(gid)
        except Exception:
            continue
        wanted += ra.pictures_of(patch)
    missing = [(n, u) for n, u in wanted if not ra.have_picture(n)]
    log('pictures: %d for %d sets, %d to fetch' % (len(wanted), len(game_ids), len(missing)))
    for i, (name, url) in enumerate(missing):
        try:
            ra.picture(name, url)
        except Exception as e:
            log('  %s: %s' % (name, e))
        if (i + 1) % 250 == 0 or i + 1 == len(missing):
            log('  fetched %d of %d pictures' % (i + 1, len(missing)))


# ---------------------------------------------------------------------------------------------
# The jingle


def chime():
    """A short chime: three notes up (C6, E6, G6), each a bright bell tone (five partials, the
    upper ones dying first) struck and ringing out, about 1 s, at -3 dB peak: made to be heard
    over a game's music, which the MCU halves under it. [(left, right)] 16-bit samples."""
    notes = [(1046.50, 0.00), (1318.51, 0.12), (1567.98, 0.24)]
    partials = [(1, 1.0), (2, 0.5), (3, 0.3), (4, 0.15), (6, 0.06)]
    seconds = 1.0
    length = int(JINGLE_RATE * seconds)
    out = []
    for i in range(length):
        t = i / JINGLE_RATE
        v = 0.0
        for freq, start in notes:
            if t < start:
                continue
            dt = t - start
            strike = min(1.0, dt * 500)
            for k, amp in partials:
                v += strike * amp * math.exp(-dt * (3.5 + 2.0 * (k - 1))) * math.sin(2 * math.pi * freq * k * dt)
        if t > seconds - 0.1:
            v *= (seconds - t) / 0.1
        out.append(v)
    gain = 0.7 / max(max(abs(x) for x in out), 1e-6)
    return [(int(x * gain * 32767),) * 2 for x in out]


def read_wav(path):
    """A WAV's samples as [(left, right)] 16-bit at 44.1 kHz (resampled if needed)."""
    with wave.open(path, 'rb') as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if width == 2:
        vals = struct.unpack('<%dh' % (len(raw) // 2), raw)
    elif width == 1:
        vals = [(b - 128) << 8 for b in raw]
    else:
        raise RuntimeError('%s: %d-bit samples; 8 or 16 wanted' % (path, width * 8))
    frames = [tuple(vals[i:i + ch]) for i in range(0, len(vals), ch)]
    if ch == 1:
        frames = [(f[0], f[0]) for f in frames]
    elif ch > 2:
        frames = [(f[0], f[1]) for f in frames]
    if rate != JINGLE_RATE:
        n_out = int(len(frames) * JINGLE_RATE / rate)
        res = []
        for i in range(n_out):
            p = i * rate / JINGLE_RATE
            k = int(p)
            fr = p - k
            a = frames[min(k, len(frames) - 1)]
            b = frames[min(k + 1, len(frames) - 1)]
            res.append((int(a[0] + (b[0] - a[0]) * fr), int(a[1] + (b[1] - a[1]) * fr)))
        frames = res
    return frames


def write_jingle(path, frames):
    limit = int(JINGLE_RATE * JINGLE_SECONDS_MAX)
    if len(frames) > limit:
        frames = frames[:limit]
        # a short fade at the cut
        fade = JINGLE_RATE // 20
        for i in range(fade):
            k = len(frames) - fade + i
            g = (fade - i) / fade
            frames[k] = (int(frames[k][0] * g), int(frames[k][1] * g))
    with open(path + '.part', 'wb') as f:
        f.write(b''.join(struct.pack('<hh', max(-32768, min(32767, l)), max(-32768, min(32767, r)))
                         for l, r in frames))
    os.replace(path + '.part', path)
    return len(frames) / JINGLE_RATE


# ---------------------------------------------------------------------------------------------


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n', 1)[1])
    ap.add_argument('--games', required=True, help='the ISO folder on the card (E:/SAROO/ISO)')
    ap.add_argument('--user', help='your RetroAchievements user name (not needed with --dry-run)')
    ap.add_argument('--password', help='its password (asked for if left out; never stored)')
    ap.add_argument('--out', help='output folder (default: <games>/../ra, i.e. /SAROO/ra)')
    ap.add_argument('--cache', help='cache folder (default: <games>/../ra_cache)')
    ap.add_argument('--jingle', help='a WAV for the unlock jingle (default: a chime)')
    ap.add_argument('--no-badges', action='store_true', help='no pictures: no <game>.bdg, no icons.bin, none fetched')
    ap.add_argument('--matched-only', action='store_true', help='fetch only the sets your games match '
                    '(default: every Saturn set, into the cache, for games added later)')
    ap.add_argument('--subsets', action='store_true', help='also sets whose title says [Subset - ...]')
    ap.add_argument('--force', action='store_true', help='fetch again, write again')
    ap.add_argument('--dry-run', action='store_true', help='hash and look up only; write nothing')
    args = ap.parse_args()

    games_dir = os.path.abspath(args.games)
    parent = os.path.dirname(games_dir)
    out = args.out or os.path.join(parent, 'ra')
    cache = args.cache or os.path.join(parent, 'ra_cache')
    if not args.dry_run and not args.user:
        ap.error('--user is needed (your RA user name, for sets not cached yet), or --dry-run')
    log = print

    ra = RA(cache, args.force, args.user)
    try:
        library = ra.hash_library()
    except Exception as e:
        log('could not get RA\'s hash library: %s' % e)
        return 1
    log('RA hash library: %d Saturn hashes' % len(library))
    try:
        titles = ra.games_with_sets()
    except Exception as e:
        log('could not get RA\'s games list (no suggestions): %s' % e)
        titles = {}

    games = scan_games(games_dir)
    log('%d game folders in %s' % (len(games), games_dir))
    if not args.dry_run:
        os.makedirs(out, exist_ok=True)

    hashes = []          # (md5, game, folder, id)
    groups = {}          # game -> {disc no: id}
    for folder, path in games:
        game = group_name(folder)
        image = first_track_file(path)
        if not image:
            log('  %s: no disc image found' % folder)
            continue
        try:
            md5 = disc_hash(image)
        except OSError as e:
            log('  %s: %s' % (folder, e))
            continue
        if not md5:
            log('  %s: no Saturn header at the start of %s (a CHD or an odd image?)' % (folder, os.path.basename(image)))
            continue
        gid = library.get(md5)
        hashes.append((md5, game, folder, gid))
        if gid:
            groups.setdefault(game, {})[disc_no(folder)] = gid
        else:
            like = suggest(folder, titles)
            if like:
                log('  %s: RA has no hash for this dump (%s), though it has a set with this title: %s'
                    % (folder, md5, ', '.join('%s (id %d)' % (t, i) for i, t in like)))
            else:
                log('  %s: no RA set (%s)' % (folder, md5))

    if args.dry_run:
        for game in sorted(groups):
            ids = groups[game]
            log('  %s: RA game %d' % (game, ids[min(ids)]))
        log('%d games with sets' % len(groups))
        return 0

    # The sets to fetch: every Saturn set (the default: into the cache, for games added later),
    # or only the matched ones. The login is needed only for sets not cached yet.
    wanted = sorted(titles) if (titles and not args.matched_only) else sorted({ids[min(ids)] for ids in groups.values()})
    missing = [gid for gid in wanted if not ra.cached_game(gid)]
    if missing:
        password = args.password or getpass.getpass('RetroAchievements password for %s (%d sets to fetch): ' % (args.user, len(missing)))
        try:
            log('logged in to RA as %s' % ra.login(password))
        except Exception as e:
            log('RA login failed: %s' % e)
            return 1
        del password
        for n, gid in enumerate(missing):
            try:
                ra.game(gid)
            except Exception as e:
                log('  RA game %d (%s): %s' % (gid, titles.get(gid, '?'), e))
            if (n + 1) % 20 == 0 or n + 1 == len(missing):
                log('  fetched %d of %d sets' % (n + 1, len(missing)))
    else:
        log('every set wanted is in the cache (no login needed)')
    if not args.no_badges:
        fetch_all_pictures(ra, wanted, titles, log)

    sets = []
    patches = []
    for game in sorted(groups):
        ids = groups[game]
        gid = ids[min(ids)]
        if len(set(ids.values())) > 1:
            log('  %s: its discs hash to different RA games %s; using disc %d\'s' % (game, sorted(set(ids.values())), min(ids)))
        try:
            data = ra.game(gid)
        except Exception as e:
            log('  %s: RA game %d: %s' % (game, gid, e))
            continue
        title = data.get('Title') or game
        if '[Subset' in title and not args.subsets:
            log('  %s: %s is a subset; skipped (--subsets)' % (game, title))
            drop_set(out, game, log)
            continue
        achievements = official(data['Achievements'])
        if not achievements:
            log('  %s: %s has no achievements' % (game, title))
            drop_set(out, game, log)
            continue
        for w in check_set(achievements):
            log('  %s: %s' % (game, w))
        set_path = os.path.join(out, game + '.txt')
        points = write_set(set_path, gid, title, achievements)
        compile_set(set_path, log)
        if not args.no_badges:
            try:
                write_badges(os.path.join(out, game + '.bdg'), ra, achievements, log)
            except ImportError:
                log('  (Pillow isn\'t installed: no badges or icons)')
                args.no_badges = True
        sets.append((game, gid, clean(title), len(achievements), points))
        patches.append(data)
        log('  %s: %s, %d achievements, %d points' % (game, title, len(achievements), points))

    if not args.no_badges and sets:
        try:
            write_icons(os.path.join(out, 'icons.bin'), ra, patches)
        except ImportError:
            pass

    with open(os.path.join(out, 'index.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('# SAROO achievements sets: game, RA id, title, achievements, points (tools/ratool)\n')
        for s in sets:
            f.write('%s\t%d\t%s\t%d\t%d\n' % s)
    with open(os.path.join(out, 'hashes.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('# md5 of track 1\'s first 512 bytes, game, folder, RA game id\n')
        for md5, game, folder, gid in hashes:
            f.write('%s\t%s\t%s\t%s\n' % (md5, game, folder, gid or '-'))

    jingle_path = os.path.join(out, 'unlock.pcm')
    if args.jingle:
        frames = read_wav(args.jingle)
    elif os.path.exists(jingle_path) and not args.force:
        frames = None
    else:
        frames = chime()
    if frames is not None:
        secs = write_jingle(jingle_path, frames)
        log('unlock.pcm: %.2f s' % secs)
    log('%d sets written to %s' % (len(sets), out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
