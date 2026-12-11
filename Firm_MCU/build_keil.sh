#!/bin/bash
# Build the MCU firmware with Keil MDK (Windows; run from Git Bash):
#   bash Firm_MCU/build_keil.sh            # the App -> Firm_MCU/mcuapp.bin  (SD card: /SAROO/mcuapp.bin)
#   bash Firm_MCU/build_keil.sh BootLoader # the bootloader -> Firm_MCU/mcuboot.bin (don't install casually)
# Setup and pack versions: devdocs/08-build-and-deploy.md. UV4.exe's exit code: 0 ok, 1 warnings,
# 2 or more errors; the build log is Firm_MCU/build.log (gitignored).

cd "$(dirname "$0")" || exit 1
target=${1:-App}

uv4=
for d in "$LOCALAPPDATA/Keil_v5" "/c/Users/$USERNAME/AppData/Local/Keil_v5" /c/Keil_v5; do
	[ -x "$d/UV4/UV4.exe" ] && { uv4="$d/UV4/UV4.exe"; break; }
done
[ -n "$uv4" ] || { echo "UV4.exe not found (Keil MDK in %LOCALAPPDATA%\\Keil_v5 or C:\\Keil_v5)"; exit 1; }

case $target in
	App) out=mcuapp.bin; max=65536 ;;           # the App runs from the 64 KB ITCM
	BootLoader) out=mcuboot.bin; max=131072 ;;  # the bootloader lives in the 128 KB flash
	*) echo "target: App or BootLoader"; exit 1 ;;
esac

rm -f "$out" build.log
"$uv4" -b ssmaster.uvprojx -t "$target" -j0 -o build.log
rc=$?
grep -E "Using Compiler|Program Size|Error|error|warning" build.log | grep -v "warning #515"
tail -2 build.log
if [ $rc -ge 2 ] || [ ! -f "$out" ]; then
	echo "BUILD FAILED (UV4 exit $rc): see Firm_MCU/build.log"
	exit 1
fi
size=$(stat -c %s "$out")
echo "$out: $size bytes (limit $max)"
[ "$size" -le "$max" ] || { echo "TOO BIG"; exit 1; }
