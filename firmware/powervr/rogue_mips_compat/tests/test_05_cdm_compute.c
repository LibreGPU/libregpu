/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M5 (T01-T04).
 * Implements specs/unit_tests/05_cdm_compute_tests.md.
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
#define CCCB_SIZE       4096U
#define CCCB_WRAP_MASK  (CCCB_SIZE - 1U)

#define ADDR_KCCB_CTL   0xC0080000U
#define ADDR_KCCB_RING  0xC0081000U
#define ADDR_RTN_SLOTS  0xC0085000U
#define ADDR_OSDATA     0xC0086000U
#define ADDR_SYSDATA    0xC0087000U
#define ADDR_POWER_SYNC 0xC0088000U
#define ADDR_MEMCTX     0xC0090000U
#define ADDR_CTX        0xC0091000U
#define ADDR_CCCB_CTL   0xC0092000U
#define ADDR_CCCB_RING  0xC0093000U
#define ADDR_FENCE_UFO  0xC0098000U
#define ADDR_DONE_UFO   0xC0098004U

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
	uint32_t reg_event_status;

	struct fw_osinit        osinit;
	struct fw_sysinit       sysinit;
	struct fw_osdata        osdata;
	struct fw_sysdata       sysdata;
	struct fw_ccb_ctl       kccb_ctrl;
	struct fw_kccb_cmd      kccb[KCCB_SLOTS];
	uint32_t                rtn_slots[KCCB_SLOTS];
	uint32_t                power_sync;
	uint32_t                scratch[1024];

	struct fw_memcontext    memctx;
	struct fw_computecontext compute_ctx;
	struct fw_cccb_ctl      cccb_ctrl;
	uint8_t                 cccb_buf[CCCB_SIZE] __attribute__((aligned(8)));
	uint32_t                fence_ufo;
	uint32_t                done_ufo;

	struct ev_entry         log[LOG_CAP];
	uint32_t                log_len;
} g;

static void reset_hw(void)
{
	memset(&g, 0, sizeof(g));
	fw_bif_reset_state();
	fw_pow_reset_state();
	fw_cdm_reset_state();

	g.osinit.kernel_ccbctl_fw_addr = ADDR_KCCB_CTL;
	g.osinit.kernel_ccb_fw_addr = ADDR_KCCB_RING;
	g.osinit.kernel_ccb_rtn_slots_fw_addr = ADDR_RTN_SLOTS;
	g.osinit.fw_os_data_fw_addr = ADDR_OSDATA;
	g.osdata.power_sync_fw_addr = ADDR_POWER_SYNC;

	g.sysinit.fw_sys_data_fw_addr = ADDR_SYSDATA;
	g.sysdata.pow_state = ROGUE_FWIF_POW_IDLE;
	g.sysdata.hwr_state_flags = ROGUE_FWIF_HWR_HARDWARE_OK;

	g.kccb_ctrl.wrap_mask = KCCB_WRAP_MASK;
	g.kccb_ctrl.cmd_size = (uint32_t)sizeof(struct fw_kccb_cmd);

	g.memctx.pc_dev_paddr = 0x000180000000ULL;
	g.memctx.page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET;

	g.compute_ctx.cdm_context.ccbctl_fw_addr = ADDR_CCCB_CTL;
	g.compute_ctx.cdm_context.ccb_fw_addr = ADDR_CCCB_RING;
	g.compute_ctx.cdm_context.dm = PVR_FWIF_DM_CDM;
	g.compute_ctx.cdm_context.fw_mem_context_fw_addr = ADDR_MEMCTX;
	g.compute_ctx.ctxswitch_regs.cdmreg_cdm_context_pds0 = 0x112233445566ULL;
	g.compute_ctx.ctxswitch_regs.cdmreg_cdm_context_pds1 = 0xAAAA1111ULL;
	g.compute_ctx.ctxswitch_regs.cdmreg_cdm_terminate_pds = 0x223344556677ULL;
	g.compute_ctx.ctxswitch_regs.cdmreg_cdm_terminate_pds1 = 0xBBBB2222ULL;
	g.compute_ctx.ctxswitch_regs.cdmreg_cdm_resume_pds0 = 0x334455667788ULL;

	g.cccb_ctrl.wrap_mask = CCCB_WRAP_MASK;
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
	uint32_t val = (reg_off == CR_EVENT_STATUS) ? g.reg_event_status : 0U;
	log_push(EV_CR_READ, 0U, reg_off, 32U, val);
	return val;
}

