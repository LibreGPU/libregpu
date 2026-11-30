/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M4 (T01-T04).
 * Implements specs/unit_tests/04_power_and_hwr_tests.md.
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
#define ADDR_POWER_SYNC 0xC0088000U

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
	uint32_t slc_status0;
	uint32_t slc_polls_left;
	uint32_t slc_clear_after;
	bool     slc_stuck;

	uint32_t slc_idle;
	uint32_t slc_idle_polls_left;
	uint32_t slc_idle_ready_after;

	uint32_t bif_inval;
	uint32_t bif_polls_left;
	uint32_t bif_clear_after;

	uint64_t reg_soft_reset;

	struct fw_osinit   osinit;
	struct fw_sysinit  sysinit;
	struct fw_osdata   osdata;
	struct fw_sysdata  sysdata;
	struct fw_ccb_ctl  kccb_ctrl;
	struct fw_kccb_cmd kccb[KCCB_SLOTS];
	uint32_t rtn_slots[KCCB_SLOTS];
	uint32_t power_sync;
	uint32_t scratch[1024];

	struct ev_entry log[LOG_CAP];
	uint32_t log_len;
} g;

static void reset_hw(void)
{
	memset(&g, 0, sizeof(g));
	fw_pow_reset_state();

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
}

static void log_push(enum ev_kind kind, uint32_t bank, uint32_t reg, uint32_t width, uint64_t val)
{
	/* Deduplicate consecutive identical read polls so timeout tests do not exhaust log. */
	if (kind == EV_CR_READ && g.log_len > 0U) {
		const struct ev_entry *prev = &g.log[g.log_len - 1U];
		if (prev->kind == kind && prev->bank == bank && prev->reg == reg &&
		    prev->width == width && prev->val == val) {
			return;
		}
	}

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
	} else if (reg_off == CR_SLC_IDLE) {
		if (g.slc_idle != CR_SLC_IDLE_MASKFULL) {
			if (g.slc_idle_polls_left > 0U)
				g.slc_idle_polls_left--;
			if (g.slc_idle_polls_left == 0U)
				g.slc_idle = CR_SLC_IDLE_MASKFULL;
		}
		val = g.slc_idle;
	} else if (reg_off == CR_BIF_CTRL_INVAL) {
		if (g.bif_inval != 0U) {
			if (g.bif_polls_left > 0U)
				g.bif_polls_left--;
			if (g.bif_polls_left == 0U)
				g.bif_inval = 0U;
		}
		val = g.bif_inval;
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
	uint64_t val = (reg_off == CR_SOFT_RESET) ? g.reg_soft_reset : 0ULL;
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
	if (reg_off == CR_SLC_CTRL_FLUSH_INVAL) {
		g.slc_status0 = CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN;
		g.slc_polls_left = g.slc_clear_after;
		g.slc_idle = 0U;
		g.slc_idle_polls_left = g.slc_idle_ready_after;
	} else if (reg_off == CR_BIF_CTRL_INVAL) {
		g.bif_inval = val;
		g.bif_polls_left = g.bif_clear_after;
	}

	log_push(EV_CR_WRITE, 0x200000U, reg_off, 32U, val);
}

uint64_t fw_cr_bcast_read64(uint32_t reg_off)
{
	uint64_t val = (reg_off == CR_SOFT_RESET) ? g.reg_soft_reset : 0ULL;
	log_push(EV_CR_READ, 0x200000U, reg_off, 64U, val);
	return val;
}

void fw_cr_bcast_write64(uint32_t reg_off, uint64_t val)
{
	if (reg_off == CR_SOFT_RESET)
		g.reg_soft_reset = val;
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
	default:
		assert(0 && "Unexpected fw_addr in M4 test resolver");
		return NULL;
	}
}

uint32_t fw_cp0_read_wired(void) { return 0U; }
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

static uint32_t enqueue_pow(uint32_t pow_type, uint32_t sub_val)
{
	uint32_t slot = g.kccb_ctrl.write_offset;
	struct fw_kccb_cmd cmd;

	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_POW;
	cmd.cmd_data.pow_data.pow_type = pow_type;
	cmd.cmd_data.pow_data.power_req_data.pow_request_type = sub_val;

	g.kccb[slot] = cmd;
	g.rtn_slots[slot] = ROGUE_FWIF_KCCB_RTN_SLOT_NO_RESPONSE;
	g.kccb_ctrl.write_offset = (slot + 1U) & g.kccb_ctrl.wrap_mask;
	return slot;
}

/* =========================================================================
 * T01: POW_OFF_REQ Hardware Flush, Idle Poll, and Quiesce Sequence
 * ========================================================================= */
static void test_t01_pow_off_quiesce(void)
{
	uint32_t slot;
	int p, next;

	reset_hw();
	g.slc_clear_after = 2U;
	g.slc_idle_ready_after = 2U;
	g.power_sync = 0U;

	slot = enqueue_pow(ROGUE_FWIF_POW_OFF_REQ, 1U);
	fw_bg_dispatch();

	/* 1. SLC_CTRL_FLUSH_INVAL = 0x1 -> 2. poll SLC_STATUS0 == 0 -> 3. poll SLC_IDLE == 0xFF. */
	p = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 1ULL);
	assert(p >= 0);
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_SLC_STATUS0, true, 0ULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_SLC_IDLE, true, 0xFFULL);
	assert(next > p); p = next;

	/* 4. MTS DM0/DM2/DM3/DM4 interrupt enables = 0. */
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0U, CR_MTS_DM0_INTERRUPT_ENABLE, true, 0ULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0U, CR_MTS_DM2_INTERRUPT_ENABLE, true, 0ULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0U, CR_MTS_DM3_INTERRUPT_ENABLE, true, 0ULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0U, CR_MTS_DM4_INTERRUPT_ENABLE, true, 0ULL);
	assert(next > p); p = next;

	/* 5. EVENT_CLEAR = 0x41FC -> barrier 0x0020 -> host IRQ 0x08A8 = 1. */
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x41FCULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL);
	assert(next > p);

	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_OFF);
	assert(g.power_sync == 1U);
	assert(g.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(!fw_pow_can_schedule());

	printf("[PASS] T01: POW_OFF_REQ Hardware Flush, Idle Poll, and Quiesce Sequence\n");
}

