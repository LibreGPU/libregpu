/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M1 (T01-T06).
 * Implements specs/unit_tests/01_boot_and_init_tests.md.
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "mock_hw.h"

struct mock_hw_state g_hw;

static void mock_log_push(enum mock_event_kind kind, uint32_t bank_offset,
			  uint32_t reg_offset, uint32_t width, uint64_t value)
{
	if (g_hw.log_len < MOCK_LOG_MAX) {
		struct mock_log_entry *e = &g_hw.log[g_hw.log_len++];
		e->kind = kind;
		e->bank_offset = bank_offset;
		e->reg_offset = reg_offset;
		e->width = width;
		e->value = value;
		e->snap_pow_state = g_hw.sysdata.pow_state;
		e->snap_fw_started = g_hw.sysinit.firmware_started;
	}
}

static void mock_record_remap_write(uint64_t val)
{
	uint32_t idx = (uint32_t)((val >> 1) & 0x1FU);
	struct mock_remap_entry *r = &g_hw.remap[idx];

	r->raw = val;
	r->addr_out = (val >> 36) & 0x0FFFFFFFULL;
	r->os_id = (uint32_t)((val >> 32) & 0x7U);
	r->base_addr_in = (uint32_t)(val & 0xFFFFF000U);
	r->region_size = (uint32_t)((val >> 7) & 0xFU);
	r->entry_idx = idx;
	r->enable = (uint32_t)(val & 0x1U);
	g_hw.remap_dirty = true;
}

/* =========================================================================
 * Mock Hardware Abstraction Layer (mmio.h implementation for FW_HOST_TEST)
 * ========================================================================= */

uint32_t fw_cr_read32(uint32_t reg_off)
{
	uint32_t val = 0U;

	if (reg_off == CR_MULTICORE_SYSTEM)
		val = g_hw.reg_multicore_system;
	else if (reg_off == CR_SLC_STATUS_SIZE_KB)
		val = g_hw.reg_slc_size_kb;
	else if (reg_off == CR_SLC_CTRL_BYPASS)
		val = (uint32_t)(g_hw.reg_slc_ctrl_bypass & 0xFFFFFFFFU);
	else if (reg_off == CR_SLC_CTRL_BYPASS_HI)
		val = (uint32_t)(g_hw.reg_slc_ctrl_bypass >> 32);
	else if (reg_off == CR_TIMER)
		val = g_hw.reg_timer;
	else if (reg_off == CR_MIPS_ADDR_REMAP_RANGE_FENCE)
		g_hw.remap_dirty = false;

	mock_log_push(MOCK_EV_CR_READ, 0U, reg_off, 32U, val);
	return val;
}

void fw_cr_write32(uint32_t reg_off, uint32_t val)
{
	mock_log_push(MOCK_EV_CR_WRITE, 0U, reg_off, 32U, val);
}

uint64_t fw_cr_read64(uint32_t reg_off)
{
	uint64_t val = 0ULL;

	if (reg_off == CR_SOFT_RESET)
		val = g_hw.reg_soft_reset;
	else if (reg_off == CR_SLC_CTRL_BYPASS)
		val = g_hw.reg_slc_ctrl_bypass;

	mock_log_push(MOCK_EV_CR_READ, 0U, reg_off, 64U, val);
	return val;
}

void fw_cr_write64(uint32_t reg_off, uint64_t val)
{
	if (reg_off == CR_MIPS_ADDR_REMAP_RANGE_CONFIG)
		mock_record_remap_write(val);
	else if (reg_off == CR_SOFT_RESET)
		g_hw.reg_soft_reset = val;
	else if (reg_off == CR_SLC_CTRL_BYPASS)
		g_hw.reg_slc_ctrl_bypass = val;

	mock_log_push(MOCK_EV_CR_WRITE, 0U, reg_off, 64U, val);
}

uint32_t fw_cr_bcast_read32(uint32_t reg_off)
{
	uint32_t val = 0U;
	mock_log_push(MOCK_EV_CR_READ, 0x200000U, reg_off, 32U, val);
	return val;
}

