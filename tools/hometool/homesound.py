#!/usr/bin/env python3
"""
homesound: the sound the main menu plays as it opens (home.c, 2026-10-27), from a WAV.

  python homesound.py <sound.wav> E:/SAROO/home/open.pcm [--level -21]

The menu has no sound of its own for this: without the file it opens silently. It's meant for a
recording you have (the user's is the Saturn BIOS's "menu boot" sound), so the file is never
kept in the repository (sd/README.md).

The WAV (16-bit PCM, any rate, mono or stereo) is mixed to mono and resampled to 44,100 Hz, or
to 22,050 Hz when it's too long for that: the menu plays it from the launch sweep's room in
sound RAM (sfx.c sfx_lend()), 26,460 samples, 0.6 s at 44.1 kHz or 1.2 s at 22.05. Longer
still, it's cut there with a 40 ms fade (and says so). --level is the loudest 50 ms's level in
dBFS: -21 sits it a little above the menu's own effects (they peak at about -20 dBFS, but are
short tones; a recording at full level would be far louder than them).

The file (big-endian, as the Saturn):
  0   'SSND'
  4   u16 version (1)
  6   u16 rate: 44100 or 22050
  8   u32 samples
  12  4 bytes reserved
  16  samples x s16, mono
"""

import argparse
import math
import struct
import sys
import wave

ROOM = 26460                        # sfx.c: the launch sweep's samples


def read_wav(path):
    with wave.open(path, "rb") as w:
        ch, sw, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        if sw != 2:
            sys.exit("%s: %d-bit; 16-bit PCM only" % (path, sw*8))
        s = struct.unpack("<%dh" % (n*ch), w.readframes(n))
    return [sum(s[i*ch:(i+1)*ch])/ch for i in range(n)], rate


def resample(x, rate, to):          # linear: fine for a short effect
    if rate == to:
        return list(x)
    n = int(len(x)*to/rate)
    out = []
    for i in range(n):
        p = i*rate/to
        k = int(p)
        f = p-k
        a = x[k]
        b = x[k+1] if k+1 < len(x) else 0.0
        out.append(a + (b-a)*f)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("wav")
    ap.add_argument("out")
    ap.add_argument("--level", type=float, default=-21.0)
    a = ap.parse_args()

    x, rate = read_wav(a.wav)
    to = 44100 if len(x)*44100/rate <= ROOM else 22050
    y = resample(x, rate, to)
    if len(y) > ROOM:
        fade = to*40//1000
        y = y[:ROOM]
        for i in range(fade):
            y[ROOM-fade+i] *= (fade-i)/fade
        print("cut to %.2f s (it's %.2f s): the room in sound RAM" % (ROOM/to, len(x)/rate))

    win = to//20
    loud = max(math.sqrt(sum(v*v for v in y[i:i+win])/len(y[i:i+win])) for i in range(0, len(y), win))
    gain = 32768*10**(a.level/20)/loud
    peak = max(abs(v) for v in y)*gain
    if peak > 32767:
        gain *= 32767/peak
        print("--level %.1f would clip: lowered" % a.level)
    pcm = [max(-32767, min(32767, int(round(v*gain)))) for v in y]

    with open(a.out, "wb") as f:
        f.write(b"SSND" + struct.pack(">HHI", 1, to, len(pcm)) + bytes(4))
        f.write(struct.pack(">%dh" % len(pcm), *pcm))
    p = max(abs(v) for v in pcm)
    print("%s: %d samples at %d Hz (%.2f s), gain %.1f dB, peak %.1f dBFS" %
          (a.out, len(pcm), to, len(pcm)/to, 20*math.log10(gain), 20*math.log10(p/32768)))


if __name__ == "__main__":
    sys.exit(main())
