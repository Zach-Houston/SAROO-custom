# SAROO-custom

A new menu and new features for [SAROO](https://github.com/tpunix/SAROO), the Sega Saturn
cartridge that takes the place of the console's CD drive and loads games from an SD card. This
fork builds on upstream's v0.8 firmware and runs on the same cartridge: it adds a main menu, a
box-art game browser with manuals and video snaps, user profiles, a video player, and
**RetroAchievements earned on the Saturn itself**, offline, with no emulator and no patched games.

<p align="center"><img src="doc/screens/main-menu.png" width="80%" alt="The main menu (mock-up)"/></p>

*The pictures here are mock-ups, drawn on a PC while each screen was being designed, at the
Saturn's resolution with the menu's own fonts and art. The screens on the Saturn match them
closely but differ in details, and the figures in them are made up.*

## What it adds

### A main menu

The Saturn now starts on a row of tiles: Game, Achievements, Users, Video Player, CD Player and
Boot Menu. Each tile has a small 3D model turning on it (a Control Pad, a gold trophy, a
6Player, a VHS tape, a CD and a ROM chip), rendered in Blender at the Saturn's own resolution so
it looks like something a Saturn game would draw. Upstream's menu is still there, behind the
Boot Menu tile.

### Browsing your games

<p align="center">
<img src="doc/screens/carousel.png" width="48%" alt="The carousel (mock-up)"/>
<img src="doc/screens/grid.png" width="48%" alt="The grid of every game (mock-up)"/>
</p>

* **The carousel** shows your games' box covers on a reflective floor, on shelves: Recently
  Played, Favorites, Playing, Completed, Multiplayer Classics and Try Something New. Each game's
  video snap plays behind it after a moment.
* **The grid** (Y) shows every game as a small box. You can sort and filter by genre, language
  and number of players; stopping on a game shows its details and a gameplay screenshot, then
  its video.
* **Game details** come from the LaunchBox Games Database: players, year, genre, rating, a
  description, and flags for the languages a disc has. The menu also counts each game's
  playtime and remembers your favorites and what you've finished.

### The open case

<p align="center">
<img src="doc/screens/box-view.png" width="48%" alt="The open case (mock-up)"/>
<img src="doc/screens/manual.png" width="48%" alt="The manual reader (mock-up)"/>
</p>

Opening a game shows its case: the front, the manual, each disc and the back. You can read the
manual as a booklet, zoom into any page or cover and pan around it, and start the game from the
disc you pick: the disc spins up and the game boots.

### Achievements, earned on the Saturn

<p align="center">
<img src="doc/screens/achievements.png" width="48%" alt="The Achievements screen (mock-up)"/>
<img src="doc/screens/achievements-case.png" width="48%" alt="A game's achievements on the back of its case (mock-up)"/>
</p>

RetroAchievements' sets are compiled on the PC and copied to the SD card. While you play, a small
hook in the firmware reads the game's memory every frame and the cartridge's own processor
checks it against the set, so achievements unlock on real hardware with nothing else attached.
An unlock plays a jingle over the game's sound and is saved to the card with its points.

* Every one of the 8,651 achievements in the 170 Saturn sets it was built against compiles for
  the cartridge. Unlocks have been seen on hardware in NiGHTS, Sonic Jam, Astal and others.
* **The Achievements screen** shows your points, the games you've played with their progress,
  every unlock in order, and each game's list with filters and sorting. From a game you can jump
  straight to its case in the menu, where the back of the case lists the game's achievements.
* Unlocks stay on the SD card: nothing is sent to RetroAchievements.org. Fetching the sets
  (`tools/ratool`) needs a RetroAchievements account.

### Profiles

<p align="center"><img src="doc/screens/profiles.png" width="48%" alt="The Users screen (mock-up)"/></p>

Several people can share one card. Each user has their own saves, playtime, statuses,
favorites and achievements, an avatar and an optional passcode. Admins can keep chosen games to
themselves. Profiles are optional: with them off, the menu works as one user with no passcode.

### A video player

The Video Player tile plays AVI files from the SD card at 320×240, decoded by the cartridge's
processor, with seeking and pause. `tools/videotool` converts any video ffmpeg can read,
burning in subtitles.

## Status

This is a personal project, tested on one Saturn with one cartridge. Each change is tested on
that hardware before it's called done. Achievement unlocks have been checked for the common kinds
of achievement; a few rarer kinds are still waiting for their first unlock on hardware.

## Installing

You need a SAROO cartridge running upstream's v0.8 firmware. The
[latest release](https://github.com/Zach-Houston/SAROO-custom/releases/latest) has the built
files; the tile art is in [`sd/SAROO/home/`](sd/README.md), and the video player's two files
(`mcuvideo.bin`, `APPS/video.bin`) aren't in a release yet, so build those. Put them on the SD
card, then power-cycle the Saturn. **[SD-CARD.md](SD-CARD.md) walks through setting up a card
step by step**, from the firmware to box art, manuals, video snaps and achievements.

| File on the card | What it is |
|---|---|
| `/SAROO/ssfirm.bin` | The menu firmware (the Saturn side) |
| `/SAROO/mcuapp.bin` | The cartridge's MCU firmware: upstream's v0.8 with a few small changes |
| `/SAROO/mcura.bin` | The achievements module, loaded when a game starts |
| `/SAROO/mcuvideo.bin` | The video decoder, loaded when a video plays |
| `/SAROO/APPS/*.bin` | The Achievements, Users and Video Player screens |
| `/SAROO/home/*.spin` | The main menu's tile art, from [`sd/SAROO/home/`](sd/README.md) |

To go back, copy upstream's `ssfirm.bin` and `mcuapp.bin` over them.

This repository carries no games, box art, manuals or videos. The tools in `tools/` turn your
own into the card's formats:

| Tool | Makes |
|---|---|
| `boxtool` | Box fronts, backs, spines, discs, zoom images, the grid's thumbnails and gameplay shots |
| `manualtool` | Manuals for the manual reader |
| `snaptool` | Video snaps for the carousel and the grid |
| `gameinfo` | Game details from LaunchBox's public database |
| `ratool` | Achievement sets, badges and the unlock jingle |
| `videotool` | Videos for the video player |
| `avatartool` | Profile avatars |

## Building

* **Saturn firmware and apps:** the SH-2 GCC toolchain (`tools/toolchain` builds it), in Linux
  or WSL. The firmware also needs Sega's boot binaries, which aren't in this repository:
  [Firm_Saturn/sega/README.md](Firm_Saturn/sega/README.md) says where to get them.
* **MCU firmware, achievements module and video decoder:** Keil MDK (the free Community
  licence).
* **FPGA:** unchanged from upstream (Quartus 14).

Step by step: [BUILDING.md](BUILDING.md).

## Documentation

* [SD-CARD.md](SD-CARD.md): setting up an SD card, from the firmware to box art, manuals,
  video snaps, achievements and settings.
* [BUILDING.md](BUILDING.md): building the firmware.
* [sd/README.md](sd/README.md): the main menu's tile art.

## Credits and licence

* [SAROO](https://github.com/tpunix/SAROO) by tpunix: the cartridge, its firmware and
  gateware. Licensed under the GPL-3.0, and so is this fork.
* [rcheevos](https://github.com/RetroAchievements/rcheevos) (MIT), in `Firm_MCU/RA`, and the
  achievement sets made by [RetroAchievements](https://retroachievements.org)' developers (not
  in this repository; `tools/ratool` fetches them).
* Game details from the [LaunchBox Games Database](https://gamesdb.launchbox-app.com) (fetched
  by `tools/gameinfo`, not in this repository).

Sega Saturn and the names of Sega's hardware are Sega's trademarks. This project isn't affiliated
with Sega, RetroAchievements or LaunchBox.

---

<details>
<summary>Upstream's README (Chinese)</summary>

SAROO是一个土星光驱模拟器。SAROO插在卡槽上，实现原主板的CDBLOCK的功能，从SD卡装载游戏并运行。
SAROO同时还提供1MB/4MB加速卡功能。

--------
### 一些图片

<img src="doc/saroo_v12_top.jpg" width=48%/>  <img src="doc/saroo_v12_bot.jpg" width=48%/>
<img src="doc/saroo_scr1.png" width=48%/>  <img src="doc/saroo_scr2.png" width=48%/>
<img src="doc/saroo_dev1.png"/>
<img src="doc/saroo_devhw.jpg"/>


--------
### 开发历史

#### V1.0
最初的SAROO仅仅是在常见的usbdevcart上增加了一个usbhost接口。需要对游戏主程序进行破解，将对CDBLOCK的操作转化为对U盘的操作。
这种方式需要针对每一个游戏做修改，不具备通用性。性能与稳定性也有很大问题。只有很少的几个游戏通过这种方式跑起来了。
(V1.0相关的文件未包括在本项目中)


#### V1.1
新版本做了全新的设计。采用FPGA+MCU的方式。FPGA(EP4CE6)用来实现CDBLOCK的硬件接口，MCU(STM32F103)运行固件来处理各种CDBLOCK命令。
这个版本基本达到了预期的目的，也有游戏几乎能运行了。但也有一个致命的问题: 随机的数据错误。在播放片头动画时会出现各种马赛克，
并最终死掉。这个问题很难调试定位。这导致了本项目停滞了很长时间。


#### V1.2
1.2版本是1.1版本的bugfix与性能提升，使用了更高性能的MCU:STM32H750。它频率足够高(400MHz)，内部有足够大的SRAM，可以容纳完整的CDC缓存。
FPGA内部也经过重构，抛弃了qsys系统，使用自己实现的SDRAM与总线结构。这个版本不负众望，已经是接近完美的状态了。
同时，通过把FPGA与MCU固件逆移植到V1.1硬件之上，V1.1也基本达到了V1.2的性能了。


--------
### 当前状态

测试的几十个游戏可以完美运行。  
1MB/4MB加速卡功能可以正常使用。  
SD卡支持FAT32/ExFAT文件系统。  
支持cue/bin格式的镜像文件。单bin或多bin。  
部分游戏会卡在加载/片头动画界面。  
部分游戏会卡在进行游戏时。  


--------
### 硬件与固件

原理图与PCB使用AltiumDesign14制作。  
V1.1版本需要飞线才能正常工作。不应该再使用这个版本了。  
V1.2版本仍然需要额外的一个上拉电阻以使用FPGA的AS配置方式。  

FPGA使用Quartus14.0开发。  

Firm_Saturn使用SaturnOrbit自带的SH-ELF编译器编译。  
Firm_v11使用MDK4编译。  
Firm_V12使用MDK5编译。  


--------
### SD卡文件放置

<pre>
/ramimage.bin      ;Saturn的固件程序.
/SAROO/ISO/        ;存放游戏镜像. 每个目录放一个游戏. 目录名将显示在菜单中.
/SAROO/update/     ;存放用于升级的固件.
                   ;  FPGA: SSMaster.rbf
                   ;  MCU : ssmaster.bin
</pre>


--------
一些开发中的记录: [SAROO技术点滴](doc/SAROO技术点滴.txt)

</details>
