#!/bin/bash
# Build the MCU's video player (Firm_MCU/Video, ov.h) with Keil's compiler (Windows; from Git Bash):
#   bash Firm_MCU/build_video.sh       # -> Firm_MCU/mcuvideo.bin  (SD card: /SAROO/mcuvideo.bin)
# The same compiler and options as the App (build_keil.sh, µVision's), run directly: the App
# loads it into AXI SRAM (Saturn/video.c). Built apart for room (the App is 64 KB at most).

cd "$(dirname "$0")" || exit 1
K=
for d in "$LOCALAPPDATA/Keil_v5" "/c/Users/$USERNAME/AppData/Local/Keil_v5" /c/Keil_v5; do
	[ -x "$d/ARM/ARMCLANG/bin/armclang.exe" ] && { K="$d/ARM/ARMCLANG/bin"; break; }
done
[ -n "$K" ] || { echo "armclang not found (Keil MDK)"; exit 1; }
PACKS="$LOCALAPPDATA/Arm/Packs"
INC="-I ./inc -I ./FatFS -I ./Saturn -I ./Video -I ./RTE/_App -I ./RTE/CMSIS
	-I $PACKS/ARM/CMSIS/5.6.0/CMSIS/Core/Include -I $PACKS/ARM/CMSIS/5.6.0/CMSIS/RTOS2/Include
	-I $PACKS/ARM/CMSIS/5.6.0/CMSIS/RTOS2/RTX/Include
	-I $PACKS/Keil/STM32H7xx_DFP/2.3.1/Drivers/CMSIS/Device/ST/STM32H7xx/Include"
FLAGS="-xc -std=c99 --target=arm-arm-none-eabi -mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard
	-funsigned-char -fshort-enums -fshort-wchar -D__RTX -D__MICROLIB -Os -ffunction-sections
	-DSTM32H750xx -D_RTE_ -Wno-packed"

mkdir -p Objects/video
rm -f mcuvideo.bin
for f in Video/video.c ../tools/vidquant/vq.c; do
	"$K/armclang.exe" $FLAGS $INC -c "$f" -o "Objects/video/$(basename "$f" .c).o" || { echo "BUILD FAILED: $f"; exit 1; }
done
"$K/armlink.exe" --cpu=Cortex-M7.fp.dp --library_type=microlib --scatter Video/ov.sct --keep=ov_head \
	--map --list=Objects/video/mcuvideo.map --diag_suppress=L6305W \
	Objects/video/video.o Objects/video/vq.o -o Objects/video/mcuvideo.axf || { echo "LINK FAILED"; exit 1; }
"$K/fromelf.exe" --bin Objects/video/mcuvideo.axf --output mcuvideo.bin || exit 1
grep -E "Total RO|Total RW|Grand Totals" Objects/video/mcuvideo.map | head -3
echo "mcuvideo.bin: $(stat -c %s mcuvideo.bin) bytes"
