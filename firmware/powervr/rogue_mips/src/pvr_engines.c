/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BXM-4-64 MC1, BVNC 36.56.104.183) Hardware Execution Engines
 */

#include <stddef.h>
#include <libregpu/lgpu_abi.h>
#include "pvr_engines.h"
#include "pvr_regs.h"

#define PVR_ENG_POLL_MAX 100000U

static inline uint64_t pvr_cr_read64(uint32_t off)
{
	uint64_t lo = (uint64_t)pvr_cr_read32(off);
	uint64_t hi = (uint64_t)pvr_cr_read32(off + 4U);

	return lo | (hi << 32);
}

static int eng_poll32_zero(uint32_t reg_off, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < PVR_ENG_POLL_MAX; i++) {
		if ((pvr_cr_read32(reg_off) & mask) == 0U)
			return 0;
	}
	return -(int)LGPU_ERR_TIMEOUT;
}

static int eng_poll32_any(uint32_t reg_off, uint32_t mask, uint32_t *out_status)
{
	uint32_t i;

	for (i = 0U; i < PVR_ENG_POLL_MAX; i++) {
		uint32_t val = pvr_cr_read32(reg_off);

		if ((val & mask) != 0U) {
			if (out_status != NULL)
				*out_status = val;
			return 0;
		}
	}
	return -(int)LGPU_ERR_TIMEOUT;
}

static void eng_flush_caches(void)
{
	pvr_cr_write32(PVR_CR_USC_CACHE_INVAL, 1U);
	pvr_cr_write32(PVR_CR_PDS_CACHE_INVAL, 1U);
	pvr_cr_write32(PVR_CR_TPU_CACHE_INVAL, 1U);
	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_SLC_CTRL_FLUSH_INVAL, PVR_SLC_FLUSH_ALL);
	(void)eng_poll32_zero(PVR_CR_SLC_CTRL_FLUSH_INVAL, PVR_SLC_FLUSH_ALL);
	pvr_mem_barrier();
}

static void pm_load_freelists(const struct pvr_pm_state *pm, bool is_frag)
{
	const struct pvr_pm_freelist *lfl = &pm->local_fl;
	const struct pvr_pm_freelist *gfl = &pm->global_fl;

	pvr_cr_write64(PVR_CR_PM_CTX_CTRL,
		       is_frag ? PVR_PM_CTX_CTRL_FRAG_VAL : PVR_PM_CTX_CTRL_GEOM_VAL);

	if (lfl->current_dev_addr != 0ULL) {
		uint64_t alloc = ((uint64_t)lfl->allocated_mmu_page_count << 32) |
				 (uint64_t)lfl->allocated_page_count;

		if (!is_frag) {
			pvr_cr_write64(PVR_CR_PM_LOCAL_FL_BASE_CTX0, lfl->current_dev_addr);
			pvr_cr_write64(PVR_CR_PM_LOCAL_FL_STACK_TOP_CTX0,
				       (uint64_t)lfl->current_stack_top << 32);
			pvr_cr_write64(PVR_CR_PM_LOCAL_FL_ALLOC_CTX0, alloc);
			pvr_cr_write32(PVR_CR_PM_LOCAL_FL_LOAD_CTX0, 1U);
			(void)eng_poll32_zero(PVR_CR_PM_LOCAL_FL_LOAD_CTX0, 1U);
		} else {
			pvr_cr_write64(PVR_CR_PM_LOCAL_FL_BASE_CTX1, lfl->current_dev_addr);
			pvr_cr_write64(PVR_CR_PM_LOCAL_FL_STACK_TOP_CTX1,
				       (uint64_t)lfl->current_stack_top << 22);
			pvr_cr_write64(PVR_CR_PM_LOCAL_FL_ALLOC_CTX1, alloc);
			pvr_cr_write32(PVR_CR_PM_LOCAL_FL_LOAD_CTX1, 1U);
			(void)eng_poll32_zero(PVR_CR_PM_LOCAL_FL_LOAD_CTX1, 1U);
		}
	}

	if (gfl->current_dev_addr != 0ULL) {
		uint64_t alloc = ((uint64_t)gfl->allocated_mmu_page_count << 32) |
				 (uint64_t)gfl->allocated_page_count;

		if (!is_frag) {
			pvr_cr_write64(PVR_CR_PM_GLOBAL_FL_BASE_CTX0, gfl->current_dev_addr);
			pvr_cr_write32(PVR_CR_PM_GLOBAL_FL_STACK_TOP_CTX0, gfl->current_stack_top);
			pvr_cr_write64(PVR_CR_PM_GLOBAL_FL_ALLOC_CTX0, alloc);
			pvr_cr_write32(PVR_CR_PM_GLOBAL_FL_LOAD_CTX0, 1U);
			(void)eng_poll32_zero(PVR_CR_PM_GLOBAL_FL_LOAD_CTX0, 1U);
		} else {
			pvr_cr_write64(PVR_CR_PM_GLOBAL_FL_BASE_CTX1, gfl->current_dev_addr);
			pvr_cr_write32(PVR_CR_PM_GLOBAL_FL_STACK_TOP_CTX1, gfl->current_stack_top);
			pvr_cr_write64(PVR_CR_PM_GLOBAL_FL_ALLOC_CTX1, alloc);
			pvr_cr_write32(PVR_CR_PM_GLOBAL_FL_LOAD_CTX1, 1U);
			(void)eng_poll32_zero(PVR_CR_PM_GLOBAL_FL_LOAD_CTX1, 1U);
		}
	}

	pvr_cr_write32(PVR_CR_PM_FL_ENABLE, PVR_PM_FL_ENABLE_BOTH);
}

