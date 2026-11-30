/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M7 (T01-T05).
 * Implements specs/unit_tests/07_multi_context_scheduling_tests.md.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/fw_abi.h"
#include "../src/mmio.h"

#define LOG_CAP         1024U
#define KCCB_SLOTS      128U
#define KCCB_WRAP_MASK  (KCCB_SLOTS - 1U)
#define CCCB_SIZE       4096U
#define CCCB_WRAP_MASK  (CCCB_SIZE - 1U)

#define ADDR_KCCB_CTL       0xC0080000U
#define ADDR_KCCB_RING      0xC0081000U
#define ADDR_RTN_SLOTS      0xC0085000U
#define ADDR_OSDATA         0xC0086000U
#define ADDR_SYSDATA        0xC0087000U
#define ADDR_POWER_SYNC     0xC0088000U

#define ADDR_MEMCTX_A       0xC0090000U
#define ADDR_MEMCTX_B       0xC0090100U
#define ADDR_LOCAL_FL       0xC0091000U
#define ADDR_GLOBAL_FL      0xC0091100U
#define ADDR_HWRT_COMMON    0xC0092000U
#define ADDR_HWRT           0xC0092100U

#define ADDR_CDM_A_CTX      0xC00A0000U
#define ADDR_CDM_A_CTL      0xC00A0100U
#define ADDR_CDM_A_RING     0xC00A1000U

#define ADDR_CDM_B_CTX      0xC00A2000U
#define ADDR_CDM_B_CTL      0xC00A2100U
#define ADDR_CDM_B_RING     0xC00A3000U

#define ADDR_GEOM_CTX       0xC00A4000U
#define ADDR_GEOM_CTL       0xC00A4100U
#define ADDR_GEOM_RING      0xC00A5000U

#define ADDR_FRAG_CTX       0xC00A6000U
#define ADDR_FRAG_CTL       0xC00A6100U
#define ADDR_FRAG_RING      0xC00A7000U

#define ADDR_UFO_A          0xC00B0000U
#define ADDR_UFO_B          0xC00B0004U
#define ADDR_UFO_GEOM       0xC00B0008U
#define ADDR_UFO_FRAG       0xC00B000CU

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
	uint64_t last_cdm_stream_base;
	uint32_t reg_event_status;
	uint64_t reg_soft_reset;

	struct fw_osinit          osinit;
	struct fw_sysinit         sysinit;
	struct fw_osdata          osdata;
	struct fw_sysdata         sysdata;
	struct fw_ccb_ctl         kccb_ctrl;
	struct fw_kccb_cmd        kccb[KCCB_SLOTS];
	uint32_t                  rtn_slots[KCCB_SLOTS];
	uint32_t                  power_sync;
	uint32_t                  scratch[1024];

	struct fw_memcontext      memctx_a;
	struct fw_memcontext      memctx_b;
	struct fw_freelist        local_fl;
	struct fw_freelist        global_fl;
	struct fw_hwrtdata_common hwrt_common;
	struct fw_hwrtdata        hwrt;

	struct fw_computecontext  cdm_a_ctx;
	struct fw_cccb_ctl        cdm_a_ctl;
	uint8_t                   cdm_a_buf[CCCB_SIZE] __attribute__((aligned(8)));

	struct fw_computecontext  cdm_b_ctx;
	struct fw_cccb_ctl        cdm_b_ctl;
	uint8_t                   cdm_b_buf[CCCB_SIZE] __attribute__((aligned(8)));

	struct fw_rendercontext   render_ctx;
	struct fw_cccb_ctl        geom_ctl;
	uint8_t                   geom_buf[CCCB_SIZE] __attribute__((aligned(8)));

	struct fw_cccb_ctl        frag_ctl;
	uint8_t                   frag_buf[CCCB_SIZE] __attribute__((aligned(8)));

	uint32_t                  ufo_a;
	uint32_t                  ufo_b;
	uint32_t                  ufo_geom;
	uint32_t                  ufo_frag;

	struct ev_entry           log[LOG_CAP];
	uint32_t                  log_len;
} g;

