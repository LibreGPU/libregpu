/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Linker script for open-rgx-fw (PowerVR Rogue MIPS32r2/microMIPS, BVNC 36.56.104.183).
 *
 * Implements the memory map and PT_LOAD layout specified in
 * cleanroom-gpu/specs/00_architecture_and_v3_format.md (Section 5.2).
 */

OUTPUT_FORMAT("elf32-tradlittlemips")
OUTPUT_ARCH(mips)
ENTRY(_start)

MEMORY
{
	BOOT (rx) : ORIGIN = 0xBFC00000, LENGTH = 0x00001000
	EXC  (rx) : ORIGIN = 0x9FC02000, LENGTH = 0x00001000
	TEXT (rx) : ORIGIN = 0xC0000000, LENGTH = 0x00036000
	DATA (rw) : ORIGIN = 0xC0038000, LENGTH = 0x00028000
}

PHDRS
{
	boot PT_LOAD FLAGS(5); /* PF_R | PF_X */
	exc  PT_LOAD FLAGS(5); /* PF_R | PF_X */
	text PT_LOAD FLAGS(5); /* PF_R | PF_X */
	data PT_LOAD FLAGS(6); /* PF_R | PF_W */
}

SECTIONS
{
	.boot.text 0xBFC00000 :
	{
		__boot_start = .;
		KEEP(*(.boot.text .boot.text.*))
		__boot_end = .;
	} > BOOT :boot

	.exc.text 0x9FC02000 :
	{
		__exc_start = .;
		KEEP(*(.exc.text .exc.text.*))
		__exc_end = .;
	} > EXC :exc

	.text 0xC0000000 :
	{
		__text_start = .;
		KEEP(*(.text.startup .text.startup.*))
		*(.text .text.*)
		__text_end = .;
	} > TEXT :text

	.data 0xC0038000 :
	{
		__data_start = .;
		*(.data.pinned .data.pinned.*)
		*(.data .data.*)
		*(.rodata .rodata.*)
		. = ALIGN(4);
		__data_end = .;
	} > DATA :data

	.bss (NOLOAD) :
	{
		. = ALIGN(4);
		__bss_start = .;
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} > DATA :data

	/DISCARD/ :
	{
		*(.MIPS.abiflags)
		*(.reginfo)
		*(.pdr)
		*(.comment)
		*(.note*)
		*(.eh_frame*)
		*(.gnu.attributes)
	}
}

ASSERT((__boot_end - __boot_start) <= 0x00001000, "BOOT section exceeds 4 KB limit")
ASSERT((__exc_end  - __exc_start)  <= 0x00001000, "EXC section exceeds 4 KB limit")
ASSERT((__text_end - __text_start) <= 0x00036000, "TEXT section exceeds 216 KB limit")
ASSERT((__bss_end  - __data_start) <= 0x00028000, "DATA+BSS section exceeds 160 KB limit")
