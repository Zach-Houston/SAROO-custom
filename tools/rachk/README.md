# rachk: the achievements path, checked on the PC

Nothing in the achievements path can be watched on the Saturn while it runs, and a hardware test
only shows that a game runs and an achievement unlocks. This checks the whole path on the PC,
every frame, for every set on the card ([devdocs/12](../../devdocs/12-achievements.md)):

* **The module against rcheevos.** For each set, the MCU module's own load (`Firm_MCU/RA/ra.c`,
  compiled for the PC with the heap laid out as on the MCU) builds the watch list. The Saturn
  hook as `Firm_Saturn/ra_runs.h` specifies it (its install, then each frame) reads a fake work
  RAM in the real byte order and writes the log. The module replays the log into its rcheevos.
  A second rcheevos, with the same achievements, reads the fake RAM itself. Every frame both must
  agree: every memory reference rcheevos keeps (plain reads, sums, pointer reads) and every
  achievement's state and measured value. The RAM changes at random watched bytes every frame,
  and every 7th frame each pointer is aimed at a valid target through its chain.
* **The firmware's machine code against `ra_runs.h`** (`sh2run.c`). The frame the Saturn runs is
  assembly (`Firm_Saturn/ra_hook_s.S`). Its machine code, from the built `ssfirm.bin`, runs on a
  small SH-2 interpreter beside the model. Every frame it must give the same records in the same
  order and leave the same arrays. It must also put back every register of the game's, use at
  most 44 bytes of the game's stack, read only the game's memory, and write only the hook's own.
  V-blank-in's tail does the frame every 5th frame (a game masking V-blank-out), and the CD-level
  boost must be called exactly when the MCU asks for it.
