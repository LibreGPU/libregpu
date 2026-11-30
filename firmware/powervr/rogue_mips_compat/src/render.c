/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Geometry (GEOM/TA), Fragment (FRAG/3D), TQ_3D render pipeline, and
 * Parameter Management (PM/freelist) for open-rgx-fw (BVNC 36.56.104.183).
 * Implements specs/06_geom_frag_render.md.
 */

#include <stddef.h>
#include "fw_abi.h"
#include "mmio.h"

struct fw_active_render {
	bool                              active;
	bool                              is_lastkick;
	volatile struct fw_commoncontext *ctx;
	uint32_t                          ctx_fw_addr;
	volatile struct fw_memcontext    *memctx;
	volatile struct fw_hwrtdata      *hwrt;
	uint32_t                          hwrt_fw_addr;
	uint32_t                          next_read_offset;
	uint32_t                          rgn_header_stride_bytes;
	uint64_t                          zls_base;
	uint32_t                          zls_stride;
	uint64_t                          sls_base;
	uint32_t                          sls_stride;
};

extern bool fw_cccb_drain_trailing(volatile struct fw_commoncontext *ctx,
				   volatile struct fw_cccb_ctl *ctl, uint32_t rd);

static struct fw_active_render fw_geom_state;
static struct fw_active_render fw_frag_state;
static volatile struct fw_commoncontext *fw_pending_frag_ctx;
static uint32_t fw_pending_frag_ctx_addr;
static uint8_t fw_pbe_dirty_mask;

static void reset_render_slot(struct fw_active_render *st)
{
	st->active = false;
	st->is_lastkick = false;
	st->ctx = NULL;
	st->ctx_fw_addr = 0U;
	st->memctx = NULL;
	st->hwrt = NULL;
	st->hwrt_fw_addr = 0U;
	st->next_read_offset = 0U;
	st->rgn_header_stride_bytes = 0U;
	st->zls_base = 0ULL;
	st->zls_stride = 0U;
	st->sls_base = 0ULL;
	st->sls_stride = 0U;
}

void fw_render_reset_state(void)
{
	reset_render_slot(&fw_geom_state);
	reset_render_slot(&fw_frag_state);
	fw_pending_frag_ctx = NULL;
	fw_pending_frag_ctx_addr = 0U;
	fw_pbe_dirty_mask = 0U;
}

#define FW_CR_POLL_MAX_ITERS 100000U

#ifndef FW_HOST_TEST
extern int fw_mmio_poll32_zero_asm(uintptr_t addr, uint32_t mask, uint32_t max_iters);
extern int fw_mmio_poll32_set_asm(uintptr_t addr, uint32_t mask, uint32_t max_iters);
#endif

static void fw_cr_poll32_zero(uint32_t reg_off, uint32_t mask)
{
#ifndef FW_HOST_TEST
	(void)fw_mmio_poll32_zero_asm((uintptr_t)(FW_CR_BASE + reg_off), mask,
				      FW_CR_POLL_MAX_ITERS);
#else
	uint32_t i;

	for (i = 0U; i < FW_CR_POLL_MAX_ITERS; i++) {
		if ((fw_cr_read32(reg_off) & mask) == 0U)
			return;
	}
#endif
}

static void fw_cr_poll32_set(uint32_t reg_off, uint32_t mask)
{
#ifndef FW_HOST_TEST
	(void)fw_mmio_poll32_set_asm((uintptr_t)(FW_CR_BASE + reg_off), mask,
				     FW_CR_POLL_MAX_ITERS);
#else
	uint32_t i;

	for (i = 0U; i < FW_CR_POLL_MAX_ITERS; i++) {
		if ((fw_cr_read32(reg_off) & mask) != 0U)
			return;
	}
#endif
}

static void fw_cr_pulse32(uint32_t reg_off, uint32_t mask)
{
	fw_cr_write32(reg_off, mask);
	fw_cr_poll32_zero(reg_off, mask);
}

static void fw_pbe_write_mrt(uint32_t mrt, uint64_t w0, uint64_t w1)
{
	uint8_t bit = (uint8_t)(1U << mrt);
	bool non_zero = (w0 | w1) != 0ULL;

	if (non_zero || (fw_pbe_dirty_mask & bit) != 0U) {
		fw_cr_bcast_write64(CR_PBE_WORD0_BASE + mrt * 8U, w0);
		fw_cr_bcast_write64(CR_PBE_WORD1_BASE + mrt * 8U, w1);
		if (non_zero)
			fw_pbe_dirty_mask |= bit;
		else
			fw_pbe_dirty_mask &= (uint8_t)~bit;
	}
}

