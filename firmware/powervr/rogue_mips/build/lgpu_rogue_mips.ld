/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Linker script for LibreGPU PowerVR Rogue MIPS firmware.
 */

OUTPUT_FORMAT("elf32-tradlittlemips")
OUTPUT_ARCH(mips)
ENTRY(_start)

MEMORY
{
	BOOT (rx)  : ORIGIN = 0xBFC00000, LENGTH = 4K
	CODE (rx)  : ORIGIN = 0xC0000000, LENGTH = 64K
	DATA (rwx) : ORIGIN = 0xC0010000, LENGTH = 32K
	STACK (rw) : ORIGIN = 0xC0018000, LENGTH = 4K
}

SECTIONS
{
	.boot : {
		*(.boot)
	} > BOOT

	.text : {
		*(.text .text.*)
	} > CODE

	.rodata : {
		*(.rodata .rodata.*)
	} > CODE

	.data : {
		*(.data .data.*)
	} > DATA

	.bss (NOLOAD) : {
		_bss_start = .;
		*(.bss .bss.* COMMON)
		_bss_end = .;
	} > DATA

	.stack (NOLOAD) : {
		. = ORIGIN(STACK) + LENGTH(STACK);
		_stack_top = .;
	} > STACK
}
