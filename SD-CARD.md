# Setting up the SD card

This guide takes you from an empty SD card to the full menu: your games with their boxes,
manuals, video snaps, game details and achievements. Only the first two steps are needed. Every
step after that is optional, and the menu does without whatever you leave out: a game with no
box art gets a plain card, a game with no manual has no Manual stop in its case, and so on.

The tools are Python scripts in [`tools/`](tools/) that you run on a PC. They turn files you
already have (box scans, manual PDFs, video clips) into the formats the Saturn can draw. This
repository doesn't include any games or art.

## What you need

* A SAROO cartridge running upstream's v0.8 firmware.
* An SD card formatted as FAT32 or exFAT.
* A PC with [Python 3](https://www.python.org/downloads/), and for some steps:

  | For | Install |
  |---|---|
  | Box art, avatars, achievements | Pillow: `pip install pillow` |
  | Manuals | pypdfium2 and Pillow: `pip install pypdfium2 pillow` |
  | Video snaps and videos | [ffmpeg](https://ffmpeg.org/download.html), with `ffmpeg` and `ffprobe` on your `PATH` |
  | Art sets that come as `.rar` files | [7-Zip](https://www.7-zip.org/) |

The commands below are run from the repository's root folder and assume the SD card is `E:`.
Change `E:` to your card's drive letter. Every tool can also write to a folder on your PC
instead: point `--games` at a copy of your `ISO` folder and copy the results over afterwards.

## 1. The firmware

Copy these files onto the card:

| Put it at | From |
|---|---|
| `/SAROO/ssfirm.bin` | The [latest release](https://github.com/Zach-Houston/SAROO-custom/releases/latest) |
| `/SAROO/mcuapp.bin` | The release |
| `/SAROO/mcura.bin` | The release (needed for achievements) |
| `/SAROO/APPS/achievements.bin`, `/SAROO/APPS/profiles.bin` | The release |
| `/SAROO/home/*.spin` | This repository's [`sd/SAROO/home/`](sd/SAROO/home/): the main menu's tile art |
| `/SAROO/mcuvideo.bin`, `/SAROO/APPS/video.bin` | Not in a release yet: build them ([BUILDING.md](BUILDING.md)). Only the video player needs them |

The cartridge reads the firmware only when the Saturn is switched on, so turn the Saturn off and
on again after copying a new one. To go back to upstream's menu, copy upstream's `ssfirm.bin`
and `mcuapp.bin` over these.

## 2. Your games

Each game goes in a folder of its own under `/SAROO/ISO/`, holding its disc image: a `.cue` with
its `.bin` files, or an `.iso`.

```
/SAROO/ISO/
  Astal (USA)/
    Astal (USA).cue
    Astal (USA).bin
  Panzer Dragoon Saga (USA) (Disc 1)/
    ...
  Panzer Dragoon Saga (USA) (Disc 2)/
    ...
```

**Name the folders the way the art sets name the games.** The tools find each game's box,
manual, clip and details by its folder name, and the art sets use the
[Redump](http://redump.org/discs/system/ss/) names: the title, then the region and other tags
in brackets, like `Astal (USA)`. The closer your folder names are to those, the more the tools
match. A game on several discs is one folder per disc, each ending in ` (Disc 1)`,
` (Disc 2)` and so on. The menu groups them into one game with one box.

A folder you'd rather not rename can be matched under another name: add a line to
`/SAROO/aliases.txt`: the folder's name, a Tab, then the name to match it as. After step 3,
the menu shows the game under that name too.

```
GRANDIA_1	Grandia (Japan) (Translated En) (Disc 1)
```

With the firmware and games in place, the menu works. Everything below adds to it.

## 3. Game details

The year, genre, number of players, rating and description come from the LaunchBox Games
Database. Download its free database file,
[Metadata.zip](https://gamesdb.launchbox-app.com/Metadata.zip) (about 110 MB), then run:

```
python tools/gameinfo/gameinfo.py --metadata Metadata.zip --games E:/SAROO/ISO
```

It writes `/SAROO/gameinfo.txt` and `/SAROO/gameabout.txt`, and lists the games it couldn't
match. For one of those, look the game up on the [LaunchBox site](https://gamesdb.launchbox-app.com)
and give its name there with `--match "Your folder name=LaunchBox's name"`. Run it again
whenever you add games.

## 4. Box art

`boxtool` makes everything the carousel, the grid and the open case show. It reads box art
sets: a zip, a `.rar` or a folder of images, one per game, named after the game. Sets made for
frontends such as LaunchBox work, for example EmuMovies' Sega Saturn sets ("Boxes-2D",
"Boxes-Back", "Boxes-Spine", "Game Media-2D" for discs, "Snaps-Gameplay" for screenshots).

**First check what matches,** without writing anything:

```
python tools/boxtool/boxtool.py --games E:/SAROO/ISO --fronts "<fronts set>" --dry-run
```

**Then make the images.** Every option is optional; give the ones you have sets for:

```
python tools/boxtool/boxtool.py --games E:/SAROO/ISO --fronts "<fronts set>" --backs "<backs set>" --spines "<spines set>" --discs "<discs set>" --shots "<gameplay screenshots set>" --zoom --thumbs
```

| Option | Makes | Shown |
|---|---|---|
| `--fronts` | `box/front/` | The box in the carousel and on the front of the case |
| `--backs` | `box/back/` | The back of the case |
| `--spines` | `box/spine/` | The edges of the boxes in the carousel, and the case as it turns |
| `--discs` | `box/disc/` | The discs inside the case. A disc no set has is drawn by the menu |
| `--shots` | `box/shot/` | The gameplay screenshot in the grid's info panel |
| `--zoom` | `box/zoom/` | The large images you zoom into with X in the case (about 1 MB a box) |
| `--thumbs` | `box/thumbs.bin` | The small boxes in the grid. Run it last, or again after adding fronts |

* **It only fills gaps.** Without `--force`, a run writes only the images that are missing, so
  you can run it again with another set to fill what the first one lacked. Give an option more
  than once to combine sets, best one first: `--fronts "<set 1>" --fronts "<set 2>"`.
* **A game a set has under another name** (another region's release, say) can be matched with
  `--match "Your game's name=The set's name"`.
* **Space:** about 100 KB a game without `--zoom`, about 3 MB with it.

## 5. Manuals

`manualtool` turns manual scans (PDFs, one per game, named after the game) into pages for the
manual reader. Give it a set of US manuals, Japanese manuals, or both, for example EmuMovies'
"Game Manuals-USA" and "Game Manuals-Japan":

```
python tools/manualtool/manualtool.py --games E:/SAROO/ISO --us "<US manuals>" --jp "<Japanese manuals>" --dry-run
python tools/manualtool/manualtool.py --games E:/SAROO/ISO --us "<US manuals>" --jp "<Japanese manuals>"
```

It writes `box/manual/<game>/us/` and `.../jp/`. Manuals are big: about 0.6 MB a US page and
1.1 MB a Japanese one, so 25 to 50 MB a game. A stopped run picks up where it left off.

## 6. Video snaps

A video snap is a short silent clip of the game, played behind the carousel, in the grid's info
panel and in the open case. `snaptool` converts clips (`.mp4`, named after the games, for
example EmuMovies' "Video Snaps"):

```
python tools/snaptool/snaptool.py --snaps "<folder of clips>" --games E:/SAROO/ISO --out E:/SAROO/snaps --dry-run
python tools/snaptool/snaptool.py --snaps "<folder of clips>" --games E:/SAROO/ISO --out E:/SAROO/snaps
```

Each becomes `/SAROO/snaps/<game>.vid`, about 290 KB a second (10 MB for a 35-second clip;
`--seconds 20` keeps only the first 20 seconds). Keep the original clips off the card: the
cartridge searches the `snaps` folder for each clip, and extra files there slow it down.

## 7. Achievements

The achievement sets come from [RetroAchievements](https://retroachievements.org), so you need
a free account there. `ratool` hashes each of your discs the way RetroAchievements does, fetches
the sets for the ones it knows, and writes them, their badges and the unlock jingle to
`/SAROO/ra/`:

```
python tools/ratool/ratool.py --games E:/SAROO/ISO --user <your RetroAchievements user name>
```

* It asks for your password once, uses it to log in, and never saves it.
* **The first run takes about an hour:** it fetches every Saturn set, so games you add later get
  theirs without logging in again. Later runs are quick, and a stopped run carries on. It keeps
  them in `ra_cache/` next to your `ISO` folder, about 18,000 small files: add
  `--cache C:/ra_cache` to keep that on your PC instead of the card.
* **A disc only gets a set if RetroAchievements knows that exact dump.** Sets are made for
  particular releases (usually the Redump ones), and the tool tells you when a disc of yours is
  another version, naming the set it would have matched.
* `--jingle sound.wav` uses your own unlock sound (up to 5 seconds) instead of the built-in chime.

Unlocks are saved on the card, in `/SAROO/achievements.txt` (and each user's own folder, with
profiles). Nothing is sent to RetroAchievements.

## 8. Users

The first time the menu starts, it asks whether more than one person will play. If you say yes,
the Users tile lets you add people, each with their own saves, playtime, favorites and
achievements, an optional passcode, and an avatar. To have avatars to choose from, convert some
pictures (any PNGs or JPGs, cropped to a square) with `avatartool`:

```
python tools/avatartool/avatartool.py "<folder of pictures>" --out E:/SAROO/users/avatars
```

## 9. Videos

The Video Player plays `.avi` files from `/SAROO/video/`. `videotool` converts any video ffmpeg
can read, at 320×240 with its subtitles burnt in:

```
python tools/videotool/videotool.py "C:/Videos/My Show - E01.mkv" --out E:/SAROO/video --avi
```

About 400 MB for a 24-minute episode. It needs `mcuvideo.bin` and `APPS/video.bin` from step 1.

## 10. A sound for the main menu (optional)

The main menu can play a short sound as it opens, from a WAV of your choice:

```
python tools/hometool/homesound.py <sound.wav> E:/SAROO/home/open.pcm
```

## The finished card

```
/SAROO/
  ssfirm.bin  mcuapp.bin  mcura.bin  mcuvideo.bin
  APPS/          achievements.bin  profiles.bin  video.bin
  home/          the main menu's tile art (*.spin), open.pcm
  ISO/           your games, a folder per disc
  aliases.txt    other names to match folders under (optional)
  gameinfo.txt  gameabout.txt              game details (step 3)
  box/           front/ back/ spine/ disc/ shot/ zoom/ thumbs.bin (step 4), manual/ (step 5)
  snaps/         video snaps (step 6)
  ra/            achievement sets (step 7)
  users/         profiles and avatars (step 8)
  video/         videos (step 9)
```

The menu also writes its own files there: `status.txt` (what you've played, your favorites),
`playtime.txt`, `achievements.txt`, and the save files `SS_SAVE.BIN` and `SS_MEMS.BIN`. Back
those up with your saves.

## Settings (`saroocfg.txt`, optional)

`/SAROO/saroocfg.txt` holds a few settings and per-game fixes. It looks like an INI file, and
**its first section must be `[global]`**:

```
[global]
sort_mode = 1
category = "RPG"
category = "Shooters"

[T-1248G   V1.004]
sector_delay = 2000
```

| Setting | What it does |
|---|---|
| `sort_mode = 1` | Sorts the game list A to Z (`0`: the folders' order on the card) |
| `category = "Name"` | Adds a category (up to 12). Its games then go in `/SAROO/ISO/Name/<game>/`, and the menu asks for a category first |
| `playtime = 0` | Stops the cartridge counting each game's playtime |

A game's own section is named after the product ID and version on its disc, as in
`[T-1248G   V1.004]` above; include the version. In it:

| Setting | What it does |
|---|---|
| `sector_delay = 2000` | Slows the emulated drive down, in microseconds a sector: the usual fix for a game that hangs in a movie or while loading |
| `exmem_1M` or `exmem_4M` | Has the cartridge act as a 1 MB or 4 MB RAM cart, for games that need one |

Upstream's [doc/saroocfg.txt](doc/saroocfg.txt) has working delays for about 30 games (its
comments are in Chinese).
