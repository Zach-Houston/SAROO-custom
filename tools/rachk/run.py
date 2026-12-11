#!/usr/bin/env python3
"""The PC check of the achievements path (tools/rachk, README.md), over a folder of sets.

For each set (a <game>.txt from tools/ratool, as on the card's /SAROO/ra), e2e.exe runs the MCU
module's load, the Saturn hook's frame as ra_runs.h specifies it, and the module's replay into
rcheevos, against a second rcheevos reading the same fake memory itself: every memory reference
and every achievement the same, every frame. Unless --no-sh2, it also runs the firmware's own
frame (ra_hook_s.S's machine code, from Firm_Saturn/ssfirm.bin) on an SH-2 interpreter beside
it: the same records, arrays and registers. Build e2e.exe first (build.bat) and, for the SH-2
part, the firmware (Firm_Saturn/build_wsl.sh).

  python tools/rachk/run.py                         every set (out/ra_sets, or the card's), 5,000 frames
  python tools/rachk/run.py --sets D:/ra --frames 1000 --only "Dragon Force" -v
  python tools/rachk/run.py --quiet --frames 200    memory left alone after 3 frames: the
                                                    frame's time when nothing changes, per set
"""
import argparse, concurrent.futures as cf, itertools, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, '..', '..'))
OUT = os.path.join(REPO, 'out', 'rachk')