void fw_cr_bcast_write32(uint32_t reg_off, uint32_t val)
{
	if (reg_off == CR_SLC_CTRL_BYPASS)
		g_hw.reg_slc_ctrl_bypass = (g_hw.reg_slc_ctrl_bypass & 0xFFFFFFFF00000000ULL) | val;
	else if (reg_off == CR_SLC_CTRL_BYPASS_HI)
		g_hw.reg_slc_ctrl_bypass = (g_hw.reg_slc_ctrl_bypass & 0x00000000FFFFFFFFULL) | ((uint64_t)val << 32);

	mock_log_push(MOCK_EV_CR_WRITE, 0x200000U, reg_off, 32U, val);
}

uint64_t fw_cr_bcast_read64(uint32_t reg_off)
{
	uint64_t val = 0ULL;

	if (reg_off == CR_SOFT_RESET)
		val = g_hw.reg_soft_reset;
	else if (reg_off == CR_SLC_CTRL_BYPASS)
		val = g_hw.reg_slc_ctrl_bypass;

	mock_log_push(MOCK_EV_CR_READ, 0x200000U, reg_off, 64U, val);
	return val;
}

void fw_cr_bcast_write64(uint32_t reg_off, uint64_t val)
{
	if (reg_off == CR_SOFT_RESET)
		g_hw.reg_soft_reset = val;
	else if (reg_off == CR_SLC_CTRL_BYPASS)
		g_hw.reg_slc_ctrl_bypass = val;

	mock_log_push(MOCK_EV_CR_WRITE, 0x200000U, reg_off, 64U, val);
}

uint32_t fw_cr_core_read32(uint32_t core, uint32_t reg_off)
{
	uint32_t val = 0U;
	mock_log_push(MOCK_EV_CR_READ, core * FW_CR_CORE_STRIDE, reg_off, 32U, val);
	return val;
}

void fw_cr_core_write32(uint32_t core, uint32_t reg_off, uint32_t val)
{
	mock_log_push(MOCK_EV_CR_WRITE, core * FW_CR_CORE_STRIDE, reg_off, 32U, val);
}

uint32_t fw_scratch_read32(uint32_t off)
{
	uint32_t val = g_hw.scratch[off >> 2];
	mock_log_push(MOCK_EV_SCRATCH_READ, 0U, off, 32U, val);
	return val;
}

void fw_scratch_write32(uint32_t off, uint32_t val)
{
	g_hw.scratch[off >> 2] = val;
	mock_log_push(MOCK_EV_SCRATCH_WRITE, 0U, off, 32U, val);
}

uint32_t fw_pt_read32(uint32_t pte_idx)
{
	assert(pte_idx < 4096U);
	return g_hw.pt[pte_idx];
}

const struct fw_mips_boot_data *fw_boot_data_ptr(void)
{
	return &g_hw.boot_data;
}

volatile struct fw_osinit *fw_osinit_ptr(void)
{
	return &g_hw.osinit;
}

volatile struct fw_sysinit *fw_sysinit_ptr(void)
{
	return &g_hw.sysinit;
}

volatile void *fw_resolve_fw_addr(uint32_t fw_addr)
{
	if (fw_addr == g_hw.osdata_fw_addr)
		return &g_hw.osdata;
	if (fw_addr == g_hw.sysdata_fw_addr)
		return &g_hw.sysdata;
	assert(0 && "Unexpected firmware address in mock resolver");
	return NULL;
}

uint32_t fw_cp0_read_status(void) { return g_hw.cp0_status; }
void fw_cp0_write_status(uint32_t val) { g_hw.cp0_status = val; }
uint32_t fw_cp0_read_wired(void) { return g_hw.cp0_wired; }
void fw_cp0_write_wired(uint32_t val) { g_hw.cp0_wired = val; }
uint32_t fw_cp0_read_random(void) { return g_hw.cp0_random; }
void fw_cp0_write_index(uint32_t val) { g_hw.cp0_index = val; }
void fw_cp0_write_pagemask(uint32_t val) { g_hw.cp0_pagemask = val; }
uint32_t fw_cp0_read_entryhi(void) { return g_hw.cp0_entryhi; }
void fw_cp0_write_entryhi(uint32_t val) { g_hw.cp0_entryhi = val; }
void fw_cp0_write_entrylo0(uint32_t val) { g_hw.cp0_entrylo0 = val; }
void fw_cp0_write_entrylo1(uint32_t val) { g_hw.cp0_entrylo1 = val; }

