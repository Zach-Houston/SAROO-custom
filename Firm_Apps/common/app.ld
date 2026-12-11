/*
 * Link script for SAROO menu apps: a flat binary run at 0x06004000 (high work RAM), entry
 * first. The menu reads it through read_file()'s bounce buffer: keep it under ~220 KB.
 */

OUTPUT_FORMAT("elf32-sh")
ENTRY(start)

SECTIONS
{
	. = 0x06004000;
	.text :
	{
		KEEP(*(.text.start))
		*(.text*)
	}
	.rodata : { *(.rodata*) }
	.data : { *(.data*) }
	. = ALIGN(4);
	.bss :
	{
		__bss_start = .;
		*(.bss*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	}
	__app_end = .;
}
