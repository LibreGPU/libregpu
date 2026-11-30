/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M3 (T01-T06).
 * Implements specs/unit_tests/03_mmu_and_bif_tests.md.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/fw_abi.h"
#include "../src/mmio.h"

#define LOG_CAP         512U
#define KCCB_SLOTS      128U
#define KCCB_WRAP_MASK  (KCCB_SLOTS - 1U)

#define ADDR_KCCB_CTL   0xC0080000U
#define ADDR_KCCB_RING  0xC0081000U
#define ADDR_RTN_SLOTS  0xC0085000U
#define ADDR_OSDATA     0xC0086000U
#define ADDR_SYSDATA    0xC0087000U
#define ADDR_MMU_SYNC   0xC008A000U

enum ev_kind {
	EV_CR_READ = 1,
	EV_CR_WRITE,
};

struct ev_entry {
	enum ev_kind kind;
	uint32_t bank;
	uint32_t reg;
	uint32_t width;
	uint64_t val;
};

static struct {
	uint64_t cat_base[8];
	uint64_t cat_base_index;

	uint32_t slc_status0;
	uint32_t slc_polls_left;
	uint32_t slc_clear_after;
	bool     slc_stuck;

	uint32_t bif_inval;
	uint32_t bif_polls_left;
	uint32_t bif_clear_after;
	bool     bif_stuck;

	uint32_t bifpm_inval;
	uint32_t bifpm_polls_left;
	uint32_t bifpm_clear_after;
	bool     bifpm_stuck;

	uint32_t fault_mmu_status[2];
	uint64_t fault_req_status[2];

	/* CP0 / TLB / wrapper remap / D-cache state for T04 MIPS dynamic TLB flush check. */
	uint32_t cp0_status;
	uint32_t cp0_wired;
	uint32_t cp0_index;
	uint32_t cp0_pagemask;
	uint32_t cp0_entryhi;
	uint32_t cp0_entrylo0;
	uint32_t cp0_entrylo1;
	struct {
		uint32_t pagemask;
		uint32_t entryhi;
		uint32_t entrylo0;
		uint32_t entrylo1;
	} tlb[FW_TLB_ENTRIES];
	uint64_t remap_raw[FW_REMAP_ENTRIES];
	uint32_t dcache_flush_all_calls;

	struct fw_osinit   osinit;
	struct fw_sysinit  sysinit;
	struct fw_osdata   osdata;
	struct fw_sysdata  sysdata;
	struct fw_ccb_ctl  kccb_ctrl;
	struct fw_kccb_cmd kccb[KCCB_SLOTS];
	uint32_t rtn_slots[KCCB_SLOTS];
	uint32_t mmu_sync_word;
	uint32_t scratch[1024];

	struct ev_entry log[LOG_CAP];
	uint32_t log_len;
} g;

static void reset_hw(void)
{
	memset(&g, 0, sizeof(g));
	fw_bif_reset_state();
	fw_mmu_reset_fault_state();

	g.cp0_status = 0x00001C01U; /* IE=1 */
	g.cp0_wired = 5U;

	g.osinit.kernel_ccbctl_fw_addr = ADDR_KCCB_CTL;
	g.osinit.kernel_ccb_fw_addr = ADDR_KCCB_RING;
	g.osinit.kernel_ccb_rtn_slots_fw_addr = ADDR_RTN_SLOTS;
	g.osinit.fw_os_data_fw_addr = ADDR_OSDATA;
	g.sysinit.fw_sys_data_fw_addr = ADDR_SYSDATA;

	g.kccb_ctrl.wrap_mask = KCCB_WRAP_MASK;
	g.kccb_ctrl.cmd_size = (uint32_t)sizeof(struct fw_kccb_cmd);
}

static void log_push(enum ev_kind kind, uint32_t bank, uint32_t reg, uint32_t width, uint64_t val)
{
	if (g.log_len < LOG_CAP) {
		struct ev_entry *e = &g.log[g.log_len++];
		e->kind = kind;
		e->bank = bank;
		e->reg = reg;
		e->width = width;
		e->val = val;
	}
}

