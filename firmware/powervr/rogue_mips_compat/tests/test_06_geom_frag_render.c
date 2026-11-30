/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M6 Rev 3 (T01-T04).
 * Implements specs/unit_tests/06_geom_frag_render_tests.md.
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

#define ADDR_MEMCTX         0xC0090000U
#define ADDR_LOCAL_FL       0xC0091000U
#define ADDR_GLOBAL_FL      0xC0091100U
#define ADDR_HWRT_COMMON    0xC0092000U
#define ADDR_HWRT           0xC0092100U

#define ADDR_GEOM_CTX       0xC0093000U
#define ADDR_GEOM_CTX_STATE 0xC0093080U
#define ADDR_GEOM_CCCB_CTL  0xC0093100U
#define ADDR_GEOM_CCCB_RING 0xC0094000U

#define ADDR_FRAG_CTX       0xC0095000U
#define ADDR_FRAG_CCCB_CTL  0xC0095100U
#define ADDR_FRAG_CCCB_RING 0xC0096000U

#define ADDR_GEOM_DONE_UFO  0xC0098000U
#define ADDR_FRAG_DONE_UFO  0xC0098004U
#define ADDR_TQ_DONE_UFO    0xC0098008U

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
	uint64_t reg_bifpm_vce0;
	uint64_t reg_bifpm_te0;
	uint64_t reg_bifpm_alist0;
	uint32_t reg_pm_mlist_sp_store;
	uint64_t reg_pm_alist_sp_store;
	uint32_t reg_local_fl_sp_ctx0;
	uint32_t reg_local_fl_alloc_ctx0;
	uint32_t reg_local_fl_mmu_ctx0;
	uint32_t reg_local_fl_sp_ctx1;
	uint32_t reg_local_fl_alloc_ctx1;
	uint32_t reg_local_fl_mmu_ctx1;
	uint32_t reg_global_fl_sp_ctx0;
	uint32_t reg_global_fl_alloc_ctx0;
	uint32_t reg_global_fl_mmu_ctx0;
	uint32_t reg_global_fl_sp_ctx1;
	uint32_t reg_global_fl_alloc_ctx1;
	uint32_t reg_global_fl_mmu_ctx1;
	uint32_t reg_ta_rta_active;

	struct fw_osinit          osinit;
	struct fw_sysinit         sysinit;
	struct fw_osdata          osdata;
	struct fw_sysdata         sysdata;
	struct fw_ccb_ctl         kccb_ctrl;
	struct fw_kccb_cmd        kccb[KCCB_SLOTS];
	uint32_t                  rtn_slots[KCCB_SLOTS];
	uint32_t                  power_sync;
	uint32_t                  scratch[1024];

	struct fw_memcontext      memctx;
	struct fw_freelist        local_fl;
	struct fw_freelist        global_fl;
	struct fw_hwrtdata_common hwrt_common;
	struct fw_hwrtdata        hwrt;

	struct fw_rendercontext   render_ctx;
	struct fw_geom_ctx_state  geom_ctx_state;
	struct fw_cccb_ctl        geom_cccb_ctl;
	uint8_t                   geom_cccb_buf[CCCB_SIZE] __attribute__((aligned(8)));

	struct fw_cccb_ctl        frag_cccb_ctl;
	uint8_t                   frag_cccb_buf[CCCB_SIZE] __attribute__((aligned(8)));

	uint32_t                  geom_done_ufo;
	uint32_t                  frag_done_ufo;
	uint32_t                  tq_done_ufo;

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

	g.memctx.pc_dev_paddr = 0x000190000000ULL;
	g.memctx.page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET;

	g.local_fl.current_dev_addr = 0x1875000ULL;
	g.local_fl.current_stack_top = 0x1FU;
	g.local_fl.allocated_page_count = 0x20U;
	g.local_fl.allocated_mmu_page_count = 0x02U;

	g.global_fl.current_dev_addr = 0x48900ULL;
	g.global_fl.current_stack_top = 0x1BFU;
	g.global_fl.allocated_page_count = 0x40U;
	g.global_fl.allocated_mmu_page_count = 0x04U;

	g.hwrt_common.screen_pixel_max = 0x0437077FU;
	g.hwrt_common.multi_sample_ctl = 0x8888888888888888ULL;
	g.hwrt_common.teaa = 0U;
	g.hwrt_common.te_mtile1 = 0x00780000U;
	g.hwrt_common.te_mtile2 = 0U;
	g.hwrt_common.te_screen = 0x00043077U;
	g.hwrt_common.mtile_stride = 0x21CU;
	g.hwrt_common.rgn_header_size = 0x200U;
	g.hwrt_common.isp_mtile_size = 0x100U;

	g.hwrt.pm_mlist_dev_addr = 0x800187F000ULL;
	g.hwrt.hwrt_data_common_fw_addr = ADDR_HWRT_COMMON;
	g.hwrt.state = ROGUE_FWIF_RTDATA_STATE_NONE;
	g.hwrt.freelists_fw_addr[0] = ADDR_LOCAL_FL;
	g.hwrt.freelists_fw_addr[1] = ADDR_GLOBAL_FL;
	g.hwrt.vheap_table_dev_addr = 0x8001876000ULL;
	g.hwrt.rgn_header_dev_addr = 0x8001881000ULL;
	g.hwrt.tail_ptrs_dev_addr = 0x8001882000ULL;
	g.hwrt.rtc_dev_addr = 0ULL;

	g.render_ctx.geom_context.ccbctl_fw_addr = ADDR_GEOM_CCCB_CTL;
	g.render_ctx.geom_context.ccb_fw_addr = ADDR_GEOM_CCCB_RING;
	g.render_ctx.geom_context.context_state_addr = ADDR_GEOM_CTX_STATE;
	g.render_ctx.geom_context.dm = PVR_FWIF_DM_GEOM;
	g.render_ctx.geom_context.fw_mem_context_fw_addr = ADDR_MEMCTX;
	g.geom_ctx_state.geom_reg_vdm_call_stack_pointer_init = 0x8000550000ULL;
	g.geom_cccb_ctl.wrap_mask = CCCB_WRAP_MASK;

	g.render_ctx.frag_context.ccbctl_fw_addr = ADDR_FRAG_CCCB_CTL;
	g.render_ctx.frag_context.ccb_fw_addr = ADDR_FRAG_CCCB_RING;
	g.render_ctx.frag_context.dm = PVR_FWIF_DM_FRAG;
	g.render_ctx.frag_context.fw_mem_context_fw_addr = ADDR_MEMCTX;
	g.frag_cccb_ctl.wrap_mask = CCCB_WRAP_MASK;

	g.render_ctx.geom_reg_vdm_context_store_task0 = 0x22001004ULL;
	g.render_ctx.geom_reg_vdm_context_resume_task0 = 0x20001004ULL;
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

	switch (reg_off) {
	case CR_EVENT_STATUS:                        val = g.reg_event_status; break;
	case CR_PM_MLIST_STACK_PTR_STORE:            val = g.reg_pm_mlist_sp_store; break;
	case CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX0:    val = g.reg_local_fl_sp_ctx0; break;
	case CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX0:  val = g.reg_local_fl_alloc_ctx0; break;
	case CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX0:    val = g.reg_local_fl_mmu_ctx0; break;
	case CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1:    val = g.reg_local_fl_sp_ctx1; break;
	case CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1:  val = g.reg_local_fl_alloc_ctx1; break;
	case CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX1:    val = g.reg_local_fl_mmu_ctx1; break;
	case CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX0:   val = g.reg_global_fl_sp_ctx0; break;
	case CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX0: val = g.reg_global_fl_alloc_ctx0; break;
	case CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX0:   val = g.reg_global_fl_mmu_ctx0; break;
	case CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX1:   val = g.reg_global_fl_sp_ctx1; break;
	case CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX1: val = g.reg_global_fl_alloc_ctx1; break;
	case CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX1:   val = g.reg_global_fl_mmu_ctx1; break;
	case CR_TA_RTA_ACTIVE:                       val = g.reg_ta_rta_active; break;
	default:                                     val = 0U; break;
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
	else if (reg_off == CR_PM_ALIST_STACK_PTR_STORE)
		val = g.reg_pm_alist_sp_store;
	else if (reg_off == CR_BIFPM_CAT_BASE_VCE0)
		val = g.reg_bifpm_vce0;
	else if (reg_off == CR_BIFPM_CAT_BASE_TE0)
		val = g.reg_bifpm_te0;
	else if (reg_off == CR_BIFPM_CAT_BASE_ALIST0)
		val = g.reg_bifpm_alist0;

	log_push(EV_CR_READ, 0U, reg_off, 64U, val);
	return val;
}

