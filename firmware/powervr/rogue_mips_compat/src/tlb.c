/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * MIPS wired TLB, 32-entry wrapper remap table, and TLB refill logic.
 * Implements specs/01_boot_and_init.md Section 2.
 */

#include "fw_abi.h"
#include "mmio.h"

static inline uint32_t entrylo_identity(uint32_t vaddr, uint32_t flags)
{
	return ((vaddr >> 12) << 6) | flags;
}

FW_BOOT_SECTION
uint64_t fw_remap_encode(uint64_t phys_addr, uint32_t vaddr, uint32_t entry_idx,
			 uint32_t region_size_enc, uint32_t os_id, uint32_t enable)
{
	return ((((phys_addr >> 12) & 0x0FFFFFFFULL) << 36) |
		(((uint64_t)(os_id & 0x7U)) << 32) |
		((uint64_t)(vaddr & 0xFFFFF000U)) |
		(((uint64_t)(region_size_enc & 0xFU)) << 7) |
		(((uint64_t)(entry_idx & 0x1FU)) << 1) |
		(enable ? 1ULL : 0ULL));
}

FW_BOOT_SECTION
void fw_remap_set(uint64_t phys_addr, uint32_t vaddr, uint32_t entry_idx,
		  uint32_t region_size_enc, uint32_t os_id, uint32_t enable)
{
	uint64_t val = fw_remap_encode(phys_addr, vaddr, entry_idx,
				       region_size_enc, os_id, enable);
	fw_cr_write64(CR_MIPS_ADDR_REMAP_RANGE_CONFIG, val);
}

FW_BOOT_SECTION
void fw_remap_fence(void)
{
	(void)fw_cr_read32(CR_MIPS_ADDR_REMAP_RANGE_FENCE);
}

FW_BOOT_SECTION
static void write_tlb_slot(uint32_t slot, uint32_t pagemask, uint32_t entryhi,
			   uint32_t lo0, uint32_t lo1)
{
	fw_cp0_write_index(slot);
	fw_cp0_write_pagemask(pagemask);
	fw_cp0_write_entryhi(entryhi);
	fw_cp0_write_entrylo0(lo0);
	fw_cp0_write_entrylo1(lo1);
	fw_ehb();
	fw_tlbwi();
	fw_ehb();
}

