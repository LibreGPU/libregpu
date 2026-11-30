/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Hand-crafted microMIPS32r2 assembly hot-path primitives for open-rgx-fw.
 * Leaf functions with zero stack frames and explicit delay-slot scheduling.
 */

	.set	micromips
	.set	noreorder
	.set	noat

/*
 * void fw_soc_barrier_asm(void)
 *
 * Full MIPS-to-SoC memory barrier: write and read back uncached DRAM fence
 * word (FW_BOOT_DATA_BASE + FW_BOOT_BARRIER_OFF = 0xBFC01800) plus GPU CR
 * fence read (CR_CORE_ID__PBVNC = 0xCF800020), bracketed by sync.
 */
	.section .text.fw_soc_barrier_asm, "ax", @progbits
	.globl	fw_soc_barrier_asm
	.type	fw_soc_barrier_asm, @function
fw_soc_barrier_asm:
	lui	$t0, 0xBFC0
	ori	$t1, $zero, 1
	sw	$t1, 0x1800($t0)
	sync
	lw	$zero, 0x1800($t0)
	lui	$t2, 0xCF80
	lw	$zero, 0x0020($t2)
	sync
	jr	$ra
	nop
	.size	fw_soc_barrier_asm, . - fw_soc_barrier_asm

/*
 * int fw_mmio_poll32_zero_asm(uintptr_t addr, uint32_t mask, uint32_t max_iters)
 *
 * Poll *(volatile uint32_t *)addr until (*addr & mask) == 0.
 * Returns 0 on match, -1 on timeout.
 */
	.section .text.fw_mmio_poll32_zero_asm, "ax", @progbits
	.globl	fw_mmio_poll32_zero_asm
	.type	fw_mmio_poll32_zero_asm, @function
fw_mmio_poll32_zero_asm:
	beqz	$a2, 2f
	addiu	$v0, $zero, -1
1:
	lw	$t0, 0($a0)
	and	$t0, $t0, $a1
	beqz	$t0, 3f
	addiu	$a2, $a2, -1
	bnez	$a2, 1b
	nop
2:
	jr	$ra
	nop
3:
	jr	$ra
	move	$v0, $zero
	.size	fw_mmio_poll32_zero_asm, . - fw_mmio_poll32_zero_asm

/*
 * int fw_mmio_poll32_set_asm(uintptr_t addr, uint32_t mask, uint32_t max_iters)
 *
 * Poll *(volatile uint32_t *)addr until (*addr & mask) == mask.
 * Returns 0 on match, -1 on timeout.
 */
	.section .text.fw_mmio_poll32_set_asm, "ax", @progbits
	.globl	fw_mmio_poll32_set_asm
	.type	fw_mmio_poll32_set_asm, @function
fw_mmio_poll32_set_asm:
	beqz	$a2, 2f
	addiu	$v0, $zero, -1
1:
	lw	$t0, 0($a0)
	and	$t0, $t0, $a1
	beq	$t0, $a1, 3f
	addiu	$a2, $a2, -1
	bnez	$a2, 1b
	nop
2:
	jr	$ra
	nop
3:
	jr	$ra
	move	$v0, $zero
	.size	fw_mmio_poll32_set_asm, . - fw_mmio_poll32_set_asm