static void reset_hw(void)
{
	memset(&g, 0, sizeof(g));
	fw_bif_reset_state();
	fw_pow_reset_state();
	fw_cdm_reset_state();
	fw_render_reset_state();
	fw_sched_init();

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

	g.memctx_a.pc_dev_paddr = 0x0001A0000000ULL;
	g.memctx_a.page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET;
	g.memctx_b.pc_dev_paddr = 0x0001B0000000ULL;
	g.memctx_b.page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET;

	g.local_fl.freelist_dev_addr = 0x0000002000000000ULL;
	g.local_fl.current_stack_top = 0x100U;
	g.global_fl.freelist_dev_addr = 0x0000002010000000ULL;
	g.global_fl.current_stack_top = 0x200U;
	g.hwrt.hwrt_data_common_fw_addr = ADDR_HWRT_COMMON;
	g.hwrt.freelists_fw_addr[0] = ADDR_LOCAL_FL;
	g.hwrt.freelists_fw_addr[1] = ADDR_GLOBAL_FL;

	g.cdm_a_ctx.cdm_context.ccbctl_fw_addr = ADDR_CDM_A_CTL;
	g.cdm_a_ctx.cdm_context.ccb_fw_addr = ADDR_CDM_A_RING;
	g.cdm_a_ctx.cdm_context.dm = PVR_FWIF_DM_CDM;
	g.cdm_a_ctx.cdm_context.fw_mem_context_fw_addr = ADDR_MEMCTX_A;
	g.cdm_a_ctl.wrap_mask = CCCB_WRAP_MASK;

	g.cdm_b_ctx.cdm_context.ccbctl_fw_addr = ADDR_CDM_B_CTL;
	g.cdm_b_ctx.cdm_context.ccb_fw_addr = ADDR_CDM_B_RING;
	g.cdm_b_ctx.cdm_context.dm = PVR_FWIF_DM_CDM;
	g.cdm_b_ctx.cdm_context.fw_mem_context_fw_addr = ADDR_MEMCTX_B;
	g.cdm_b_ctl.wrap_mask = CCCB_WRAP_MASK;

	g.render_ctx.geom_context.ccbctl_fw_addr = ADDR_GEOM_CTL;
	g.render_ctx.geom_context.ccb_fw_addr = ADDR_GEOM_RING;
	g.render_ctx.geom_context.dm = PVR_FWIF_DM_GEOM;
	g.render_ctx.geom_context.fw_mem_context_fw_addr = ADDR_MEMCTX_A;
	g.geom_ctl.wrap_mask = CCCB_WRAP_MASK;

	g.render_ctx.frag_context.ccbctl_fw_addr = ADDR_FRAG_CTL;
	g.render_ctx.frag_context.ccb_fw_addr = ADDR_FRAG_RING;
	g.render_ctx.frag_context.dm = PVR_FWIF_DM_FRAG;
	g.render_ctx.frag_context.fw_mem_context_fw_addr = ADDR_MEMCTX_A;
	g.frag_ctl.wrap_mask = CCCB_WRAP_MASK;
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
	if (reg_off == CR_EVENT_STATUS)
		val = g.reg_event_status;
	else if (reg_off == CR_SLC_IDLE)
		val = CR_SLC_IDLE_MASKFULL;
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
	else if (reg_off == CR_SOFT_RESET)
		val = g.reg_soft_reset;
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
	else if (reg_off == CR_CDM_CTRL_STREAM_BASE)
		g.last_cdm_stream_base = val;
	else if (reg_off == CR_SOFT_RESET)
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
	case ADDR_MEMCTX_A:   return &g.memctx_a;
	case ADDR_MEMCTX_B:   return &g.memctx_b;
	case ADDR_LOCAL_FL:   return &g.local_fl;
	case ADDR_GLOBAL_FL:  return &g.global_fl;
	case ADDR_HWRT_COMMON:return &g.hwrt_common;
	case ADDR_HWRT:       return &g.hwrt;
	case ADDR_CDM_A_CTX:  return &g.cdm_a_ctx.cdm_context;
	case ADDR_CDM_A_CTL:  return &g.cdm_a_ctl;
	case ADDR_CDM_A_RING: return g.cdm_a_buf;
	case ADDR_CDM_B_CTX:  return &g.cdm_b_ctx.cdm_context;
	case ADDR_CDM_B_CTL:  return &g.cdm_b_ctl;
	case ADDR_CDM_B_RING: return g.cdm_b_buf;
	case ADDR_GEOM_CTX:   return &g.render_ctx.geom_context;
	case ADDR_GEOM_CTL:   return &g.geom_ctl;
	case ADDR_GEOM_RING:  return g.geom_buf;
	case ADDR_FRAG_CTX:   return &g.render_ctx.frag_context;
	case ADDR_FRAG_CTL:   return &g.frag_ctl;
	case ADDR_FRAG_RING:  return g.frag_buf;
	case ADDR_UFO_A:      return &g.ufo_a;
	case ADDR_UFO_B:      return &g.ufo_b;
	case ADDR_UFO_GEOM:   return &g.ufo_geom;
	case ADDR_UFO_FRAG:   return &g.ufo_frag;
	default:
		assert(0 && "Unexpected fw_addr in M7 test resolver");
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

static uint32_t append_cccb(uint8_t *buf, uint32_t off, uint32_t cmd_type,
			    const void *payload, uint32_t payload_sz)
{
	struct fw_ccb_cmd_header hdr;

	memset(&hdr, 0, sizeof(hdr));
	hdr.cmd_type = cmd_type;
	hdr.cmd_size = payload_sz;
	memcpy(&buf[off], &hdr, sizeof(hdr));
	if (payload != NULL && payload_sz > 0U)
		memcpy(&buf[off + sizeof(hdr)], payload, payload_sz);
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

static void enqueue_kick(uint32_t ctx_addr, uint32_t woff)
{
	struct fw_kccb_cmd kcmd;
	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_KICK;
	kcmd.cmd_data.cmd_kick_data.context_fw_addr = ctx_addr;
	kcmd.cmd_data.cmd_kick_data.client_woff_update = woff;
	enqueue_kccb(&kcmd);
}

static void setup_two_cdm_jobs(uint32_t *woff_a_out, uint32_t *woff_b_out)
{
	struct fw_cmd_compute comp_a, comp_b;
	struct fw_ufo ufo_a = { .addr = ADDR_UFO_A, .value = 1U };
	struct fw_ufo ufo_b = { .addr = ADDR_UFO_B, .value = 2U };
	uint32_t oa = 0U, ob = 0U;

	reset_hw();
	memset(&comp_a, 0, sizeof(comp_a));
	comp_a.regs.cdm_ctrl_stream_base = 0x100000ULL;
	oa = append_cccb(g.cdm_a_buf, oa, ROGUE_FWIF_CCB_CMD_TYPE_CDM, &comp_a, (uint32_t)sizeof(comp_a));
	oa = append_cccb(g.cdm_a_buf, oa, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &ufo_a, (uint32_t)sizeof(ufo_a));

	memset(&comp_b, 0, sizeof(comp_b));
	comp_b.regs.cdm_ctrl_stream_base = 0x200000ULL;
	ob = append_cccb(g.cdm_b_buf, ob, ROGUE_FWIF_CCB_CMD_TYPE_CDM, &comp_b, (uint32_t)sizeof(comp_b));
	ob = append_cccb(g.cdm_b_buf, ob, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &ufo_b, (uint32_t)sizeof(ufo_b));

	if (woff_a_out != NULL) *woff_a_out = oa;
	if (woff_b_out != NULL) *woff_b_out = ob;
}

/* =========================================================================
 * T01: Back-to-Back Multi-Context CDM Queueing and Round-Robin Launch
 * ========================================================================= */
static void test_t01_multi_ctx_cdm_queueing(void)
{
	uint32_t woff_a, woff_b;

	setup_two_cdm_jobs(&woff_a, &woff_b);
	enqueue_kick(ADDR_CDM_A_CTX, woff_a);
	enqueue_kick(ADDR_CDM_B_CTX, woff_b);

	/* Action 1: cdm_a launches, cdm_b stays queued without overwriting 0x0480. */
	fw_bg_dispatch();
	assert(g.last_cdm_stream_base == 0x100000ULL);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_START, true, 1ULL) >= 0);
	assert(fw_sched_is_ctx_queued(ADDR_CDM_B_CTX));
	assert(fw_sched_queue_count(PVR_FWIF_DM_CDM) == 1U);

	/* Deduplication: re-kick cdm_b while queued -> count stays 1. */
	enqueue_kick(ADDR_CDM_B_CTX, woff_b);
	fw_bg_dispatch();
	assert(fw_sched_queue_count(PVR_FWIF_DM_CDM) == 1U);

	/* Action 2: COMPUTE_FINISHED -> ufo_a updated, cdm_b launches automatically. */
	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_CDM_MASK;
	fw_irq_dispatch();
	assert(g.ufo_a == 1U);
	assert(g.last_cdm_stream_base == 0x200000ULL);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_START, true, 1ULL) >= 0);
	assert((fw_pow_get_dm_active_mask() & (1U << PVR_FWIF_DM_CDM)) != 0U);

	/* Action 3: second COMPUTE_FINISHED -> ufo_b updated, idle. */
	g.reg_event_status = CR_EVENT_STATUS_CDM_MASK;
	fw_irq_dispatch();
	assert(g.ufo_b == 2U);
	assert(fw_pow_get_dm_active_mask() == 0U);
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);

	printf("[PASS] T01: Back-to-Back Multi-Context CDM Queueing and Round-Robin Launch\n");
}

