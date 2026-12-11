#
# The profiles app: profiles.bin -> /SAROO/APPS/profiles.bin (see ../README.md)
#

CC      = sh-elf-gcc
AS      = sh-elf-as
OBJCOPY = sh-elf-objcopy
FLAGS   = -Wall -m2 -Os -fomit-frame-pointer -std=c99 -I../../Firm_Saturn
LDFLAGS = -nostartfiles -T ../common/app.ld -Wl,--no-warn-rwx-segments

OBJ     = obj/crt0.o obj/profiles.o

all: obj profiles.bin

obj:
	mkdir -p obj

profiles.bin: $(OBJ) ../common/app.ld
	$(CC) $(LDFLAGS) $(OBJ) -lgcc -o profiles.elf
	$(OBJCOPY) -O binary profiles.elf profiles.bin
	@echo "profiles.bin: $$(stat -c %s profiles.bin) bytes"

obj/crt0.o: ../common/crt0.S
	$(AS) $< -o $@

obj/%.o: %.c ../../Firm_Saturn/main.h ../../Firm_Saturn/app_api.h ../../Firm_Saturn/profile.h
	$(CC) -c $< -o $@ $(FLAGS)

clean:
	rm -f obj/*.o profiles.elf profiles.bin