static void pm_load_context(const struct pvr_pm_state *pm, bool is_frag, bool is_firstkick)
{
	pvr_cr_write32(PVR_CR_BIFPM_CTRL_INVAL, 1U);
	(void)eng_poll32_zero(PVR_CR_BIFPM_CTRL_INVAL, 1U);

	if (!is_frag) {
		pvr_cr_write64(PVR_CR_PM_MLIST_BASE_CTX0, pm->mlist_dev_addr);
		pvr_cr_write64(PVR_CR_BIFPM_CAT_BASE_VCE0, pm->vce_cat_base);
		pvr_cr_write64(PVR_CR_BIFPM_CAT_BASE_TE0, pm->te_cat_base);
		pvr_cr_write64(PVR_CR_BIFPM_CAT_BASE_ALIST0, pm->alist_cat_base);

		if (!is_firstkick) {
			pvr_cr_write32(PVR_CR_PM_MLIST_STACK_PTR_CTX0, pm->mlist_stack_ptr);
			pvr_cr_write64(PVR_CR_PM_ALIST_STACK_PTR_CTX0, pm->alist_stack_ptr);
			pvr_cr_write32(PVR_CR_PM_MLIST_LOAD, 1U);
			(void)eng_poll32_zero(PVR_CR_PM_MLIST_LOAD, 1U);
			pvr_cr_write32(PVR_CR_PM_ALIST_LOAD, 1U);
			(void)eng_poll32_zero(PVR_CR_PM_ALIST_LOAD, 1U);
		}
	} else {
		pvr_cr_write64(PVR_CR_PM_MLIST_BASE_CTX1, pm->mlist_dev_addr);
		pvr_cr_write64(PVR_CR_BIFPM_CAT_BASE_VCE1, pm->vce_cat_base);
		pvr_cr_write64(PVR_CR_BIFPM_CAT_BASE_TE1, pm->te_cat_base);
		pvr_cr_write64(PVR_CR_BIFPM_CAT_BASE_ALIST1, pm->alist_cat_base);

		pvr_cr_write32(PVR_CR_PM_MLIST_STACK_PTR_CTX1, pm->mlist_stack_ptr);
		pvr_cr_write64(PVR_CR_PM_ALIST_STACK_PTR_CTX1, pm->alist_stack_ptr);
		pvr_cr_write32(PVR_CR_PM_MLIST_LOAD, 1U);
		(void)eng_poll32_zero(PVR_CR_PM_MLIST_LOAD, 1U);
		pvr_cr_write32(PVR_CR_PM_ALIST_LOAD, 1U);
		(void)eng_poll32_zero(PVR_CR_PM_ALIST_LOAD, 1U);
	}
}

