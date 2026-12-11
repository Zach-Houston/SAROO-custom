#
# The Achievements app: achievements.bin -> /SAROO/APPS/achievements.bin (see ../README.md)
#

CC      = sh-elf-gcc
AS      = sh-elf-as
OBJCOPY = sh-elf-objcopy
FLAGS   = -Wall -m2 -Os -fomit-frame-pointer -std=c99 -I../../Firm_Saturn
LDFLAGS = -nostartfiles -T ../common/app.ld -Wl,--no-warn-rwx-segments

OBJ     = obj/crt0.o obj/achievements.o

all: obj achievements.bin

obj:
	mkdir -p obj

achievements.bin: $(OBJ) ../common/app.ld
	$(CC) $(LDFLAGS) $(OBJ) -lgcc -o achievements.elf
	$(OBJCOPY) -O binary achievements.elf achievements.bin
	@echo "achievements.bin: $$(stat -c %s achievements.bin) bytes"

obj/crt0.o: ../common/crt0.S
	$(AS) $< -o $@

obj/%.o: %.c ../../Firm_Saturn/main.h ../../Firm_Saturn/app_api.h ../../Firm_Saturn/profile.h
	$(CC) -c $< -o $@ $(FLAGS)

clean:
	rm -f obj/*.o achievements.elf achievements.bin