static int find_ev(uint32_t start, enum ev_kind kind, uint32_t bank, uint32_t reg,
		   bool check_val, uint64_t val)
{
	uint32_t i;

	for (i = start; i < g.log_len; i++) {
		const struct ev_entry *e = &g.log[i];
		if (e->kind == kind && e->bank == bank && e->reg == reg &&
		    (!check_val || e->val == val)) {
			return (int)i;
		}
	}
	return -1;
}

/* =========================================================================
 * Mock Hardware Abstraction Layer (mmio.h)
 * ========================================================================= */

uint32_t fw_cr_read32(uint32_t reg_off)
{
	uint32_t val = 0U;

	if (reg_off == CR_SLC_STATUS0) {
		if (!g.slc_stuck && g.slc_status0 != 0U) {
			if (g.slc_polls_left > 0U)
				g.slc_polls_left--;
			if (g.slc_polls_left == 0U)
				g.slc_status0 = 0U;
		}
		val = g.slc_status0;
	} else if (reg_off == CR_BIF_CTRL_INVAL) {
		if (!g.bif_stuck && g.bif_inval != 0U) {
			if (g.bif_polls_left > 0U)
				g.bif_polls_left--;
			if (g.bif_polls_left == 0U)
				g.bif_inval = 0U;
		}
		val = g.bif_inval;
	} else if (reg_off == CR_BIFPM_CTRL_INVAL) {
		if (!g.bifpm_stuck && g.bifpm_inval != 0U) {
			if (g.bifpm_polls_left > 0U)
				g.bifpm_polls_left--;
			if (g.bifpm_polls_left == 0U)
				g.bifpm_inval = 0U;
		}
		val = g.bifpm_inval;
	} else if (reg_off == CR_BIF_FAULT_BANK0_MMU_STATUS) {
		val = g.fault_mmu_status[0];
	} else if (reg_off == CR_BIF_FAULT_BANK1_MMU_STATUS) {
		val = g.fault_mmu_status[1];
	}

	log_push(EV_CR_READ, 0U, reg_off, 32U, val);
	return val;
}

void fw_cr_write32(uint32_t reg_off, uint32_t val)
{
	log_push(EV_CR_WRITE, 0U, reg_off, 32U, val);
}

uint64_t fw_cr_read64(uint32_t reg_off)
{
	uint64_t val = 0ULL;

	if (reg_off == CR_BIF_CAT_BASE_INDEX)
		val = g.cat_base_index;
	else if (reg_off == CR_BIF_FAULT_BANK0_REQ_STATUS)
		val = g.fault_req_status[0];
	else if (reg_off == CR_BIF_FAULT_BANK1_REQ_STATUS)
		val = g.fault_req_status[1];
	else if (reg_off >= CR_BIF_CAT_BASE0 && reg_off <= CR_BIF_CAT_BASE(7U))
		val = g.cat_base[(reg_off - CR_BIF_CAT_BASE0) / 8U];

	log_push(EV_CR_READ, 0U, reg_off, 64U, val);
	return val;
}

void fw_cr_write64(uint32_t reg_off, uint64_t val)
{
	if (reg_off == CR_MIPS_ADDR_REMAP_RANGE_CONFIG) {
		uint32_t idx = (uint32_t)((val >> 1) & 0x1FU);
		g.remap_raw[idx] = val;
	}
	log_push(EV_CR_WRITE, 0U, reg_off, 64U, val);
}

uint32_t fw_cr_bcast_read32(uint32_t reg_off)
{
	log_push(EV_CR_READ, 0x200000U, reg_off, 32U, 0U);
	return 0U;
}