void fw_tlbwi(void)
{
	assert(g_hw.cp0_index < FW_TLB_ENTRIES);
	if (g_hw.remap_dirty)
		g_hw.tlbwi_fence_violated = true;

	g_hw.tlb[g_hw.cp0_index].pagemask = g_hw.cp0_pagemask;
	g_hw.tlb[g_hw.cp0_index].entryhi = g_hw.cp0_entryhi;
	g_hw.tlb[g_hw.cp0_index].entrylo0 = g_hw.cp0_entrylo0;
	g_hw.tlb[g_hw.cp0_index].entrylo1 = g_hw.cp0_entrylo1;
	mock_log_push(MOCK_EV_TLBWI, 0U, g_hw.cp0_index, 32U, g_hw.cp0_entryhi);
}

void fw_ehb(void) {}
void fw_sync(void) {}
void fw_ei(void) {}
void fw_wait(void) {}
void fw_dcache_flush_range(uint32_t addr, uint32_t size)
{
	(void)addr;
	(void)size;
}
void fw_dcache_flush_all(void)
{
	g_hw.dcache_flush_all_calls++;
}

/* Helper to encode a 36-bit physical address + flags into a 32-bit MIPS PTE. */
static uint32_t make_pte36(uint64_t pa, uint32_t flags)
{
	uint32_t pfn24 = (uint32_t)((pa >> 12) & 0x00FFFFFFULL);
	return (pfn24 << 6) | (flags & FW_ENTRYLO_ATTR_MASK);
}

/* Helper to find next matching log entry starting at *cursor. */
static int find_log_event(uint32_t start, enum mock_event_kind kind,
			  uint32_t bank_offset, uint32_t reg_offset,
			  bool check_val, uint64_t val)
{
	uint32_t i;

	for (i = start; i < g_hw.log_len; i++) {
		const struct mock_log_entry *e = &g_hw.log[i];
		if (e->kind == kind &&
		    e->bank_offset == bank_offset &&
		    e->reg_offset == reg_offset &&
		    (!check_val || e->value == val)) {
			return (int)i;
		}
	}
	return -1;
}

/* =========================================================================
 * T01: Wired TLB and Remap Setup (pt_num_pages = 4, 36-bit PAs)
 * ========================================================================= */