static void pm_store_context(struct pvr_pm_state *pm, bool is_frag)
{
	if (!is_frag) {
		pm->mlist_stack_ptr = pvr_cr_read32(PVR_CR_PM_MLIST_STACK_PTR_STORE);
		pm->alist_stack_ptr = pvr_cr_read64(PVR_CR_PM_ALIST_STACK_PTR_STORE);
		pm->vce_cat_base = pvr_cr_read64(PVR_CR_BIFPM_CAT_BASE_VCE0);
		pm->te_cat_base = pvr_cr_read64(PVR_CR_BIFPM_CAT_BASE_TE0);
		pm->alist_cat_base = pvr_cr_read64(PVR_CR_BIFPM_CAT_BASE_ALIST0);
	} else {
		pm->mlist_stack_ptr = pvr_cr_read32(PVR_CR_PM_MLIST_STACK_PTR_STORE_CTX1);
		pm->alist_stack_ptr = pvr_cr_read64(PVR_CR_PM_ALIST_STACK_PTR_STORE_CTX1);
		pm->vce_cat_base = pvr_cr_read64(PVR_CR_BIFPM_CAT_BASE_VCE1);
		pm->te_cat_base = pvr_cr_read64(PVR_CR_BIFPM_CAT_BASE_TE1);
		pm->alist_cat_base = pvr_cr_read64(PVR_CR_BIFPM_CAT_BASE_ALIST1);
	}
}

static void pm_store_freelists(struct pvr_pm_state *pm, bool is_frag)
{
	if (pm->local_fl.current_dev_addr != 0ULL) {
		if (!is_frag) {
			pm->local_fl.current_stack_top =
				pvr_cr_read32(PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX0);
			pm->local_fl.allocated_page_count =
				pvr_cr_read32(PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX0);
			pm->local_fl.allocated_mmu_page_count =
				pvr_cr_read32(PVR_CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX0);
		} else {
			pm->local_fl.current_stack_top =
				pvr_cr_read32(PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1);
			pm->local_fl.allocated_page_count =
				pvr_cr_read32(PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1);
			pm->local_fl.allocated_mmu_page_count =
				pvr_cr_read32(PVR_CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX1);
		}
	}

	if (pm->global_fl.current_dev_addr != 0ULL) {
		if (!is_frag) {
			pm->global_fl.current_stack_top =
				pvr_cr_read32(PVR_CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX0);
			pm->global_fl.allocated_page_count =
				pvr_cr_read32(PVR_CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX0);
			pm->global_fl.allocated_mmu_page_count =
				pvr_cr_read32(PVR_CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX0);
		} else {
			pm->global_fl.current_stack_top =
				pvr_cr_read32(PVR_CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX1);
			pm->global_fl.allocated_page_count =
				pvr_cr_read32(PVR_CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX1);
			pm->global_fl.allocated_mmu_page_count =
				pvr_cr_read32(PVR_CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX1);
		}
	}
}

int pvr_engine_kick_cdm(const struct pvr_cdm_job *job)
{
	int rc;

	if (job == NULL || job->ctrl_stream_base == 0ULL)
		return -(int)LGPU_ERR_INVAL;

	pvr_cr_write64(PVR_CR_CDM_CTRL_STREAM_BASE, job->ctrl_stream_base);
	pvr_cr_write32(PVR_CR_CDM_MAX_INSTANCES, job->max_instances);
	pvr_cr_write64(PVR_CR_TPU_BORDER_COLOUR_TABLE_CDM, job->tpu_border_colour_table);
	pvr_cr_write64(PVR_CR_CDM_CONTEXT_STATE_BASE, job->context_state_base);
	pvr_cr_write32(PVR_CR_TPU_TAG_CDM_CTRL, job->tpu_tag_cdm_ctrl);
	pvr_cr_write64(PVR_CR_CDM_CONTEXT_PDS0, job->context_pds0);
	pvr_cr_write32(PVR_CR_CDM_CONTEXT_PDS1, job->context_pds1);
	pvr_cr_write64(PVR_CR_CDM_TERMINATE_PDS, job->terminate_pds);
	pvr_cr_write32(PVR_CR_CDM_TERMINATE_PDS1, job->terminate_pds1);
	pvr_cr_write64(PVR_CR_CDM_CONTEXT_LOAD_PDS0, job->load_pds0);
	pvr_cr_write32(PVR_CR_CDM_CONTEXT_LOAD_PDS1, job->load_pds1);
	pvr_mem_barrier();

	if ((job->flags & PVR_CDM_FLAG_RESUME) != 0U)
		pvr_cr_write32(PVR_CR_CDM_RESUME, 1U);
	else
		pvr_cr_write32(PVR_CR_CDM_START, 1U);

	rc = eng_poll32_any(PVR_CR_EVENT_STATUS, PVR_ENG_EVT_CDM_FINISHED, NULL);
	if (rc != 0)
		return rc;

	pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_CDM_FINISHED);
	eng_flush_caches();
	return 0;
}

