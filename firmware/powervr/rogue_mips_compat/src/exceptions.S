/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Exception and vectored interrupt handlers for open-rgx-fw.
 * Placed in .exc.text at 0x9FC02000 (EBase, VS=8 -> 256-byte spacing).
 * Implements specs/01_boot_and_init.md Sections 2.4 and 3.
 */

	.set	micromips
	.set	noreorder
	.set	noat

	.section .exc.text, "ax", @progbits

/* =========================================================================
 * +0x000: TLB Refill Vector (0x9FC02000)
 * ========================================================================= */
	.org	0x000
	.globl	exc_tlb_refill
	.type	exc_tlb_refill, @function
exc_tlb_refill:
	/* Save scratch registers in uncached boot data (0xBFC01840..0xBFC01850). */
	lui	$k0, 0xBFC0
	sw	$t0, 0x1840($k0)
	sw	$t1, 0x1844($k0)
	sw	$t2, 0x1848($k0)
	sw	$t3, 0x184C($k0)
	sw	$t4, 0x1850($k0)

	/* 1. Read EntryHi and align to 8 KB even page. */
	mfc0	$t0, $10, 0
	li	$t1, 0xFFFFE000
	and	$t0, $t0, $t1		/* t0 = va_even */

	/* 2-3. Load even and odd PTEs from wired MIPS page table (0xCF000000). */
	li	$t1, 0x00FFFFFF
	and	$t1, $t0, $t1
	srl	$t1, $t1, 10
	lui	$t2, 0xCF00
	addu	$t1, $t1, $t2
	lw	$t2, 0($t1)		/* t2 = pte_even */
	lw	$t3, 4($t1)		/* t3 = pte_odd */

	/* 4. Read victim slot idx = CP0 Random ($1, 0). */
	mfc0	$t4, $1, 0		/* t4 = idx */
	lui	$k1, 0xCF80		/* k1 = GPU CR base */

	/* 5. Program remap entry idx (even page). */
	sll	$k0, $t4, 1		/* idx << 1 */
	or	$k0, $k0, $t0		/* va_even | (idx << 1) */
	srl	$t1, $t2, 1
	andi	$t1, $t1, 1		/* enable = (pte_even & 2) != 0 */
	or	$k0, $k0, $t1
	sw	$k0, 0x0878($k1)	/* low word */
	li	$k0, 0x3FFFFFC0
	and	$k0, $t2, $k0
	srl	$k0, $k0, 2		/* ADDR_OUT in upper word [27:4] */
	sw	$k0, 0x087C($k1)	/* high word */

	/* 6. Program remap entry idx + 16 (odd page). */
	addiu	$k0, $t4, 16
	sll	$k0, $k0, 1
	addiu	$t1, $t0, 0x1000	/* va_odd */
	or	$k0, $k0, $t1
	srl	$t1, $t3, 1
	andi	$t1, $t1, 1		/* enable = (pte_odd & 2) != 0 */
	or	$k0, $k0, $t1
	sw	$k0, 0x0878($k1)
	li	$k0, 0x3FFFFFC0
	and	$k0, $t3, $k0
	srl	$k0, $k0, 2
	sw	$k0, 0x087C($k1)

	/* 7. Fence read of 0xCF80087C. */
	lw	$zero, 0x087C($k1)

	/* 8-9. Build identity EntryLo0 and EntryLo1 and write TLB slot. */
	li	$k1, 0xC000003F
	srl	$k0, $t0, 6		/* (va_even >> 12) << 6 */
	and	$t1, $t2, $k1
	or	$k0, $k0, $t1
	mtc0	$k0, $2, 0		/* EntryLo0 */

	addiu	$t0, $t0, 0x1000
	srl	$k0, $t0, 6		/* (va_odd >> 12) << 6 */
	and	$t1, $t3, $k1
	or	$k0, $k0, $t1
	mtc0	$k0, $3, 0		/* EntryLo1 */

	mtc0	$t4, $0, 0		/* Index = idx */
	ori	$k0, $zero, 0x1800
	mtc0	$k0, $5, 0		/* PageMask = 4 KB */
	ehb
	tlbwi
	ehb

	/* Restore scratch registers and return. */
	lui	$k0, 0xBFC0
	lw	$t0, 0x1840($k0)
	lw	$t1, 0x1844($k0)
	lw	$t2, 0x1848($k0)
	lw	$t3, 0x184C($k0)
	lw	$t4, 0x1850($k0)
	eret
	.size	exc_tlb_refill, . - exc_tlb_refill