void fw_cr_bcast_write32(uint32_t reg_off, uint32_t val)
{
	if (reg_off == CR_SLC_CTRL_FLUSH_INVAL) {
		g.slc_status0 = CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN;
		g.slc_polls_left = g.slc_clear_after;
	} else if (reg_off == CR_BIF_CTRL_INVAL) {
		g.bif_inval = val;
		g.bif_polls_left = g.bif_clear_after;
	} else if (reg_off == CR_BIFPM_CTRL_INVAL) {
		g.bifpm_inval = val;
		g.bifpm_polls_left = g.bifpm_clear_after;
	}

	log_push(EV_CR_WRITE, 0x200000U, reg_off, 32U, val);
}

uint64_t fw_cr_bcast_read64(uint32_t reg_off)
{
	log_push(EV_CR_READ, 0x200000U, reg_off, 64U, 0ULL);
	return 0ULL;
}

void fw_cr_bcast_write64(uint32_t reg_off, uint64_t val)
{
	if (reg_off >= CR_BIF_CAT_BASE0 && reg_off <= CR_BIF_CAT_BASE(7U))
		g.cat_base[(reg_off - CR_BIF_CAT_BASE0) / 8U] = val;
	else if (reg_off == CR_BIF_CAT_BASE_INDEX)
		g.cat_base_index = val;

	log_push(EV_CR_WRITE, 0x200000U, reg_off, 64U, val);
}

uint32_t fw_cr_core_read32(uint32_t core, uint32_t reg_off) { (void)core; (void)reg_off; return 0U; }
void fw_cr_core_write32(uint32_t core, uint32_t reg_off, uint32_t val) { (void)core; (void)reg_off; (void)val; }
uint32_t fw_scratch_read32(uint32_t off) { return g.scratch[off >> 2]; }
void fw_scratch_write32(uint32_t off, uint32_t val) { g.scratch[off >> 2] = val; }
uint32_t fw_pt_read32(uint32_t pte_idx) { (void)pte_idx; return 0U; }
const struct fw_mips_boot_data *fw_boot_data_ptr(void) { return NULL; }
volatile struct fw_osinit *fw_osinit_ptr(void) { return &g.osinit; }
volatile struct fw_sysinit *fw_sysinit_ptr(void) { return &g.sysinit; }

volatile void *fw_resolve_fw_addr(uint32_t fw_addr)
{
	switch (fw_addr) {
	case ADDR_KCCB_CTL:  return &g.kccb_ctrl;
	case ADDR_KCCB_RING: return g.kccb;
	case ADDR_RTN_SLOTS: return g.rtn_slots;
	case ADDR_OSDATA:    return &g.osdata;
	case ADDR_SYSDATA:   return &g.sysdata;
	case ADDR_MMU_SYNC:  return &g.mmu_sync_word;
	default:
		assert(0 && "Unexpected fw_addr in M3 test resolver");
		return NULL;
	}
}

uint32_t fw_cp0_read_status(void) { return g.cp0_status; }
void fw_cp0_write_status(uint32_t val) { g.cp0_status = val; }
uint32_t fw_cp0_read_wired(void) { return g.cp0_wired; }
void fw_cp0_write_wired(uint32_t val) { g.cp0_wired = val; }
uint32_t fw_cp0_read_random(void) { return 0U; }
void fw_cp0_write_index(uint32_t val) { g.cp0_index = val; }
void fw_cp0_write_pagemask(uint32_t val) { g.cp0_pagemask = val; }
uint32_t fw_cp0_read_entryhi(void) { return g.cp0_entryhi; }
void fw_cp0_write_entryhi(uint32_t val) { g.cp0_entryhi = val; }
void fw_cp0_write_entrylo0(uint32_t val) { g.cp0_entrylo0 = val; }
void fw_cp0_write_entrylo1(uint32_t val) { g.cp0_entrylo1 = val; }
void fw_tlbwi(void)
{
	assert(g.cp0_index < FW_TLB_ENTRIES);
	g.tlb[g.cp0_index].pagemask = g.cp0_pagemask;
	g.tlb[g.cp0_index].entryhi = g.cp0_entryhi;
	g.tlb[g.cp0_index].entrylo0 = g.cp0_entrylo0;
	g.tlb[g.cp0_index].entrylo1 = g.cp0_entrylo1;
}
void fw_ehb(void) {}
void fw_sync(void) {}
void fw_ei(void) {}
void fw_wait(void) {}
void fw_dcache_flush_range(uint32_t addr, uint32_t size) { (void)addr; (void)size; }
void fw_dcache_flush_all(void) { g.dcache_flush_all_calls++; }