/* =========================================================================
 * T02: Cross-DM Fence Wakeup (GEOM -> FRAG)
 * ========================================================================= */
static void test_t02_cross_dm_fence_wakeup(void)
{
	struct fw_cmd_geom gcmd;
	struct fw_cmd_frag fcmd;
	struct fw_ufo f_fence = { .addr = ADDR_UFO_GEOM, .value = 5U };
	struct fw_ufo g_upd = { .addr = ADDR_UFO_GEOM, .value = 5U };
	struct fw_ufo f_upd = { .addr = ADDR_UFO_FRAG, .value = 5U };
	uint32_t og = 0U, of = 0U;

	reset_hw();
	memset(&gcmd, 0, sizeof(gcmd));
	gcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	memset(&fcmd, 0, sizeof(fcmd));
	fcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;

	of = append_cccb(g.frag_buf, of, ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR, &f_fence, (uint32_t)sizeof(f_fence));
	of = append_cccb(g.frag_buf, of, ROGUE_FWIF_CCB_CMD_TYPE_FRAG, &fcmd, (uint32_t)sizeof(fcmd));
	of = append_cccb(g.frag_buf, of, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &f_upd, (uint32_t)sizeof(f_upd));

	og = append_cccb(g.geom_buf, og, ROGUE_FWIF_CCB_CMD_TYPE_GEOM, &gcmd, (uint32_t)sizeof(gcmd));
	og = append_cccb(g.geom_buf, og, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &g_upd, (uint32_t)sizeof(g_upd));

	/* Kick FRAG first (stalls), then GEOM (launches). */
	enqueue_kick(ADDR_FRAG_CTX, of);
	enqueue_kick(ADDR_GEOM_CTX, og);

	fw_bg_dispatch();
	assert(fw_sched_is_ctx_queued(ADDR_FRAG_CTX));
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, false, 0ULL) == -1);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_VDM_START, true, 1ULL) >= 0);

	/* Action 2: TA_FINISHED -> ufo_geom == 5 -> wakes FRAG automatically. */
	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_TA_FINISHED;
	fw_irq_dispatch();
	assert(g.ufo_geom == 5U);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, true, 1ULL) >= 0);

	/* Action 3: PIXELBE_END_RENDER | PM_3D_MEM_FREE -> ufo_frag == 5, idle. */
	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END | CR_EVENT_STATUS_PM_3D_MEM_FREE;
	fw_irq_dispatch();
	assert(g.ufo_frag == 5U);
	assert(fw_pow_get_dm_active_mask() == 0U);

	printf("[PASS] T02: Cross-DM Fence Wakeup (GEOM -> FRAG)\n");
}

