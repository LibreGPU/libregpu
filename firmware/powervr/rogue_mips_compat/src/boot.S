/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Cold boot and NMI handler for open-rgx-fw (MIPS32r2/microMIPS).
 * Placed in .boot.text at 0xBFC00000 (MIPS_BOOT_CODE, max 4 KB).
 * Implements specs/01_boot_and_init.md Section 1.
 */

	.set	micromips
	.set	noreorder
	.set	noat

	.section .boot.text, "ax", @progbits
	.globl	_start
	.type	_start, @function
_start:
	/* Save gp to CP0 DESAVE ($31, 0) and test Status.NMI (bit 19). */
	mtc0	$gp, $31, 0
	mfc0	$k0, $12, 0
	lui	$k1, 0x0008
	and	$k0, $k0, $k1
	bnez	$k0, nmi_handler
	nop

cold_boot:
	/* 1. Clear general-purpose registers. */
	move	$1, $zero
	move	$8, $zero
	move	$9, $zero
	move	$10, $zero
	move	$11, $zero
	move	$12, $zero
	move	$13, $zero
	move	$14, $zero
	move	$15, $zero
	move	$16, $zero
	move	$17, $zero
	move	$18, $zero
	move	$19, $zero
	move	$20, $zero
	move	$21, $zero
	move	$22, $zero
	move	$23, $zero
	move	$24, $zero
	move	$25, $zero
	move	$30, $zero
	move	$31, $zero

	/* 2. Set temporary uncached boot stack inside MIPS_BOOT_DATA. */
	lui	$sp, 0xBFC0
	ori	$sp, $sp, 0x19FC

	/* 3. Initialize CP0 control registers. */
	/* Status = 0x00001C00: IM2|IM3|IM4 enabled; BEV=0, ERL=0, EXL=0, IE=0. */
	ori	$t0, $zero, 0x1C00
	mtc0	$t0, $12, 0

	/* Cause = 0x00800000: IV=1 (vectored interrupts). */
	lui	$t0, 0x0080
	mtc0	$t0, $13, 0

	/* IntCtl: set VS=8 (256-byte vector spacing, bits [9:5]). */
	mfc0	$t0, $12, 1
	li	$t1, ~0x03E0
	and	$t0, $t0, $t1
	ori	$t0, $t0, 0x0100
	mtc0	$t0, $12, 1

	/* EBase = 0x9FC02000 (.exc.text). */
	lui	$t0, 0x9FC0
	ori	$t0, $t0, 0x2000
	mtc0	$t0, $15, 1

	/* Count = 0, Compare = 0xFFFFFFFF. */
	mtc0	$zero, $9, 0
	addiu	$t0, $zero, -1
	mtc0	$t0, $11, 0

	/* Config: set K0[2:0] = 3 (write-back cacheable kseg0). */
	mfc0	$t0, $16, 0
	li	$t1, ~0x7
	and	$t0, $t0, $t1
	ori	$t0, $t0, 3
	mtc0	$t0, $16, 0

	/* TagLo = 0. */
	mtc0	$zero, $28, 0
	ehb

	/* 4. Initialize 2 KB I-cache and 2 KB D-cache (128 lines x 16 bytes). */
	lui	$t0, 0x8000
	ori	$t1, $t0, 0x0800
cache_init_loop:
	cache	0x08, 0($t0)	/* Index Store Tag I-cache */
	cache	0x09, 0($t0)	/* Index Store Tag D-cache */
	addiu	$t0, $t0, 16
	bne	$t0, $t1, cache_init_loop
	nop
	sync
	ehb

	/* 5. Initialize wired TLB entries, wrapper remap table, and dynamic slots. */
	lui	$t9, %hi(fw_tlb_init)
	addiu	$t9, $t9, %lo(fw_tlb_init)
	jalr	$t9
	nop

	/* 6. Zero .bss (__bss_start .. __bss_end) in MIPS_PRIVATE_DATA. */
	lui	$t0, %hi(__bss_start)
	addiu	$t0, $t0, %lo(__bss_start)
	lui	$t1, %hi(__bss_end)
	addiu	$t1, $t1, %lo(__bss_end)
	beq	$t0, $t1, bss_done
	nop
bss_zero_loop:
	sw	$zero, 0($t0)
	addiu	$t0, $t0, 4
	bne	$t0, $t1, bss_zero_loop
	nop
bss_done:

	/* 7. Switch to permanent stack (0xCF600FF8). */
	lui	$sp, 0xCF60
	ori	$sp, $sp, 0x0FF8

	/* 8. Zero argument registers, sync, and jump to C entry via jr.hb. */
	move	$a0, $zero
	move	$a1, $zero
	move	$a2, $zero
	move	$a3, $zero
	sync
	lui	$t9, %hi(fw_main)
	addiu	$t9, $t9, %lo(fw_main)
	ori	$t9, $t9, 1
	jr.hb	$t9
	nop

/*
 * NMI Handler (Status.NMI == 1):
 * Dumps struct rogue_mips_state at 0xBFC01104 (after sync flag at 0xBFC01100),
 * signals host, executes MIPS-to-SoC barrier, clears NMI/TS/BEV, and erets.
 */