static void fw_pm_load_freelists(volatile struct fw_hwrtdata *hwrt, bool is_frag)
{
	uint32_t local_addr;
	uint32_t global_addr;

	if (hwrt == NULL)
		return;

	local_addr = hwrt->freelists_fw_addr[0];
	global_addr = hwrt->freelists_fw_addr[1];

	/* PM Context Control (0x03D0): GEOM ctx 0 unicast, FRAG ctx 1 broadcast. */
	if (is_frag)
		fw_cr_bcast_write64(CR_PM_CTX_CTRL, CR_PM_CTX_CTRL_FRAG_VAL);
	else
		fw_cr_write64(CR_PM_CTX_CTRL, CR_PM_CTX_CTRL_GEOM_VAL);

	/* Load local freelist (unicast bank 0xCF800000). */
	if (local_addr != 0U) {
		volatile struct fw_freelist *local_fl =
			(volatile struct fw_freelist *)fw_resolve_fw_addr(local_addr);
		uint64_t alloc = ((uint64_t)local_fl->allocated_mmu_page_count << 32) |
				 (uint64_t)local_fl->allocated_page_count;

		fw_cr_write64(is_frag ? CR_PM_LOCAL_FL_BASE_CTX1 : CR_PM_LOCAL_FL_BASE_CTX0,
			      local_fl->current_dev_addr);
		fw_cr_write64(is_frag ? CR_PM_LOCAL_FL_STACK_TOP_CTX1
				      : CR_PM_LOCAL_FL_STACK_TOP_CTX0,
			      (uint64_t)local_fl->current_stack_top << (is_frag ? 22U : 32U));
		fw_cr_write64(is_frag ? CR_PM_LOCAL_FL_ALLOC_CTX1 : CR_PM_LOCAL_FL_ALLOC_CTX0,
			      alloc);
		fw_cr_pulse32(is_frag ? CR_PM_LOCAL_FL_LOAD_CTX1 : CR_PM_LOCAL_FL_LOAD_CTX0, 1U);
	}

	/* Load global freelist (unicast bank 0xCF800000, 0x2078..0x20D0). */
	if (global_addr != 0U) {
		volatile struct fw_freelist *global_fl =
			(volatile struct fw_freelist *)fw_resolve_fw_addr(global_addr);
		uint64_t alloc = ((uint64_t)global_fl->allocated_mmu_page_count << 32) |
				 (uint64_t)global_fl->allocated_page_count;

		fw_cr_write64(is_frag ? CR_PM_GLOBAL_FL_BASE_CTX1 : CR_PM_GLOBAL_FL_BASE_CTX0,
			      global_fl->current_dev_addr);
		fw_cr_write32(is_frag ? CR_PM_GLOBAL_FL_STACK_TOP_CTX1
				      : CR_PM_GLOBAL_FL_STACK_TOP_CTX0,
			      global_fl->current_stack_top);
		fw_cr_write64(is_frag ? CR_PM_GLOBAL_FL_ALLOC_CTX1 : CR_PM_GLOBAL_FL_ALLOC_CTX0,
			      alloc);
		fw_cr_pulse32(is_frag ? CR_PM_GLOBAL_FL_LOAD_CTX1 : CR_PM_GLOBAL_FL_LOAD_CTX0, 1U);
	}

	/* Enable both global and local freelists (0xCF8002B0 = 0x3). */
	fw_cr_write32(CR_PM_FL_ENABLE, CR_PM_FL_ENABLE_BOTH);
}

static void fw_pm_load_context(volatile struct fw_hwrtdata *hwrt, bool is_frag)
{
	if (hwrt == NULL)
		return;

	/* Step 1: Invalidate BIFPM cache before loading PM context bases. */
	fw_cr_bcast_write32(CR_BIFPM_CTRL_INVAL, 1U);
	fw_cr_poll32_zero(CR_BIFPM_CTRL_INVAL, 1U);

	if (!is_frag) {
		/* GEOM (PM context 0, unicast 0xCF800000). */
		fw_cr_write64(CR_PM_MLIST_BASE_CTX0, hwrt->pm_mlist_dev_addr);
		fw_cr_write64(CR_BIFPM_CAT_BASE_VCE0, hwrt->vce_cat_base[0]);
		fw_cr_write64(CR_BIFPM_CAT_BASE_TE0, hwrt->te_cat_base[0]);
		fw_cr_write64(CR_BIFPM_CAT_BASE_ALIST0, hwrt->alist_cat_base);
	} else {
		/* FRAG (PM context 1). */
		fw_cr_bcast_write64(CR_PM_MLIST_BASE_CTX1, hwrt->pm_mlist_dev_addr);
		fw_cr_bcast_write64(CR_BIFPM_CAT_BASE_VCE1, hwrt->vce_cat_base[0]);
		fw_cr_bcast_write64(CR_BIFPM_CAT_BASE_TE1, hwrt->te_cat_base[0]);
		fw_cr_bcast_write64(CR_BIFPM_CAT_BASE_ALIST1, hwrt->alist_cat_base);
	}

	if (is_frag || hwrt->state != ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST) {
		fw_cr_write32(is_frag ? CR_PM_MLIST_STACK_PTR_CTX1 : CR_PM_MLIST_STACK_PTR_CTX0,
			      hwrt->pm_mlist_stack_pointer);
		fw_cr_write64(is_frag ? CR_PM_ALIST_STACK_PTR_CTX1 : CR_PM_ALIST_STACK_PTR_CTX0,
			      hwrt->pm_alist_stack_pointer);
		fw_cr_pulse32(CR_PM_MLIST_LOAD, 1U);
		fw_cr_pulse32(CR_PM_ALIST_LOAD, 1U);
	}
}

static void fw_pm_store_all(volatile struct fw_hwrtdata *hwrt, bool is_frag)
{
	uint32_t local_addr;
	uint32_t global_addr;

	if (hwrt == NULL)
		return;

	hwrt->pm_mlist_stack_pointer = fw_cr_read32(
		is_frag ? CR_PM_MLIST_STACK_PTR_STORE_CTX1 : CR_PM_MLIST_STACK_PTR_STORE);
	hwrt->pm_alist_stack_pointer = fw_cr_read64(
		is_frag ? CR_PM_ALIST_STACK_PTR_STORE_CTX1 : CR_PM_ALIST_STACK_PTR_STORE);
	hwrt->vce_cat_base[0] = fw_cr_read64(
		is_frag ? CR_BIFPM_CAT_BASE_VCE1 : CR_BIFPM_CAT_BASE_VCE0);
	hwrt->te_cat_base[0] = fw_cr_read64(
		is_frag ? CR_BIFPM_CAT_BASE_TE1 : CR_BIFPM_CAT_BASE_TE0);
	hwrt->alist_cat_base = fw_cr_read64(
		is_frag ? CR_BIFPM_CAT_BASE_ALIST1 : CR_BIFPM_CAT_BASE_ALIST0);

	local_addr = hwrt->freelists_fw_addr[0];
	if (local_addr != 0U) {
		volatile struct fw_freelist *local_fl =
			(volatile struct fw_freelist *)fw_resolve_fw_addr(local_addr);

		local_fl->current_stack_top = fw_cr_read32(
			is_frag ? CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1
				: CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX0);
		local_fl->allocated_page_count = fw_cr_read32(
			is_frag ? CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1
				: CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX0);
		local_fl->allocated_mmu_page_count = fw_cr_read32(
			is_frag ? CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX1
				: CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX0);
	}

	global_addr = hwrt->freelists_fw_addr[1];
	if (global_addr != 0U) {
		volatile struct fw_freelist *global_fl =
			(volatile struct fw_freelist *)fw_resolve_fw_addr(global_addr);

		global_fl->current_stack_top = fw_cr_read32(
			is_frag ? CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX1
				: CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX0);
		global_fl->allocated_page_count = fw_cr_read32(
			is_frag ? CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX1
				: CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX0);
		global_fl->allocated_mmu_page_count = fw_cr_read32(
			is_frag ? CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX1
				: CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX0);
	}
}