/* =========================================================================
 * T02: POW_FORCED_IDLE_REQ Deferred While DM Active, Completes on DM Idle
 * ========================================================================= */
static void test_t02_deferred_forced_idle(void)
{
	uint32_t slot;

	reset_hw();
	fw_pow_dm_start(PVR_FWIF_DM_CDM);
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_ON);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_DM_RUNNING_OK) != 0U);

	/* Action 1: FORCE_IDLE while CDM is active -> deferred. */
	g.power_sync = 0U;
	slot = enqueue_pow(ROGUE_FWIF_POW_FORCED_IDLE_REQ, ROGUE_FWIF_POWER_FORCE_IDLE);
	fw_bg_dispatch();

	assert(g.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(!fw_pow_can_schedule());
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_ON);
	assert(g.power_sync == 0U);

	/* Action 2: CDM completes -> transitions to FORCED_IDLE, signals power_sync + IRQ. */
	g.log_len = 0U;
	fw_pow_dm_done(PVR_FWIF_DM_CDM);

	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_FORCED_IDLE);
	assert(g.power_sync == 1U);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_DM_RUNNING_OK) == 0U);
	assert(find_ev(0U, EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL) >= 0);

	/* Action 3: CANCEL_FORCED_IDLE -> back to IDLE and schedulable. */
	g.power_sync = 0U;
	slot = enqueue_pow(ROGUE_FWIF_POW_FORCED_IDLE_REQ, ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE);
	fw_bg_dispatch();

	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);
	assert(fw_pow_can_schedule());
	assert(g.power_sync == 1U);
	assert(g.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	printf("[PASS] T02: POW_FORCED_IDLE_REQ Deferred While DM Active\n");
}

/* =========================================================================
 * T03: fw_hwr_trigger() Lockup and MMU Fault Recovery Sequence
 * ========================================================================= */
static void test_t03_hwr_recovery_sequence(void)
{
	int p, next;

	reset_hw();
	g.slc_clear_after = 2U;
	g.bif_clear_after = 2U;
	fw_pow_dm_start(PVR_FWIF_DM_CDM);

	assert(fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_LOCKUP) == 0);

	/* 1. SLC flush/inval + poll. */
	p = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 1ULL);
	assert(p >= 0);
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_SLC_STATUS0, true, 0ULL);
	assert(next > p); p = next;

	/* 2. BIF inval 0x0F + poll. */
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0x200000U, CR_BIF_CTRL_INVAL, true, 0x0FULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_BIF_CTRL_INVAL, true, 0ULL);
	assert(next > p); p = next;

	/* 3. 3-step SOFT_RESET pulse, each followed by core 0 read-back fence (0xCF800100). */
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_ASSERT_VAL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_SOFT_RESET, false, 0ULL);
	assert(next > p); p = next;

	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_STAGE1_VAL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_SOFT_RESET, false, 0ULL);
	assert(next > p); p = next;

	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_STAGE2_VAL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_SOFT_RESET, false, 0ULL);
	assert(next > p); p = next;

	/* 4. EVENT_CLEAR = 0x41FC -> 5. barrier + host IRQ. */
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x41FCULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
	assert(next > p); p = next;
	next = find_ev((uint32_t)(p + 1), EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL);
	assert(next > p);

	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_HARDWARE_OK) != 0U);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_GENERAL_LOCKUP) != 0U);
	assert((g.sysdata.hwr_state_flags & (ROGUE_FWIF_HWR_RESET_IN_PROGRESS |
					     ROGUE_FWIF_HWR_DM_RUNNING_OK |
					     ROGUE_FWIF_HWR_DM_STALLING)) == 0U);
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);
	assert(fw_pow_get_dm_active_mask() == 0U);
	assert(fw_hwr_get_count() == 1U);

	/* Fault variant: FW_HWR_REASON_MMU_FAULT sets ROGUE_FWIF_HWR_FW_FAULT. */
	reset_hw();
	g.slc_clear_after = 1U;
	g.bif_clear_after = 1U;
	assert(fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_MMU_FAULT) == 0);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_FW_FAULT) != 0U);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_HARDWARE_OK) != 0U);

	printf("[PASS] T03: fw_hwr_trigger() Lockup and MMU Fault Recovery Sequence\n");
}

/* =========================================================================
 * T04: fw_hwr_trigger() Poll-Timeout Error Handling Without Infinite Hang
 * ========================================================================= */
static void test_t04_hwr_poll_timeout(void)
{
	reset_hw();
	g.slc_stuck = true;
	g.bif_clear_after = 1U;

	assert(fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_LOCKUP) == -1);

	/* 3-step SOFT_RESET pulse still executes to restore hardware. */
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_ASSERT_VAL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_STAGE1_VAL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_STAGE2_VAL) >= 0);

	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_HARDWARE_OK) == 0U);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_RESTART_REQUESTED) != 0U);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL) >= 0);

	printf("[PASS] T04: fw_hwr_trigger() Poll-Timeout Error Handling\n");
}

int main(void)
{
	test_t01_pow_off_quiesce();
	test_t02_deferred_forced_idle();
	test_t03_hwr_recovery_sequence();
	test_t04_hwr_poll_timeout();
	printf("All 4 Milestone M4 tests passed.\n");
	return 0;
}