/* =========================================================================
 * +0x180: General Exception Vector (0x9FC02180)
 * ========================================================================= */
	.org	0x180
	.globl	exc_general
	.type	exc_general, @function
exc_general:
	/* Set exception active marker at 0xBFC01100. */
	lui	$k0, 0xBFC0
	ori	$k1, $zero, 1
	sw	$k1, 0x1100($k0)

	/* Decode exc_code = (Cause >> 2) & 0x1F. */
	mfc0	$k1, $13, 0
	srl	$k1, $k1, 2
	andi	$k1, $k1, 0x1F

	/* Recover only TLB Mod (1), TLB Load (2), or TLB Store (3). */
	beq	$k1, $zero, exc_fatal
	nop
	sltiu	$k0, $k1, 4
	beqz	$k0, exc_fatal
	nop

	/* Save scratch registers in 0xBFC01860..0xBFC01870. */
	lui	$k0, 0xBFC0
	sw	$t0, 0x1860($k0)
	sw	$t1, 0x1864($k0)
	sw	$t2, 0x1868($k0)
	sw	$t3, 0x186C($k0)
	sw	$t4, 0x1870($k0)

	/* Record BadVAddr, EntryLo0, EntryLo1, exc_code at 0xBFC01814..0xBFC01820. */
	mfc0	$t0, $8, 0		/* t0 = BadVAddr */
	sw	$t0, 0x1814($k0)
	mfc0	$t1, $2, 0
	sw	$t1, 0x1818($k0)
	mfc0	$t1, $3, 0
	sw	$t1, 0x181C($k0)
	sw	$k1, 0x1820($k0)

	/* Probe dynamic TLB slot for BadVAddr & 0xFFFFE000. */
	li	$t1, 0xFFFFE000
	and	$t1, $t0, $t1
	mtc0	$t1, $10, 0		/* EntryHi = va_even */
	ehb
	tlbp
	ehb
	mfc0	$t2, $0, 0		/* Index */
	bgez	$t2, exc_tlb_found
	nop
	mfc0	$t2, $1, 0		/* Fallback to Random if not present */
	mtc0	$t2, $0, 0
	ehb
exc_tlb_found:
	tlbr
	ehb

	/* Load dummy fault page PFN from 0xBFC01810. */
	lw	$t3, 0x1810($k0)
	sll	$t3, $t3, 4		/* upper word ADDR_OUT [27:4] */

	/* Remap faulting half-page (even if bit 12 == 0, else odd). */
	li	$t4, 0xFFFFF000
	and	$t4, $t0, $t4		/* faulting page VA */
	andi	$t1, $t0, 0x1000
	beqz	$t1, exc_fault_even
	nop

	/* Odd half-page fault: remap entry idx + 16, update EntryLo1 with 0x17. */
	addiu	$k1, $t2, 16
	sll	$k1, $k1, 1
	or	$k1, $k1, $t4
	ori	$k1, $k1, 1		/* MODE_ENABLE = 1 */
	lui	$t1, 0xCF80
	sw	$k1, 0x0878($t1)
	sw	$t3, 0x087C($t1)
	lw	$zero, 0x087C($t1)
	srl	$k1, $t4, 6
	ori	$k1, $k1, 0x17		/* D|V|G uncached per auditor note */
	mtc0	$k1, $3, 0		/* EntryLo1 */
	b	exc_fault_commit
	nop

