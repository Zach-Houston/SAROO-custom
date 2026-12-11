"""Tests for snaptool's matching. Run: python test_snaptool.py"""

import snaptool

CLIPS = [
    'Astal (USA)', 'Astal (USA) (1S)', 'Layer Section II (Japan)', 'Panzer Dragoon (USA)',
    'Panzer Dragoon II - Zwei (USA)', 'Duke Nukem 3D (Europe)', 'Madden NFL 98 (USA)',
    'Command & Conquer (USA) (Disc 1)', 'Command & Conquer (USA) (Disc 2)',
    'Sakura Taisen (Japan)', 'Sega Ages - OutRun (Japan)',
    'Shoujo Kakumei Utena - Itsuka Kakumei Sareru Monogatari (Japan) (Translated En) (Disc 1)',
    'Shoujo Kakumei Utena - Itsuka Kakumei Sareru Monogatari (Japan) (Translated En) (Disc 2)',
    'Albert Odyssey - Legend of Eldean (USA)', 'Albert Odyssey - Legend of Eldean (USA) (RE)',
    'Clockwork Knight 2 - Pepperouchau\'s Adventure (USA)', 'Bust-A-Move 3 (USA)',
    'Sega Rally Championship (Europe) (Made in EU)', 'Sega Rally Championship (USA)',
    'House of the Dead, The (Europe)', 'House of the Dead, The (USA)', 'Gungriffon (USA)',
    'Gungriffon II (Japan)', 'Street Racer (Europe)',
]

CASES = [
    ('Astal (USA)', 'Astal (USA)'),                                   # exact
    ('Astal (USA) (Rev A)', 'Astal (USA)'),                           # clip starts the game name
    ('Bust-a-Move 3 (USA)', 'Bust-A-Move 3 (USA)'),                   # case
    ('Layer Section (Japan)', None),                                  # never a sequel
    ('Panzer Dragoon (USA)', 'Panzer Dragoon (USA)'),
    ('Panzer Dragoon II Zwei (USA)', 'Panzer Dragoon II - Zwei (USA)'),  # punctuation
    ('Duke Nukem 3D (USA)', 'Duke Nukem 3D (Europe)'),                # other region as fallback
    ('Madden NFL 98', 'Madden NFL 98 (USA)'),                         # game starts the clip name
    ('Command & Conquer (USA) (Disc 2)', 'Command & Conquer (USA) (Disc 2)'),
    ('Sakura Taisen (Japan) (Disc 2)', 'Sakura Taisen (Japan)'),
    ('Sega Ages Out Run (Japan)', 'Sega Ages - OutRun (Japan)'),
    ('Shoujo Kakumei Utena - Itsuka Kakumei Sareru Monogatari (English v1.04) (Disc 2)[Fenrir]',
     'Shoujo Kakumei Utena - Itsuka Kakumei Sareru Monogatari (Japan) (Translated En) (Disc 2)'),  # same disc
    ('Albert Odyssey Legend of Eldean (USA) (Re)', 'Albert Odyssey - Legend of Eldean (USA)'),
    ('Clockwork Knight 2 - Pepperouchau\'s Adventure (USA, Brazil)',
     'Clockwork Knight 2 - Pepperouchau\'s Adventure (USA)'),
    ('Sega Rally Championship (USA)', 'Sega Rally Championship (USA)'),
    ('Sonic Jam (USA)', None),
    ('The House of the Dead (USA)', 'House of the Dead, The (USA)'),  # leading article
    ('Gungriffon 2 (Japan)', 'Gungriffon II (Japan)'),                # numerals
    ('Gungriffon (Japan)', 'Gungriffon (USA)'),                       # not the sequel
    ('Street Racer Extra (Japan)', None),
]

fails = 0
for game, want in CASES:
    got = snaptool.match(game, CLIPS)
    ok = got==want
    fails += not ok
    print('%-4s %-60.60s -> %s' % ('ok' if ok else 'FAIL', game, got))
print('all passed' if not fails else '%d FAILED' % fails)
raise SystemExit(1 if fails else 0)