static void init_memctx(struct fw_memcontext *ctx, uint64_t pa)
{
	memset(ctx, 0, sizeof(*ctx));
	ctx->pc_dev_paddr = pa;
	ctx->page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET;
}

/* =========================================================================
 * T01: PC Slot Allocation, CAT_BASE Programming, and DM Routing
 * ========================================================================= */
static void test_t01_pc_slot_allocation(void)
{
	struct fw_memcontext memctx_a;
	int slot, idx_wr, idx_rd;

	reset_hw();
	init_memctx(&memctx_a, 0x000123456000ULL);

	slot = fw_bif_activate_memctx(&memctx_a, 0xC0200000U, PVR_FWIF_DM_CDM);
	assert(slot == 1);
	assert(memctx_a.page_cat_base_reg_set == 1U);
	assert(g.cat_base[1] == 0x000123456000ULL);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_BIF_CAT_BASE(1U), true, 0x000123456000ULL) >= 0);

	assert(((g.cat_base_index >> 16) & 0x7ULL) == 1ULL);
	idx_wr = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_BIF_CAT_BASE_INDEX, false, 0ULL);
	assert(idx_wr >= 0);
	idx_rd = find_ev((uint32_t)(idx_wr + 1), EV_CR_READ, 0U, CR_BIF_CAT_BASE_INDEX, false, 0ULL);
	assert(idx_rd > idx_wr);

	printf("[PASS] T01: PC Slot Allocation, CAT_BASE Programming, and DM Routing\n");
}

/* =========================================================================
 * T02: Multi-DM Reference Counting and Reuse Across DMs
 * ========================================================================= */
static void test_t02_multi_dm_refcount(void)
{
	struct fw_memcontext memctx_a;
	uint32_t log_before;

	reset_hw();
	init_memctx(&memctx_a, 0x000123456000ULL);

	assert(fw_bif_activate_memctx(&memctx_a, 0xC0200000U, PVR_FWIF_DM_CDM) == 1);
	log_before = g.log_len;

	assert(fw_bif_activate_memctx(&memctx_a, 0xC0200000U, PVR_FWIF_DM_GEOM) == 1);
	assert(fw_bif_activate_memctx(&memctx_a, 0xC0200000U, PVR_FWIF_DM_FRAG) == 1);

	/* CAT_BASE1 must NOT be rewritten on reuse. */
	assert(find_ev(log_before, EV_CR_WRITE, 0x200000U, CR_BIF_CAT_BASE(1U), false, 0ULL) == -1);
	assert(((g.cat_base_index >> 0) & 0x7ULL) == 1ULL);  /* TA */
	assert(((g.cat_base_index >> 8) & 0x7ULL) == 1ULL);  /* PIXEL */
	assert(((g.cat_base_index >> 16) & 0x7ULL) == 1ULL); /* CDM */

	/* Deactivate CDM -> ref_count == 2 -> release must return -1 (busy). */
	fw_bif_deactivate_memctx(&memctx_a, PVR_FWIF_DM_CDM);
	assert(fw_bif_release_memctx(&memctx_a, 0xC0200000U) == -1);
	assert(memctx_a.page_cat_base_reg_set == 1U);

	/* Deactivate GEOM and FRAG -> ref_count == 0 -> release succeeds. */
	fw_bif_deactivate_memctx(&memctx_a, PVR_FWIF_DM_GEOM);
	fw_bif_deactivate_memctx(&memctx_a, PVR_FWIF_DM_FRAG);
	assert(fw_bif_release_memctx(&memctx_a, 0xC0200000U) == 0);
	assert(memctx_a.page_cat_base_reg_set == ROGUE_FW_BIF_INVALID_PCSET);

	printf("[PASS] T02: Multi-DM Reference Counting and Reuse Across DMs\n");
}