void fw_pm_setup_context(volatile struct fw_hwrtdata *hwrt, uint32_t dm)
{
	bool is_frag = (dm == PVR_FWIF_DM_FRAG);

	fw_pm_load_freelists(hwrt, is_frag);
	fw_pm_load_context(hwrt, is_frag);
}

static int fw_render_complete_common(struct fw_active_render *st, uint32_t dm)
{
	volatile struct fw_commoncontext *ctx = st->ctx;
	uint32_t ctx_fw_addr = st->ctx_fw_addr;
	uint32_t next_off = st->next_read_offset;
	volatile struct fw_cccb_ctl *ctl;
	bool updated_ufo;

	fw_caches_flushinval_dm(dm);

	ctl = (volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(ctx->ccbctl_fw_addr);
	fw_bif_deactivate_memctx(st->memctx, dm);
	st->active = false;
	st->is_lastkick = false;
	st->hwrt = NULL;
	st->hwrt_fw_addr = 0U;

	updated_ufo = fw_cccb_drain_trailing(ctx, ctl, next_off);
	fw_pow_dm_done(dm);
	fw_signal_host_irq();
	fw_sched_on_dm_complete(dm, ctx, ctx_fw_addr);
	if (updated_ufo)
		fw_sched_on_ufo_update();
	return 1;
}

int fw_geom_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		 const volatile struct fw_cmd_geom *cmd, uint32_t next_off)
{
	const volatile struct fw_rendercontext *rctx;
	volatile struct fw_memcontext *memctx;
	volatile struct fw_hwrtdata *hwrt = NULL;
	volatile struct fw_hwrtdata_common *common = NULL;
	uint32_t memctx_addr;
	uint32_t hwrt_addr;
	uint32_t state_addr;
	uint32_t flags;
	bool is_firstkick;
	bool is_lastkick;
	uint64_t vdm_csp = 0ULL;

	if (!fw_pow_can_schedule() || fw_geom_state.active || ctx == NULL || cmd == NULL)
		return -1;

	memctx_addr = ctx->fw_mem_context_fw_addr;
	if (memctx_addr == 0U)
		return -1;

	memctx = (volatile struct fw_memcontext *)fw_resolve_fw_addr(memctx_addr);
	if (fw_bif_activate_memctx(memctx, memctx_addr, PVR_FWIF_DM_GEOM) < 0)
		return -1;

	flags = cmd->flags;
	is_firstkick = (flags & ROGUE_GEOM_FLAGS_FIRSTKICK) != 0U;
	is_lastkick = (flags & ROGUE_GEOM_FLAGS_LASTKICK) != 0U;

	hwrt_addr = cmd->cmd_shared.hwrt_data_fw_addr;
	if (hwrt_addr != 0U) {
		uint32_t common_addr;

		hwrt = (volatile struct fw_hwrtdata *)fw_resolve_fw_addr(hwrt_addr);
		hwrt->state = is_firstkick ? ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST
					   : ROGUE_FWIF_RTDATA_STATE_KICK_GEOM;
		fw_pm_load_freelists(hwrt, false);
		fw_pm_load_context(hwrt, false);
		common_addr = hwrt->hwrt_data_common_fw_addr;
		if (common_addr != 0U) {
			common = (volatile struct fw_hwrtdata_common *)fw_resolve_fw_addr(
				common_addr);
		}
	}

	fw_geom_state.ctx = ctx;
	fw_geom_state.ctx_fw_addr = ctx_fw_addr;
	fw_geom_state.memctx = memctx;
	fw_geom_state.hwrt = hwrt;
	fw_geom_state.hwrt_fw_addr = hwrt_addr;
	fw_geom_state.next_read_offset = next_off;
	fw_geom_state.is_lastkick = is_lastkick;
	fw_geom_state.active = true;

	/* Step 4: PM VHEAP table and reset/resume PM stacks. */
	if (hwrt != NULL) {
		fw_cr_write64(CR_PM_VHEAP_TABLE, hwrt->vheap_table_dev_addr);
		if (is_firstkick) {
			fw_cr_pulse32(CR_PM_VHEAP_RESET, 1U);
			fw_cr_write64(CR_PM_CTX_CTRL, CR_PM_CTX_CTRL_GEOM_VAL);
			fw_cr_write32(CR_PM_ALIST_RESET, 1U);
			fw_cr_write32(CR_PM_MLIST_RESET, 1U);
		} else {
			fw_cr_pulse32(CR_PM_VHEAP_RESUME, 1U);
		}
	}

	/* Step 5: Program PPP, TE, TPU, and USC geometry registers (unicast 0xCF800000). */
	fw_cr_write32(CR_PPP_CTRL, cmd->regs.ppp_ctrl);
	if (common != NULL) {
		fw_cr_write32(CR_PPP_SCREEN, common->screen_pixel_max);
		fw_cr_write64(CR_PPP_MULTISAMPLECTL, common->multi_sample_ctl);
	}
	fw_cr_write32(CR_TE_PSG, cmd->regs.te_psg);
	if (hwrt != NULL) {
		fw_cr_write64(CR_TE_PSGREGION_ADDR, hwrt->rgn_header_dev_addr);
		fw_cr_write64(CR_TE_TPC_ADDR, hwrt->tail_ptrs_dev_addr);
	}
	if (common != NULL) {
		fw_cr_write32(CR_TE_AA, common->teaa);
		fw_cr_write32(CR_TE_MTILE1, common->te_mtile1);
		fw_cr_write32(CR_TE_MTILE2, common->te_mtile2);
		fw_cr_write32(CR_TE_SCREEN, common->te_screen);
		fw_cr_write32(CR_TE_MTILE_STRIDE, common->mtile_stride);
	}
	fw_cr_write32(CR_USC_VIEW_IDX_GEOM, cmd->regs.view_idx & 0xFFU);
	fw_cr_write64(CR_TPU_BORDER_COLOUR_TABLE_VDM, cmd->regs.tpu_border_colour_table);

	/* Step 6: Program RTA / RTC registers. */
	if (hwrt == NULL || hwrt->rtc_dev_addr == 0ULL) {
		fw_cr_write32(CR_TA_RTA_MODE, is_firstkick ? 1U : 3U);
		fw_cr_write32(CR_TA_RTA_ACTIVE, 0U);
		fw_cr_write64(CR_TA_RTC_ADDR_BASE, 0ULL);
		fw_cr_write32(CR_TA_RTC_ENABLE, 1U);
		fw_cr_write32(CR_TA_RTA_ACTIVE, 0U);
	} else {
		if (is_firstkick) {
			uint32_t pr_addr = hwrt->rta_ctl.rta_num_partial_renders_fw_addr;
			uint32_t max_rts = hwrt->rta_ctl.max_rts;

			hwrt->rta_ctl.render_target_index = 0U;
			hwrt->rta_ctl.current_render_target = 0U;
			hwrt->rta_ctl.active_render_targets = 0U;
			hwrt->rta_ctl.cumul_active_render_targets = 0U;
			if (pr_addr != 0U && max_rts > 0U) {
				volatile uint32_t *pr_counts =
					(volatile uint32_t *)fw_resolve_fw_addr(pr_addr);
				uint32_t k;

				for (k = 0U; k < max_rts; k++)
					pr_counts[k] = 0U;
			}
		}
		fw_cr_write64(CR_TA_RTC_ADDR_BASE, hwrt->rtc_dev_addr);
		if (common != NULL)
			fw_cr_write32(CR_TE_TPC_STRIDE, common->tpc_stride);
		fw_cr_write32(CR_TA_RTA_MODE, 0U);
		fw_cr_write32(CR_TA_RTC_ENABLE, 1U);
		fw_cr_write32(CR_TA_RTA_ACTIVE,
			      is_firstkick ? 0U : hwrt->rta_ctl.active_render_targets);
	}

	/* Step 7-8: USC geometry control and FIRSTKICK TE/TPC clear. */
	fw_cr_write32(CR_USC_GEOM_CTRL, 0U);
	fw_cr_write32(CR_USC_GEOM_CTRL, 0U);
	if (is_firstkick)
		fw_cr_pulse32(CR_TE_TPC_CLEAR, 1U);

	/* Step 9: VDM context switch registers from static_render_context_state. */
	rctx = (const volatile struct fw_rendercontext *)ctx;
	fw_cr_write64(CR_VDM_CONTEXT_STORE_TASK0, rctx->geom_reg_vdm_context_store_task0);
	fw_cr_write64(CR_VDM_CONTEXT_STORE_TASK1, rctx->geom_reg_vdm_context_store_task1);
	fw_cr_write64(CR_VDM_CONTEXT_STORE_TASK2, rctx->geom_reg_vdm_context_store_task2);
	fw_cr_write64(CR_VDM_CONTEXT_RESUME_TASK0, rctx->geom_reg_vdm_context_resume_task0);
	fw_cr_write64(CR_VDM_CONTEXT_RESUME_TASK1, rctx->geom_reg_vdm_context_resume_task1);
	fw_cr_write64(CR_VDM_CONTEXT_RESUME_TASK2, rctx->geom_reg_vdm_context_resume_task2);

	/* Step 10: VDM stream base, call stack pointer, and VDM_START (0xCF800400 = 1). */
	state_addr = ctx->context_state_addr;
	if (state_addr != 0U) {
		const volatile struct fw_geom_ctx_state *gstate =
			(const volatile struct fw_geom_ctx_state *)fw_resolve_fw_addr(state_addr);
		vdm_csp = gstate->geom_reg_vdm_call_stack_pointer_init;
	}
	fw_cr_write64(CR_VDM_CTRL_STREAM_BASE, cmd->regs.vdm_ctrl_stream_base);
	fw_cr_write64(CR_VDM_CALL_STACK_POINTER, vdm_csp);

	fw_pow_dm_start(PVR_FWIF_DM_GEOM);
	fw_cr_write32(CR_VDM_START, 1U);

	return 0;
}

