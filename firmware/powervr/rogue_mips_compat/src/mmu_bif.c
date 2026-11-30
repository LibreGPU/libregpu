/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * BIF Page Catalog slot management, SLC/BIF/BIFPM cache invalidation,
 * and MMU fault bank inspection for open-rgx-fw (BVNC 36.56.104.183).
 * Implements specs/03_mmu_and_bif.md.
 */

#include <stddef.h>
#include "fw_abi.h"
#include "mmio.h"

#ifndef FW_POLL_MAX_ITERS
#define FW_POLL_MAX_ITERS 100000U
#endif

struct fw_bif_pc_slot {
	volatile struct fw_memcontext *memctx;
	uint32_t memctx_fw_addr;
	uint64_t pc_dev_paddr;
	uint32_t ref_count;
	uint32_t dm_mask;
};

static struct fw_bif_pc_slot fw_bif_slots[8];
static uint64_t fw_bif_cat_base_index_shadow;
static bool fw_bif_cat_base_index_valid;
static struct fw_mmu_fault_record fw_last_fault;
static uint32_t fw_fault_count;

#ifndef FW_HOST_TEST
extern int fw_mmio_poll32_zero_asm(uintptr_t addr, uint32_t mask, uint32_t max_iters);
#endif

static int fw_cr_poll32_zero(uint32_t reg_off, uint32_t mask, uint32_t max_iters)
{
#ifndef FW_HOST_TEST
	return fw_mmio_poll32_zero_asm((uintptr_t)(FW_CR_BASE + reg_off), mask, max_iters);
#else
	uint32_t i;

	for (i = 0U; i < max_iters; i++) {
		if ((fw_cr_read32(reg_off) & mask) == 0U)
			return 0;
	}
	return -1;
#endif
}

static int fw_bif_dm_routing(uint32_t dm, uint32_t *shift_out, uint64_t *clrmsk_out)
{
	switch (dm) {
	case PVR_FWIF_DM_GEOM:
		*shift_out = 0U;
		*clrmsk_out = 0xFFFFFFFFFFFFFFF8ULL;
		return 0;
	case PVR_FWIF_DM_FRAG:
		*shift_out = 8U;
		*clrmsk_out = 0xFFFFFFFFFFFFF8FFULL;
		return 0;
	case PVR_FWIF_DM_CDM:
		*shift_out = 16U;
		*clrmsk_out = 0xFFFFFFFFFFF8FFFFULL;
		return 0;
	case PVR_FWIF_DM_TDM:
		*shift_out = 19U;
		*clrmsk_out = 0xFFFFFFFFFFC7FFFFULL;
		return 0;
	default:
		return -1;
	}
}

void fw_bif_reset_state(void)
{
	uint32_t i;

	for (i = 0U; i < 8U; i++) {
		fw_bif_slots[i].memctx = NULL;
		fw_bif_slots[i].memctx_fw_addr = 0U;
		fw_bif_slots[i].pc_dev_paddr = 0ULL;
		fw_bif_slots[i].ref_count = 0U;
		fw_bif_slots[i].dm_mask = 0U;
	}
	fw_bif_cat_base_index_shadow = 0ULL;
	fw_bif_cat_base_index_valid = false;
}

