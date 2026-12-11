#!/bin/bash
# Rebuild the Latin font header from the BDF (WSL): bdfont built with gcc, then font_latin.h
# written here and compared with Firm_Saturn's. Run from Windows:
#   (in the repository's root) wsl -d Ubuntu -- bash tools/bdfont/build_latin_wsl.sh [--install]
# --install copies the new header over Firm_Saturn/font_latin.h.
set -e
cd "$(dirname "$0")"
gcc -Wall -g -o bdfont bdfont.c 2>&1 | grep -v "warning" || true
./bdfont cbdf/helvR14c.bdf -l latin.txt -h font_latin.h font_latin | tail -3
if cmp -s font_latin.h ../../Firm_Saturn/font_latin.h; then
	echo "font_latin.h: same as Firm_Saturn's"
else
	echo "font_latin.h: differs from Firm_Saturn's"
	diff <(grep -c . font_latin.h) <(grep -c . ../../Firm_Saturn/font_latin.h) || true
	grep -m1 font_latin_size font_latin.h ../../Firm_Saturn/font_latin.h
	if [ "$1" = "--install" ]; then
		cp font_latin.h ../../Firm_Saturn/font_latin.h
		echo "installed"
	fi
fi