int fw_geom_irq_complete(void)
{
	volatile struct fw_hwrtdata *hwrt;
	bool is_lastkick;

	if (!fw_geom_state.active)
		return 0;

	hwrt = fw_geom_state.hwrt;
	is_lastkick = fw_geom_state.is_lastkick;

	/* Step 2: Non-LASTKICK PM sync pulse. */
	if (!is_lastkick)
		fw_cr_pulse32(CR_PM_TA_NON_LAST_SYNC, 1U);

	/* Step 3: RTA active render target readback and RTC cache flush. */
	if (hwrt != NULL && hwrt->rtc_dev_addr != 0ULL) {
		uint32_t active_rts = fw_cr_read32(CR_TA_RTA_ACTIVE);
		uint32_t max_rts = hwrt->rta_ctl.max_rts;

		if (max_rts > 0U && active_rts > max_rts)
			active_rts = max_rts;
		hwrt->rta_ctl.active_render_targets = active_rts;
		fw_cr_pulse32(CR_TA_RTC_ENABLE, 2U);
		if (is_lastkick) {
			hwrt->rta_ctl.render_target_index = 0U;
			hwrt->rta_ctl.current_render_target = 0U;
		}
	}

	/* Step 4: Flush TPC cache (0xCF800C50 BIT(30)). */
	fw_cr_pulse32(CR_TE_TPC_FLUSH, CR_TE_TPC_FLUSH_BIT);

	/* Step 5: On LASTKICK, store PM ctx 0 and freelist state back to hwrt/freelists. */
	if (is_lastkick && hwrt != NULL) {
		fw_pm_store_all(hwrt, false);
		hwrt->state = ROGUE_FWIF_RTDATA_STATE_GEOM_FINISHED;
	}

	return fw_render_complete_common(&fw_geom_state, PVR_FWIF_DM_GEOM);
}