int pvr_engine_kick_tq3d(const struct pvr_tq3d_job *job)
{
	uint32_t tiles_in_flight;
	uint32_t i;
	int rc;

	if (job == NULL)
		return -(int)LGPU_ERR_INVAL;

	pvr_cr_write32(PVR_CR_USC_PIXEL_OUTPUT_CTRL, job->usc_pixel_output_ctrl);
	for (i = 0U; i < 4U; i++)
		pvr_cr_write32(PVR_CR_USC_CLEAR_REGISTER_BASE + i * 8U,
			       job->usc_clear_register[i]);

	pvr_cr_write32(PVR_CR_PBE_SCREEN, job->frag_screen);
	pvr_cr_write32(PVR_CR_ISP_MTILE_SIZE, job->isp_mtile_size);
	pvr_cr_write64(PVR_CR_ISP_RGN_BASE, job->isp_mtile_base);
	pvr_cr_write32(PVR_CR_ISP_RGN_STRIDE, job->isp_rgn_stride);
	pvr_cr_write32(PVR_CR_ISP_RENDER, job->isp_render);
	pvr_cr_write32(PVR_CR_ISP_RGN, job->isp_rgn);
	pvr_cr_write64(PVR_CR_ISP_RENDER_ORIGIN, job->isp_render_origin);

	tiles_in_flight = ((job->isp_ctl >> 12) & 0xFU) + 1U;
	if (tiles_in_flight > 6U)
		tiles_in_flight = 6U;
	pvr_cr_write32(PVR_CR_ISP_TILES_IN_FLIGHT, tiles_in_flight);

	pvr_cr_write32(PVR_CR_ISP_CTL, job->isp_ctl);
	pvr_cr_write32(PVR_CR_ISP_AA, job->isp_aa);
	pvr_cr_write32(PVR_CR_ISP_BGOBJVALS, job->isp_bgobjvals);
	pvr_cr_write64(PVR_CR_ISP_MULTISAMPLECTL, 0x8888888888888888ULL);
	pvr_cr_write64(PVR_CR_ISP_ZLSCTL, 0ULL);

	pvr_cr_write64(PVR_CR_PDS_BGND0_BASE, job->pds_bgnd0_base);
	pvr_cr_write64(PVR_CR_PDS_BGND1_BASE, job->pds_bgnd1_base);
	pvr_cr_write64(PVR_CR_PDS_BGND3_SIZEINFO, job->pds_bgnd3_sizeinfo);

	pvr_cr_write32(PVR_CR_EVENT_PIXEL_PDS_CODE, job->event_pixel_pds_code);
	pvr_cr_write32(PVR_CR_EVENT_PIXEL_PDS_DATA, job->event_pixel_pds_data);
	pvr_cr_write32(PVR_CR_EVENT_PIXEL_PDS_INFO, job->event_pixel_pds_info);

	for (i = 0U; i < 3U; i++) {
		pvr_cr_write64(PVR_CR_PBE_WORD0_BASE + i * 8U, job->pbe_word0[i]);
		pvr_cr_write64(PVR_CR_PBE_WORD1_BASE + i * 8U, job->pbe_word1[i]);
	}

	/* Bypass PM for 2D transfer renders. */
	pvr_cr_write32(PVR_CR_PM_3D_CTRL3, 0U);
	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_ISP_START_RENDER, 1U);

	rc = eng_poll32_any(PVR_CR_EVENT_STATUS, PVR_ENG_EVT_PIXELBE_END, NULL);
	if (rc != 0)
		return rc;

	pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_FRAG_RENDER_DONE);
	eng_flush_caches();
	return 0;
}