exc_fault_even:
	/* Even half-page fault: remap entry idx, update EntryLo0 with 0x17. */
	sll	$k1, $t2, 1
	or	$k1, $k1, $t4
	ori	$k1, $k1, 1
	lui	$t1, 0xCF80
	sw	$k1, 0x0878($t1)
	sw	$t3, 0x087C($t1)
	lw	$zero, 0x087C($t1)
	srl	$k1, $t4, 6
	ori	$k1, $k1, 0x17		/* D|V|G uncached per auditor note */
	mtc0	$k1, $2, 0		/* EntryLo0 */

exc_fault_commit:
	ori	$k1, $zero, 0x1800
	mtc0	$k1, $5, 0		/* PageMask = 4 KB */
	ehb
	tlbwi
	ehb

	/* Signal MMU page fault event bit 9 (0x200) in ROGUE_CR_EVENT_STATUS (0x0130). */
	ori	$k1, $zero, 0x0200
	sw	$k1, 0x0130($t1)

	/* Clear active marker and restore registers. */
	sw	$zero, 0x1100($k0)
	lw	$t0, 0x1860($k0)
	lw	$t1, 0x1864($k0)
	lw	$t2, 0x1868($k0)
	lw	$t3, 0x186C($k0)
	lw	$t4, 0x1870($k0)
	eret

exc_fatal:
	di
	ehb
exc_fatal_loop:
	wait
	b	exc_fatal_loop
	nop
	.size	exc_general, . - exc_general

/* =========================================================================
 * +0x400: HW0 Interrupt Vector (0x9FC02400, IM2, CP0 Timer)
 * ========================================================================= */
	.org	0x400
	.globl	exc_irq_hw0
	.type	exc_irq_hw0, @function
exc_irq_hw0:
	/* Set pending timer flag at 0xBFC01804. */
	lui	$k0, 0xBFC0
	ori	$k1, $zero, 1
	sw	$k1, 0x1804($k0)

	/* Write 0 to ROGUE_CR_MTS_SCHEDULE (0xCF800B00). */
	lui	$k0, 0xCF80
	sw	$zero, 0x0B00($k0)

	/* Acknowledge CP0 Compare ($11, 0). */
	mfc0	$k0, $11, 0
	mtc0	$k0, $11, 0
	ehb
	eret
	.size	exc_irq_hw0, . - exc_irq_hw0

/* =========================================================================
 * +0x500: HW1 Interrupt Vector (0x9FC02500, IM3, MTS BGCTX)
 * ========================================================================= */
	.org	0x500
	.globl	exc_irq_hw1
	.type	exc_irq_hw1, @function
exc_irq_hw1:
	addiu	$sp, $sp, -96
	sw	$at, 0($sp)
	sw	$v0, 4($sp)
	sw	$v1, 8($sp)
	sw	$a0, 12($sp)
	sw	$a1, 16($sp)
	sw	$a2, 20($sp)
	sw	$a3, 24($sp)
	sw	$t0, 28($sp)
	sw	$t1, 32($sp)
	sw	$t2, 36($sp)
	sw	$t3, 40($sp)
	sw	$t4, 44($sp)
	sw	$t5, 48($sp)
	sw	$t6, 52($sp)
	sw	$t7, 56($sp)
	sw	$t8, 60($sp)
	sw	$t9, 64($sp)
	sw	$ra, 68($sp)
	mfc0	$t0, $12, 0
	mfc0	$t1, $14, 0
	sw	$t0, 72($sp)
	sw	$t1, 76($sp)

	/* Mask IE, EXL, IM2, IM3 (Status &= ~0x0C03), then re-enable IE for HW2 preemption. */
	li	$t1, ~0x0C03
	and	$t0, $t0, $t1
	mtc0	$t0, $12, 0
	ehb
	ei
	ehb

	/* Call C background dispatcher. */
	lui	$t9, %hi(fw_bg_dispatch)
	addiu	$t9, $t9, %lo(fw_bg_dispatch)
	jalr	$t9
	nop

	/* Acknowledge MTS BGCTX completion (0xCF800B08 = 0, read back). */
	lui	$t9, %hi(fw_mts_bgctx_ack)
	addiu	$t9, $t9, %lo(fw_mts_bgctx_ack)
	jalr	$t9
	nop

	/* Disable interrupts and restore Status, EPC, and GPRs. */
	di
	ehb
	lw	$t0, 72($sp)
	lw	$t1, 76($sp)
	mtc0	$t0, $12, 0
	mtc0	$t1, $14, 0
	lw	$at, 0($sp)
	lw	$v0, 4($sp)
	lw	$v1, 8($sp)
	lw	$a0, 12($sp)
	lw	$a1, 16($sp)
	lw	$a2, 20($sp)
	lw	$a3, 24($sp)
	lw	$t0, 28($sp)
	lw	$t1, 32($sp)
	lw	$t2, 36($sp)
	lw	$t3, 40($sp)
	lw	$t4, 44($sp)
	lw	$t5, 48($sp)
	lw	$t6, 52($sp)
	lw	$t7, 56($sp)
	lw	$t8, 60($sp)
	lw	$t9, 64($sp)
	lw	$ra, 68($sp)
	addiu	$sp, $sp, 96
	ehb
	eret
	.size	exc_irq_hw1, . - exc_irq_hw1