/* =========================================================================
 * T03: Slot Pool Exhaustion and Idle Slot Eviction
 * ========================================================================= */
static void test_t03_pool_exhaustion_and_eviction(void)
{
	struct fw_memcontext ctx[8];
	uint32_t i, log_before;

	reset_hw();
	for (i = 0U; i < 8U; i++)
		init_memctx(&ctx[i], 0x000200000000ULL + ((uint64_t)(i + 1U) << 16));

	/* Fill slots 1..7 (all ref_count == 1). */
	for (i = 0U; i < 7U; i++) {
		int slot = fw_bif_activate_memctx(&ctx[i], 0xC0300000U + i * 0x100U, PVR_FWIF_DM_CDM);
		assert(slot == (int)(i + 1U));
	}

	/* 8th context fails with -1 while all 7 slots are active. */
	assert(fw_bif_activate_memctx(&ctx[7], 0xC0300700U, PVR_FWIF_DM_CDM) == -1);

	/* Deactivate slot 3 (ctx[2]), then activate ctx[7] -> evicts slot 3. */
	fw_bif_deactivate_memctx(&ctx[2], PVR_FWIF_DM_CDM);
	log_before = g.log_len;

	assert(fw_bif_activate_memctx(&ctx[7], 0xC0300700U, PVR_FWIF_DM_CDM) == 3);
	assert(ctx[2].page_cat_base_reg_set == ROGUE_FW_BIF_INVALID_PCSET);
	assert(ctx[7].page_cat_base_reg_set == 3U);
	assert(find_ev(log_before, EV_CR_WRITE, 0x200000U, CR_BIF_CTRL_INVAL, true, CR_BIF_CTRL_INVAL_ALL) >= 0);
	assert(g.cat_base[3] == ctx[7].pc_dev_paddr);

	printf("[PASS] T03: Slot Pool Exhaustion and Idle Slot Eviction\n");
}

/* =========================================================================
 * T04: fw_mmu_cache_op() Single-Context PT/PD/PC/TLB/PMTLB Invalidation
 * ========================================================================= */