* **The compact engine against the module's rcheevos** (since 2026-10-30; the leaner engine of
  [devdocs/15](../../devdocs/15-achievements-lean-engine.md), `Firm_MCU/RA/lean.c`). Since
  2026-10-30 the module itself compiles it after the load (into its on-chip heap, laid out as the
  MCU's four blocks) and evaluates with it; in the PC build the module runs its rcheevos beside it
  at the same moment (`RA_PC_BOTH`), so every achievement's state and measured value must be the
  same in all three, every frame. Its line per set gives the compact form's size in the module's
  heap, what was left out for room, and the arena rcheevos's parse took. `LEAN=0` puts the
  module's `ra/nolean` switch on: rcheevos evaluates, as before 2026-10-30.

Any part prints DIFFERENT, with the frame and what differed, when something is off. Breaking
the model on purpose shows both catch it: `E2E_RUNS_BUG=1` (a word read as 0) or `E2E_BUG=1`
(the entries' reads one byte off).

**The fuzz test**, `lfuzz.exe` (`lfuzz.c`), checks the compact engine on what the card's sets
never exercise: random condition strings from rcheevos's grammar (every flag, size and operator,
hits, pauses, resets, pointer chains, sums, Remember/Recall, floats, BCD and inverted reads,
groups repeated between achievements), activated in a stock rcheevos and compiled from it, over
a small RAM that changes at random:

```
out\rachk\lfuzz.exe <seed> <sets> <frames> [achievements a set]     e.g. lfuzz.exe 1 300 1500 16
```

It prints what it checked and, for a difference, the seed, set, frame and the achievement's
string; `LFUZZ_BUG=1` runs the engine twice every 50th frame, to show the check sees one. Run a
dozen seeds after any change to `lean.c`: the two differences it has found were rcheevos's own
optimized comparators disagreeing with its general path (devdocs/15, phase 1).

## Building and running

Needs Visual Studio 2022 (Community; 32-bit `cl`, as the MCU is 32-bit), Python 3, and for the
SH-2 part the firmware built (`Firm_Saturn/build_wsl.sh`: `ssfirm.bin` and `ssfirm.elf`, whose
symbols `run.py` reads with WSL's `sh-elf-nm`).

```
tools\rachk\build.bat                     -> out\rachk\e2e.exe, pcrun.exe, lean.exe, lfuzz.exe, leanc.exe
python tools\rachk\run.py                 every set (out\ra_sets, or else E:\SAROO\ra), 5,000 frames
python tools\rachk\run.py --sets <dir> --frames 1000 --only "Dragon Force" -v
python tools\rachk\run.py --quiet --frames 200
```

The sets are `tools/ratool`'s files (`<game>.txt`, on the card in `/SAROO/ra`; they aren't in the
repo). `run.py` runs six at once and prints a summary line, then any set that differed. It also
prints the SH-2's estimate of the heaviest sets' frame times, and writes every set's output to
`out\rachk\last.txt`. It exits with 1 when anything differed. The whole card (170 sets, 5,000
frames each) takes a few minutes.

`--quiet` leaves the memory alone after the first three frames. That gives the frame's time when
nothing changes, as in a game sitting on a movie or a title screen. Without it, memory changes
every frame and most frames run the second pass, so the times are a stress figure.

## How much of each set fits

`capacity.py` runs `pcrun.exe` (the module's load alone, `pcrun.c`, built by `build.bat`) over
the sets with the heap laid out as on the MCU: four blocks, the third the size the module leaves
(`--heap`, 115,864 since 2026-10-30, the module without rcheevos: the module map's "Execution Region RA" size says where the
module ends, SRAM3's end is `0x30048000`). It writes `out/rachk/capacity.tsv` (per set:
achievements, watched, no room, the room the compact form would take in one block) and
`out/rachk/missing.txt` (what's left out, by title), and prints the sets that don't load whole
(`PC_NOLEAN=1` in the environment: the module's old way, rcheevos on the four blocks). `--stats` adds what they're made
of (conditions, flags, groups repeated across achievements, hit targets): the leaner engine's
numbers ([devdocs/15](../../devdocs/15-achievements-lean-engine.md)).

```
python tools\rachk\capacity.py --stats
```

## The sets' compiler for the card

`leanc.exe` (`leanc.c`, built by `build.bat`) is what the MCU module needs since the afternoon of
2026-10-30 ([devdocs/15](../../devdocs/15-achievements-lean-engine.md), phase 4): the module no
longer parses a set, it loads `/SAROO/ra/<game>.lean`. For each `<game>.txt` given, `leanc.exe`
runs the module's own load on the PC exactly as `e2e.exe` does (rcheevos parses, the watch list
and the hook's budget are decided, `lean_compile()` runs, with the heap laid out as the MCU's four
blocks, the third 1 KB smaller than it is so what fits here fits there) and writes `<game>.lean`
beside the `.txt`: the module's blob (its header, the achievements' ids and points, the hook's
watch list, the compact form). One line per set: how many compiled and why the rest weren't,
the list's size and the hook's time by the module's count, and its runs through a pointer
(`ra.c` `fold_runs()`, 2026-10-30: only Dragon Force's list has one). `RA_NO_RUNS=1` in the
environment compiles without them (the switch to back that change out with the firmware kept);
`e2e.exe` takes it too. `RA_NO_TABLES=1` likewise leaves index tables out (the chains as entries,
`ra.c` `tbl_decide()`; the evening of 2026-10-30), and `RA_BUDGET=<tenths of a µs>` overrides
the hook's budget, for a measurement's list (e.g. a whole Shining Force III for its Y page).
The line also gives the plain words' runs, the `RUN` entries and the reads served from tables.
`RA_MECH=<file>` appends a line per achievement with special handling or not watched, which
`python tools/rachk/mechanisms.py` gathers over a folder of sets into
`devdocs/16-achievement-mechanisms.md` (regenerate it after a change to the sets or the builder).
`tools/ratool` runs it for every set it writes; by hand, from a working folder of its own:

```
set PC_RA_DIR=C:\path\to\SAROO-custom\out\ra_sets
out\rachk\leanc.exe C:\path\to\SAROO-custom\out\ra_sets\*.txt      (Git Bash or Python expand the *)
```

The PC build of the module (`RA_COMPILER` in `ra.c`, `LEAN_COMPILER` in `lean.c`) packs the same
blob after every compile and loads it back the way the MCU does, so `e2e.exe` checks the loader
and the loaded form on every set. The MCU's build has only the loader, the evaluator and
`Firm_MCU/RA/rc_eval.c`: rcheevos's typed arithmetic and size transforms copied out of
`value.c` and `memref.c` by `excerpt.py` (`run.py` first checks that copy is current:
`python tools/rachk/excerpt.py --check`; after a change to rcheevos, run it without `--check`).

## The leaner engine's sizes

`lean.exe` (`lean.c`, built by `build.bat`) is phase 0 of the leaner engine
([devdocs/15](../../devdocs/15-achievements-lean-engine.md)): each set loaded whole by the module's
own code (one heap big enough for everything), then its triggers walked as the compiler will walk
them, and the compact form's bytes counted from rcheevos's parsed structures: the value nodes
(rcheevos's memref pool), the constants, the conditions kept (AddSource, SubSource, AddAddress
and Remember are folded into operands at parse time and not kept), the groups and which of them
repeat within the set, the hit counters and bits each achievement's state needs, and the arena
rcheevos itself takes while the set loads (its pool and the biggest trigger). It prints the
layouts' totals: the plan's first (12-byte conditions, 16-byte expression nodes), the tight one
(8-byte conditions with the hit targets in the group's table, 12-byte expression nodes unless
something reads their delta), and that one with expression chains (a sum's running totals as
4-byte steps of one node). One tab-separated line per set; the totals and the sets that still
wouldn't fit on stderr. Run it from a working folder of its own (it writes `lean_playtime.txt`):

```
cd out\rachk\wd\lean
set PC_RA_DIR=C:\path\to\SAROO-custom\out\ra_sets
..\..\lean.exe C:\path\to\SAROO-custom\out\ra_sets\*.txt > ..\..\lean.tsv
```

(From Git Bash the paths must be Windows ones, `cygpath -w`: the set's name is cut at the last
backslash, as the module cuts the card's path. `cmd` doesn't expand the `*`: list the files, or
run it from Git Bash or Python.) Nothing is evaluated: the numbers are what devdocs/15 reports.

**The sets** default to `out/ra_sets` (gitignored): a copy of the card's `/SAROO/ra/*.txt` made
2026-10-30, so the PC work needs no card. Copy them again after `tools/ratool` changes the card's
(`--sets E:\SAROO\ra` reads the card itself); `run.py` takes `--sets` the same way.

## The estimate of the Saturn's time

The interpreter counts what costs time on the Saturn. Each 16-byte cache line of code or data
read through the cached window is a line fill (the game has pushed the hook's lines out since
the last frame). It also counts uncached cartridge accesses, work RAM reads and instructions. The
costs per item were fitted to the C hook of `52035e7`, run the same way (`SH2_OLD=1`, with that
commit's `ssfirm.bin` and symbols), against its Dragon Force frame on the Y page: 1.18 ms of
words, 0.34 of entries, 1.59 in all. The fit gives a cartridge access ~0.69 us (a line fill 8 of
them), an instruction ~0.072 us and a work RAM read ~0.25 us. On that scale the assembly frame was
0.97 ms, and the Y page measured 1.15 (2026-10-30): the words cost more than the fit says.

## By hand

`out\rachk\e2e.exe <frames> <set.txt>...`, from a working folder of its own (it writes
`e2e_playtime.txt` there), with:

| Variable | |
|---|---|
| `PC_RA_DIR` | the folder of set files (the module opens `/SAROO/ra/<game>.txt` there) |
| `SH2_FW`, `SH2_SYMS` | `ssfirm.bin` and its `sh-elf-nm` output: the SH-2 part runs |
| `SH2_TRACE=1` | each frame's counts, split at each read of the timer (the Y page's sections) |
| `SH2_OLD=1` | the firmware is `52035e7`'s C hook: counts only, for the fit |
| `E2E_QUIET=1` | no memory changes after frame 3 |
| `E2E_TRACE=<RA address>` | that word's value and records, frame by frame |
| `E2E_RUNS_BUG=1`, `E2E_BUG=1` | break the model on purpose |
| `E2E_ENT=<frame>` | the module's entries (values, the frame before's) after that frame and the three next |
| `LEAN=0` | the module's `ra/nolean` switch: rcheevos evaluates, as before 2026-10-30 |
| `PC_VERBOSE=1` | the module's `printk` lines (the load's counts, the compact form's) |

## Keep in step

* `e2e.c` lays the module's heap out as `Firm_MCU/RA/ra.c` does on the MCU (the four blocks'
  sizes in `main()`). Change both.
* `sh2run.c` knows the hook's state layout (`RA_STATE` in `ra_hook.c`, `S_*` in `ra_hook_s.S`:
  the boost flag at +36, the refresh at +24, the record pointer at +4). Change all three.
* The interpreter knows only the instructions the hook uses (and those `52035e7`'s C used). An
  unknown one stops the run with its opcode and address. Add it to `sh_exec()`.
* `pcinc/` stands in for the MCU's `main.h` and FatFs's `ff.h`: only what `ra.c` uses.
* `Firm_MCU/RA/lean.c` is built here with its compiler (`LEAN_COMPILER`) and rcheevos's
  objects; the MCU builds its loader and evaluator alone, with `rc_eval.c` in rcheevos's place.
  The includers of `ra.c` (`e2e.c`, `pcrun.c`, `lean.c`, `leanc.c`) name the blob's buffer
  (`RA_BLOB_BUF`) and the MCU's four heap blocks; the third block's size is the module's
  (the Keil map's region): `e2e.c`, `leanc.c` and `capacity.py` carry it.