/* =========================================================================
 * +0x600: HW2 Interrupt Vector (0x9FC02600, IM4, MTS INTCTX)
 * ========================================================================= */
	.org	0x600
	.globl	exc_irq_hw2
	.type	exc_irq_hw2, @function
exc_irq_hw2:
	addiu	$sp, $sp, -96
	sw	$at, 0($sp)
	sw	$v0, 4($sp)
	sw	$v1, 8($sp)
	sw	$a0, 12($sp)
	sw	$a1, 16($sp)
	sw	$a2, 20($sp)
	sw	$a3, 24($sp)
	sw	$t0, 28($sp)
	sw	$t1, 32($sp)
	sw	$t2, 36($sp)
	sw	$t3, 40($sp)
	sw	$t4, 44($sp)
	sw	$t5, 48($sp)
	sw	$t6, 52($sp)
	sw	$t7, 56($sp)
	sw	$t8, 60($sp)
	sw	$t9, 64($sp)
	sw	$ra, 68($sp)
	mfc0	$t0, $12, 0
	mfc0	$t1, $14, 0
	sw	$t0, 72($sp)
	sw	$t1, 76($sp)

	/* Clear IE and EXL (Status &= ~0x0003); keep IE=0 throughout INTCTX. */
	li	$t1, ~0x0003
	and	$t0, $t0, $t1
	mtc0	$t0, $12, 0
	ehb

	/* Call C interrupt dispatcher. */
	lui	$t9, %hi(fw_irq_dispatch)
	addiu	$t9, $t9, %lo(fw_irq_dispatch)
	jalr	$t9
	nop

	/* Acknowledge MTS INTCTX completion (0xCF800B08 = 2, read back). */
	lui	$t9, %hi(fw_mts_intctx_ack)
	addiu	$t9, $t9, %lo(fw_mts_intctx_ack)
	jalr	$t9
	nop

	/* Restore Status, EPC, and GPRs. */
	lw	$t0, 72($sp)
	lw	$t1, 76($sp)
	mtc0	$t0, $12, 0
	mtc0	$t1, $14, 0
	lw	$at, 0($sp)
	lw	$v0, 4($sp)
	lw	$v1, 8($sp)
	lw	$a0, 12($sp)
	lw	$a1, 16($sp)
	lw	$a2, 20($sp)
	lw	$a3, 24($sp)
	lw	$t0, 28($sp)
	lw	$t1, 32($sp)
	lw	$t2, 36($sp)
	lw	$t3, 40($sp)
	lw	$t4, 44($sp)
	lw	$t5, 48($sp)
	lw	$t6, 52($sp)
	lw	$t7, 56($sp)
	lw	$t8, 60($sp)
	lw	$t9, 64($sp)
	lw	$ra, 68($sp)
	addiu	$sp, $sp, 96
	ehb
	eret
	.size	exc_irq_hw2, . - exc_irq_hw2