int fw_frag_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		 const volatile struct fw_cmd_frag *cmd, uint32_t next_off)
{
	volatile struct fw_memcontext *memctx;
	volatile struct fw_hwrtdata *hwrt = NULL;
	volatile struct fw_hwrtdata_common *common = NULL;
	uint32_t memctx_addr;
	uint32_t hwrt_addr;
	uint32_t active_rts = 1U;
	uint32_t rt_idx = 0U;
	bool is_last_rt;
	uint32_t rgn_stride_bytes = 0U;
	uint64_t zls_addr;
	uint64_t sls_addr;
	uint32_t isp_ctl;
	uint32_t tiles_in_flight;
	uint32_t pixelmerge;
	uint32_t last_rt_u32;
	uint32_t i;
	uint32_t mrt;

	if (!fw_pow_can_schedule() || fw_frag_state.active || ctx == NULL || cmd == NULL)
		return -1;

	memctx_addr = ctx->fw_mem_context_fw_addr;
	if (memctx_addr == 0U)
		return -1;

	memctx = (volatile struct fw_memcontext *)fw_resolve_fw_addr(memctx_addr);
	if (fw_bif_activate_memctx(memctx, memctx_addr, PVR_FWIF_DM_FRAG) < 0)
		return -1;

	hwrt_addr = cmd->cmd_shared.hwrt_data_fw_addr;
	if (hwrt_addr != 0U) {
		uint32_t common_addr;
		uint32_t hw_active_rts;

		hwrt = (volatile struct fw_hwrtdata *)fw_resolve_fw_addr(hwrt_addr);
		hwrt->state = ROGUE_FWIF_RTDATA_STATE_KICK_FRAG;
		fw_pm_load_freelists(hwrt, true);
		fw_pm_load_context(hwrt, true);
		common_addr = hwrt->hwrt_data_common_fw_addr;
		if (common_addr != 0U) {
			common = (volatile struct fw_hwrtdata_common *)fw_resolve_fw_addr(
				common_addr);
		}
		hw_active_rts = hwrt->rta_ctl.active_render_targets;
		if (hw_active_rts > 0U)
			active_rts = hw_active_rts;
		rt_idx = hwrt->rta_ctl.render_target_index;
		hwrt->rta_ctl.current_render_target = rt_idx;
	}

	is_last_rt = (rt_idx + 1U >= active_rts);
	zls_addr = cmd->regs.isp_zload_store_base;
	sls_addr = cmd->regs.isp_stencil_load_store_base;

	fw_frag_state.ctx = ctx;
	fw_frag_state.ctx_fw_addr = ctx_fw_addr;
	fw_frag_state.memctx = memctx;
	fw_frag_state.hwrt = hwrt;
	fw_frag_state.hwrt_fw_addr = hwrt_addr;
	fw_frag_state.next_read_offset = next_off;
	fw_frag_state.active = true;

	if (!is_last_rt || rt_idx != 0U) {
		uint32_t zls_stride = cmd->zls_stride;
		uint32_t sls_stride = cmd->sls_stride;

		if (common != NULL)
			rgn_stride_bytes = ((common->rgn_header_size * 6U) + 4095U) & ~4095U;
		fw_frag_state.rgn_header_stride_bytes = rgn_stride_bytes;
		fw_frag_state.zls_base = zls_addr;
		fw_frag_state.zls_stride = zls_stride;
		fw_frag_state.sls_base = sls_addr;
		fw_frag_state.sls_stride = sls_stride;
		if (rt_idx != 0U) {
			zls_addr += (uint64_t)rt_idx * (uint64_t)zls_stride;
			sls_addr += (uint64_t)rt_idx * (uint64_t)sls_stride;
		}
	}

	/* Step 4: USC registers (broadcast 0xCFA00000). */
	fw_cr_bcast_write32(CR_USC_PIXEL_OUTPUT_CTRL, cmd->regs.usc_pixel_output_ctrl);
	for (i = 0U; i < 4U; i++)
		fw_cr_bcast_write32(CR_USC_CLEAR_REGISTER_BASE + i * 8U,
				    cmd->regs.usc_clear_register[i]);
	fw_cr_bcast_write32(CR_USC_VIEW_IDX_FRAG, cmd->regs.view_idx & 0xFFU);

	/* Step 5: ISP region, screen, AA, scissor, and depth-bias registers. */
	if (hwrt != NULL) {
		uint64_t rgn_addr = hwrt->rgn_header_dev_addr;
		if (rt_idx != 0U)
			rgn_addr += (uint64_t)rt_idx * (uint64_t)rgn_stride_bytes;
		fw_cr_bcast_write64(CR_ISP_RGN_BASE, rgn_addr);
	}
	if (common != NULL) {
		fw_cr_bcast_write32(CR_PBE_SCREEN, common->screen_pixel_max);
		fw_cr_bcast_write32(CR_ISP_MTILE_SIZE, common->isp_mtile_size);
		fw_cr_bcast_write64(CR_ISP_MULTISAMPLECTL, common->multi_sample_ctl);
	}
	fw_cr_bcast_write64(CR_ISP_SCISSOR_BASE, cmd->regs.isp_scissor_base);
	fw_cr_bcast_write64(CR_ISP_DBIAS_BASE, cmd->regs.isp_dbias_base);
	fw_cr_bcast_write32(CR_ISP_BGOBJDEPTH, cmd->regs.isp_bgobjdepth);
	fw_cr_bcast_write32(CR_ISP_AA, cmd->regs.isp_aa);
	if (common != NULL)
		fw_cr_bcast_write32(CR_ISP_RGN_STRIDE, common->rgn_header_size);
	fw_cr_bcast_write32(CR_ISP_RENDER, 0U);
	fw_cr_bcast_write32(CR_ISP_RGN, 0U);
	fw_cr_bcast_write64(CR_ISP_RENDER_ORIGIN, 0ULL);

	/* Step 6: Event Pixel PDS registers (0x0618 = 0x80, 0x0620 = DATA, 0x0628 = INFO). */
	fw_cr_bcast_write32(CR_EVENT_PIXEL_PDS_CODE, CR_EVENT_PIXEL_PDS_CODE_3D_CONST);
	fw_cr_bcast_write32(CR_EVENT_PIXEL_PDS_DATA, cmd->regs.event_pixel_pds_data);
	fw_cr_bcast_write32(CR_EVENT_PIXEL_PDS_INFO, cmd->regs.event_pixel_pds_info);

	/* Step 7: PBE MRT registers (mrt = 0..7); skip already-zeroed unused MRTs. */
	for (mrt = 0U; mrt < 8U; mrt++)
		fw_pbe_write_mrt(mrt, cmd->regs.pbe_word[mrt][0], cmd->regs.pbe_word[mrt][1]);

	/* Step 8: TPU, ISP control, ZLS, pixel-merge, and PDS background registers. */
	fw_cr_bcast_write64(CR_TPU_BORDER_COLOUR_TABLE_PDM, cmd->regs.tpu_border_colour_table);
	isp_ctl = cmd->regs.isp_ctl;
	tiles_in_flight = ((isp_ctl >> 12) & 0xFU) + 1U;
	if (tiles_in_flight > 6U)
		tiles_in_flight = 6U;
	fw_cr_bcast_write32(CR_ISP_TILES_IN_FLIGHT, tiles_in_flight);
	fw_cr_bcast_write64(CR_ISP_ZLSCTL, cmd->regs.isp_zlsctl);
	fw_cr_bcast_write32(CR_ISP_CTL, isp_ctl);
	fw_cr_bcast_write32(CR_ISP_BGOBJVALS, cmd->regs.isp_bgobjvals);
	fw_cr_bcast_write64(CR_ISP_ZLOAD_BASE, zls_addr);
	fw_cr_bcast_write64(CR_ISP_ZSTORE_BASE, zls_addr);
	fw_cr_bcast_write64(CR_ISP_STENCIL_LOAD_BASE, sls_addr);
	fw_cr_bcast_write64(CR_ISP_STENCIL_STORE_BASE, sls_addr);
	pixelmerge = ((cmd->flags & ROGUE_FRAG_FLAGS_DISABLE_PIXELMERGE) != 0U) ? 127U : 31U;
	fw_cr_bcast_write32(CR_PDS_PIXELMERGE_CTRL, pixelmerge);
	fw_cr_bcast_write64(CR_PDS_BGND0_BASE, cmd->regs.pds_bgnd[0]);
	fw_cr_bcast_write64(CR_PDS_BGND1_BASE, cmd->regs.pds_bgnd[1]);
	fw_cr_bcast_write64(CR_PDS_BGND3_SIZEINFO, cmd->regs.pds_bgnd[2]);

	/* Step 9: PM 3D control registers and ISP_START_RENDER (0xCFA00F00 = 1). */
	last_rt_u32 = is_last_rt ? 1U : 0U;
	fw_cr_bcast_write32(CR_PM_3D_CTRL3, last_rt_u32);
	if (hwrt != NULL)
		fw_cr_bcast_write32(CR_PM_3D_RTA_IDX, rt_idx);
	fw_cr_write32(CR_PM_3D_START, last_rt_u32);
	fw_cr_write32(CR_PM_3D_CTRL0, 0U);
	fw_cr_write32(CR_PM_3D_CTRL2, 0U);
	fw_cr_write32(CR_PM_3D_CTRL1, 0U);

	fw_pow_dm_start(PVR_FWIF_DM_FRAG);
	fw_cr_bcast_write32(CR_ISP_START_RENDER, 1U);

	return 0;
}