FW_BOOT_SECTION
void fw_tlb_init(void)
{
	const struct fw_mips_boot_data *boot = fw_boot_data_ptr();
	uint32_t slot;
	uint32_t wired;
	uint32_t pte_even;
	uint32_t pte_odd;
	uint64_t pa_even;
	uint64_t pa_odd;
	uint32_t i;

	/*
	 * Slot 0: 4 MB GPU CR MMIO bank (0xCF800000, even) and 4 MB NMI dump
	 * window (0xCFC00000, odd). Install TLB entry first so 0xCF800878 is
	 * reachable on MIPS hardware, then program remap entries 0 and 16.
	 */
	write_tlb_slot(0U, FW_PAGEMASK_4M, FW_CR_BASE,
		       entrylo_identity(FW_CR_BASE, FW_ENTRYLO_XI_UNCACHED),
		       entrylo_identity(FW_NMI_WINDOW_BASE, FW_ENTRYLO_XI_UNCACHED));

	fw_remap_set(boot->reg_base, FW_CR_BASE, 0U, FW_REMAP_SIZE_4M, 0U, 1U);
	fw_remap_set(0ULL, FW_NMI_WINDOW_BASE, 16U, FW_REMAP_SIZE_4M, 0U, 0U);
	fw_remap_fence();
	write_tlb_slot(0U, FW_PAGEMASK_4M, FW_CR_BASE,
		       entrylo_identity(FW_CR_BASE, FW_ENTRYLO_XI_UNCACHED),
		       entrylo_identity(FW_NMI_WINDOW_BASE, FW_ENTRYLO_XI_UNCACHED));

	/* Slot 1: MIPS page table pages 0 and 1 (0xCF000000..0xCF001FFF). */
	fw_remap_set(boot->pt_phys_addr[0], FW_PT_BASE, 1U, FW_REMAP_SIZE_4K, 0U, 1U);
	fw_remap_set(boot->pt_phys_addr[1], FW_PT_BASE + 0x1000U, 17U, FW_REMAP_SIZE_4K, 0U, 1U);
	fw_remap_fence();
	write_tlb_slot(1U, FW_PAGEMASK_4K, FW_PT_BASE,
		       entrylo_identity(FW_PT_BASE, FW_ENTRYLO_DVG_WB),
		       entrylo_identity(FW_PT_BASE + 0x1000U, FW_ENTRYLO_DVG_WB));

	slot = 2U;

	/* Slot 2 (when pt_num_pages > 2): MIPS page table pages 2 and 3. */
	if (boot->pt_num_pages > 2U) {
		fw_remap_set(boot->pt_phys_addr[2], FW_PT_BASE + 0x2000U,
			     slot, FW_REMAP_SIZE_4K, 0U, 1U);
		fw_remap_set(boot->pt_phys_addr[3], FW_PT_BASE + 0x3000U,
			     slot + 16U, FW_REMAP_SIZE_4K, 0U, 1U);
		fw_remap_fence();
		write_tlb_slot(slot, FW_PAGEMASK_4K, FW_PT_BASE + 0x2000U,
			       entrylo_identity(FW_PT_BASE + 0x2000U, FW_ENTRYLO_DVG_WB),
			       entrylo_identity(FW_PT_BASE + 0x3000U, FW_ENTRYLO_DVG_WB));
		slot++;
	}

	/* Stack slot (2 or 3): 4 KB MIPS_STACK at 0xCF600000 (even only). */
	fw_remap_set(boot->stack_phys_addr, FW_STACK_BASE, slot, FW_REMAP_SIZE_4K, 0U, 1U);
	fw_remap_set(0ULL, FW_STACK_BASE + 0x1000U, slot + 16U, FW_REMAP_SIZE_4K, 0U, 0U);
	fw_remap_fence();
	write_tlb_slot(slot, FW_PAGEMASK_4K, FW_STACK_BASE,
		       entrylo_identity(FW_STACK_BASE, FW_ENTRYLO_DVG_WB), 0U);
	slot++;

	/*
	 * Pinned private data slot (3 or 4): 0xC0038000..0xC0039FFF.
	 * PTE indices 0x38 (0xCF0000E0) and 0x39 (0xCF0000E4).
	 */
	pte_even = fw_pt_read32((FW_PRIVATE_DATA_BASE & 0x00FFFFFFU) >> 12);
	pte_odd = fw_pt_read32(((FW_PRIVATE_DATA_BASE + 0x1000U) & 0x00FFFFFFU) >> 12);
	pa_even = ((uint64_t)(pte_even & FW_PTE_PFN_MASK)) << 6;
	pa_odd = ((uint64_t)(pte_odd & FW_PTE_PFN_MASK)) << 6;

	fw_remap_set(pa_even, FW_PRIVATE_DATA_BASE, slot, FW_REMAP_SIZE_4K, 0U,
		     (pte_even & FW_PTE_VALID_BIT) != 0U);
	fw_remap_set(pa_odd, FW_PRIVATE_DATA_BASE + 0x1000U, slot + 16U, FW_REMAP_SIZE_4K, 0U,
		     (pte_odd & FW_PTE_VALID_BIT) != 0U);
	fw_remap_fence();
	write_tlb_slot(slot, FW_PAGEMASK_4K, FW_PRIVATE_DATA_BASE,
		       entrylo_identity(FW_PRIVATE_DATA_BASE, FW_ENTRYLO_DVG_WB),
		       entrylo_identity(FW_PRIVATE_DATA_BASE + 0x1000U, FW_ENTRYLO_DVG_WB));
	slot++;

	wired = slot;
	fw_cp0_write_wired(wired);

	/* Invalidate dynamic TLB slots Wired..15 and disable their remap entries. */
	for (i = wired; i < FW_TLB_ENTRIES; i++) {
		fw_remap_set(0ULL, 0U, i, FW_REMAP_SIZE_4K, 0U, 0U);
		fw_remap_set(0ULL, 0U, i + 16U, FW_REMAP_SIZE_4K, 0U, 0U);
		fw_remap_fence();
		write_tlb_slot(i, FW_PAGEMASK_4K, 0xF0000000U + (i << 13), 0U, 0U);
	}
}