static void test_t01_wired_tlb_4_pages(void)
{
	uint32_t i;

	mock_hw_reset();
	g_hw.boot_data.pt_num_pages = 4U;
	g_hw.boot_data.pt_log2_page_size = 12U;
	g_hw.boot_data.reg_base = 0x000001800000ULL;
	g_hw.boot_data.stack_phys_addr = 0x000123456000ULL;
	g_hw.boot_data.pt_phys_addr[0] = 0x000210000000ULL;
	g_hw.boot_data.pt_phys_addr[1] = 0x000210001000ULL;
	g_hw.boot_data.pt_phys_addr[2] = 0x000210002000ULL;
	g_hw.boot_data.pt_phys_addr[3] = 0x000210003000ULL;

	/* PTEs at 0xCF0000E0 (idx 0x38) and 0xCF0000E4 (idx 0x39). */
	g_hw.pt[0x38] = make_pte36(0x000345670000ULL, FW_ENTRYLO_DVG_WB);
	g_hw.pt[0x39] = make_pte36(0x000345671000ULL, FW_ENTRYLO_DVG_WB);

	fw_tlb_init();

	assert(!g_hw.tlbwi_fence_violated);
	assert(g_hw.cp0_wired == 5U);

	/* Slot 0: 4 MB MMIO bank. */
	assert(g_hw.tlb[0].pagemask == FW_PAGEMASK_4M);
	assert(g_hw.tlb[0].entryhi == 0xCF800000U);
	assert(g_hw.tlb[0].entrylo0 == (((0xCF800000U >> 12) << 6) | 0x40000017U));
	assert(g_hw.remap[0].base_addr_in == 0xCF800000U);
	assert(g_hw.remap[0].addr_out == (0x000001800000ULL >> 12));
	assert(g_hw.remap[0].region_size == 5U);
	assert(g_hw.remap[0].os_id == 0U);
	assert(g_hw.remap[0].enable == 1U);
	assert(g_hw.remap[16].enable == 0U);

	/* Slots 1 & 2: 4 page-table pages (36-bit PAs via remap 1, 17, 2, 18). */
	assert(g_hw.tlb[1].entryhi == 0xCF000000U);
	assert(g_hw.remap[1].addr_out == (0x000210000000ULL >> 12));
	assert(g_hw.remap[1].enable == 1U);
	assert(g_hw.remap[17].addr_out == (0x000210001000ULL >> 12));
	assert(g_hw.remap[17].enable == 1U);

	assert(g_hw.tlb[2].entryhi == 0xCF002000U);
	assert(g_hw.remap[2].addr_out == (0x000210002000ULL >> 12));
	assert(g_hw.remap[2].enable == 1U);
	assert(g_hw.remap[18].addr_out == (0x000210003000ULL >> 12));
	assert(g_hw.remap[18].enable == 1U);

	/* Slot 3: MIPS_STACK (even only; odd remap 19 disabled). */
	assert(g_hw.tlb[3].entryhi == 0xCF600000U);
	assert(g_hw.remap[3].base_addr_in == 0xCF600000U);
	assert(g_hw.remap[3].addr_out == (0x000123456000ULL >> 12));
	assert(g_hw.remap[3].enable == 1U);
	assert(g_hw.remap[19].enable == 0U);

	/* Slot 4: Pinned private data 0xC0038000/0xC0039000 via remap 4 and 20. */
	assert(g_hw.tlb[4].entryhi == 0xC0038000U);
	assert(g_hw.remap[4].addr_out == (0x000345670000ULL >> 12));
	assert(g_hw.remap[4].enable == 1U);
	assert(g_hw.remap[20].addr_out == (0x000345671000ULL >> 12));
	assert(g_hw.remap[20].enable == 1U);

	/* Dynamic slots 5..15 invalidated. */
	for (i = 5U; i < FW_TLB_ENTRIES; i++) {
		assert(g_hw.tlb[i].entrylo0 == 0U);
		assert(g_hw.tlb[i].entrylo1 == 0U);
		assert(g_hw.tlb[i].entryhi == (0xF0000000U + (i << 13)));
		assert(g_hw.remap[i].enable == 0U);
		assert(g_hw.remap[i + 16U].enable == 0U);
	}

	printf("[PASS] T01: Wired TLB and Remap Setup (pt_num_pages = 4)\n");
}

/* =========================================================================
 * T02: Wired TLB Setup (pt_num_pages = 2)
 * ========================================================================= */
static void test_t02_wired_tlb_2_pages(void)
{
	uint32_t i;

	mock_hw_reset();
	g_hw.boot_data.pt_num_pages = 2U;
	g_hw.boot_data.pt_log2_page_size = 12U;
	g_hw.boot_data.reg_base = 0x000001800000ULL;
	g_hw.boot_data.stack_phys_addr = 0x000123456000ULL;
	g_hw.boot_data.pt_phys_addr[0] = 0x000210000000ULL;
	g_hw.boot_data.pt_phys_addr[1] = 0x000210001000ULL;
	g_hw.pt[0x38] = make_pte36(0x000345670000ULL, FW_ENTRYLO_DVG_WB);
	g_hw.pt[0x39] = make_pte36(0x000345671000ULL, FW_ENTRYLO_DVG_WB);

	fw_tlb_init();

	assert(!g_hw.tlbwi_fence_violated);
	assert(g_hw.cp0_wired == 4U);
	assert(g_hw.tlb[1].entryhi == 0xCF000000U);
	assert(g_hw.tlb[2].entryhi == 0xCF600000U);
	assert(g_hw.tlb[3].entryhi == 0xC0038000U);

	for (i = 4U; i < FW_TLB_ENTRIES; i++) {
		assert(g_hw.tlb[i].entrylo0 == 0U);
		assert(g_hw.tlb[i].entrylo1 == 0U);
		assert(g_hw.tlb[i].entryhi == (0xF0000000U + (i << 13)));
		assert(g_hw.remap[i].enable == 0U);
		assert(g_hw.remap[i + 16U].enable == 0U);
	}

	printf("[PASS] T02: Wired TLB Setup (pt_num_pages = 2)\n");
}

