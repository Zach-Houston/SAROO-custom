# Menu apps

Programs the SAROO menu loads from the SD card and runs from its main menu, for features too
big for the 152 KB menu image (`Firm_Saturn`, which has a few KB left). Each is a flat SH-2
binary, `/SAROO/APPS/<name>.bin`, read into high work RAM at `0x06004000` and called with a
table of the menu's services: `Firm_Saturn/app_api.h` (file reads, the pad, the timer, text and
the theme, fades, sounds, the pop-ups, `snprintf`, and `app_exit()` back to the main menu).

| App | Main-menu tile | What |
|---|---|---|
| `video/` | Video Player | Plays shows and films converted by `tools/videotool` from `/SAROO/video` |
| `profiles/` | Users (and at power-up) | Who's playing: users, passcodes, admin settings, an admin's non-admin passcode (`devdocs/menu/profiles.md`); API v2 |
| `achievements/` | Achievements | The user's RetroAchievements earned on the Saturn, in the grid's frame: an overview card, the games played with their progress, every unlock, a game's achievements with badges, a details screen, the game's video snap in its panel, Z to open the game's case in the game menu (`devdocs/13-achievements-menu.md`, `devdocs/12-achievements.md`, `devdocs/14-achievements-in-the-menu.md`); API v4 |

## Building

In WSL Ubuntu, with the `sh-elf` toolchain from `tools/toolchain` (as for `Firm_Saturn`):

```
export PATH=$HOME/x-tools/sh-elf/bin:$PATH
cd Firm_Apps/video && make        # -> video.bin: copy it to /SAROO/APPS/video.bin
```

`common/` holds what every app shares: `crt0.S` (clears the app's `.bss`, calls
`app_main(api)`; returning ends the app) and `app.ld` (links at `0x06004000`, entry first).
Apps include `Firm_Saturn`'s headers for the types, the register macros and `app_api.h`, and
link newlib for `memcpy`, `strchr` and so on. Use the menu's `snprintf` (`api->snprintf`), not
newlib's.

## Rules

* An app gets the screen faded out, VDP1 stopped, the menu's VDP2 setup as it was (NBG0 the
  8-bit text bitmap at VRAM 0; palette entries 0-15 the theme), and the MCU idle. It owns
  cartridge SDRAM `0x22100000`-`0x221E0000` and `0x22400000`-`0x22800000`, and work RAM from
  its own end to `0x060F0000`. It runs on the menu's stack.
* Put back anything the menu doesn't set up again at its start: e.g. `CYCB0L/U` if you change
  VRAM access cycles. The menu restarts when the app ends (`app_exit()`: `.data` restored,
  `SSCMD_STARTUP` again, the main menu on the app's tile), so most state comes back by itself.
* Sound RAM `0x58000`-`0x80000` is the menu's sound effects: an app that uses it calls
  `api->sfx_init()` before the menu's sounds play again.
* The file is read through `read_file()`'s bounce buffer: keep it under ~220 KB.
* `app_api.h` only grows at its end (raise `APP_API_VERSION`); an app checks `api->version`.
* Never hand `read_file()` a buffer on the stack or in the app's own data: the menu's stack and
  the cartridge image are at cached addresses, and `read_file()` passes a cartridge address to
  the MCU as it is, so the SH-2 can read a stale cache line instead of the MCU's bytes (the
  Achievements app's badge headers, 2026-10-27). Read into SDRAM (`0x22xxxxxx`, uncached), or
  into work RAM, which `read_file()` bounces through the mailbox.