int fw_tq3d_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		 const volatile struct fw_cmd_transfer *cmd, uint32_t next_off)
{
	volatile struct fw_memcontext *memctx;
	const volatile uint64_t *pbe;
	uint32_t memctx_addr;
	uint32_t isp_ctl;
	uint32_t tiles_in_flight;
	uint32_t mrt;

	if (!fw_pow_can_schedule() || fw_frag_state.active || ctx == NULL || cmd == NULL)
		return -1;

	memctx_addr = ctx->fw_mem_context_fw_addr;
	if (memctx_addr == 0U)
		return -1;

	memctx = (volatile struct fw_memcontext *)fw_resolve_fw_addr(memctx_addr);
	if (fw_bif_activate_memctx(memctx, memctx_addr, PVR_FWIF_DM_FRAG) < 0)
		return -1;

	fw_frag_state.ctx = ctx;
	fw_frag_state.ctx_fw_addr = ctx_fw_addr;
	fw_frag_state.memctx = memctx;
	fw_frag_state.hwrt = NULL;
	fw_frag_state.hwrt_fw_addr = 0U;
	fw_frag_state.next_read_offset = next_off;
	fw_frag_state.active = true;

	/* Broadcast 0xCFA00000 registers from cmd_transfer->regs (Section 5.2). */
	fw_cr_bcast_write32(CR_USC_PIXEL_OUTPUT_CTRL, cmd->regs.usc_pixel_output_ctrl);
	fw_cr_bcast_write32(CR_USC_CLEAR_REGISTER_BASE + 0U, cmd->regs.usc_clear_register0);
	fw_cr_bcast_write32(CR_USC_CLEAR_REGISTER_BASE + 8U, cmd->regs.usc_clear_register1);
	fw_cr_bcast_write32(CR_USC_CLEAR_REGISTER_BASE + 16U, cmd->regs.usc_clear_register2);
	fw_cr_bcast_write32(CR_USC_CLEAR_REGISTER_BASE + 24U, cmd->regs.usc_clear_register3);

	fw_cr_bcast_write32(CR_PBE_SCREEN, cmd->regs.frag_screen);
	fw_cr_bcast_write32(CR_ISP_MTILE_SIZE, cmd->regs.isp_mtile_size);
	fw_cr_bcast_write64(CR_ISP_RGN_BASE, cmd->regs.isp_mtile_base);
	fw_cr_bcast_write32(CR_ISP_RGN_STRIDE, 0U);
	fw_cr_bcast_write32(CR_ISP_RENDER, cmd->regs.isp_render);
	fw_cr_bcast_write32(CR_ISP_RGN, cmd->regs.isp_rgn);
	fw_cr_bcast_write64(CR_ISP_RENDER_ORIGIN, (uint64_t)cmd->regs.isp_render_origin);
	isp_ctl = cmd->regs.isp_ctl;
	tiles_in_flight = ((isp_ctl >> 12) & 0xFU) + 1U;
	if (tiles_in_flight > 6U)
		tiles_in_flight = 6U;
	fw_cr_bcast_write32(CR_ISP_TILES_IN_FLIGHT, tiles_in_flight);
	fw_cr_bcast_write32(CR_ISP_CTL, isp_ctl);
	fw_cr_bcast_write32(CR_ISP_AA, cmd->regs.isp_aa);
	fw_cr_bcast_write32(CR_ISP_BGOBJVALS, cmd->regs.isp_bgobjvals);
	fw_cr_bcast_write64(CR_ISP_MULTISAMPLECTL, 0x8888888888888888ULL);
	fw_cr_bcast_write64(CR_ISP_ZLSCTL, 0ULL);

	fw_cr_bcast_write64(CR_PDS_BGND0_BASE, cmd->regs.pds_bgnd0_base);
	fw_cr_bcast_write64(CR_PDS_BGND1_BASE, cmd->regs.pds_bgnd1_base);
	fw_cr_bcast_write64(CR_PDS_BGND3_SIZEINFO, cmd->regs.pds_bgnd3_sizeinfo);

	fw_cr_bcast_write32(CR_EVENT_PIXEL_PDS_CODE, cmd->regs.event_pixel_pds_code);
	fw_cr_bcast_write32(CR_EVENT_PIXEL_PDS_DATA, cmd->regs.event_pixel_pds_data);
	fw_cr_bcast_write32(CR_EVENT_PIXEL_PDS_INFO, cmd->regs.event_pixel_pds_info);

	pbe = cmd->regs.pbe_wordx_mrty;
	for (mrt = 0U; mrt < 3U; mrt++, pbe += 3)
		fw_pbe_write_mrt(mrt, pbe[0], pbe[1]);

	fw_cr_bcast_write32(CR_PM_3D_CTRL3, 0U);

	/* Start transfer render (0xCFA00F00 = 1). */
	fw_pow_dm_start(PVR_FWIF_DM_FRAG);
	fw_cr_bcast_write32(CR_ISP_START_RENDER, 1U);

	return 0;
}