/* =========================================================================
 * T03: TLB Refill PTE Decoding and Even/Odd Remap Pairing
 * ========================================================================= */
static void test_t03_tlb_refill(void)
{
	int w1, w2, fence, tlbwi;

	mock_hw_reset();
	/* 0xC0FF0000 -> PTE index 0x0FF0; 0xC0FF1000 -> PTE index 0x0FF1. */
	g_hw.pt[0x0FF0] = make_pte36(0x0009ABCD0000ULL, 0x17U);
	g_hw.pt[0x0FF1] = 0U;
	g_hw.cp0_entryhi = 0xC0FF0000U;
	g_hw.cp0_random = 7U;

	fw_tlb_refill_c();

	assert(!g_hw.tlbwi_fence_violated);
	assert(g_hw.remap[7].base_addr_in == 0xC0FF0000U);
	assert(g_hw.remap[7].addr_out == 0x0009ABCD0ULL);
	assert(g_hw.remap[7].region_size == 0U);
	assert(g_hw.remap[7].os_id == 0U);
	assert(g_hw.remap[7].enable == 1U);

	assert(g_hw.remap[23].enable == 0U);

	/* Verify strict ordering: 2x 0x0878 writes -> 0x087C fence read -> tlbwi. */
	w1 = find_log_event(0U, MOCK_EV_CR_WRITE, 0U, CR_MIPS_ADDR_REMAP_RANGE_CONFIG, false, 0ULL);
	assert(w1 >= 0);
	w2 = find_log_event((uint32_t)(w1 + 1), MOCK_EV_CR_WRITE, 0U, CR_MIPS_ADDR_REMAP_RANGE_CONFIG, false, 0ULL);
	assert(w2 > w1);
	fence = find_log_event((uint32_t)(w2 + 1), MOCK_EV_CR_READ, 0U, CR_MIPS_ADDR_REMAP_RANGE_FENCE, false, 0ULL);
	assert(fence > w2);
	tlbwi = find_log_event((uint32_t)(fence + 1), MOCK_EV_TLBWI, 0U, 7U, false, 0ULL);
	assert(tlbwi > fence);

	assert(g_hw.tlb[7].entrylo0 == (((0xC0FF0000U >> 12) << 6) | 0x17U));
	assert(g_hw.tlb[7].entrylo1 == (((0xC0FF1000U >> 12) << 6) | 0U));

	printf("[PASS] T03: TLB Refill PTE Decoding and Even/Odd Remap Pairing\n");
}

/* =========================================================================
 * T04: GPU Hardware Init Register Write Sequence and Ordering
 * ========================================================================= */