int pvr_engine_kick_geom(const struct pvr_3d_job *job, struct pvr_pm_state *pm)
{
	bool is_firstkick;
	bool is_lastkick;
	uint32_t evt_status = 0U;
	int rc;

	if (job == NULL || pm == NULL || job->vdm_ctrl_stream_base == 0ULL)
		return -(int)LGPU_ERR_INVAL;

	is_firstkick = (job->geom_flags & PVR_GEOM_FLAG_FIRSTKICK) != 0U;
	is_lastkick = (job->geom_flags & PVR_GEOM_FLAG_LASTKICK) != 0U;

	/* Load PM ctx 0 freelists and context state. */
	pm_load_freelists(pm, false);
	pm_load_context(pm, false, is_firstkick);

	/* Program VHEAP table and reset or resume PM stacks. */
	pvr_cr_write64(PVR_CR_PM_VHEAP_TABLE, pm->vheap_table_dev_addr);
	if (is_firstkick) {
		pvr_cr_write32(PVR_CR_PM_VHEAP_RESET, 1U);
		(void)eng_poll32_zero(PVR_CR_PM_VHEAP_RESET, 1U);
		pvr_cr_write64(PVR_CR_PM_CTX_CTRL, PVR_PM_CTX_CTRL_GEOM_VAL);
		pvr_cr_write32(PVR_CR_PM_ALIST_RESET, 1U);
		pvr_cr_write32(PVR_CR_PM_MLIST_RESET, 1U);
	} else {
		pvr_cr_write32(PVR_CR_PM_VHEAP_RESUME, 1U);
		(void)eng_poll32_zero(PVR_CR_PM_VHEAP_RESUME, 1U);
	}

	/* Program PPP, TE, TPU, and USC geometry registers. */
	pvr_cr_write32(PVR_CR_PPP_CTRL, job->ppp_ctrl);
	pvr_cr_write32(PVR_CR_PPP_SCREEN, job->screen_pixel_max);
	pvr_cr_write64(PVR_CR_PPP_MULTISAMPLECTL, job->multi_sample_ctl);
	pvr_cr_write32(PVR_CR_TE_PSG, job->te_psg);
	pvr_cr_write64(PVR_CR_TE_PSGREGION_ADDR, job->rgn_header_dev_addr);
	pvr_cr_write64(PVR_CR_TE_TPC_ADDR, job->tail_ptrs_dev_addr);
	pvr_cr_write32(PVR_CR_TE_AA, job->te_aa);
	pvr_cr_write32(PVR_CR_TE_MTILE1, job->te_mtile1);
	pvr_cr_write32(PVR_CR_TE_MTILE2, job->te_mtile2);
	pvr_cr_write32(PVR_CR_TE_SCREEN, job->te_screen);
	pvr_cr_write32(PVR_CR_TE_MTILE_STRIDE, job->te_mtile_stride);
	pvr_cr_write32(PVR_CR_USC_VIEW_IDX_GEOM, job->geom_view_idx & 0xFFU);
	pvr_cr_write64(PVR_CR_TPU_BORDER_COLOUR_TABLE_VDM, job->geom_tpu_border_colour_table);

	/* Program RTA / RTC registers. */
	if (job->rtc_dev_addr == 0ULL) {
		pvr_cr_write32(PVR_CR_TA_RTA_MODE, is_firstkick ? 1U : 3U);
		pvr_cr_write32(PVR_CR_TA_RTA_ACTIVE, 0U);
		pvr_cr_write64(PVR_CR_TA_RTC_ADDR_BASE, 0ULL);
		pvr_cr_write32(PVR_CR_TA_RTC_ENABLE, 1U);
		pvr_cr_write32(PVR_CR_TA_RTA_ACTIVE, 0U);
	} else {
		pvr_cr_write64(PVR_CR_TA_RTC_ADDR_BASE, job->rtc_dev_addr);
		pvr_cr_write32(PVR_CR_TE_TPC_STRIDE, job->te_tpc_stride);
		pvr_cr_write32(PVR_CR_TA_RTA_MODE, 0U);
		pvr_cr_write32(PVR_CR_TA_RTC_ENABLE, 1U);
		pvr_cr_write32(PVR_CR_TA_RTA_ACTIVE, is_firstkick ? 0U : pm->rta_active_targets);
	}

	/* USC geometry control and FIRSTKICK TPC clear. */
	pvr_cr_write32(PVR_CR_USC_GEOM_CTRL, 0U);
	pvr_cr_write32(PVR_CR_USC_GEOM_CTRL, 0U);
	if (is_firstkick) {
		pvr_cr_write32(PVR_CR_TE_TPC_CLEAR, 1U);
		(void)eng_poll32_zero(PVR_CR_TE_TPC_CLEAR, 1U);
	}

	/* VDM context switch tasks and stream base. */
	pvr_cr_write64(PVR_CR_VDM_CONTEXT_STORE_TASK0, job->vdm_store_task[0]);
	pvr_cr_write64(PVR_CR_VDM_CONTEXT_STORE_TASK1, job->vdm_store_task[1]);
	pvr_cr_write64(PVR_CR_VDM_CONTEXT_STORE_TASK2, job->vdm_store_task[2]);
	pvr_cr_write64(PVR_CR_VDM_CONTEXT_RESUME_TASK0, job->vdm_resume_task[0]);
	pvr_cr_write64(PVR_CR_VDM_CONTEXT_RESUME_TASK1, job->vdm_resume_task[1]);
	pvr_cr_write64(PVR_CR_VDM_CONTEXT_RESUME_TASK2, job->vdm_resume_task[2]);
	pvr_cr_write64(PVR_CR_VDM_CTRL_STREAM_BASE, job->vdm_ctrl_stream_base);
	pvr_cr_write64(PVR_CR_VDM_CALL_STACK_POINTER, job->vdm_call_stack_pointer);
	pvr_mem_barrier();

	if ((job->geom_flags & PVR_GEOM_FLAG_RESUME) != 0U)
		pvr_cr_write32(PVR_CR_VDM_CONTEXT_LOAD, 1U);
	else
		pvr_cr_write32(PVR_CR_VDM_START, 1U);

	rc = eng_poll32_any(PVR_CR_EVENT_STATUS,
			    PVR_ENG_EVT_TA_FINISHED | PVR_ENG_EVT_PM_OUT_OF_MEMORY,
			    &evt_status);
	if (rc != 0)
		return rc;

	if ((evt_status & PVR_ENG_EVT_PM_OUT_OF_MEMORY) != 0U)
		return -(int)LGPU_ERR_NOMEM;

	pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_TA_FINISHED);

	if (!is_lastkick) {
		pvr_cr_write32(PVR_CR_PM_TA_NON_LAST_SYNC, 1U);
		(void)eng_poll32_zero(PVR_CR_PM_TA_NON_LAST_SYNC, 1U);
	}

	pvr_cr_write32(PVR_CR_TE_TPC_FLUSH, PVR_TE_TPC_FLUSH_BIT);
	(void)eng_poll32_zero(PVR_CR_TE_TPC_FLUSH, PVR_TE_TPC_FLUSH_BIT);

	if (is_lastkick) {
		pm_store_context(pm, false);
		pm_store_freelists(pm, false);
	}

	eng_flush_caches();
	return 0;
}