int fw_frag_irq_complete(void)
{
	volatile struct fw_hwrtdata *hwrt;

	if (!fw_frag_state.active)
		return 0;

	hwrt = fw_frag_state.hwrt;
	if (hwrt != NULL) {
		uint32_t hw_active_rts = hwrt->rta_ctl.active_render_targets;
		uint32_t active_rts = (hw_active_rts > 0U) ? hw_active_rts : 1U;
		uint32_t next_rt = hwrt->rta_ctl.render_target_index + 1U;

		/* Multi-layer GS RTA continuation: re-kick next layer without finishing CCCB. */
		if (next_rt < active_rts) {
			uint32_t last_rt_u32 = (next_rt + 1U >= active_rts) ? 1U : 0U;
			uint64_t zls_addr = fw_frag_state.zls_base +
					    (uint64_t)next_rt * (uint64_t)fw_frag_state.zls_stride;
			uint64_t sls_addr = fw_frag_state.sls_base +
					    (uint64_t)next_rt * (uint64_t)fw_frag_state.sls_stride;

			fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_FRAG_RENDER_DONE);
			hwrt->rta_ctl.render_target_index = next_rt;
			hwrt->rta_ctl.current_render_target = next_rt;

			fw_cr_bcast_write64(
				CR_ISP_RGN_BASE,
				hwrt->rgn_header_dev_addr +
					(uint64_t)next_rt *
						(uint64_t)fw_frag_state.rgn_header_stride_bytes);
			fw_cr_bcast_write64(CR_ISP_ZLOAD_BASE, zls_addr);
			fw_cr_bcast_write64(CR_ISP_ZSTORE_BASE, zls_addr);
			fw_cr_bcast_write64(CR_ISP_STENCIL_LOAD_BASE, sls_addr);
			fw_cr_bcast_write64(CR_ISP_STENCIL_STORE_BASE, sls_addr);
			fw_cr_bcast_write32(CR_PM_3D_RTA_IDX, next_rt);
			fw_cr_bcast_write32(CR_PM_3D_CTRL3, last_rt_u32);
			fw_cr_write32(CR_PM_3D_START, last_rt_u32);
			fw_cr_bcast_write32(CR_ISP_START_RENDER, 1U);
			return 0;
		}

		fw_cr_poll32_set(CR_EVENT_STATUS, CR_EVENT_STATUS_PM_3D_MEM_FREE);
		fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_STATUS_PM_3D_MEM_FREE);
		fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_FRAG_RENDER_DONE);
		hwrt->rta_ctl.render_target_index = 0U;
		hwrt->rta_ctl.current_render_target = 0U;
		fw_pm_store_all(hwrt, true);
		hwrt->state = ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED;
	} else {
		fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_FRAG_RENDER_DONE);
	}

	return fw_render_complete_common(&fw_frag_state, PVR_FWIF_DM_FRAG);
}