void fw_cr_write32(uint32_t reg_off, uint32_t val)
{
	log_push(EV_CR_WRITE, 0U, reg_off, 32U, val);
}

uint64_t fw_cr_read64(uint32_t reg_off)
{
	uint64_t val = (reg_off == CR_BIF_CAT_BASE_INDEX) ? g.cat_base_index : 0ULL;
	log_push(EV_CR_READ, 0U, reg_off, 64U, val);
	return val;
}

void fw_cr_write64(uint32_t reg_off, uint64_t val)
{
	log_push(EV_CR_WRITE, 0U, reg_off, 64U, val);
}

uint32_t fw_cr_bcast_read32(uint32_t reg_off)
{
	log_push(EV_CR_READ, 0x200000U, reg_off, 32U, 0U);
	return 0U;
}

void fw_cr_bcast_write32(uint32_t reg_off, uint32_t val)
{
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
	case ADDR_KCCB_CTL:   return &g.kccb_ctrl;
	case ADDR_KCCB_RING:  return g.kccb;
	case ADDR_RTN_SLOTS:  return g.rtn_slots;
	case ADDR_OSDATA:     return &g.osdata;
	case ADDR_SYSDATA:    return &g.sysdata;
	case ADDR_POWER_SYNC: return &g.power_sync;
	case ADDR_MEMCTX:     return &g.memctx;
	case ADDR_CTX:        return &g.compute_ctx.cdm_context;
	case ADDR_CCCB_CTL:   return &g.cccb_ctrl;
	case ADDR_CCCB_RING:  return g.cccb_buf;
	case ADDR_FENCE_UFO:  return &g.fence_ufo;
	case ADDR_DONE_UFO:   return &g.done_ufo;
	default:
		assert(0 && "Unexpected fw_addr in M5 test resolver");
		return NULL;
	}
}

uint32_t fw_cp0_read_status(void) { return 0U; }
void fw_cp0_write_status(uint32_t val) { (void)val; }
uint32_t fw_cp0_read_wired(void) { return 5U; }
void fw_cp0_write_wired(uint32_t val) { (void)val; }
uint32_t fw_cp0_read_random(void) { return 0U; }
void fw_cp0_write_index(uint32_t val) { (void)val; }
void fw_cp0_write_pagemask(uint32_t val) { (void)val; }
uint32_t fw_cp0_read_entryhi(void) { return 0U; }
void fw_cp0_write_entryhi(uint32_t val) { (void)val; }
void fw_cp0_write_entrylo0(uint32_t val) { (void)val; }
void fw_cp0_write_entrylo1(uint32_t val) { (void)val; }
void fw_tlbwi(void) {}
void fw_ehb(void) {}
void fw_sync(void) {}
void fw_ei(void) {}
void fw_wait(void) {}
void fw_dcache_flush_range(uint32_t addr, uint32_t size) { (void)addr; (void)size; }
void fw_dcache_flush_all(void) {}

static uint32_t append_cccb_cmd(uint32_t off, uint32_t cmd_type, const void *payload, uint32_t payload_sz)
{
	struct fw_ccb_cmd_header hdr;

	memset(&hdr, 0, sizeof(hdr));
	hdr.cmd_type = cmd_type;
	hdr.cmd_size = payload_sz;
	memcpy(&g.cccb_buf[off], &hdr, sizeof(hdr));
	if (payload != NULL && payload_sz > 0U)
		memcpy(&g.cccb_buf[off + sizeof(hdr)], payload, payload_sz);
	return (off + (uint32_t)sizeof(hdr) + payload_sz) & CCCB_WRAP_MASK;
}

static uint32_t enqueue_kccb(const struct fw_kccb_cmd *cmd)
{
	uint32_t slot = g.kccb_ctrl.write_offset;
	g.kccb[slot] = *cmd;
	g.rtn_slots[slot] = ROGUE_FWIF_KCCB_RTN_SLOT_NO_RESPONSE;
	g.kccb_ctrl.write_offset = (slot + 1U) & g.kccb_ctrl.wrap_mask;
	return slot;
}

