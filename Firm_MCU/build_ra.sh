#!/bin/bash
# Build the MCU's achievements module (Firm_MCU/RA, ra.h) with Keil's compiler (Windows; from Git Bash):
#   bash Firm_MCU/build_ra.sh          # -> Firm_MCU/mcura.bin  (SD card: /SAROO/mcura.bin)
# The same compiler and options as the App (build_keil.sh, µVision's), run directly, as
# build_video.sh does: the App loads it into D2 SRAM2 (Saturn/ra_app.c).

cd "$(dirname "$0")" || exit 1
K=
for d in "$LOCALAPPDATA/Keil_v5" "/c/Users/$USERNAME/AppData/Local/Keil_v5" /c/Keil_v5; do
	[ -x "$d/ARM/ARMCLANG/bin/armclang.exe" ] && { K="$d/ARM/ARMCLANG/bin"; break; }
done
[ -n "$K" ] || { echo "armclang not found (Keil MDK)"; exit 1; }
PACKS="$LOCALAPPDATA/Arm/Packs"
INC="-I ./inc -I ./FatFS -I ./Saturn -I ./RA -I ./RA/include -I ./RA/rcheevos -I ./RTE/_App -I ./RTE/CMSIS
	-I $PACKS/ARM/CMSIS/5.6.0/CMSIS/Core/Include -I $PACKS/ARM/CMSIS/5.6.0/CMSIS/RTOS2/Include
	-I $PACKS/ARM/CMSIS/5.6.0/CMSIS/RTOS2/RTX/Include
	-I $PACKS/Keil/STM32H7xx_DFP/2.3.1/Drivers/CMSIS/Device/ST/STM32H7xx/Include"
FLAGS="-xc -std=c99 --target=arm-arm-none-eabi -mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard
	-funsigned-char -fshort-enums -fshort-wchar -D__RTX -D__MICROLIB -Os -ffunction-sections
	-DSTM32H750xx -D_RTE_ -Wno-packed"
RCFLAGS="-DRC_NO_THREADS -DRC_STATIC -DNDEBUG -Dmalloc=ra_malloc -Dcalloc=ra_calloc -Drealloc=ra_realloc
	-Dfree=ra_free -Dstrtoul=ra_strtoul -ffp-mode=std -Wno-unused-function -Wno-unused-parameter"

mkdir -p Objects/ra
rm -f mcura.bin Objects/ra/*.o
OBJS=
# The module: the loader, the evaluator and rcheevos's arithmetic copied out (rc_eval.c, kept in
# step by tools/rachk/excerpt.py). rcheevos itself isn't on the MCU since 2026-10-30 (devdocs/15,
# phase 4): the PC compiles the sets (tools/rachk/leanc.exe, run by ratool).
for f in RA/ra.c RA/lean.c RA/rc_eval.c; do
	"$K/armclang.exe" $FLAGS -ffp-mode=std $INC -c "$f" -o "Objects/ra/$(basename "$f" .c).o" || { echo "BUILD FAILED: $f"; exit 1; }
	OBJS="$OBJS Objects/ra/$(basename "$f" .c).o"
done
"$K/armlink.exe" --cpu=Cortex-M7.fp.dp --library_type=microlib --scatter RA/ra.sct --keep=ra_head \
	--map --list=Objects/ra/mcura.map --diag_suppress=L6305W \
	$OBJS -o Objects/ra/mcura.axf || { echo "LINK FAILED"; exit 1; }
"$K/fromelf.exe" --bin Objects/ra/mcura.axf --output mcura.bin || exit 1
grep -E "Total RO|Total RW|Grand Totals" Objects/ra/mcura.map | head -3
echo "mcura.bin: $(stat -c %s mcura.bin) bytes (limit $((0x18000)))"
[ "$(stat -c %s mcura.bin)" -le $((0x18000)) ] || { echo "TOO BIG"; exit 1; }
REPO=$(cd .. && pwd)
mkdir -p "$REPO/out/SAROO" && cp mcura.bin "$REPO/out/SAROO/mcura.bin" && echo "staged out/SAROO/mcura.bin"