void fw_render_hwr_abort(uint32_t dm)
{
	struct fw_active_render *st = NULL;

	if (dm == PVR_FWIF_DM_GEOM) {
		st = &fw_geom_state;
	} else if (dm == PVR_FWIF_DM_FRAG) {
		st = &fw_frag_state;
		fw_pbe_dirty_mask = 0U;
	}

	if (st == NULL || !st->active)
		return;

	if (st->ctx != NULL) {
		volatile struct fw_cccb_ctl *ctl =
			(volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(st->ctx->ccbctl_fw_addr);
		ctl->read_offset = st->next_read_offset;
	}
	if (st->hwrt != NULL)
		st->hwrt->state = ROGUE_FWIF_RTDATA_STATE_HWR;
	fw_bif_deactivate_memctx(st->memctx, dm);
	st->active = false;
	st->ctx = NULL;
	st->ctx_fw_addr = 0U;
	st->memctx = NULL;
	st->hwrt = NULL;
	st->hwrt_fw_addr = 0U;
}

/* Strong overrides for CCCB, IRQ, BGCTX pending frag, and CLEANUP hooks. */
int fw_cccb_handle_render_cmd(uint32_t cmd_type, volatile struct fw_commoncontext *ctx,
			      uint32_t ctx_fw_addr, const volatile uint8_t *payload,
			      uint32_t next_off)
{
	if (cmd_type == ROGUE_FWIF_CCB_CMD_TYPE_GEOM) {
		const volatile struct fw_cmd_geom *cmd =
			(const volatile struct fw_cmd_geom *)payload;
		if (fw_geom_kick(ctx, ctx_fw_addr, cmd, next_off) != 0)
			return FW_CCCB_BUSY;
		return FW_CCCB_RUNNING;
	}

	if (cmd_type == ROGUE_FWIF_CCB_CMD_TYPE_FRAG) {
		const volatile struct fw_cmd_frag *cmd =
			(const volatile struct fw_cmd_frag *)payload;
		if (fw_frag_kick(ctx, ctx_fw_addr, cmd, next_off) != 0)
			return FW_CCCB_BUSY;
		return FW_CCCB_RUNNING;
	}

	if (cmd_type == ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D) {
		const volatile struct fw_cmd_transfer *cmd =
			(const volatile struct fw_cmd_transfer *)payload;
		if (fw_tq3d_kick(ctx, ctx_fw_addr, cmd, next_off) != 0)
			return FW_CCCB_BUSY;
		return FW_CCCB_RUNNING;
	}

	return -1;
}

int fw_render_irq_dm_hook(uint32_t dm, uint32_t dm_status)
{
	if (dm == PVR_FWIF_DM_GEOM && (dm_status & CR_EVENT_STATUS_TA_FINISHED) != 0U)
		return fw_geom_irq_complete();

	if (dm == PVR_FWIF_DM_FRAG && (dm_status & CR_EVENT_STATUS_PIXELBE_END) != 0U)
		return fw_frag_irq_complete();

	return 0;
}

static bool hwrt_uses_freelist(volatile struct fw_hwrtdata *hwrt, uint32_t fl_addr)
{
	if (hwrt == NULL || fl_addr == 0U)
		return false;
	return (hwrt->freelists_fw_addr[0] == fl_addr || hwrt->freelists_fw_addr[1] == fl_addr);
}

int fw_render_cleanup_busy(uint32_t cleanup_type, uint32_t resource_fw_addr)
{
	if (cleanup_type == ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT) {
		if ((fw_geom_state.active && fw_geom_state.ctx_fw_addr == resource_fw_addr) ||
		    (fw_frag_state.active && fw_frag_state.ctx_fw_addr == resource_fw_addr)) {
			return -1;
		}
	} else if (cleanup_type == ROGUE_FWIF_CLEANUP_HWRTDATA) {
		if ((fw_geom_state.active && fw_geom_state.hwrt_fw_addr == resource_fw_addr) ||
		    (fw_frag_state.active && fw_frag_state.hwrt_fw_addr == resource_fw_addr)) {
			return -1;
		}
	} else if (cleanup_type == ROGUE_FWIF_CLEANUP_FREELIST) {
		if ((fw_geom_state.active && hwrt_uses_freelist(fw_geom_state.hwrt, resource_fw_addr)) ||
		    (fw_frag_state.active && hwrt_uses_freelist(fw_frag_state.hwrt, resource_fw_addr))) {
			return -1;
		}
	}
	return 0;
}

void fw_render_register_pending_frag(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr)
{
	fw_pending_frag_ctx = ctx;
	fw_pending_frag_ctx_addr = ctx_fw_addr;
}

void fw_render_poll_pending(void)
{
	if (fw_pending_frag_ctx != NULL && !fw_frag_state.active) {
		volatile struct fw_commoncontext *ctx = fw_pending_frag_ctx;
		uint32_t addr = fw_pending_frag_ctx_addr;
		int rc = fw_cccb_process(ctx, addr);

		if (rc == FW_CCCB_RUNNING || rc == FW_CCCB_IDLE) {
			fw_pending_frag_ctx = NULL;
			fw_pending_frag_ctx_addr = 0U;
		}
	}
}