int fw_bif_activate_memctx(volatile struct fw_memcontext *memctx,
			   uint32_t memctx_fw_addr, uint32_t dm)
{
	uint32_t shift = 0U;
	uint64_t clrmsk = 0ULL;
	uint64_t pc_paddr;
	uint32_t slot;

	if (memctx == NULL || fw_bif_dm_routing(dm, &shift, &clrmsk) != 0)
		return -1;

	pc_paddr = memctx->pc_dev_paddr & CR_BIF_CAT_BASE_ADDR_MASK;
	slot = memctx->page_cat_base_reg_set;
	if (slot >= 1U && slot <= 7U &&
	    fw_bif_slots[slot].memctx_fw_addr == memctx_fw_addr &&
	    fw_bif_slots[slot].pc_dev_paddr == pc_paddr) {
		fw_bif_slots[slot].ref_count++;
		fw_bif_slots[slot].dm_mask |= (1U << dm);
	} else {
		uint32_t i;
		uint32_t chosen = 0U;
		bool same_ctx = false;

		if (slot >= 1U && slot <= 7U &&
		    fw_bif_slots[slot].memctx_fw_addr == memctx_fw_addr) {
			chosen = slot;
			same_ctx = true;
		} else {
			/* Search for a free slot in 1..7. */
			for (i = 1U; i <= 7U; i++) {
				if (fw_bif_slots[i].memctx_fw_addr == 0U) {
					chosen = i;
					break;
				}
			}
		}

		/* If none free, evict an idle cached slot (ref_count == 0). */
		if (chosen == 0U) {
			for (i = 1U; i <= 7U; i++) {
				if (fw_bif_slots[i].ref_count == 0U) {
					chosen = i;
					break;
				}
			}
			if (chosen == 0U)
				return -1;

			if (fw_bif_slots[chosen].memctx != NULL)
				fw_bif_slots[chosen].memctx->page_cat_base_reg_set =
					ROGUE_FW_BIF_INVALID_PCSET;

			fw_bif_slots[chosen].memctx = NULL;
			fw_bif_slots[chosen].memctx_fw_addr = 0U;
			fw_bif_slots[chosen].pc_dev_paddr = 0ULL;
			fw_bif_slots[chosen].dm_mask = 0U;
		}

		slot = chosen;
		fw_cr_bcast_write64(CR_BIF_CAT_BASE(slot), pc_paddr);

		/* Flush SLC MMU and invalidate all BIF MMU caches on every new CAT_BASE assignment. */
		fw_cr_bcast_write32(CR_SLC_CTRL_FLUSH_INVAL, CR_SLC_CTRL_FLUSH_INVAL_DM_MMU_EN);
		(void)fw_cr_poll32_zero(CR_SLC_STATUS0, CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN,
					FW_POLL_MAX_ITERS);
		fw_cr_bcast_write32(CR_BIF_CTRL_INVAL, CR_BIF_CTRL_INVAL_ALL);
		(void)fw_cr_poll32_zero(CR_BIF_CTRL_INVAL, CR_BIF_CTRL_INVAL_ALL,
					FW_POLL_MAX_ITERS);

		memctx->page_cat_base_reg_set = slot;
		fw_bif_slots[slot].memctx = memctx;
		fw_bif_slots[slot].memctx_fw_addr = memctx_fw_addr;
		fw_bif_slots[slot].pc_dev_paddr = pc_paddr;
		if (same_ctx) {
			fw_bif_slots[slot].ref_count++;
			fw_bif_slots[slot].dm_mask |= (1U << dm);
		} else {
			fw_bif_slots[slot].ref_count = 1U;
			fw_bif_slots[slot].dm_mask = (1U << dm);
		}
	}

	if (!fw_bif_cat_base_index_valid) {
		fw_bif_cat_base_index_shadow = fw_cr_read64(CR_BIF_CAT_BASE_INDEX);
		fw_bif_cat_base_index_valid = true;
	}
	if ((((uint32_t)fw_bif_cat_base_index_shadow >> shift) & 0x7U) != slot) {
		uint64_t idx_val = (fw_bif_cat_base_index_shadow & clrmsk) |
				   (uint64_t)(slot << shift);
		fw_cr_bcast_write64(CR_BIF_CAT_BASE_INDEX, idx_val);
		(void)fw_cr_read64(CR_BIF_CAT_BASE_INDEX);
		fw_bif_cat_base_index_shadow = idx_val;
	}

	return (int)slot;
}

void fw_bif_deactivate_memctx(volatile struct fw_memcontext *memctx, uint32_t dm)
{
	uint32_t slot;

	if (memctx == NULL)
		return;

	slot = memctx->page_cat_base_reg_set;
	if (slot < 1U || slot > 7U || fw_bif_slots[slot].ref_count == 0U)
		return;

	fw_bif_slots[slot].ref_count--;
	fw_bif_slots[slot].dm_mask &= ~(1U << dm);
}