def symbols():
    """the firmware's symbols (sh-elf-nm in WSL, as Firm_Saturn/build_wsl.sh has it)"""
    elf = os.path.join(REPO, 'Firm_Saturn', 'ssfirm.elf')
    if not os.path.exists(elf):
        sys.exit('no Firm_Saturn/ssfirm.elf: build the firmware first (Firm_Saturn/build_wsl.sh), or --no-sh2')
    wsl_elf = '/mnt/' + elf[0].lower() + elf[2:].replace('\\', '/')
    r = subprocess.run(['wsl', '-d', 'Ubuntu', '--exec', 'bash', '-c', '"$HOME/x-tools/sh-elf/bin/sh-elf-nm" "$0"', wsl_elf],
                       capture_output=True, text=True)
    if r.returncode != 0 or '_ra_after_vbo' not in r.stdout:
        sys.exit('sh-elf-nm failed: ' + r.stderr.strip())
    path = os.path.join(OUT, 'ssfirm.sym')
    open(path, 'w').write(r.stdout)
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sets_dir = os.path.join(REPO, 'out', 'ra_sets')
    ap.add_argument('--sets', default=sets_dir if os.path.isdir(sets_dir) else 'E:/SAROO/ra',
                    help='the folder of set files (default out/ra_sets, the card\'s copied, or else E:/SAROO/ra)')
    ap.add_argument('--frames', type=int, default=5000)
    ap.add_argument('--only', action='append', help='only the sets whose file name has this (may repeat)')
    ap.add_argument('--no-sh2', action='store_true', help='leave the firmware\'s machine code out')
    ap.add_argument('--quiet', action='store_true', help='no memory changes after the first 3 frames (E2E_QUIET)')
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('-v', action='store_true', help='each set\'s lines')
    a = ap.parse_args()

    exe = os.path.join(OUT, 'e2e.exe')
    if not os.path.exists(exe):
        sys.exit('no out/rachk/e2e.exe: run tools/rachk/build.bat first')
    # the MCU's copies of rcheevos's arithmetic (Firm_MCU/RA/rc_eval.c) are what the PC links
    if subprocess.run([sys.executable, os.path.join(HERE, 'excerpt.py'), '--check']).returncode != 0:
        sys.exit(1)
    sets = []
    for f in sorted(os.listdir(a.sets)):
        p = os.path.join(a.sets, f)
        if not f.endswith('.txt') or (a.only and not any(o.lower() in f.lower() for o in a.only)):
            continue
        with open(p, encoding='utf-8', errors='replace') as fh:
            if any(l.startswith('ach\t') for l in fh):
                sets.append(os.path.abspath(p))
    if not sets:
        sys.exit('no sets in ' + a.sets)
    env = dict(os.environ, PC_RA_DIR=os.path.abspath(a.sets))
    for k in ('E2E_RUNS_BUG', 'E2E_TRACE', 'E2E_BUG', 'E2E_QUIET', 'SH2_TRACE', 'SH2_OLD', 'SH2_FW', 'SH2_SYMS'):
        env.pop(k, None)
    if a.quiet:
        env['E2E_QUIET'] = '1'
    if not a.no_sh2:
        env['SH2_FW'] = os.path.join(REPO, 'Firm_Saturn', 'ssfirm.bin')
        env['SH2_SYMS'] = symbols()
    n = itertools.count()

    def one(s):
        wd = os.path.join(OUT, 'wd', str(next(n) % 1000))
        os.makedirs(wd, exist_ok=True)
        try:
            r = subprocess.run([exe, str(a.frames), s], capture_output=True, text=True, encoding='utf-8',
                               errors='replace', env=env, cwd=wd, timeout=3600)
        except subprocess.TimeoutExpired:
            return os.path.basename(s), 'timeout', '', '', []
        lines = [l for l in r.stdout.splitlines() if l.strip()]
        res = [l for l in lines if 'the same every frame' in l or ('DIFFERENT' in l and 'SH-2' not in l) or 'not watched' in l]
        sh = [l.strip() for l in lines if l.strip().startswith('SH-2:') and ('frames' in l or 'DIFFERENT' in l)]
        return os.path.basename(s)[:-4], r.returncode, res[-1] if res else '(no result)', sh[0] if sh else '', lines

    with cf.ThreadPoolExecutor(a.jobs) as ex:
        out = list(ex.map(one, sets))
    with open(os.path.join(OUT, 'last.txt'), 'w', encoding='utf-8') as f:
        for name, rc, res, sh, lines in out:
            f.write('== %s (exit %s)\n%s\n' % (name, rc, '\n'.join(lines)))
    same = [x for x in out if 'the same every frame' in x[2]]
    diff = [x for x in out if 'DIFFERENT' in x[2]]
    notw = [x for x in out if 'not watched' in x[2]]
    bad = [x for x in out if x[1] not in (0, 1)]
    shs = [x for x in out if x[3].startswith('SH-2: the same')]
    shd = [x for x in out if 'DIFFERENT' in x[3]]
    print('%d sets, %d frames: rcheevos the same %d, different %d, not watched %d; SH-2 %s; crashed %d'
          % (len(out), a.frames, len(same), len(diff), len(notw),
             'left out' if a.no_sh2 else 'the same %d, different %d' % (len(shs), len(shd)), len(bad)))
    for x in out:
        if x in diff or x in shd or x in bad:
            print('  %s:%s%s%s' % (x[0], ' rcheevos DIFFERENT;' if x in diff else '', ' ' + x[3] if x in shd else '',
                                   ' exit %s' % x[1] if x in bad else ''))
    if a.v:
        for x in out:
            print('%s\n   %s\n   %s' % (x[0], x[2].strip(), x[3]))
    if not a.no_sh2:
        t = []
        for x in out:
            m = re.search(r'~(\d+) us a frame \(most (\d+)\)', x[3])
            if m:
                t.append((int(m.group(1)), int(m.group(2)), x[0]))
        t.sort(reverse=True)
        print('the SH-2\'s estimate, the heaviest (%s): average / most, us' % ('nothing changing after 3 frames' if a.quiet else 'memory changing every frame'))
        for us, most, name in t[:10]:
            print('  %6d %6d  %s' % (us, most, name))
    print('each set\'s lines: out/rachk/last.txt')
    return 1 if (diff or bad or shd) else 0


if __name__ == '__main__':
    sys.exit(main())