void fw_tlb_refill_c(void)
{
	uint32_t va_even = fw_cp0_read_entryhi() & 0xFFFFE000U;
	uint32_t va_odd = va_even + 0x1000U;
	uint32_t pte_idx = (va_even & 0x00FFFFFFU) >> 12;
	uint32_t pte_even = fw_pt_read32(pte_idx);
	uint32_t pte_odd = fw_pt_read32(pte_idx + 1U);
	uint32_t idx = fw_cp0_read_random();
	uint64_t pa_even = ((uint64_t)(pte_even & FW_PTE_PFN_MASK)) << 6;
	uint64_t pa_odd = ((uint64_t)(pte_odd & FW_PTE_PFN_MASK)) << 6;
	uint32_t lo0 = entrylo_identity(va_even, pte_even & FW_ENTRYLO_ATTR_MASK);
	uint32_t lo1 = entrylo_identity(va_odd, pte_odd & FW_ENTRYLO_ATTR_MASK);

	fw_remap_set(pa_even, va_even, idx, FW_REMAP_SIZE_4K, 0U,
		     (pte_even & FW_PTE_VALID_BIT) != 0U);
	fw_remap_set(pa_odd, va_odd, idx + 16U, FW_REMAP_SIZE_4K, 0U,
		     (pte_odd & FW_PTE_VALID_BIT) != 0U);
	fw_remap_fence();

	fw_cp0_write_index(idx);
	fw_cp0_write_pagemask(FW_PAGEMASK_4K);
	fw_cp0_write_entrylo0(lo0);
	fw_cp0_write_entrylo1(lo1);
	fw_ehb();
	fw_tlbwi();
	fw_ehb();
}

/*
 * Placed in .exc.text (0x9FC02000, fixed REMAP3) so dynamic TLB invalidation
 * executes without triggering dynamic TLB faults. Uses only inline mmio.h ops.
 */
FW_EXC_SECTION
void fw_mips_tlb_flush_dynamic(bool flush_dcache)
{
	uint32_t saved_status = fw_cp0_read_status();
	uint32_t wired;
	uint32_t i;

	/* Disable interrupts while invalidating dynamic TLB slots and remaps. */
	fw_cp0_write_status(saved_status & ~1U);
	fw_ehb();

	wired = fw_cp0_read_wired();
	for (i = wired; i < FW_TLB_ENTRIES; i++) {
		fw_cp0_write_index(i);
		fw_cp0_write_pagemask(FW_PAGEMASK_4K);
		fw_cp0_write_entryhi(0xF0000000U + (i << 13));
		fw_cp0_write_entrylo0(0U);
		fw_cp0_write_entrylo1(0U);
		fw_ehb();
		fw_tlbwi();
		fw_ehb();

		/* Disable wrapper remap entries i and i + 16 (MODE_ENABLE = 0). */
		fw_cr_write64(CR_MIPS_ADDR_REMAP_RANGE_CONFIG, (uint64_t)(i << 1));
		fw_cr_write64(CR_MIPS_ADDR_REMAP_RANGE_CONFIG, (uint64_t)((i + 16U) << 1));
	}

	/* Fence read of 0xCF80087C to commit remap disables. */
	(void)fw_cr_read32(CR_MIPS_ADDR_REMAP_RANGE_FENCE);

	/* Restore CP0 Status.IE. */
	fw_cp0_write_status(saved_status);
	fw_ehb();

	/* Flush/invalidate all 128 lines of the 2 KB MIPS D-cache. */
	if (flush_dcache)
		fw_dcache_flush_all();
}