int fw_bif_release_memctx(volatile struct fw_memcontext *memctx, uint32_t memctx_fw_addr)
{
	uint32_t slot;

	if (memctx == NULL)
		return 0;

	slot = memctx->page_cat_base_reg_set;
	if (slot == ROGUE_FW_BIF_INVALID_PCSET)
		return 0;

	if (slot >= 1U && slot <= 7U && fw_bif_slots[slot].memctx_fw_addr == memctx_fw_addr) {
		if (fw_bif_slots[slot].ref_count > 0U)
			return -1;

		fw_bif_slots[slot].memctx = NULL;
		fw_bif_slots[slot].memctx_fw_addr = 0U;
		fw_bif_slots[slot].pc_dev_paddr = 0ULL;
		fw_bif_slots[slot].dm_mask = 0U;
		memctx->page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET;
	}

	return 0;
}

int fw_mmu_cache_op(const struct fw_mmucachedata *data)
{
	uint32_t bif_mask;
	int poll_err = 0;

	/* 1. SLC MMU flush/invalidate. */
	fw_cr_bcast_write32(CR_SLC_CTRL_FLUSH_INVAL, CR_SLC_CTRL_FLUSH_INVAL_DM_MMU_EN);
	if (fw_cr_poll32_zero(CR_SLC_STATUS0, CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN,
			      FW_POLL_MAX_ITERS) != 0) {
		poll_err = -1;
	}

	/* 2. BIF MMU cache invalidate. */
	if (poll_err == 0) {
		bif_mask = data->cache_flags & CR_BIF_CTRL_INVAL_ALL;
		if ((data->cache_flags & ROGUE_FWIF_MMUCACHEDATA_FLAGS_CTX_ALL) != 0U)
			bif_mask |= CR_BIF_CTRL_INVAL_ALL;

		if (bif_mask != 0U) {
			fw_cr_bcast_write32(CR_BIF_CTRL_INVAL, bif_mask);
			if (fw_cr_poll32_zero(CR_BIF_CTRL_INVAL, bif_mask, FW_POLL_MAX_ITERS) != 0)
				poll_err = -1;
		}
	}

	/* 3. BIFPM TLB invalidate. */
	if (poll_err == 0 && (data->cache_flags & ROGUE_FWIF_MMUCACHEDATA_FLAGS_PMTLB) != 0U) {
		fw_cr_bcast_write32(CR_BIFPM_CTRL_INVAL, 0x00000001U);
		if (fw_cr_poll32_zero(CR_BIFPM_CTRL_INVAL, 0x00000001U, FW_POLL_MAX_ITERS) != 0)
			poll_err = -1;
	}

	/* 4. MIPS dynamic TLB, wrapper remap, and D-cache flush (always executed). */
	fw_soc_barrier();
	fw_mips_tlb_flush_dynamic(true);

	if (poll_err != 0)
		return -1;

	/* 5. Sync word update. */
	if (data->mmu_cache_sync_fw_addr != 0U) {
		volatile uint32_t *sync_word =
			(volatile uint32_t *)fw_resolve_fw_addr(data->mmu_cache_sync_fw_addr);
		*sync_word = data->mmu_cache_sync_update_value;
	}

	return 0;
}

uint32_t fw_mmu_get_fault_count(void)
{
	return fw_fault_count;
}

const struct fw_mmu_fault_record *fw_mmu_get_last_fault(void)
{
	return &fw_last_fault;
}

void fw_mmu_reset_fault_state(void)
{
	fw_fault_count = 0U;
	fw_last_fault.bank = 0U;
	fw_last_fault.mmu_status = 0U;
	fw_last_fault.req_status = 0ULL;
	fw_last_fault.fault_addr = 0ULL;
	fw_last_fault.cat_base = 0U;
	fw_last_fault.page_size = 0U;
	fw_last_fault.data_type = 0U;
	fw_last_fault.fault_ro = 0U;
	fw_last_fault.rnw = 0U;
	fw_last_fault.tag_sb = 0U;
	fw_last_fault.tag_id = 0U;
}