static void test_t04_mmu_cache_invalidation_order(void)
{
	struct fw_mmucachedata data;
	int slc_wr, slc_rd, bif_wr, bif_rd, pm_wr, pm_rd, remap_fence;
	uint32_t i;

	reset_hw();
	g.slc_clear_after = 2U;
	g.bif_clear_after = 2U;
	g.bifpm_clear_after = 2U;
	g.mmu_sync_word = 0U;

	/* Seed dynamic TLB slots 5..15 and remap entries as valid to verify flush clears them. */
	for (i = g.cp0_wired; i < FW_TLB_ENTRIES; i++) {
		g.tlb[i].entrylo0 = 0x17U;
		g.tlb[i].entrylo1 = 0x17U;
		g.remap_raw[i] = 1ULL;
		g.remap_raw[i + 16U] = 1ULL;
	}

	data.cache_flags = ROGUE_FWIF_MMUCACHEDATA_FLAGS_PT |
			   ROGUE_FWIF_MMUCACHEDATA_FLAGS_PD |
			   ROGUE_FWIF_MMUCACHEDATA_FLAGS_PC |
			   ROGUE_FWIF_MMUCACHEDATA_FLAGS_TLB |
			   ROGUE_FWIF_MMUCACHEDATA_FLAGS_INTERRUPT;
	data.mmu_cache_sync_fw_addr = ADDR_MMU_SYNC;
	data.mmu_cache_sync_update_value = 0x99U;

	assert(fw_mmu_cache_op(&data) == 0);
	assert(g.mmu_sync_word == 0x99U);

	slc_wr = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 0x10ULL);
	assert(slc_wr >= 0);
	slc_rd = find_ev((uint32_t)(slc_wr + 1), EV_CR_READ, 0U, CR_SLC_STATUS0, true, 0ULL);
	assert(slc_rd > slc_wr);

	bif_wr = find_ev((uint32_t)(slc_rd + 1), EV_CR_WRITE, 0x200000U, CR_BIF_CTRL_INVAL, true, 0x0FULL);
	assert(bif_wr > slc_rd);
	bif_rd = find_ev((uint32_t)(bif_wr + 1), EV_CR_READ, 0U, CR_BIF_CTRL_INVAL, true, 0ULL);
	assert(bif_rd > bif_wr);

	pm_wr = find_ev((uint32_t)(bif_rd + 1), EV_CR_WRITE, 0x200000U, CR_BIFPM_CTRL_INVAL, true, 0x01ULL);
	assert(pm_wr > bif_rd);
	pm_rd = find_ev((uint32_t)(pm_wr + 1), EV_CR_READ, 0U, CR_BIFPM_CTRL_INVAL, true, 0ULL);
	assert(pm_rd > pm_wr);

	/* Step 6: MIPS dynamic TLB slots Wired..15 invalidated, remaps disabled, fence read, D-cache flushed. */
	remap_fence = find_ev((uint32_t)(pm_rd + 1), EV_CR_READ, 0U, CR_MIPS_ADDR_REMAP_RANGE_FENCE, false, 0ULL);
	assert(remap_fence > pm_rd);
	assert(g.dcache_flush_all_calls == 1U);
	assert(g.cp0_status == 0x00001C01U); /* IE restored */
	for (i = g.cp0_wired; i < FW_TLB_ENTRIES; i++) {
		assert(g.tlb[i].entryhi == (0xF0000000U + (i << 13)));
		assert(g.tlb[i].entrylo0 == 0U);
		assert(g.tlb[i].entrylo1 == 0U);
		assert((g.remap_raw[i] & 1ULL) == 0ULL);
		assert((g.remap_raw[i + 16U] & 1ULL) == 0ULL);
	}

	printf("[PASS] T04: fw_mmu_cache_op() Ordered PT/PD/PC/TLB/PMTLB + MIPS TLB/D-Cache Flush\n");
}

/* =========================================================================
 * T05: fw_mmu_cache_op() CTX_ALL and Poll-Timeout POLL_FAILURE
 * ========================================================================= */
static void test_t05_ctx_all_and_timeouts(void)
{
	struct fw_mmucachedata data;
	struct fw_kccb_cmd cmd;

	/* Case A: CTX_ALL only -> BIF gets 0x0F, BIFPM (0x1348) is NOT written. */
	reset_hw();
	g.slc_clear_after = 1U;
	g.bif_clear_after = 1U;
	memset(&data, 0, sizeof(data));
	data.cache_flags = ROGUE_FWIF_MMUCACHEDATA_FLAGS_CTX_ALL;

	assert(fw_mmu_cache_op(&data) == 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_BIF_CTRL_INVAL, true, 0x0FULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_BIFPM_CTRL_INVAL, false, 0ULL) == -1);

	/* Case B: SLC poll timeout via KCCB MMUCACHE -> POLL_FAILURE (0x5), sync unchanged. */
	reset_hw();
	g.slc_stuck = true;
	g.mmu_sync_word = 0x11U;
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_MMUCACHE;
	cmd.cmd_data.mmu_cache_data.cache_flags = ROGUE_FWIF_MMUCACHEDATA_FLAGS_PT;
	cmd.cmd_data.mmu_cache_data.mmu_cache_sync_fw_addr = ADDR_MMU_SYNC;
	cmd.cmd_data.mmu_cache_data.mmu_cache_sync_update_value = 0x22U;
	g.kccb[0] = cmd;
	g.kccb_ctrl.write_offset = 1U;

	fw_bg_dispatch();
	assert(g.mmu_sync_word == 0x11U);
	assert(g.rtn_slots[0] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE));

	/* Case C: BIF poll timeout via KCCB MMUCACHE -> POLL_FAILURE (0x5). */
	reset_hw();
	g.slc_clear_after = 1U;
	g.bif_stuck = true;
	g.kccb[0] = cmd;
	g.kccb_ctrl.write_offset = 1U;

	fw_bg_dispatch();
	assert(g.rtn_slots[0] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE));

	printf("[PASS] T05: fw_mmu_cache_op() CTX_ALL and Poll-Timeout POLL_FAILURE\n");
}

