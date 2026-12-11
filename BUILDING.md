# Building SAROO-custom

The firmware has three parts, built with two toolchains:

| Part | Files it makes | Toolchain |
|---|---|---|
| The Saturn side: the menu and its apps | `ssfirm.bin`, `APPS/*.bin` | SH-2 GCC, in Linux or WSL |
| The cartridge's MCU: the CD-drive emulation, the achievements module, the video decoder | `mcuapp.bin`, `mcura.bin`, `mcuvideo.bin` | Keil MDK, on Windows |
| The FPGA | `SSMaster.rbf` | Quartus 14. Unchanged from upstream: use upstream's |

Each file goes on the SD card as [SD-CARD.md](SD-CARD.md) describes. The cartridge reads them
when the Saturn is switched on, so power-cycle after copying new ones.

## The Saturn side

### One-time setup

In Ubuntu (or WSL on Windows), install the build tools, then build the SH-2 cross compiler
(binutils 2.42, GCC 13.2.0 and newlib, into `~/x-tools/sh-elf`; about 10 minutes):

```bash
sudo apt-get install -y build-essential bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev wget xz-utils git gpg
bash tools/toolchain/build_sh_toolchain.sh
```

The firmware also needs Sega's boot code, which this repository doesn't carry: copy the ten
`sys_*.bin` files into `Firm_Saturn/sega/` from upstream, as
[Firm_Saturn/sega/README.md](Firm_Saturn/sega/README.md) says.

### Building

From the repository's root:

```bash
bash Firm_Saturn/build_wsl.sh          # the menu    -> out/SAROO/ssfirm.bin
bash Firm_Apps/build_wsl.sh achievements   # an app  -> out/SAROO/APPS/achievements.bin
bash Firm_Apps/build_wsl.sh profiles
bash Firm_Apps/build_wsl.sh video
```

On Windows, run the same from PowerShell in the repository's root with
`wsl -d Ubuntu -- bash Firm_Saturn/build_wsl.sh`, and so on.

The menu's code must fit in 152 KB (the image holds two fonts after it): the build fails if it
doesn't, and the script prints how much room is left. An app needs a menu built from the same
version of `Firm_Saturn/app_api.h`, so after changing that file copy both.

## The MCU side

### One-time setup

1. Install **Keil MDK, Community edition** from
   [keil.arm.com/mdk-community](https://www.keil.arm.com/mdk-community/) (free for non-commercial
   use, with an Arm account). The free MDK-Lite isn't enough: it stops at 32 KB, and the MCU
   firmware is about 60 KB.
2. Activate the licence: in µVision, File → License Management → User-Based License, and pick
   "Keil MDK Community".
3. In µVision's Pack Installer, install `Keil::STM32H7xx_DFP` **2.3.1** and `ARM::CMSIS`
   **5.6.0** (an old version: it's under the pack's previous versions). The project needs these
   two exact versions; newer ones can be installed alongside.

The project uses Arm Compiler 6.24, which comes with current versions of MDK.

### Building

From Git Bash on Windows (not WSL), in the repository's root:

```bash
bash Firm_MCU/build_keil.sh       # the MCU firmware      -> Firm_MCU/mcuapp.bin
bash Firm_MCU/build_ra.sh         # achievements module  -> Firm_MCU/mcura.bin
bash Firm_MCU/build_video.sh      # video decoder        -> Firm_MCU/mcuvideo.bin
```

`build_keil.sh` checks the firmware against its 64 KB limit. A warning about
`Device:Startup` in `build.log` is expected. Don't build or install the bootloader
(`build_keil.sh BootLoader`): the cartridge keeps upstream's.

`Firm_MCU/` is upstream's v0.8 MCU firmware (the release that goes with FPGA gateware 05) with
a few small changes. To go back to upstream, copy upstream's `mcuapp.bin` and `ssfirm.bin` back
together.

## The PC tools

The tools in `tools/` are Python 3 scripts with no build step; [SD-CARD.md](SD-CARD.md) lists
what each needs. `tools/rachk` is a PC check of the achievements code (the MCU module against
rcheevos, and the Saturn hook on an SH-2 interpreter): see its README.