/* =========================================================================
 * T03: CLEANUP Returns CLEANUP_BUSY for Queued Context
 * ========================================================================= */
static void test_t03_cleanup_busy_when_queued(void)
{
	uint32_t woff_a, woff_b, slot;
	struct fw_kccb_cmd kcmd;

	setup_two_cdm_jobs(&woff_a, &woff_b);
	enqueue_kick(ADDR_CDM_A_CTX, woff_a);
	enqueue_kick(ADDR_CDM_B_CTX, woff_b);
	fw_bg_dispatch();

	/* cdm_b is queued (not active) -> CLEANUP must return CLEANUP_BUSY (0x3). */
	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_CLEANUP;
	kcmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT;
	kcmd.cmd_data.cleanup_data.resource_fw_addr = ADDR_CDM_B_CTX;
	slot = enqueue_kccb(&kcmd);
	fw_bg_dispatch();
	assert(g.rtn_slots[slot] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY));

	/* Complete both jobs -> CLEANUP succeeds (0x1). */
	g.reg_event_status = CR_EVENT_STATUS_CDM_MASK;
	fw_irq_dispatch();
	fw_irq_dispatch();

	slot = enqueue_kccb(&kcmd);
	fw_bg_dispatch();
	assert(g.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	printf("[PASS] T03: CLEANUP Returns CLEANUP_BUSY for Queued Context\n");
}

/* =========================================================================
 * T04: Concurrent GEOM + FRAG + CDM with Deferred POW_FORCED_IDLE
 * ========================================================================= */