int pvr_engine_kick_frag(const struct pvr_3d_job *job, struct pvr_pm_state *pm)
{
	uint32_t tiles_in_flight;
	uint32_t pixelmerge;
	uint32_t i;
	int rc;

	if (job == NULL || pm == NULL)
		return -(int)LGPU_ERR_INVAL;

	/* Load PM ctx 1 freelists and context state. */
	pm_load_freelists(pm, true);
	pm_load_context(pm, true, false);

	/* USC output and clear registers. */
	pvr_cr_write32(PVR_CR_USC_PIXEL_OUTPUT_CTRL, job->usc_pixel_output_ctrl);
	for (i = 0U; i < 4U; i++)
		pvr_cr_write32(PVR_CR_USC_CLEAR_REGISTER_BASE + i * 8U,
			       job->usc_clear_register[i]);
	pvr_cr_write32(PVR_CR_USC_VIEW_IDX_FRAG, job->frag_view_idx & 0xFFU);

	/* ISP region, screen, AA, scissor, and depth-bias registers. */
	pvr_cr_write64(PVR_CR_ISP_RGN_BASE, job->rgn_header_dev_addr);
	pvr_cr_write32(PVR_CR_PBE_SCREEN, job->screen_pixel_max);
	pvr_cr_write32(PVR_CR_ISP_MTILE_SIZE, job->isp_mtile_size);
	pvr_cr_write64(PVR_CR_ISP_MULTISAMPLECTL, job->multi_sample_ctl);
	pvr_cr_write64(PVR_CR_ISP_SCISSOR_BASE, job->isp_scissor_base);
	pvr_cr_write64(PVR_CR_ISP_DBIAS_BASE, job->isp_dbias_base);
	pvr_cr_write32(PVR_CR_ISP_BGOBJDEPTH, job->isp_bgobjdepth);
	pvr_cr_write32(PVR_CR_ISP_AA, job->isp_aa);
	pvr_cr_write32(PVR_CR_ISP_RGN_STRIDE, job->rgn_header_size);
	pvr_cr_write32(PVR_CR_ISP_RENDER, 0U);
	pvr_cr_write32(PVR_CR_ISP_RGN, 0U);
	pvr_cr_write64(PVR_CR_ISP_RENDER_ORIGIN, 0ULL);

	/* Event Pixel PDS registers. */
	pvr_cr_write32(PVR_CR_EVENT_PIXEL_PDS_CODE, PVR_EVENT_PIXEL_PDS_CODE_3D_CONST);
	pvr_cr_write32(PVR_CR_EVENT_PIXEL_PDS_DATA, job->event_pixel_pds_data);
	pvr_cr_write32(PVR_CR_EVENT_PIXEL_PDS_INFO, job->event_pixel_pds_info);

	/* PBE MRT registers (mrt = 0..7). */
	for (i = 0U; i < 8U; i++) {
		pvr_cr_write64(PVR_CR_PBE_WORD0_BASE + i * 8U, job->pbe_word0[i]);
		pvr_cr_write64(PVR_CR_PBE_WORD1_BASE + i * 8U, job->pbe_word1[i]);
	}

	/* TPU, ISP control, ZLS, pixel-merge, and PDS background registers. */
	pvr_cr_write64(PVR_CR_TPU_BORDER_COLOUR_TABLE_PDM, job->frag_tpu_border_colour_table);
	tiles_in_flight = ((job->isp_ctl >> 12) & 0xFU) + 1U;
	if (tiles_in_flight > 6U)
		tiles_in_flight = 6U;
	pvr_cr_write32(PVR_CR_ISP_TILES_IN_FLIGHT, tiles_in_flight);
	pvr_cr_write64(PVR_CR_ISP_ZLSCTL, job->isp_zlsctl);
	pvr_cr_write32(PVR_CR_ISP_CTL, job->isp_ctl);
	pvr_cr_write32(PVR_CR_ISP_BGOBJVALS, job->isp_bgobjvals);
	pvr_cr_write64(PVR_CR_ISP_ZLOAD_BASE, job->isp_zload_store_base);
	pvr_cr_write64(PVR_CR_ISP_ZSTORE_BASE, job->isp_zload_store_base);
	pvr_cr_write64(PVR_CR_ISP_STENCIL_LOAD_BASE, job->isp_stencil_load_store_base);
	pvr_cr_write64(PVR_CR_ISP_STENCIL_STORE_BASE, job->isp_stencil_load_store_base);
	pixelmerge = ((job->frag_flags & PVR_FRAG_FLAG_DISABLE_PIXELMERGE) != 0U) ? 127U : 31U;
	pvr_cr_write32(PVR_CR_PDS_PIXELMERGE_CTRL, pixelmerge);
	pvr_cr_write64(PVR_CR_PDS_BGND0_BASE, job->pds_bgnd[0]);
	pvr_cr_write64(PVR_CR_PDS_BGND1_BASE, job->pds_bgnd[1]);
	pvr_cr_write64(PVR_CR_PDS_BGND3_SIZEINFO, job->pds_bgnd[2]);

	/* PM 3D control registers and ISP render kickoff. */
	pvr_cr_write32(PVR_CR_PM_3D_CTRL3, 1U);
	pvr_cr_write32(PVR_CR_PM_3D_RTA_IDX, pm->rta_index);
	pvr_cr_write32(PVR_CR_PM_3D_START, 1U);
	pvr_cr_write32(PVR_CR_PM_3D_CTRL0, 0U);
	pvr_cr_write32(PVR_CR_PM_3D_CTRL2, 0U);
	pvr_cr_write32(PVR_CR_PM_3D_CTRL1, 0U);
	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_ISP_START_RENDER, 1U);

	/* Wait for PixelBE render completion and PM 3D memory recycling. */
	rc = eng_poll32_any(PVR_CR_EVENT_STATUS, PVR_ENG_EVT_PIXELBE_END, NULL);
	if (rc != 0)
		return rc;

	rc = eng_poll32_any(PVR_CR_EVENT_STATUS, PVR_ENG_EVT_PM_3D_MEM_FREE, NULL);
	if (rc != 0)
		return rc;

	pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_PM_3D_MEM_FREE);
	pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_FRAG_RENDER_DONE);

	/* Save PM ctx 1 context and recycled freelist state back. */
	pm_store_context(pm, true);
	pm_store_freelists(pm, true);

	eng_flush_caches();
	return 0;
}

