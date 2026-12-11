/*
 * Not linked into the firmware. The Makefile compiles this and copies the .fontlatin section
 * into font_latin.bin, which is appended to ssfirm.bin at 0x0207A400 (after the CJK font), so
 * the Latin font doesn't take 14 KB of the 144 KB code image. conio.c reads it from there.
 */

#define static __attribute__((section(".fontlatin")))
#include "font_latin.h"
