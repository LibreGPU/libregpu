/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Minimal microMIPS entry point for LibreGPU PowerVR Rogue firmware.
 */

	.set micromips
	.set noreorder

	.section .boot, "ax", @progbits
	.globl _start
	.type _start, @function
_start:
	la	$sp, _stack_top
	la	$t0, _bss_start
	la	$t1, _bss_end
1:
	beq	$t0, $t1, 2f
	nop
	sw	$zero, 0($t0)
	addiu	$t0, $t0, 4
	b	1b
	nop
2:
	la	$t9, lgpu_pvr_main
	jalr	$t9
	nop
3:
	wait
	b	3b
	nop
	.size _start, .-_start