/* Helper to set up and submit the T02 CDM job. */
static void setup_and_kick_cdm_job(void)
{
	struct fw_cmd_compute comp;
	struct fw_ufo done_ufo = { .addr = ADDR_DONE_UFO, .value = 7U };
	struct fw_kccb_cmd kcmd;
	uint32_t off = 0U;

	reset_hw();
	memset(&comp, 0, sizeof(comp));
	comp.regs.cdm_ctrl_stream_base = 0x0000001000200000ULL;
	comp.regs.tpu_border_colour_table = 0x0000001000300000ULL;
	comp.regs.cdm_context_state_base_addr = 0x0000001000400000ULL;
	comp.regs.cdm_resume_pds1 = 0x1234U;
	comp.regs.tpu_tag_cdm_ctrl = 0x5678U;

	off = append_cccb_cmd(off, ROGUE_FWIF_CCB_CMD_TYPE_CDM, &comp, (uint32_t)sizeof(comp));
	off = append_cccb_cmd(off, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &done_ufo, (uint32_t)sizeof(done_ufo));

	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_KICK;
	kcmd.cmd_data.cmd_kick_data.context_fw_addr = ADDR_CTX;
	kcmd.cmd_data.cmd_kick_data.client_woff_update = off;
	enqueue_kccb(&kcmd);

	fw_bg_dispatch();
}

/* =========================================================================
 * T01: CCCB Padding Wrap and Sync Fence Stall/Proceed
 * ========================================================================= */
static void test_t01_padding_wrap_and_fence(void)
{
	struct fw_ufo fence = { .addr = ADDR_FENCE_UFO, .value = 5U };
	uint32_t off;

	reset_hw();
	g.cccb_ctrl.read_offset = 4048U;
	/* PADDING: 40 + 8 = 48 bytes -> wraps 4048 + 48 = 4096 -> 0. */
	off = append_cccb_cmd(4048U, ROGUE_FWIF_CCB_CMD_TYPE_PADDING, NULL, 8U);
	assert(off == 0U);
	/* FENCE_PR at 0: 40 + 8 = 48 bytes -> next = 48. */
	off = append_cccb_cmd(0U, ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR, &fence, (uint32_t)sizeof(fence));
	assert(off == 48U);
	g.cccb_ctrl.write_offset = 48U;

	/* Action 1: unmet fence (4 < 5) -> stalls at 0 after consuming PADDING. */
	g.fence_ufo = 4U;
	assert(fw_cccb_process(&g.compute_ctx.cdm_context, ADDR_CTX) == FW_CCCB_STALLED);
	assert(g.cccb_ctrl.read_offset == 0U);
	assert(g.compute_ctx.cdm_context.last_failed_ufo.value == 5U);

	/* Action 2: met fence (5 >= 5) -> advances dep_offset and read_offset to 48. */
	g.fence_ufo = 5U;
	assert(fw_cccb_process(&g.compute_ctx.cdm_context, ADDR_CTX) == FW_CCCB_IDLE);
	assert(g.cccb_ctrl.dep_offset == 48U);
	assert(g.cccb_ctrl.read_offset == 48U);

	printf("[PASS] T01: CCCB Padding Wrap and Sync Fence Stall/Proceed\n");
}

/* =========================================================================
 * T02: Full CDM Compute Kick (BIF + CDM CRs + 0x0478 Start)
 * ========================================================================= */
