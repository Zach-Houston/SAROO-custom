#!/bin/bash
# Build the Saturn menu firmware in WSL and stage it as out/SAROO/ssfirm.bin.
# From Windows, in the repository's root: wsl -d Ubuntu -- bash Firm_Saturn/build_wsl.sh
# Prints errors and warnings, the room left in the 152 KB code image, each object's size.
export PATH=$HOME/x-tools/sh-elf/bin:$PATH
cd "$(dirname "$0")"
REPO=$(cd .. && pwd)
make clean > /dev/null
make > /tmp/ss_build.log 2>&1; rc=$?
# (conio.c:133 is upstream's known palette-copy warning: devdocs/08)
grep -E -i "error|warning|undefined" /tmp/ss_build.log | grep -v "conio.c:133"
echo "make exit=$rc"
[ $rc -eq 0 ] || exit 1
# The image is text, rodata, data and the stack (the stack ends it); .bss is at 0x021FA000.
end=$(sh-elf-nm ssfirm.elf | awk '$3=="__stack_end"{print $1}')
printf "free in the 152 KB image: %d bytes\n" $((0x02025FFC - 0x$end))
bss=$(sh-elf-nm ssfirm.elf | awk '$3=="__bss_end"{print $1}')
printf ".bss: %d bytes of 24 KB (0x1FA000-0x200000)\n" $((0x$bss - 0x021FA000))
# (per object, before --gc-sections drops the unreferenced; the sections are .text.<name> etc.)
for o in obj/*.o; do
	sh-elf-size -A $o | awk -v f=$(basename $o .o) '$1 ~ /^\.text/{t+=$2} $1 ~ /^\.rodata/{r+=$2} $1 ~ /^\.data/{d+=$2} $1 ~ /^\.bss/{b+=$2} END{printf "  %-12s text=%6d rodata=%6d data=%5d bss=%6d\n", f, t, r, d, b}'
done
ls -l ssfirm.bin
mkdir -p $REPO/out/SAROO && cp ssfirm.bin $REPO/out/SAROO/ssfirm.bin && echo "staged out/SAROO/ssfirm.bin"
