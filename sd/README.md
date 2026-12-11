# SD card files kept in the repository

`sd/SAROO/` holds the card files that a build doesn't make and that most people couldn't make
themselves. Copy it over the card's `/SAROO/` (it only adds files; nothing here replaces a
setting or a save).

| File | What | Made by |
|---|---|---|
| `SAROO/home/game.spin` | the main menu's Game tile: Sega's 3D Control Pad turning | `tools/hometool` (`pad_blender.py`) |
| `SAROO/home/achievements.spin` | the Achievements tile: the Saturn logo's planet as a gold trophy | `hometool --model planet` |
| `SAROO/home/users.spin` | the Users tile: Sega's 6Player multitap | `hometool --model multitap` |
| `SAROO/home/video.spin` | the Video Player tile: a VHS tape | `hometool --model vhs` |
| `SAROO/home/boot.spin` | the Boot Menu tile: a ROM chip | `hometool --model rom` |

The tile art is rendered in Blender 5.0, so it's kept here rather than rebuilt with the
firmware. Without a file, its tile shows a flat icon. These are the versions tested on hardware.
When a tile's art changes, write the new file here
too (`python tools/hometool/hometool.py --model <m> sd/SAROO/home/<tile>.spin`), then copy it
to the card.

The main menu's opening sound (`home/open.pcm`) isn't kept here either: it's made from a
recording you have (`python tools/hometool/homesound.py <sound.wav> E:/SAROO/home/open.pcm`),
such as the Saturn BIOS's own "menu boot" sound, which is Sega's. Without it the menu opens
silently.

The firmware (`ssfirm.bin`) is never kept here: it carries Sega's boot code, which this
repository leaves out (`Firm_Saturn/sega/README.md`). Build it as
[BUILDING.md](../BUILDING.md) says, or take it from the release.