void fw_cr_write64(uint32_t reg_off, uint64_t val)
{
	if (reg_off == CR_BIFPM_CAT_BASE_VCE0)
		g.reg_bifpm_vce0 = val;
	else if (reg_off == CR_BIFPM_CAT_BASE_TE0)
		g.reg_bifpm_te0 = val;
	else if (reg_off == CR_BIFPM_CAT_BASE_ALIST0)
		g.reg_bifpm_alist0 = val;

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
	case ADDR_KCCB_CTL:       return &g.kccb_ctrl;
	case ADDR_KCCB_RING:      return g.kccb;
	case ADDR_RTN_SLOTS:      return g.rtn_slots;
	case ADDR_OSDATA:         return &g.osdata;
	case ADDR_SYSDATA:        return &g.sysdata;
	case ADDR_POWER_SYNC:     return &g.power_sync;
	case ADDR_MEMCTX:         return &g.memctx;
	case ADDR_LOCAL_FL:       return &g.local_fl;
	case ADDR_GLOBAL_FL:      return &g.global_fl;
	case ADDR_HWRT_COMMON:    return &g.hwrt_common;
	case ADDR_HWRT:           return &g.hwrt;
	case ADDR_GEOM_CTX:       return &g.render_ctx.geom_context;
	case ADDR_GEOM_CTX_STATE: return &g.geom_ctx_state;
	case ADDR_GEOM_CCCB_CTL:  return &g.geom_cccb_ctl;
	case ADDR_GEOM_CCCB_RING: return g.geom_cccb_buf;
	case ADDR_FRAG_CTX:       return &g.render_ctx.frag_context;
	case ADDR_FRAG_CCCB_CTL:  return &g.frag_cccb_ctl;
	case ADDR_FRAG_CCCB_RING: return g.frag_cccb_buf;
	case ADDR_GEOM_DONE_UFO:  return &g.geom_done_ufo;
	case ADDR_FRAG_DONE_UFO:  return &g.frag_done_ufo;
	case ADDR_TQ_DONE_UFO:    return &g.tq_done_ufo;
	default:
		assert(0 && "Unexpected fw_addr in M6 test resolver");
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

/* =========================================================================
 * T01: Combined GEOM + FRAG Kick with PM Freelist, VHEAP, PPP/TE, VDM, ISP
 * ========================================================================= */
static void test_t01_combined_geom_frag_kick(void)
{
	struct fw_cmd_geom gcmd;
	struct fw_cmd_frag fcmd;
	struct fw_ufo geom_upd = { .addr = ADDR_GEOM_DONE_UFO, .value = 1U };
	struct fw_ufo frag_fence = { .addr = ADDR_GEOM_DONE_UFO, .value = 1U };
	struct fw_ufo frag_upd = { .addr = ADDR_FRAG_DONE_UFO, .value = 1U };
	struct fw_kccb_cmd kcmd;
	uint32_t goff = 0U, foff = 0U;

	reset_hw();

	memset(&gcmd, 0, sizeof(gcmd));
	gcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	gcmd.flags = ROGUE_GEOM_FLAGS_FIRSTKICK | ROGUE_GEOM_FLAGS_LASTKICK;
	gcmd.regs.ppp_ctrl = 2U;
	gcmd.regs.te_psg = 0x20000U;
	gcmd.regs.vdm_ctrl_stream_base = 0x8001888000ULL;

	memset(&fcmd, 0, sizeof(fcmd));
	fcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	fcmd.regs.isp_ctl = 0x1234U;
	fcmd.regs.isp_aa = 0U;
	fcmd.regs.isp_bgobjdepth = 0x3F800000U;
	fcmd.regs.isp_bgobjvals = 0x55U;
	fcmd.regs.event_pixel_pds_data = 0x2BC0U;
	fcmd.regs.event_pixel_pds_info = 0x200U;
	fcmd.regs.pbe_word[0][0] = 0xAAULL;
	fcmd.regs.pbe_word[0][1] = 0xBBULL;
	fcmd.regs.usc_clear_register[0] = 1U;
	fcmd.regs.usc_clear_register[1] = 2U;
	fcmd.regs.usc_clear_register[2] = 3U;
	fcmd.regs.usc_clear_register[3] = 4U;

	goff = append_cccb(g.geom_cccb_buf, goff, ROGUE_FWIF_CCB_CMD_TYPE_GEOM, &gcmd, (uint32_t)sizeof(gcmd));
	goff = append_cccb(g.geom_cccb_buf, goff, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &geom_upd, (uint32_t)sizeof(geom_upd));

	foff = append_cccb(g.frag_cccb_buf, foff, ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR, &frag_fence, (uint32_t)sizeof(frag_fence));
	foff = append_cccb(g.frag_cccb_buf, foff, ROGUE_FWIF_CCB_CMD_TYPE_FRAG, &fcmd, (uint32_t)sizeof(fcmd));
	foff = append_cccb(g.frag_cccb_buf, foff, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &frag_upd, (uint32_t)sizeof(frag_upd));

	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.geom_cmd_kick_data.context_fw_addr = ADDR_GEOM_CTX;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.geom_cmd_kick_data.client_woff_update = goff;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.frag_cmd_kick_data.context_fw_addr = ADDR_FRAG_CTX;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.frag_cmd_kick_data.client_woff_update = foff;
	enqueue_kccb(&kcmd);

	/* Action 1: Kick GEOM, FRAG stalls on FENCE_PR. */
	fw_bg_dispatch();

	/* Check PM / Freelist (GEOM ctx 0). */
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_CTX_CTRL, true, 0x0000000100000100ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_LOCAL_FL_BASE_CTX0, true, 0x1875000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_LOCAL_FL_STACK_TOP_CTX0, true, 0x1FULL << 32) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_LOCAL_FL_LOAD_CTX0, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_GLOBAL_FL_BASE_CTX0, true, 0x48900ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_GLOBAL_FL_STACK_TOP_CTX0, true, 0x1BFULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_GLOBAL_FL_LOAD_CTX0, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_FL_ENABLE, true, 3ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_MLIST_BASE_CTX0, true, 0x800187F000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_VHEAP_TABLE, true, 0x8001876000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_VHEAP_RESET, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_ALIST_RESET, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_MLIST_RESET, true, 1ULL) >= 0);

	/* Check PPP / TE / VDM (unicast 0xCF800000). */
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PPP_CTRL, true, 2ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PPP_SCREEN, true, 0x0437077FULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PPP_MULTISAMPLECTL, true, 0x8888888888888888ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_AA, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_MTILE1, true, 0x00780000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_SCREEN, true, 0x00043077ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_MTILE_STRIDE, true, 0x21CULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_PSG, true, 0x20000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_PSGREGION_ADDR, true, 0x8001881000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_TPC_ADDR, true, 0x8001882000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_TPC_CLEAR, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_VDM_CONTEXT_STORE_TASK0, true, 0x22001004ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_VDM_CONTEXT_RESUME_TASK0, true, 0x20001004ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_VDM_CTRL_STREAM_BASE, true, 0x8001888000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_VDM_CALL_STACK_POINTER, true, 0x8000550000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_VDM_START, true, 1ULL) >= 0);

	/* Check FRAG stalled. */
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, false, 0ULL) == -1);
	assert(g.hwrt.state == ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST);

	/* Action 2: Hardware updates PM ctx 0 and freelist state, TA_FINISHED fires -> FRAG launches. */
	g.log_len = 0U;
	g.reg_bifpm_vce0 = 0x10001ULL;
	g.reg_pm_mlist_sp_store = 0x44U;
	g.reg_pm_alist_sp_store = 0x88ULL;
	g.reg_local_fl_sp_ctx0 = 0x08U;
	g.reg_local_fl_alloc_ctx0 = 0x0EU;
	g.reg_local_fl_mmu_ctx0 = 4U;
	g.reg_global_fl_sp_ctx0 = 0x1B0U;
	g.reg_event_status = CR_EVENT_STATUS_TA_FINISHED;
	fw_irq_dispatch();

	/* Check GEOM completion. */
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_TPC_FLUSH, true, 0x40000000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 0x02ULL) >= 0);
	assert(g.hwrt.vce_cat_base[0] == 0x10001ULL);
	assert(g.hwrt.pm_mlist_stack_pointer == 0x44U);
	assert(g.hwrt.pm_alist_stack_pointer == 0x88ULL);
	assert(g.local_fl.current_stack_top == 0x08U);
	assert(g.local_fl.allocated_page_count == 0x0EU);
	assert(g.local_fl.allocated_mmu_page_count == 4U);
	assert(g.global_fl.current_stack_top == 0x1B0U);
	assert(g.geom_done_ufo == 1U);

	/* Check FRAG auto-launch. */
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_CTX_CTRL, true, 0x0000010100010100ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_MLIST_BASE_CTX1, true, 0x800187F000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_BIFPM_CAT_BASE_VCE1, true, 0x10001ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_MLIST_STACK_PTR_CTX1, true, 0x44ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_ALIST_STACK_PTR_CTX1, true, 0x88ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_MLIST_LOAD, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_ALIST_LOAD, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_USC_CLEAR_REGISTER_BASE + 0U, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_USC_CLEAR_REGISTER_BASE + 8U, true, 2ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_USC_CLEAR_REGISTER_BASE + 16U, true, 3ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_USC_CLEAR_REGISTER_BASE + 24U, true, 4ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RGN_BASE, true, 0x8001881000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_MTILE_SIZE, true, 0x100ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_AA, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_CTL, true, 0x1234ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_BGOBJDEPTH, true, 0x3F800000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_BGOBJVALS, true, 0x55ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_PIXEL_PDS_CODE, true, 0x80ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_PIXEL_PDS_DATA, true, 0x2BC0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_PIXEL_PDS_INFO, true, 0x200ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PBE_WORD0_BASE, true, 0xAAULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PBE_WORD1_BASE, true, 0xBBULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_CTRL3, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, true, 1ULL) >= 0);

	/* Action 3: PIXELBE_END_RENDER | PM_3D_MEM_FREE -> FRAG completes and stores freelists. */
	g.log_len = 0U;
	g.reg_local_fl_sp_ctx1 = 0x1FU;
	g.reg_local_fl_alloc_ctx1 = 0U;
	g.reg_local_fl_mmu_ctx1 = 0U;
	g.reg_global_fl_sp_ctx1 = 0x1BFU;
	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END | CR_EVENT_STATUS_PM_3D_MEM_FREE;
	fw_irq_dispatch();
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x100ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x18ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 0x06ULL) >= 0);
	assert(g.local_fl.current_stack_top == 0x1FU);
	assert(g.global_fl.current_stack_top == 0x1BFU);
	assert(g.frag_done_ufo == 1U);
	assert(g.hwrt.state == ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED);
	assert(fw_pow_get_dm_active_mask() == 0U);

	printf("[PASS] T01: Combined GEOM + FRAG Kick with PM Freelist, VHEAP, PPP/TE, VDM, and ISP\n");
}

