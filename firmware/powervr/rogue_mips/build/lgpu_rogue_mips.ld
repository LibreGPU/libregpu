/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Linker script for LibreGPU PowerVR Rogue MIPS firmware.
 * Single 16 KB uncached kseg1 window mapped by REMAP1 (0xBFC00000..0xBFC03FFF).
 */

OUTPUT_FORMAT("elf32-tradlittlemips")
OUTPUT_ARCH(mips)
ENTRY(_start)

MEMORY
{
	FW_MEM (rwx) : ORIGIN = 0xBFC00000, LENGTH = 64K
}

SECTIONS
{
	.boot : {
		*(.boot)
	} > FW_MEM

	.text : {
		*(.text .text.*)
	} > FW_MEM

	.rodata : {
		*(.rodata .rodata.*)
	} > FW_MEM

	.data : {
		*(.data .data.*)
	} > FW_MEM

	.bss (NOLOAD) : {
		. = ALIGN(4);
		_bss_start = .;
		*(.bss .bss.* COMMON)
		. = ALIGN(4);
		_bss_end = .;
	} > FW_MEM

	_stack_top = ORIGIN(FW_MEM) + LENGTH(FW_MEM) - 8;
}