static void test_t04_concurrent_dms_and_forced_idle(void)
{
	struct fw_cmd_geom gcmd;
	struct fw_cmd_transfer tcmd;
	struct fw_cmd_compute ccmd;
	struct fw_kccb_cmd pcmd;
	uint32_t og = 0U, of = 0U, oc = 0U;

	reset_hw();
	memset(&gcmd, 0, sizeof(gcmd));
	gcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	memset(&tcmd, 0, sizeof(tcmd));
	memset(&ccmd, 0, sizeof(ccmd));
	ccmd.regs.cdm_ctrl_stream_base = 0x300000ULL;

	og = append_cccb(g.geom_buf, og, ROGUE_FWIF_CCB_CMD_TYPE_GEOM, &gcmd, (uint32_t)sizeof(gcmd));
	of = append_cccb(g.frag_buf, of, ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D, &tcmd, (uint32_t)sizeof(tcmd));
	oc = append_cccb(g.cdm_a_buf, oc, ROGUE_FWIF_CCB_CMD_TYPE_CDM, &ccmd, (uint32_t)sizeof(ccmd));

	enqueue_kick(ADDR_GEOM_CTX, og);
	enqueue_kick(ADDR_FRAG_CTX, of);
	enqueue_kick(ADDR_CDM_A_CTX, oc);

	/* Action 1: All three DMs active simultaneously. */
	fw_bg_dispatch();
	assert(fw_pow_get_dm_active_mask() ==
	       ((1U << PVR_FWIF_DM_GEOM) | (1U << PVR_FWIF_DM_FRAG) | (1U << PVR_FWIF_DM_CDM)));
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_ON);

	/* Action 2: POW_FORCED_IDLE deferred while any DM active. */
	g.power_sync = 0U;
	memset(&pcmd, 0, sizeof(pcmd));
	pcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_POW;
	pcmd.cmd_data.pow_data.pow_type = ROGUE_FWIF_POW_FORCED_IDLE_REQ;
	pcmd.cmd_data.pow_data.power_req_data.pow_request_type = ROGUE_FWIF_POWER_FORCE_IDLE;
	enqueue_kccb(&pcmd);
	fw_bg_dispatch();

	assert(!fw_pow_can_schedule());
	assert(g.power_sync == 0U);

	/* Action 3: Complete GEOM -> FRAG -> CDM; power_sync fires only on last DM. */
	g.reg_event_status = CR_EVENT_STATUS_TA_FINISHED;
	fw_irq_dispatch();
	assert(g.power_sync == 0U);

	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END;
	fw_irq_dispatch();
	assert(g.power_sync == 0U);

	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_CDM_MASK;
	fw_irq_dispatch();
	assert(fw_pow_get_dm_active_mask() == 0U);
	assert(g.sysdata.pow_state == ROGUE_FWIF_POW_FORCED_IDLE);
	assert(g.power_sync == 1U);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL) >= 0);

	printf("[PASS] T04: Concurrent GEOM + FRAG + CDM with Deferred POW_FORCED_IDLE\n");
}

/* =========================================================================
 * T05: HWR Aborts Faulted Context and Resumes Queued Context
 * ========================================================================= */
static void test_t05_hwr_aborts_and_resumes_queued(void)
{
	uint32_t woff_a, woff_b;

	setup_two_cdm_jobs(&woff_a, &woff_b);
	enqueue_kick(ADDR_CDM_A_CTX, woff_a);
	enqueue_kick(ADDR_CDM_B_CTX, woff_b);
	fw_bg_dispatch();

	assert(g.cdm_a_ctl.read_offset == 0U);
	assert(fw_sched_is_ctx_queued(ADDR_CDM_B_CTX));

	g.log_len = 0U;
	assert(fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_LOCKUP) == 0);

	/* cdm_a aborted (read_offset advanced past CDM cmd), SOFT_RESET ran, HARDWARE_OK restored. */
	assert(g.cdm_a_ctl.read_offset > 0U);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SOFT_RESET, true, CR_SOFT_RESET_ASSERT_VAL) >= 0);
	assert((g.sysdata.hwr_state_flags & ROGUE_FWIF_HWR_HARDWARE_OK) != 0U);

	/* cdm_b resumed and launched automatically. */
	assert(g.last_cdm_stream_base == 0x200000ULL);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_CDM_START, true, 1ULL) >= 0);

	printf("[PASS] T05: HWR Aborts Faulted Context and Resumes Queued Context\n");
}

int main(void)
{
	test_t01_multi_ctx_cdm_queueing();
	test_t02_cross_dm_fence_wakeup();
	test_t03_cleanup_busy_when_queued();
	test_t04_concurrent_dms_and_forced_idle();
	test_t05_hwr_aborts_and_resumes_queued();
	printf("All 5 Milestone M7 tests passed.\n");
	return 0;
}