/* =========================================================================
 * T02: TQ_3D Execution on PVR_FWIF_DM_FRAG
 * ========================================================================= */
static void test_t02_tq3d_execution(void)
{
	struct fw_cmd_transfer tcmd;
	struct fw_ufo ufo = { .addr = ADDR_TQ_DONE_UFO, .value = 7U };
	struct fw_kccb_cmd kcmd;
	uint32_t off = 0U;

	reset_hw();
	memset(&tcmd, 0, sizeof(tcmd));
	tcmd.regs.isp_bgobjvals = 0x3FFU;
	tcmd.regs.isp_render = 0x40U;
	tcmd.regs.isp_render_origin = 0x00100020U;
	tcmd.regs.isp_ctl = 0x2000U;
	tcmd.regs.isp_mtile_base = 0x8001881000ULL;
	tcmd.regs.pds_bgnd0_base = 0x1000ULL;
	tcmd.regs.pds_bgnd1_base = 0x2000ULL;
	tcmd.regs.pds_bgnd3_sizeinfo = 0x3000ULL;
	tcmd.regs.event_pixel_pds_code = 0x333U;
	tcmd.regs.event_pixel_pds_data = 0x444U;
	tcmd.regs.event_pixel_pds_info = 0x555U;
	tcmd.regs.pbe_wordx_mrty[0] = 0x11ULL;
	tcmd.regs.pbe_wordx_mrty[1] = 0x22ULL;

	off = append_cccb(g.frag_cccb_buf, off, ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D, &tcmd, (uint32_t)sizeof(tcmd));
	off = append_cccb(g.frag_cccb_buf, off, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &ufo, (uint32_t)sizeof(ufo));

	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_KICK;
	kcmd.cmd_data.cmd_kick_data.context_fw_addr = ADDR_FRAG_CTX;
	kcmd.cmd_data.cmd_kick_data.client_woff_update = off;
	enqueue_kccb(&kcmd);

	fw_bg_dispatch();

	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_BGOBJVALS, true, 0x3FFULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RENDER, true, 0x40ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RENDER_ORIGIN, true, 0x00100020ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RGN_BASE, true, 0x8001881000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RGN_STRIDE, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_TILES_IN_FLIGHT, true, 3ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PDS_BGND0_BASE, true, 0x1000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PDS_BGND1_BASE, true, 0x2000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PDS_BGND3_SIZEINFO, true, 0x3000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_PIXEL_PDS_CODE, true, 0x333ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_PIXEL_PDS_DATA, true, 0x444ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_PIXEL_PDS_INFO, true, 0x555ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PBE_WORD0_BASE, true, 0x11ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PBE_WORD1_BASE, true, 0x22ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_CTRL3, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_LOCAL_FL_LOAD_CTX0, false, 0ULL) == -1);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_LOCAL_FL_LOAD_CTX1, false, 0ULL) == -1);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_GLOBAL_FL_LOAD_CTX0, false, 0ULL) == -1);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_PM_GLOBAL_FL_LOAD_CTX1, false, 0ULL) == -1);

	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END;
	fw_irq_dispatch();
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x18ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_SLC_CTRL_FLUSH_INVAL, true, 0x06ULL) >= 0);
	assert(g.tq_done_ufo == 7U);
	assert(fw_pow_get_dm_active_mask() == 0U);

	printf("[PASS] T02: TQ_3D Execution on PVR_FWIF_DM_FRAG\n");
}

