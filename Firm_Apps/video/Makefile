#
# The video player app: video.bin -> /SAROO/APPS/video.bin (see ../README.md)
#

CC      = sh-elf-gcc
AS      = sh-elf-as
OBJCOPY = sh-elf-objcopy
FLAGS   = -Wall -m2 -Os -fomit-frame-pointer -std=c99 -I../../Firm_Saturn
LDFLAGS = -nostartfiles -T ../common/app.ld -Wl,--no-warn-rwx-segments

OBJ     = obj/crt0.o obj/video.o

all: obj video.bin

obj:
	mkdir -p obj

video.bin: $(OBJ) ../common/app.ld
	$(CC) $(LDFLAGS) $(OBJ) -lgcc -o video.elf
	$(OBJCOPY) -O binary video.elf video.bin
	@echo "video.bin: $$(stat -c %s video.bin) bytes"

obj/crt0.o: ../common/crt0.S
	$(AS) $< -o $@

obj/%.o: %.c ../../Firm_Saturn/main.h ../../Firm_Saturn/app_api.h
	$(CC) -c $< -o $@ $(FLAGS)

clean:
	rm -f obj/*.o video.elf video.bin
