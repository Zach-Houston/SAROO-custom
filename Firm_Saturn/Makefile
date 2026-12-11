#
# Sega Saturn USB flash cart ROM
# by Anders Montonen, 2012
# Creative Commons Attribution-ShareAlike 3.0 Unported (CC BY-SA 3.0)
#

CC	=	sh-elf-gcc
AS	=	sh-elf-as
OBJDUMP = sh-elf-objdump
OBJCOPY = sh-elf-objcopy
#LDFLAGS	=	-nostartfiles -nostdlib -T ldscript
# Each function and variable in a section of its own, so the linker drops the unreferenced ones
# (--gc-sections: 5 KB of upstream's unused helpers, 2026-10-26). ldscript matches .text.* etc.
LDFLAGS	=	-nostartfiles -Wl,--gc-sections -T ldscript
FLAGS	=	-Wall -m2 -Os -fomit-frame-pointer -std=c99 -ffunction-sections -fdata-sections

LIBS	=	-lgcc

EXE	=	ssfirm.elf

OBJ	=	obj/crt0.o  \
		obj/main.o  \
		obj/sysid.o \
		obj/conio.o \
		obj/cdblock.o  \
		obj/game_load.o  \
		obj/game_patch.o  \
		obj/game_save.o  \
		obj/game_status.o  \
		obj/game_list.o  \
		obj/carousel.o  \
		obj/grid.o  \
		obj/home.o  \
		obj/snapvid.o  \
		obj/flags.o  \
		obj/sfx.o  \
		obj/about.o  \
		obj/overlay.o  \
		obj/boxview.o  \
		obj/manual.o  \
		obj/vdp1.o  \
		obj/profile.o  \
		obj/ra_hook.o  \
		obj/ra_hook_s.o  \
		obj/crc32.o  \
		obj/string.o \
		obj/printk.o \
		obj/version.o

define ECHO_CMD
	$(if $(V), , @echo "    "$(1)" " $(2))
	$(if $(V), $(3), @$(3))
endef

all	: obj BUILD_VER $(EXE)

obj:
	$(call ECHO_CMD, "MKDIR  ", obj,      mkdir obj)

BUILD_VER:
	$(call ECHO_CMD, "TOUCH  ", version.c, touch version.c)

# ssfirm.bin: the 152 KB code image, the CJK font at 0x26000, then the Latin font at 0x7C400
# (FONT_LATIN_OFF; conio.c reads it at 0x0207C400). Both end below IMGINFO at 0x80000, and the
# file stays under 512 KB (522,813 bytes).
FONT_LATIN_OFF = 508928

$(EXE)	: $(OBJ) font_latin.bin
	$(call ECHO_CMD, "LD     ", $@,       $(CC) $(LDFLAGS) $(OBJ) $(LIBS) -o $(EXE))
	$(call ECHO_CMD, "OBJDUMP", dump.txt, $(OBJDUMP) -xd $(EXE) > dump.txt)
	$(call ECHO_CMD, "OBJCOPY", tmp.bin,  $(OBJCOPY) -O binary $(EXE) tmp.bin)
	$(call ECHO_CMD, "CAT    ", ssfirm.bin, cat tmp.bin font_cjk.bin >ssfirm.bin)
	@test $$(stat -c %s ssfirm.bin) -le $(FONT_LATIN_OFF) || (echo "CJK font runs into the Latin font"; false)
	$(call ECHO_CMD, "CAT    ", font_latin.bin, truncate -s $(FONT_LATIN_OFF) ssfirm.bin && cat font_latin.bin >>ssfirm.bin)
	$(call ECHO_CMD, "RM     ", tmp.bin,  rm -f tmp.bin)

font_latin.bin : font_latin_data.c font_latin.h
	$(call ECHO_CMD, "OBJCOPY", font_latin.bin, $(CC) -c font_latin_data.c -o obj/font_latin_data.o $(FLAGS) && $(OBJCOPY) -O binary -j .fontlatin obj/font_latin_data.o font_latin.bin)

$(OBJ): main.h smpc.h vdp2.h font_latin.h


obj/%.o :	%.c
	$(call ECHO_CMD, "CC     ", $@, $(CC) -c $< -o $@ $(FLAGS))

obj/%.o :	%.S
	$(call ECHO_CMD, "AS     ", $@, $(AS) $< -o $@)

clean	:
		rm -f obj/*.o
		rm -f $(EXE) ssfirm.bin dump.txt font_latin.bin


#
# end of makefile
#