/* =========================================================================
 * T03: KCCB_CMD_CLEANUP for HWRTDATA and FREELIST
 * ========================================================================= */
static void test_t03_cleanup_hwrtdata_and_freelist(void)
{
	struct fw_cmd_geom gcmd;
	struct fw_kccb_cmd kcmd;
	uint32_t off = 0U;
	uint32_t s_hwrt, s_fl;

	reset_hw();
	memset(&gcmd, 0, sizeof(gcmd));
	gcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	gcmd.flags = ROGUE_GEOM_FLAGS_FIRSTKICK | ROGUE_GEOM_FLAGS_LASTKICK;
	off = append_cccb(g.geom_cccb_buf, off, ROGUE_FWIF_CCB_CMD_TYPE_GEOM, &gcmd, (uint32_t)sizeof(gcmd));

	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_KICK;
	kcmd.cmd_data.cmd_kick_data.context_fw_addr = ADDR_GEOM_CTX;
	kcmd.cmd_data.cmd_kick_data.client_woff_update = off;
	enqueue_kccb(&kcmd);
	fw_bg_dispatch();

	/* Action 1: CLEANUP while GEOM active -> CMD_EXECUTED | CLEANUP_BUSY (0x3). */
	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_CLEANUP;
	kcmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_HWRTDATA;
	kcmd.cmd_data.cleanup_data.resource_fw_addr = ADDR_HWRT;
	s_hwrt = enqueue_kccb(&kcmd);

	kcmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_FREELIST;
	kcmd.cmd_data.cleanup_data.resource_fw_addr = ADDR_LOCAL_FL;
	s_fl = enqueue_kccb(&kcmd);

	fw_bg_dispatch();
	assert(g.rtn_slots[s_hwrt] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY));
	assert(g.rtn_slots[s_fl] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY));

	/* Action 2: Complete GEOM, re-submit -> CMD_EXECUTED (0x1). */
	g.reg_event_status = CR_EVENT_STATUS_TA_FINISHED;
	fw_irq_dispatch();

	kcmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_HWRTDATA;
	kcmd.cmd_data.cleanup_data.resource_fw_addr = ADDR_HWRT;
	s_hwrt = enqueue_kccb(&kcmd);

	kcmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_FREELIST;
	kcmd.cmd_data.cleanup_data.resource_fw_addr = ADDR_LOCAL_FL;
	s_fl = enqueue_kccb(&kcmd);

	fw_bg_dispatch();
	assert(g.rtn_slots[s_hwrt] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g.rtn_slots[s_fl] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	printf("[PASS] T03: KCCB_CMD_CLEANUP for HWRTDATA and FREELIST\n");
}