static void test_t04_hw_init_sequence(void)
{
	int idx, prev;

	/* Run 1: slc_kb = 16 -> both TPU (bit 24) and TCU (bit 45) bypass set. */
	mock_hw_reset();
	g_hw.reg_multicore_system = 1U;
	g_hw.reg_slc_size_kb = 16U;
	g_hw.sysinit.fault_phys_addr = 0x000100004000ULL;
	g_hw.sysinit.pds_exec_base = 0x0000DA00000000ULL;
	g_hw.sysinit.usc_exec_base = 0x0000D800000000ULL;
	g_hw.sysdata.config_flags = 0U;

	assert(fw_init() == 0);

	/* XPU_BROADCAST = 1 before broadcast writes. */
	idx = find_log_event(0U, MOCK_EV_CR_WRITE, 0U, CR_XPU_BROADCAST, true, 1ULL);
	assert(idx >= 0);
	prev = idx;

	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_ENABLE, true, 1ULL);
	assert(idx > prev);
	prev = idx;

	/* BIF_FAULT_READ and global PDS/USC execution bases on broadcast bank. */
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_BIF_FAULT_READ, true, 0x000100004000ULL);
	assert(idx > prev);
	prev = idx;

	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_PDS_EXEC_BASE, true, 0x0000DA00000000ULL);
	assert(idx > prev);
	prev = idx;

	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_USC_CODE_BASE_VERTEX, true, 0x0000D800000000ULL);
	assert(idx > prev);
	prev = idx;

	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_USC_CODE_BASE_PIXEL, true, 0x0000D800000000ULL);
	assert(idx > prev);
	prev = idx;

	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_USC_CODE_BASE_COMPUTE, true, 0x0000D800000000ULL);
	assert(idx > prev);
	prev = idx;

	/* CR_SOFT_RESET (0x0100) and CR_SOFT_RESET2 (0x0108) must NOT be written during cold boot. */
	assert(find_log_event(0U, MOCK_EV_CR_WRITE, 0U, CR_SOFT_RESET, false, 0ULL) == -1);
	assert(find_log_event(0U, MOCK_EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, false, 0ULL) == -1);
	assert(find_log_event(0U, MOCK_EV_CR_WRITE, 0U, CR_SOFT_RESET2, false, 0ULL) == -1);
	assert(find_log_event(0U, MOCK_EV_CR_WRITE, 0x200000U, CR_SOFT_RESET2, false, 0ULL) == -1);

	/* SLC bypass for 16 KB: BIT_ULL(24) and BIT_ULL(45) both set via 32-bit split writes. */
	assert(find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_BYPASS, false, 0ULL) > prev);
	assert(find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_BYPASS_HI, false, 0ULL) > prev);
	assert((g_hw.reg_slc_ctrl_bypass & CR_SLC_BYPASS_REQ_TPU_EN) != 0ULL);
	assert((g_hw.reg_slc_ctrl_bypass & CR_SLC_BYPASS_REQ_TCU_EN) != 0ULL);

	/* MTS event clear and interrupt enable writes in order. */
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x3000ULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x41FCULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MTS_DM0_INTERRUPT_ENABLE, true, 0x00089200ULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MTS_DM2_INTERRUPT_ENABLE, true, 0x000000A0ULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MTS_DM3_INTERRUPT_ENABLE, true, 0x00000008ULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MTS_DM4_INTERRUPT_ENABLE, true, 0x00000004ULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MTS_INTCTX_THREAD0_DM_ASSOC, true, 0x0000FFFFULL);
	assert(idx > prev); prev = idx;
	idx = find_log_event((uint32_t)(prev + 1), MOCK_EV_CR_WRITE, 0U, CR_MTS_BGCTX_THREAD0_DM_ASSOC, true, 0x00000001ULL);
	assert(idx > prev);

	/* Run 2: slc_kb = 64 -> BIT_ULL(24) set, BIT_ULL(45) clear. */
	mock_hw_reset();
	g_hw.reg_slc_size_kb = 64U;
	g_hw.reg_slc_ctrl_bypass = CR_SLC_BYPASS_REQ_TCU_EN;
	assert(fw_init() == 0);
	assert((g_hw.reg_slc_ctrl_bypass & CR_SLC_BYPASS_REQ_TPU_EN) != 0ULL);
	assert((g_hw.reg_slc_ctrl_bypass & CR_SLC_BYPASS_REQ_TCU_EN) == 0ULL);

	/* Run 3: slc_kb = 128 -> both BIT_ULL(24) and BIT_ULL(45) clear. */
	mock_hw_reset();
	g_hw.reg_slc_size_kb = 128U;
	g_hw.reg_slc_ctrl_bypass = CR_SLC_BYPASS_REQ_TPU_EN | CR_SLC_BYPASS_REQ_TCU_EN;
	assert(fw_init() == 0);
	assert((g_hw.reg_slc_ctrl_bypass & CR_SLC_BYPASS_REQ_TPU_EN) == 0ULL);
	assert((g_hw.reg_slc_ctrl_bypass & CR_SLC_BYPASS_REQ_TCU_EN) == 0ULL);

	printf("[PASS] T04: GPU Hardware Init Register Write Sequence and Ordering\n");
}

/* =========================================================================
 * T05: Mainline v3 firmware_started, pow_state, and align_checks Handshake
 * ========================================================================= */