void fw_irq_mmu_fault_hook(uint32_t status)
{
	uint32_t bank;
	volatile struct fw_sysinit *sysinit = fw_sysinit_ptr();

	(void)status;

	for (bank = 0U; bank < 2U; bank++) {
		uint32_t mmu_reg = (bank == 0U) ? CR_BIF_FAULT_BANK0_MMU_STATUS
						: CR_BIF_FAULT_BANK1_MMU_STATUS;
		uint32_t req_reg = (bank == 0U) ? CR_BIF_FAULT_BANK0_REQ_STATUS
						: CR_BIF_FAULT_BANK1_REQ_STATUS;
		uint32_t mmu_status = fw_cr_read32(mmu_reg);
		uint64_t req_status;

		if ((mmu_status & 0x1U) == 0U)
			continue;

		req_status = fw_cr_read64(req_reg);

		fw_last_fault.bank = bank;
		fw_last_fault.mmu_status = mmu_status;
		fw_last_fault.req_status = req_status;
		fw_last_fault.cat_base = (mmu_status >> 12) & 0xFU;
		fw_last_fault.page_size = (mmu_status >> 8) & 0x7U;
		fw_last_fault.data_type = (mmu_status >> 5) & 0x3U;
		fw_last_fault.fault_ro = (mmu_status >> 4) & 0x1U;
		fw_last_fault.fault_addr = req_status & 0x000000FFFFFFFFF0ULL;
		fw_last_fault.rnw = (uint32_t)((req_status >> 52) & 0x1ULL);
		fw_last_fault.tag_sb = (uint32_t)((req_status >> 46) & 0x3FULL);
		fw_last_fault.tag_id = (uint32_t)((req_status >> 40) & 0x3FULL);
		fw_fault_count++;

		if (sysinit != NULL && sysinit->fw_sys_data_fw_addr != 0U) {
			volatile struct fw_sysdata *sysdata =
				(volatile struct fw_sysdata *)fw_resolve_fw_addr(
					sysinit->fw_sys_data_fw_addr);
			sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_FW_FAULT;
		}
	}
}

void fw_caches_flushinval_dm(uint32_t dm)
{
	uint32_t pds_mask;
	uint32_t mcu_hi;
	uint32_t mcu_ctrl;
	uint32_t slc_dm_mask;

	switch (dm) {
	case PVR_FWIF_DM_GEOM:
		pds_mask = 1U;
		mcu_hi = 0x0080U;
		mcu_ctrl = 0x27U;
		slc_dm_mask = CR_SLC_CTRL_FLUSH_INVAL_DM_TA_EN;
		break;
	case PVR_FWIF_DM_FRAG:
		pds_mask = 2U;
		mcu_hi = 0x0180U;
		mcu_ctrl = 0x2BU;
		slc_dm_mask = CR_SLC_CTRL_FLUSH_INVAL_DM_PIXEL_TA_EN;
		break;
	case PVR_FWIF_DM_CDM:
		pds_mask = 4U;
		mcu_hi = 0x0280U;
		mcu_ctrl = 0x33U;
		slc_dm_mask = CR_SLC_CTRL_FLUSH_INVAL_DM_CDM_EN;
		break;
	default:
		return;
	}

	/* 1. Issue USC, PDS, TPU, and MCU cache operations concurrently. */
	fw_cr_bcast_write32(CR_USC_CACHE_INVAL, 1U);
	fw_cr_bcast_write32(CR_PDS_CACHE_INVAL, pds_mask);
	fw_cr_bcast_write32(CR_TPU_CACHE_INVAL, 1U);
	fw_cr_bcast_write64(CR_MCU_FENCE, (uint64_t)mcu_hi << 32);
	fw_cr_bcast_write32(CR_MCU_CTRL, mcu_ctrl);

	/* 2. Poll MCU flush/inval first, then PDS inval (overlapped in hardware). */
	(void)fw_cr_poll32_zero(CR_MCU_STATUS, 1U, FW_POLL_MAX_ITERS);
	(void)fw_cr_poll32_zero(CR_PDS_CACHE_INVAL, pds_mask, FW_POLL_MAX_ITERS);

	/* 3. SLC flush and invalidate to DRAM. */
	fw_cr_bcast_write32(CR_SLC_CTRL_FLUSH_INVAL, slc_dm_mask);
	(void)fw_cr_poll32_zero(CR_SLC_STATUS0, CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN,
				FW_POLL_MAX_ITERS);
}
