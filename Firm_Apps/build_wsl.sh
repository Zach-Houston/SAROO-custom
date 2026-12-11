#!/bin/bash
# Build a menu app in WSL and stage it as out/SAROO/APPS/<app>.bin.
# From Windows, in the repository's root: wsl -d Ubuntu -- bash Firm_Apps/build_wsl.sh video
export PATH=$HOME/x-tools/sh-elf/bin:$PATH
APP=${1:?usage: build_wsl.sh <app folder, e.g. video>}
cd "$(dirname "$0")"
REPO=$(cd .. && pwd)
cd "$APP" || exit 1
make clean > /dev/null
make 2>&1 | grep -v "^mkdir\|^sh-elf-"; rc=${PIPESTATUS[0]}
echo "make exit=$rc"
[ $rc -eq 0 ] && [ -f $APP.bin ] || exit 1
sh-elf-nm $APP.elf | grep -E " (start|_app_main|__bss_end|__app_end)$"
ls -l $APP.bin
mkdir -p $REPO/out/SAROO/APPS && cp $APP.bin $REPO/out/SAROO/APPS/$APP.bin && echo "staged out/SAROO/APPS/$APP.bin"