static void test_t05_mainline_v3_handshake(void)
{
	int bar1, bar2;

	mock_hw_reset();
	g_hw.sysinit.align_checks = 0U;
	g_hw.sysinit.firmware_started = 0U;
	g_hw.sysinit.marker_val = 1U;
	g_hw.reg_timer = 0x12345678U;

	assert(fw_init() == 0);

	assert(g_hw.sysdata.hwr_state_flags == ROGUE_FWIF_HWR_HARDWARE_OK);
	assert(g_hw.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);
	assert(g_hw.sysinit.firmware_started_timestamp == 0x12345678U);
	assert(g_hw.sysinit.marker_val == 1U);
	assert(g_hw.sysinit.firmware_started == 1U);

	/* Verify barrier read of 0xCF800020 before (pow_state==3, fw_started==0) and after (fw_started==1). */
	bar1 = find_log_event(0U, MOCK_EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
	assert(bar1 >= 0);
	assert(g_hw.log[bar1].snap_pow_state == ROGUE_FWIF_POW_IDLE);
	assert(g_hw.log[bar1].snap_fw_started == 0U);

	bar2 = find_log_event((uint32_t)(bar1 + 1), MOCK_EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
	assert(bar2 > bar1);
	assert(g_hw.log[bar2].snap_fw_started == 1U);

	/* Negative check: non-zero align_checks must fail and leave firmware_started == 0. */
	mock_hw_reset();
	g_hw.sysinit.align_checks = 0xDEADBEEFU;
	g_hw.sysinit.firmware_started = 0U;
	assert(fw_init() != 0);
	assert(g_hw.sysinit.firmware_started == 0U);

	printf("[PASS] T05: Mainline v3 firmware_started, pow_state, and align_checks Handshake\n");
}

/* =========================================================================
 * T06: Host IRQ Signaling and MTS Completion Acks
 * ========================================================================= */
static void test_t06_host_irq_and_mts_acks(void)
{
	int s_wr, s_rd, cr_rd, irq_wr;
	int ack_wr, ack_rd;

	mock_hw_reset();
	fw_signal_host_irq();

	s_wr = find_log_event(0U, MOCK_EV_SCRATCH_WRITE, 0U, FW_BOOT_BARRIER_OFF, true, 1ULL);
	assert(s_wr >= 0);
	s_rd = find_log_event((uint32_t)(s_wr + 1), MOCK_EV_SCRATCH_READ, 0U, FW_BOOT_BARRIER_OFF, true, 1ULL);
	assert(s_rd > s_wr);
	cr_rd = find_log_event((uint32_t)(s_rd + 1), MOCK_EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
	assert(cr_rd > s_rd);
	irq_wr = find_log_event((uint32_t)(cr_rd + 1), MOCK_EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL);
	assert(irq_wr > cr_rd);

	/* BGCTX completion ack: write 0 to 0x0B08 then read back 0x0B08. */
	mock_hw_reset();
	fw_mts_bgctx_ack();
	ack_wr = find_log_event(0U, MOCK_EV_CR_WRITE, 0U, CR_MTS_CTX_ACK, true, 0ULL);
	assert(ack_wr >= 0);
	ack_rd = find_log_event((uint32_t)(ack_wr + 1), MOCK_EV_CR_READ, 0U, CR_MTS_CTX_ACK, false, 0ULL);
	assert(ack_rd > ack_wr);

	/* INTCTX completion ack: write 2 to 0x0B08 then read back 0x0B08. */
	mock_hw_reset();
	fw_mts_intctx_ack();
	ack_wr = find_log_event(0U, MOCK_EV_CR_WRITE, 0U, CR_MTS_CTX_ACK, true, 2ULL);
	assert(ack_wr >= 0);
	ack_rd = find_log_event((uint32_t)(ack_wr + 1), MOCK_EV_CR_READ, 0U, CR_MTS_CTX_ACK, false, 0ULL);
	assert(ack_rd > ack_wr);

	printf("[PASS] T06: Host IRQ Signaling and MTS Completion Acks\n");
}

int main(void)
{
	test_t01_wired_tlb_4_pages();
	test_t02_wired_tlb_2_pages();
	test_t03_tlb_refill();
	test_t04_hw_init_sequence();
	test_t05_mainline_v3_handshake();
	test_t06_host_irq_and_mts_acks();
	printf("All 6 Milestone M1 tests passed.\n");
	return 0;
}