/* =========================================================================
 * T06: fw_irq_mmu_fault_hook() Fault Bank Decoding
 * ========================================================================= */
static void test_t06_mmu_fault_bank_decoding(void)
{
	const struct fw_mmu_fault_record *rec;

	reset_hw();
	g.fault_mmu_status[0] = (3U << 12) | (0U << 8) | (1U << 5) | (1U << 4) | 1U;
	g.fault_req_status[0] = (1ULL << 52) | (5ULL << 46) | (9ULL << 40) | 0x0000001234567890ULL;
	g.fault_mmu_status[1] = 0U;

	fw_irq_mmu_fault_hook(CR_EVENT_STATUS_MMU_PAGE_FAULT);

	assert(fw_mmu_get_fault_count() == 1U);
	rec = fw_mmu_get_last_fault();
	assert(rec->bank == 0U);
	assert(rec->cat_base == 3U);
	assert(rec->fault_ro == 1U);
	assert(rec->fault_addr == 0x0000001234567890ULL);
	assert(rec->rnw == 1U);
	assert(rec->tag_sb == 5U);
	assert(rec->tag_id == 9U);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_FW_FAULT) != 0U);

	printf("[PASS] T06: fw_irq_mmu_fault_hook() Fault Bank Decoding\n");
}

/* =========================================================================
 * T07: GPU BIF Invalidation on Released Slot Reuse
 * ========================================================================= */
static void test_t07_bif_inval_on_released_slot_reuse(void)
{
	struct fw_memcontext memctx_a, memctx_b;
	uint32_t log_before;
	int cat_wr, slc_wr, bif_wr;

	reset_hw();
	g.slc_clear_after = 1U;
	g.bif_clear_after = 1U;
	init_memctx(&memctx_a, 0x000111110000ULL);
	init_memctx(&memctx_b, 0x000222220000ULL);

	assert(fw_bif_activate_memctx(&memctx_a, 0xC0200000U, PVR_FWIF_DM_CDM) == 1);
	fw_bif_deactivate_memctx(&memctx_a, PVR_FWIF_DM_CDM);
	assert(fw_bif_release_memctx(&memctx_a, 0xC0200000U) == 0);

	log_before = g.log_len;
	assert(fw_bif_activate_memctx(&memctx_b, 0xC0210000U, PVR_FWIF_DM_CDM) == 1);
	assert(g.cat_base[1] == 0x000222220000ULL);

	cat_wr = find_ev(log_before, EV_CR_WRITE, 0x200000U, CR_BIF_CAT_BASE(1U), true, 0x000222220000ULL);
	assert(cat_wr >= (int)log_before);
	slc_wr = find_ev((uint32_t)(cat_wr + 1), EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 0x10ULL);
	assert(slc_wr > cat_wr);
	bif_wr = find_ev((uint32_t)(slc_wr + 1), EV_CR_WRITE, 0x200000U, CR_BIF_CTRL_INVAL, true, 0x0FULL);
	assert(bif_wr > slc_wr);

	printf("[PASS] T07: GPU BIF Invalidation on Released Slot Reuse\n");
}

int main(void)
{
	test_t01_pc_slot_allocation();
	test_t02_multi_dm_refcount();
	test_t03_pool_exhaustion_and_eviction();
	test_t04_mmu_cache_invalidation_order();
	test_t05_ctx_all_and_timeouts();
	test_t06_mmu_fault_bank_decoding();
	test_t07_bif_inval_on_released_slot_reuse();
	printf("All 7 Milestone M3 tests passed.\n");
	return 0;
}
