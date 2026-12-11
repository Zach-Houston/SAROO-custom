#!/usr/bin/env python3
"""How much of each set the MCU module loads (tools/rachk, README.md), and what's left out.

Runs out/rachk/pcrun.exe (the module's own load, Firm_MCU/RA/ra.c, built for the PC) over a
folder of sets with the heap laid out as on the MCU, and writes:
  out/rachk/capacity.tsv   per set: achievements, watched, no room, the heap it would need whole
  out/rachk/missing.txt    the achievements left out, per set, with their points and size
It prints the totals and the sets that don't load whole. --stats adds what the short sets are
made of (conditions, flags, groups repeated across achievements), for the leaner engine's plan
(devdocs/15-achievements-lean-engine.md).

  python tools/rachk/capacity.py                    the sets in out/ra_sets (or --sets E:/SAROO/ra)
  python tools/rachk/capacity.py --heap 115864      the third heap block's size (the module's)
"""
import argparse, collections, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, '..', '..'))
OUT = os.path.join(REPO, 'out', 'rachk')


def run(exe, sets, d, heap, x, ids=False):
    env = dict(os.environ, PC_RA_DIR=os.path.abspath(d))
    for k in ('PC_X', 'PC_IDS', 'PC_VERBOSE'):
        env.pop(k, None)
    if x:
        env['PC_X'] = '1'
    if ids:
        env['PC_IDS'] = '1'
    wd = os.path.join(OUT, 'wd', 'capacity')
    os.makedirs(wd, exist_ok=True)
    r = subprocess.run([exe, str(heap), '0'] + sets, capture_output=True, text=True, encoding='utf-8',
                       errors='replace', env=env, cwd=wd)
    rows = {l.split('\t')[0]: l.split('\t') for l in r.stdout.splitlines()[1:] if l.strip()}
    act = {}
    for l in r.stderr.splitlines():
        m = re.match(r'^(.*?):((?: \d+)*)$', l)
        if m:
            act[m.group(1)] = set(int(v) for v in m.group(2).split())
    return rows, act


def achievements(path):
    out = []
    for l in open(path, encoding='utf-8', errors='replace'):
        if l.startswith('ach\t'):
            v = l.rstrip('\r\n').split('\t')
            if len(v) >= 8:
                out.append((int(v[1]), int(v[2]), v[3], v[5], v[7]))
    return out


def shape(achs):
    """conditions, flags and repeated groups (core and alternatives the same string elsewhere)"""
    groups, flags, conds = [], collections.Counter(), 0
    for a in achs:
        gs = re.split(r'(?<!0x)S', a[4])
        groups += gs
        for g in gs:
            for c in g.split('_'):
                if c:
                    conds += 1
                    m = re.match(r'^([A-Z]):', c)
                    flags[m.group(1) if m else '-'] += 1
    cnt = collections.Counter(groups)
    n = lambda g: g.count('_') + 1 if g else 0
    rep = sum(n(g) * (k - 1) for g, k in cnt.items() if k > 1)
    hits = sum(len(re.findall(r'\.\d+\.', g)) for g in groups)
    return conds, rep, hits, flags


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('--sets', default=os.path.join(REPO, 'out', 'ra_sets'), help='the folder of set files')
    ap.add_argument('--heap', type=int, default=115864, help='the third heap block (default 115,864: the module of 2026-10-30 without rcheevos)')
    ap.add_argument('--stats', action='store_true', help='what the short sets are made of')
    a = ap.parse_args()
    exe = os.path.join(OUT, 'pcrun.exe')
    if not os.path.exists(exe):
        sys.exit('no out/rachk/pcrun.exe: run tools/rachk/build.bat first')
    sets = sorted(os.path.join(a.sets, f) for f in os.listdir(a.sets)
                  if f.endswith('.txt') and f not in ('index.txt', 'hashes.txt'))
    card, act = run(exe, sets, a.sets, a.heap, True, ids=True)
    whole, _ = run(exe, sets, a.sets, 16 << 20, False)
    tot = sum(int(v[2]) for v in card.values())
    watched = sum(int(v[6]) for v in card.values())
    rows, missing, short = [], [], []
    for f in sets:
        name = os.path.basename(f)[:-4]
        if name not in card:
            continue
        c, w = card[name], whole.get(name)
        need = int(w[9]) if w else 0
        rows.append('\t'.join([name, c[2], c[6], c[4], c[5], str(need)]))
        if int(c[6]) < int(c[2]):
            achs = achievements(f)
            miss = [x for x in achs if x[0] not in act.get(name, set())]
            short.append((len(miss), name, int(c[2]), int(c[6]), need, achs))
            missing.append((len(miss), '%s: %d of %d missing (%d points)' % (name, len(miss), len(achs), sum(x[1] for x in miss)),
                            ['  %3d  %-12s %s (%d conditions)' % (x[1], x[2] if x[2] != '-' else '', x[3], x[4].count('_') + 1)
                             for x in miss]))
    open(os.path.join(OUT, 'capacity.tsv'), 'w', encoding='utf-8').write(
        'set\tachievements\twatched\tno_room\tdropped\theap_whole\n' + '\n'.join(rows) + '\n')
    missing.sort(key=lambda m: -m[0])
    txt = ['The achievements the module leaves out (tools/rachk/capacity.py, heap block %d; cheapest first, so' % a.heap,
           'the ones left out are each set\'s biggest). Points, type, title, its condition count.', '',
           'In all: %d of %d watched, %d left out in %d sets.' % (watched, tot, tot - watched, len(missing)), '']
    for n, h, ls in missing:
        txt += [h] + ls + ['']
    open(os.path.join(OUT, 'missing.txt'), 'w', encoding='utf-8').write('\n'.join(txt))
    print('%d sets, %d achievements: %d watched (%.1f%%), %d left out in %d sets' % (
        len(rows), tot, watched, 100.0 * watched / max(1, tot), tot - watched, len(missing)))
    short.sort(key=lambda s: -s[0])
    for n, name, t, w, need, achs in short:
        line = '  %-46.46s %4d of %4d  (whole: %5d KB)' % (name, w, t, need // 1024)
        if a.stats:
            conds, rep, hits, flags = shape(achs)
            line += '  %6d conditions, %3d%% in repeated groups, %4d with hit targets; %s' % (
                conds, 100 * rep // max(1, conds), hits, ' '.join('%s%d' % kv for kv in flags.most_common(5)))
        print(line)
    print('per set: out/rachk/capacity.tsv; what\'s left out: out/rachk/missing.txt')


if __name__ == '__main__':
    sys.exit(main())