int pvr_engine_freelist_grow(struct pvr_pm_freelist *fl, uint32_t add_pages,
			     uint64_t new_dev_addr)
{
	uint64_t alloc;

	if (fl == NULL || add_pages == 0U)
		return -(int)LGPU_ERR_INVAL;

	if (add_pages > fl->max_pages || fl->current_pages > fl->max_pages - add_pages)
		return -(int)LGPU_ERR_NOMEM;

	fl->current_pages += add_pages;
	fl->current_stack_top += add_pages;
	if (new_dev_addr != 0ULL)
		fl->current_dev_addr = new_dev_addr;

	alloc = ((uint64_t)fl->allocated_mmu_page_count << 32) |
		(uint64_t)fl->allocated_page_count;

	pvr_cr_write64(PVR_CR_PM_LOCAL_FL_BASE_CTX0, fl->current_dev_addr);
	pvr_cr_write64(PVR_CR_PM_LOCAL_FL_STACK_TOP_CTX0,
		       (uint64_t)fl->current_stack_top << 32);
	pvr_cr_write64(PVR_CR_PM_LOCAL_FL_ALLOC_CTX0, alloc);
	pvr_cr_write32(PVR_CR_PM_LOCAL_FL_LOAD_CTX0, 1U);
	(void)eng_poll32_zero(PVR_CR_PM_LOCAL_FL_LOAD_CTX0, 1U);

	pvr_cr_write32(PVR_CR_BIFPM_CTRL_INVAL, 1U);
	(void)eng_poll32_zero(PVR_CR_BIFPM_CTRL_INVAL, 1U);
	pvr_mem_barrier();

	return 0;
}