static void test_t02_cdm_compute_kick(void)
{
	int s_base, t_bct, cs_base, t_tag, c_pds0, c_pds1, term0, term1, l_pds0, l_pds1, start_ev;

	setup_and_kick_cdm_job();

	assert(g.cat_base[1] == 0x000180000000ULL);
	assert(((g.cat_base_index >> 16) & 0x7ULL) == 1ULL);

	s_base  = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_CTRL_STREAM_BASE, true, 0x1000200000ULL);
	t_bct   = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_TPU_BORDER_COLOUR_TABLE_CDM, true, 0x1000300000ULL);
	cs_base = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_CONTEXT_STATE_BASE, true, 0x1000400000ULL);
	t_tag   = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_TPU_TAG_CDM_CTRL, true, 0x5678ULL);
	c_pds0  = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_CONTEXT_PDS0, true, 0x112233445566ULL);
	c_pds1  = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_CONTEXT_PDS1, true, 0xAAAA1111ULL);
	term0   = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_TERMINATE_PDS, true, 0x223344556677ULL);
	term1   = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_TERMINATE_PDS1, true, 0xBBBB2222ULL);
	l_pds0  = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_CONTEXT_LOAD_PDS0, true, 0x334455667788ULL);
	l_pds1  = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_CONTEXT_LOAD_PDS1, true, 0x1234ULL);
	start_ev = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_START, true, 1ULL);

	assert(s_base >= 0 && t_bct >= 0 && cs_base >= 0 && t_tag >= 0 &&
	       c_pds0 >= 0 && c_pds1 >= 0 && term0 >= 0 && term1 >= 0 &&
	       l_pds0 >= 0 && l_pds1 >= 0);
	assert(start_ev > s_base && start_ev > t_bct && start_ev > cs_base && start_ev > t_tag &&
	       start_ev > c_pds0 && start_ev > c_pds1 && start_ev > term0 && start_ev > term1 &&
	       start_ev > l_pds0 && start_ev > l_pds1);

	/* 0x0490 (CDM_RESUME) must NOT be written for a fresh kick. */
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_CDM_RESUME, false, 0ULL) == -1);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_RESUME, false, 0ULL) == -1);

	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_ON);
	assert((fw_pow_get_dm_active_mask() & (1U << PVR_FWIF_DM_CDM)) != 0U);
	assert(g.done_ufo == 0U);

	printf("[PASS] T02: Full CDM Compute Kick (BIF + CDM CRs + 0x0478 Start)\n");
}

/* =========================================================================
 * T03: CDM Completion IRQ (COMPUTE_FINISHED)
 * ========================================================================= */
static void test_t03_cdm_completion_irq(void)
{
	setup_and_kick_cdm_job();

	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_CDM_MASK;
	fw_irq_dispatch();

	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x00000004ULL) >= 0);
	assert(g.done_ufo == 7U);
	assert(g.cccb_ctrl.read_offset == g.cccb_ctrl.write_offset);
	assert(fw_pow_get_dm_active_mask() == 0U);
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);
	assert(find_ev(0U, EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_MTS_SCHEDULE, true, PVR_FWIF_DM_GP) >= 0);

	printf("[PASS] T03: CDM Completion IRQ (COMPUTE_FINISHED)\n");
}

/* =========================================================================
 * T04: Context Cleanup Busy vs. Executed
 * ========================================================================= */
static void test_t04_context_cleanup(void)
{
	struct fw_kccb_cmd kcmd;
	uint32_t slot;

	setup_and_kick_cdm_job();

	/* Case A: CDM active -> CLEANUP returns CMD_EXECUTED | CLEANUP_BUSY (0x3). */
	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_CLEANUP;
	kcmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT;
	kcmd.cmd_data.cleanup_data.resource_fw_addr = ADDR_CTX;
	slot = enqueue_kccb(&kcmd);
	fw_bg_dispatch();
	assert(g.rtn_slots[slot] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY));

	/* Case B: After COMPUTE_FINISHED IRQ -> CLEANUP returns CMD_EXECUTED (0x1) & releases PC slot. */
	g.reg_event_status = CR_EVENT_STATUS_CDM_MASK;
	fw_irq_dispatch();

	slot = enqueue_kccb(&kcmd);
	fw_bg_dispatch();
	assert(g.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g.memctx.page_cat_base_reg_set == ROGUE_FW_BIF_INVALID_PCSET);

	printf("[PASS] T04: Context Cleanup Busy vs. Executed\n");
}

int main(void)
{
	test_t01_padding_wrap_and_fence();
	test_t02_cdm_compute_kick();
	test_t03_cdm_completion_irq();
	test_t04_context_cleanup();
	printf("All 4 Milestone M5 tests passed.\n");
	return 0;
}