nmi_handler:
	mtc0	$sp, $4, 2		/* Save sp to CP0 UserLocal */
	lui	$sp, 0xBFC0
	ori	$sp, $sp, 0x19FC
	addiu	$sp, $sp, -48
	sw	$t0, 0($sp)
	sw	$t1, 4($sp)
	sw	$t2, 8($sp)
	sw	$t3, 12($sp)
	sw	$t4, 16($sp)
	sw	$t5, 20($sp)
	sw	$ra, 24($sp)
	mfc0	$t0, $12, 0
	sw	$t0, 28($sp)

	/* Base of struct rogue_mips_state at 0xBFC01104 (word 1). */
	lui	$t0, 0xBFC0
	ori	$t0, $t0, 0x1104

	ori	$t1, $zero, 1
	sw	$t1, 0x00($t0)		/* error_state = 1 */
	mfc0	$t1, $30, 0
	sw	$t1, 0x04($t0)		/* error_epc */
	lw	$t1, 28($sp)
	sw	$t1, 0x08($t0)		/* status_register */
	mfc0	$t1, $13, 0
	sw	$t1, 0x0C($t0)		/* cause_register */
	mfc0	$t1, $8, 0
	sw	$t1, 0x10($t0)		/* bad_register */
	mfc0	$t1, $14, 0
	sw	$t1, 0x14($t0)		/* epc */
	mfc0	$t1, $4, 2
	sw	$t1, 0x18($t0)		/* saved sp */
	mfc0	$t1, $23, 0
	sw	$t1, 0x1C($t0)		/* debug */
	mfc0	$t1, $24, 0
	sw	$t1, 0x20($t0)		/* depc */
	mfc0	$t1, $8, 1
	sw	$t1, 0x24($t0)		/* bad_instr */

	/* Capture and clear ROGUE_CR_MIPS_ADDR_REMAP_UNMAPPED_STATUS (0x0868/0x0870). */
	lui	$t2, 0xCF80
	lw	$t1, 0x0868($t2)
	sw	$t1, 0x28($t0)		/* unmapped_address */
	ori	$t1, $zero, 1
	sw	$t1, 0x0870($t2)

	/* Dump all 16 TLB entries at offset +0x2C (16 x 16 bytes). */
	addiu	$t3, $t0, 0x2C
	move	$t4, $zero
	ori	$t5, $zero, 16
nmi_tlb_loop:
	mtc0	$t4, $0, 0		/* Index = i */
	ehb
	tlbr
	ehb
	mfc0	$t1, $5, 0		/* PageMask */
	sw	$t1, 0($t3)
	mfc0	$t1, $10, 0		/* EntryHi */
	sw	$t1, 4($t3)
	mfc0	$t1, $2, 0		/* EntryLo0 */
	sw	$t1, 8($t3)
	mfc0	$t1, $3, 0		/* EntryLo1 */
	sw	$t1, 12($t3)
	addiu	$t3, $t3, 16
	addiu	$t4, $t4, 1
	bne	$t4, $t5, nmi_tlb_loop
	nop

	/* Dump all 32 remap entries via 0x0880/0x0888 at offset +0x12C. */
	move	$t4, $zero
	ori	$t5, $zero, 32
nmi_remap_loop:
	sw	$t4, 0x0880($t2)	/* REMAP_RANGE_READ = i */
	lw	$t1, 0x0888($t2)	/* low word: addr_in + region_size */
	li	$k0, 0xFFFFF000
	and	$k1, $t1, $k0
	sw	$k1, 0($t3)		/* remap_addr_in */
	lw	$k1, 0x088C($t2)	/* high word: addr_out */
	sw	$k1, 4($t3)		/* remap_addr_out */
	srl	$t1, $t1, 7
	andi	$t1, $t1, 0xF
	sw	$t1, 8($t3)		/* remap_region_size */
	addiu	$t3, $t3, 12
	addiu	$t4, $t4, 1
	bne	$t4, $t5, nmi_remap_loop
	nop

	/* Signal NMI sync flag at 0xBFC01100. */
	ori	$t1, $zero, 1
	sw	$t1, -4($t0)

	/* MIPS-to-SoC memory barrier: write/read 0xBFC01800, read 0xCF800020. */
	lui	$t3, 0xBFC0
	sw	$t1, 0x1800($t3)
	ehb
	sync
	lw	$zero, 0x1800($t3)
	lw	$zero, 0x0020($t2)

	/* Clear Status bits 19 (NMI), 21 (TS), 22 (BEV). */
	lw	$t0, 28($sp)
	li	$t1, ~0x00680000
	and	$t0, $t0, $t1
	mtc0	$t0, $12, 0

	lw	$t0, 0($sp)
	lw	$t1, 4($sp)
	lw	$t2, 8($sp)
	lw	$t3, 12($sp)
	lw	$t4, 16($sp)
	lw	$t5, 20($sp)
	lw	$ra, 24($sp)
	mfc0	$gp, $31, 0		/* Restore gp from DESAVE */
	mfc0	$sp, $4, 2		/* Restore sp from UserLocal */
	ehb
	eret
	.size	_start, . - _start