int pvr_engine_handle_pm_oom(const struct pvr_3d_job *pr_job,
			     struct pvr_pm_state *pm,
			     uint32_t grow_pages,
			     uint64_t new_fl_dev_addr)
{
	int rc;

	if (pm == NULL)
		return -(int)LGPU_ERR_INVAL;

	pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_PM_OUT_OF_MEMORY);
	pm->oom_count++;

	/* Attempt dynamic freelist grow before falling back to partial render (SPM). */
	if (grow_pages > 0U &&
	    grow_pages <= pm->local_fl.max_pages &&
	    pm->local_fl.current_pages <= pm->local_fl.max_pages - grow_pages) {
		rc = pvr_engine_freelist_grow(&pm->local_fl, grow_pages, new_fl_dev_addr);
		if (rc == 0)
			return PVR_OOM_GROWN;
	}

	if (pr_job == NULL)
		return -(int)LGPU_ERR_NOMEM;

	/* Save stalled geometry PM ctx 0 state, flush partial render, and reload ctx 0. */
	pm_store_context(pm, false);
	pm_store_freelists(pm, false);

	rc = pvr_engine_kick_frag(pr_job, pm);
	if (rc != 0)
		return rc;

	pm->partial_render_count++;

	pm_load_freelists(pm, false);
	pm_load_context(pm, false, false);
	return PVR_OOM_PARTIAL_RENDERED;
}

int pvr_engine_preempt_vdm(uint64_t *saved_csp)
{
	uint32_t status = 0U;
	int rc;

	pvr_cr_write32(PVR_CR_VDM_CONTEXT_STORE_START, 1U);
	rc = eng_poll32_any(PVR_CR_VDM_CONTEXT_STORE_STATUS,
			    PVR_CSTORE_STATUS_COMPLETE, &status);
	if (rc != 0)
		return rc;

	if (saved_csp != NULL)
		*saved_csp = pvr_cr_read64(PVR_CR_VDM_CALL_STACK_POINTER);

	if ((pvr_cr_read32(PVR_CR_EVENT_STATUS) & PVR_ENG_EVT_TA_TERMINATE) != 0U)
		pvr_cr_write32(PVR_CR_EVENT_CLEAR, PVR_ENG_EVT_TA_TERMINATE);

	return ((status & PVR_CSTORE_STATUS_NEED_RESUME) != 0U) ? 1 : 0;
}

int pvr_engine_resume_vdm(uint64_t saved_csp)
{
	pvr_cr_write64(PVR_CR_VDM_CALL_STACK_POINTER, saved_csp);
	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_VDM_CONTEXT_LOAD, 1U);
	return 0;
}

int pvr_engine_preempt_cdm(uint64_t context_state_base)
{
	uint32_t status = 0U;
	int rc;

	if (context_state_base != 0ULL)
		pvr_cr_write64(PVR_CR_CDM_CONTEXT_STATE_BASE, context_state_base);

	pvr_cr_write32(PVR_CR_CDM_CONTEXT_STORE_START, 1U);
	rc = eng_poll32_any(PVR_CR_CDM_CONTEXT_STORE_STATUS,
			    PVR_CSTORE_STATUS_COMPLETE, &status);
	if (rc != 0)
		return rc;

	return ((status & PVR_CSTORE_STATUS_NEED_RESUME) != 0U) ? 1 : 0;
}

int pvr_engine_resume_cdm(uint64_t context_state_base)
{
	if (context_state_base != 0ULL)
		pvr_cr_write64(PVR_CR_CDM_CONTEXT_STATE_BASE, context_state_base);

	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_CDM_RESUME, 1U);
	return 0;
}