/* =========================================================================
 * T04: KCCB_CMD_FREELIST_GROW_UPDATE
 * ========================================================================= */
static void test_t04_freelist_grow_update(void)
{
	struct fw_kccb_cmd kcmd;
	uint32_t slot;

	reset_hw();
	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_FREELIST_GROW_UPDATE;
	slot = enqueue_kccb(&kcmd);

	fw_bg_dispatch();
	assert(g.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	printf("[PASS] T04: KCCB_CMD_FREELIST_GROW_UPDATE\n");
}

/* =========================================================================
 * T05: Multi-Layer GS RTA (GEOM + 3-Layer FRAG Loop)
 * ========================================================================= */
static void test_t05_multi_layer_gs_rta(void)
{
	struct fw_cmd_geom gcmd;
	struct fw_cmd_frag fcmd;
	struct fw_ufo geom_upd = { .addr = ADDR_GEOM_DONE_UFO, .value = 1U };
	struct fw_ufo frag_fence = { .addr = ADDR_GEOM_DONE_UFO, .value = 1U };
	struct fw_ufo frag_upd = { .addr = ADDR_FRAG_DONE_UFO, .value = 1U };
	struct fw_kccb_cmd kcmd;
	uint32_t goff = 0U, foff = 0U;

	reset_hw();

	g.hwrt.rtc_dev_addr = 0x8001900000ULL;
	g.hwrt.rgn_header_dev_addr = 0x8001881000ULL;
	g.hwrt.rta_ctl.max_rts = 3U;
	g.hwrt_common.tpc_stride = 0x10U;
	g.hwrt_common.rgn_header_size = 0x200U;

	memset(&gcmd, 0, sizeof(gcmd));
	gcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	gcmd.flags = ROGUE_GEOM_FLAGS_FIRSTKICK | ROGUE_GEOM_FLAGS_LASTKICK;

	memset(&fcmd, 0, sizeof(fcmd));
	fcmd.cmd_shared.hwrt_data_fw_addr = ADDR_HWRT;
	fcmd.regs.isp_zload_store_base = 0x8002000000ULL;
	fcmd.zls_stride = 0x4000U;
	fcmd.regs.isp_stencil_load_store_base = 0x8003000000ULL;
	fcmd.sls_stride = 0x2000U;

	goff = append_cccb(g.geom_cccb_buf, goff, ROGUE_FWIF_CCB_CMD_TYPE_GEOM, &gcmd, (uint32_t)sizeof(gcmd));
	goff = append_cccb(g.geom_cccb_buf, goff, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &geom_upd, (uint32_t)sizeof(geom_upd));

	foff = append_cccb(g.frag_cccb_buf, foff, ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR, &frag_fence, (uint32_t)sizeof(frag_fence));
	foff = append_cccb(g.frag_cccb_buf, foff, ROGUE_FWIF_CCB_CMD_TYPE_FRAG, &fcmd, (uint32_t)sizeof(fcmd));
	foff = append_cccb(g.frag_cccb_buf, foff, ROGUE_FWIF_CCB_CMD_TYPE_UPDATE, &frag_upd, (uint32_t)sizeof(frag_upd));

	memset(&kcmd, 0, sizeof(kcmd));
	kcmd.cmd_type = ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.geom_cmd_kick_data.context_fw_addr = ADDR_GEOM_CTX;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.geom_cmd_kick_data.client_woff_update = goff;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.frag_cmd_kick_data.context_fw_addr = ADDR_FRAG_CTX;
	kcmd.cmd_data.combined_geom_frag_cmd_kick_data.frag_cmd_kick_data.client_woff_update = foff;
	enqueue_kccb(&kcmd);

	/* Action 1: GEOM RTA setup. */
	fw_bg_dispatch();
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TA_RTC_ADDR_BASE, true, 0x8001900000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TE_TPC_STRIDE, true, 0x10ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TA_RTA_MODE, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TA_RTC_ENABLE, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TA_RTA_ACTIVE, true, 0ULL) >= 0);

	/* Action 2: Hardware reports 3 active layers; TA_FINISHED -> FRAG layer 0 launches. */
	g.log_len = 0U;
	g.reg_ta_rta_active = 3U;
	g.reg_event_status = CR_EVENT_STATUS_TA_FINISHED;
	fw_irq_dispatch();
	assert(g.hwrt.rta_ctl.active_render_targets == 3U);
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_TA_RTC_ENABLE, true, 2ULL) >= 0);
	assert(g.geom_done_ufo == 1U);

	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RGN_BASE, true, 0x8001881000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_ZLOAD_BASE, true, 0x8002000000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_STENCIL_LOAD_BASE, true, 0x8003000000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_RTA_IDX, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_CTRL3, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, true, 1ULL) >= 0);

	/* Action 3: Layer 0 finishes -> re-kick layer 1. */
	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END;
	fw_irq_dispatch();
	assert(g.frag_done_ufo == 0U);
	assert(g.hwrt.rta_ctl.render_target_index == 1U);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RGN_BASE, true, 0x8001882000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_ZLOAD_BASE, true, 0x8002004000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_STENCIL_LOAD_BASE, true, 0x8003002000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_RTA_IDX, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_CTRL3, true, 0ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, true, 1ULL) >= 0);

	/* Action 4: Layer 1 finishes -> re-kick layer 2 (final layer, PM free enabled). */
	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END;
	fw_irq_dispatch();
	assert(g.frag_done_ufo == 0U);
	assert(g.hwrt.rta_ctl.render_target_index == 2U);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_RGN_BASE, true, 0x8001883000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_ZLOAD_BASE, true, 0x8002008000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_STENCIL_LOAD_BASE, true, 0x8003004000ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_RTA_IDX, true, 2ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_PM_3D_CTRL3, true, 1ULL) >= 0);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_ISP_START_RENDER, true, 1ULL) >= 0);

	/* Action 5: Final layer 2 finishes with PM_3D_MEM_FREE -> complete. */
	g.log_len = 0U;
	g.reg_event_status = CR_EVENT_STATUS_PIXELBE_END | CR_EVENT_STATUS_PM_3D_MEM_FREE;
	fw_irq_dispatch();
	assert(g.frag_done_ufo == 1U);
	assert(g.hwrt.rta_ctl.render_target_index == 0U);
	assert(g.hwrt.state == ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED);
	assert(fw_pow_get_dm_active_mask() == 0U);

	printf("[PASS] T05: Multi-Layer GS RTA (GEOM + 3-Layer FRAG Loop)\n");
}

int main(void)
{
	test_t01_combined_geom_frag_kick();
	test_t02_tq3d_execution();
	test_t03_cleanup_hwrtdata_and_freelist();
	test_t04_freelist_grow_update();
	test_t05_multi_layer_gs_rta();
	printf("All 5 Milestone M6 tests passed.\n");
	return 0;
}
