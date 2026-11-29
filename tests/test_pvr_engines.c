/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host unit tests (E01..E06) for PowerVR Rogue MIPS (BXM-4-64 MC1)
 * Hardware Pipeline Init and Execution Engines (pvr_hw_init + pvr_engines).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libregpu/lgpu_abi.h>
#include "pvr_regs.h"
#include "pvr_hw_init.h"
#include "pvr_engines.h"

#define MOCK_REG_BYTES 0x8000U

static uint32_t mock_regs[MOCK_REG_BYTES / 4U];
static uint32_t mock_write_count;
static uint32_t mock_slc_invals;
static uint32_t mock_bif_invals;
static uint32_t mock_bifpm_invals;
static uint32_t mock_cdm_starts;
static uint32_t mock_cdm_resumes;
static uint32_t mock_vdm_starts;
static uint32_t mock_vdm_loads;
static uint32_t mock_isp_starts;
static uint32_t mock_pm_fl_loads_ctx0;
static uint32_t mock_pm_fl_loads_ctx1;
static uint32_t mock_vdm_cstore_starts;
static uint32_t mock_cdm_cstore_starts;

static bool mock_inject_geom_oom;
static bool mock_cstore_need_resume;

static void mock_reset(void)
{
	memset(mock_regs, 0, sizeof(mock_regs));
	mock_write_count = 0U;
	mock_slc_invals = 0U;
	mock_bif_invals = 0U;
	mock_bifpm_invals = 0U;
	mock_cdm_starts = 0U;
	mock_cdm_resumes = 0U;
	mock_vdm_starts = 0U;
	mock_vdm_loads = 0U;
	mock_isp_starts = 0U;
	mock_pm_fl_loads_ctx0 = 0U;
	mock_pm_fl_loads_ctx1 = 0U;
	mock_vdm_cstore_starts = 0U;
	mock_cdm_cstore_starts = 0U;
	mock_inject_geom_oom = false;
	mock_cstore_need_resume = true;
}

static uint64_t mock_read64_raw(uint32_t off)
{
	uint64_t lo = (uint64_t)mock_regs[off / 4U];
	uint64_t hi = (uint64_t)mock_regs[(off / 4U) + 1U];

	return lo | (hi << 32);
}

static void mock_write64_raw(uint32_t off, uint64_t val)
{
	mock_regs[off / 4U] = (uint32_t)(val & 0xFFFFFFFFULL);
	mock_regs[(off / 4U) + 1U] = (uint32_t)(val >> 32);
}

void pvr_mock_write32(uint32_t off, uint32_t val)
{
	assert(off < MOCK_REG_BYTES);
	mock_regs[off / 4U] = val;
	mock_write_count++;

	/* Self-clearing init/flush/load pulses. */
	if (off == PVR_CR_SLC_CTRL_FLUSH_INVAL) {
		mock_slc_invals++;
		mock_regs[off / 4U] = 0U;
		mock_regs[PVR_CR_SLC_STATUS0 / 4U] &= ~PVR_SLC_STATUS0_PENDING;
	} else if (off == PVR_CR_BIF_CTRL_INVAL) {
		mock_bif_invals++;
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_BIFPM_CTRL_INVAL) {
		mock_bifpm_invals++;
		mock_regs[off / 4U] = 0U;
	} else if (off == 0x4068U || off == 0x0CD8U ||
		   off == PVR_CR_PM_VHEAP_RESET || off == PVR_CR_PM_VHEAP_RESUME ||
		   off == PVR_CR_PM_MLIST_LOAD || off == PVR_CR_PM_ALIST_LOAD ||
		   off == PVR_CR_PM_TA_NON_LAST_SYNC ||
		   off == PVR_CR_TE_TPC_CLEAR || off == PVR_CR_TE_TPC_FLUSH) {
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_PM_LOCAL_FL_LOAD_CTX0 || off == PVR_CR_PM_GLOBAL_FL_LOAD_CTX0) {
		mock_pm_fl_loads_ctx0++;
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_PM_LOCAL_FL_LOAD_CTX1 || off == PVR_CR_PM_GLOBAL_FL_LOAD_CTX1) {
		mock_pm_fl_loads_ctx1++;
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_CDM_START && val == 1U) {
		mock_cdm_starts++;
		mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_CDM_FINISHED;
	} else if (off == PVR_CR_CDM_RESUME && val == 1U) {
		mock_cdm_resumes++;
		mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_CDM_FINISHED;
	} else if (off == PVR_CR_VDM_START && val == 1U) {
		mock_vdm_starts++;
		if (mock_inject_geom_oom)
			mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_PM_OUT_OF_MEMORY;
		else
			mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_TA_FINISHED;
	} else if (off == PVR_CR_VDM_CONTEXT_LOAD && val == 1U) {
		mock_vdm_loads++;
		mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_TA_FINISHED;
	} else if (off == PVR_CR_ISP_START_RENDER && val == 1U) {
		mock_isp_starts++;
		mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_PIXELBE_END;
		if (mock_regs[PVR_CR_PM_3D_CTRL3 / 4U] == 1U)
			mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_PM_3D_MEM_FREE;
	} else if (off == PVR_CR_VDM_CONTEXT_STORE_START && val == 1U) {
		mock_vdm_cstore_starts++;
		mock_regs[PVR_CR_VDM_CONTEXT_STORE_STATUS / 4U] =
			PVR_CSTORE_STATUS_COMPLETE |
			(mock_cstore_need_resume ? PVR_CSTORE_STATUS_NEED_RESUME : 0U);
		mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_TA_TERMINATE;
	} else if (off == PVR_CR_CDM_CONTEXT_STORE_START && val == 1U) {
		mock_cdm_cstore_starts++;
		mock_regs[PVR_CR_CDM_CONTEXT_STORE_STATUS / 4U] =
			PVR_CSTORE_STATUS_COMPLETE |
			(mock_cstore_need_resume ? PVR_CSTORE_STATUS_NEED_RESUME : 0U);
	} else if (off == PVR_CR_EVENT_CLEAR) {
		mock_regs[PVR_CR_EVENT_STATUS / 4U] &= ~val;
	}
}

void pvr_mock_write64(uint32_t off, uint64_t val)
{
	pvr_mock_write32(off, (uint32_t)(val & 0xFFFFFFFFULL));
	pvr_mock_write32(off + 4U, (uint32_t)(val >> 32));
}

uint32_t pvr_mock_read32(uint32_t off)
{
	assert(off < MOCK_REG_BYTES);
	return mock_regs[off / 4U];
}

void pvr_mock_barrier(void) {}

static void test_e01_hw_init(void)
{
	uint32_t i;

	mock_reset();
	pvr_gpu_set_exec_bases(0x0000000080001000ULL,
			       0x0000001000000000ULL,
			       0x0000002000000000ULL);
	pvr_gpu_hw_init();

	/* Exec base registers. */
	assert(mock_read64_raw(PVR_CR_BIF_FAULT_READ) == 0x0000000080001000ULL);
	assert(mock_read64_raw(PVR_CR_PDS_EXEC_BASE) == 0x0000001000000000ULL);
	assert(mock_read64_raw(PVR_CR_USC_CODE_BASE_VERTEX) == 0x0000002000000000ULL);
	assert(mock_read64_raw(PVR_CR_USC_CODE_BASE_PIXEL) == 0x0000002000000000ULL);
	assert(mock_read64_raw(PVR_CR_USC_CODE_BASE_COMPUTE) == 0x0000002000000000ULL);

	/* Dust enable & initial SLC/BIF/BIFPM invalidations. */
	assert(mock_regs[PVR_CR_DUST_ENABLE / 4U] == 1U);
	assert(mock_slc_invals == 1U);
	assert(mock_bif_invals == 1U);
	assert(mock_bifpm_invals == 1U);

	/* TPU/MCU base, PDS global, TPU tag control 0xA, PPP/ISP/PM defaults. */
	assert(mock_regs[0x18C0U / 4U] == 0x007FC000U);
	assert(mock_regs[0x18E0U / 4U] == 0x007FC000U);
	assert(mock_read64_raw(0x0600U) == 0x0080000094939300ULL);
	assert(mock_regs[0x4050U / 4U] == 0x00002000U);
	assert(mock_regs[0x17B8U / 4U] == 0x0000000AU);
	assert(mock_regs[0x1850U / 4U] == 0x0000000AU);
	assert(mock_regs[0x1858U / 4U] == 0x0000000AU);
	assert(mock_read64_raw(0x0C90U) == 0x3089705F3089705FULL);
	assert(mock_regs[0x1500U / 4U] == 128U);
	assert(mock_read64_raw(0x1710U) == 0x0000000090000000ULL);
	for (i = 0U; i < 8U; i++)
		assert(mock_read64_raw(0x15A0U + i * 8U) == 0ULL);
	assert(mock_read64_raw(0x0240U) == 0x0000008000000000ULL);
	assert(mock_read64_raw(0x1878U) == 0x0000002000000020ULL);
	assert(mock_write_count >= 80U);

	printf("[PASS] E01: pvr_gpu_hw_init() global pipeline defaults + invalidations (%u reg writes)\n",
	       mock_write_count);
}

static void test_e02_cdm_compute(void)
{
	struct pvr_cdm_job job;

	mock_reset();
	memset(&job, 0, sizeof(job));
	job.ctrl_stream_base = 0x0000000120000000ULL;
	job.max_instances = 16U;
	job.tpu_border_colour_table = 0x0000000120010000ULL;
	job.context_state_base = 0x0000000120020000ULL;
	job.tpu_tag_cdm_ctrl = 0x0000000AU;
	job.context_pds0 = 0x1111222233334444ULL;
	job.context_pds1 = 0x55556666U;
	job.terminate_pds = 0x777788889999AAAAULL;
	job.terminate_pds1 = 0xBBBBCCCCU;
	job.load_pds0 = 0xDDDDEEEEFFFF0000ULL;
	job.load_pds1 = 0x12345678U;

	assert(pvr_engine_kick_cdm(NULL) == -(int)LGPU_ERR_INVAL);
	assert(pvr_engine_kick_cdm(&job) == 0);

	assert(mock_read64_raw(PVR_CR_CDM_CTRL_STREAM_BASE) == job.ctrl_stream_base);
	assert(mock_regs[PVR_CR_CDM_MAX_INSTANCES / 4U] == 16U);
	assert(mock_read64_raw(PVR_CR_TPU_BORDER_COLOUR_TABLE_CDM) == job.tpu_border_colour_table);
	assert(mock_read64_raw(PVR_CR_CDM_CONTEXT_STATE_BASE) == job.context_state_base);
	assert(mock_regs[PVR_CR_TPU_TAG_CDM_CTRL / 4U] == 0x0AU);
	assert(mock_read64_raw(PVR_CR_CDM_CONTEXT_PDS0) == job.context_pds0);
	assert(mock_regs[PVR_CR_CDM_CONTEXT_PDS1 / 4U] == job.context_pds1);
	assert(mock_read64_raw(PVR_CR_CDM_TERMINATE_PDS) == job.terminate_pds);
	assert(mock_regs[PVR_CR_CDM_TERMINATE_PDS1 / 4U] == job.terminate_pds1);
	assert(mock_read64_raw(PVR_CR_CDM_CONTEXT_LOAD_PDS0) == job.load_pds0);
	assert(mock_regs[PVR_CR_CDM_CONTEXT_LOAD_PDS1 / 4U] == job.load_pds1);
	assert(mock_cdm_starts == 1U);
	assert(mock_cdm_resumes == 0U);
	assert((mock_regs[PVR_CR_EVENT_STATUS / 4U] & PVR_ENG_EVT_CDM_FINISHED) == 0U);
	assert(mock_slc_invals == 1U);

	printf("[PASS] E02: CDM compute register programming + kickoff + completion\n");
}

static void test_e03_tq3d_transfer(void)
{
	struct pvr_tq3d_job job;

	mock_reset();
	memset(&job, 0, sizeof(job));
	job.usc_pixel_output_ctrl = 0x00000010U;
	job.usc_clear_register[0] = 0xFF112233U;
	job.frag_screen = 0x0437077FU;
	job.isp_mtile_size = 0x0010001EU;
	job.isp_mtile_base = 0x0000000200000000ULL;
	job.isp_rgn_stride = 0x00000040U;
	job.isp_render = 0x00000001U;
	job.isp_rgn = 0x00000002U;
	job.isp_render_origin = 0x0000001000000020ULL;
	job.isp_ctl = (3U << 12) | 0x5U; /* tiles_in_flight = 3 + 1 = 4 */
	job.isp_aa = 0U;
	job.isp_bgobjvals = 0xCAFEBABEU;
	job.pds_bgnd0_base = 0x0000000210000000ULL;
	job.pds_bgnd1_base = 0x0000000210001000ULL;
	job.pds_bgnd3_sizeinfo = 0x0000000210002000ULL;
	job.event_pixel_pds_code = 0x00000080U;
	job.event_pixel_pds_data = 0x00001000U;
	job.event_pixel_pds_info = 0x00002000U;
	job.pbe_word0[0] = 0xAAAA000011112222ULL;
	job.pbe_word1[0] = 0xBBBB000033334444ULL;
	job.pbe_word0[1] = 0xCCCC000055556666ULL;
	job.pbe_word1[1] = 0xDDDD000077778888ULL;

	/* Pre-set PM_3D_CTRL3 to 1 to verify TQ_3D explicitly clears it to 0. */
	mock_regs[PVR_CR_PM_3D_CTRL3 / 4U] = 1U;

	assert(pvr_engine_kick_tq3d(&job) == 0);
	assert(mock_regs[PVR_CR_ISP_BGOBJVALS / 4U] == 0xCAFEBABEU);
	assert(mock_regs[PVR_CR_ISP_RENDER / 4U] == 0x00000001U);
	assert(mock_read64_raw(PVR_CR_ISP_RENDER_ORIGIN) == job.isp_render_origin);
	assert(mock_read64_raw(PVR_CR_ISP_RGN_BASE) == job.isp_mtile_base);
	assert(mock_regs[PVR_CR_ISP_RGN_STRIDE / 4U] == 0x00000040U);
	assert(mock_regs[PVR_CR_ISP_TILES_IN_FLIGHT / 4U] == 4U);
	assert(mock_read64_raw(PVR_CR_PDS_BGND0_BASE) == job.pds_bgnd0_base);
	assert(mock_read64_raw(PVR_CR_PDS_BGND1_BASE) == job.pds_bgnd1_base);
	assert(mock_read64_raw(PVR_CR_PDS_BGND3_SIZEINFO) == job.pds_bgnd3_sizeinfo);
	assert(mock_read64_raw(PVR_CR_PBE_WORD0_BASE) == job.pbe_word0[0]);
	assert(mock_read64_raw(PVR_CR_PBE_WORD1_BASE) == job.pbe_word1[0]);
	assert(mock_read64_raw(PVR_CR_PBE_WORD0_BASE + 8U) == job.pbe_word0[1]);
	assert(mock_read64_raw(PVR_CR_PBE_WORD1_BASE + 8U) == job.pbe_word1[1]);
	assert(mock_regs[PVR_CR_PM_3D_CTRL3 / 4U] == 0U);
	assert(mock_isp_starts == 1U);
	assert((mock_regs[PVR_CR_EVENT_STATUS / 4U] & PVR_ENG_EVT_PIXELBE_END) == 0U);

	printf("[PASS] E03: TQ_3D 2D transfer register programming + PM_3D_CTRL3==0 + kickoff\n");
}

static void init_sample_3d_job_and_pm(struct pvr_3d_job *job, struct pvr_pm_state *pm)
{
	memset(job, 0, sizeof(*job));
	memset(pm, 0, sizeof(*pm));

	pm->local_fl.base_dev_addr = 0x0000000300000000ULL;
	pm->local_fl.current_dev_addr = 0x0000000300000000ULL;
	pm->local_fl.current_stack_top = 128U;
	pm->local_fl.current_pages = 128U;
	pm->local_fl.max_pages = 256U;
	pm->local_fl.grow_pages = 64U;
	pm->local_fl.allocated_page_count = 16U;
	pm->local_fl.allocated_mmu_page_count = 4U;

	pm->global_fl.base_dev_addr = 0x0000000310000000ULL;
	pm->global_fl.current_dev_addr = 0x0000000310000000ULL;
	pm->global_fl.current_stack_top = 256U;
	pm->global_fl.current_pages = 256U;
	pm->global_fl.max_pages = 512U;
	pm->global_fl.grow_pages = 64U;

	pm->vheap_table_dev_addr = 0x0000000320000000ULL;
	pm->mlist_dev_addr = 0x0000000330000000ULL;
	pm->vce_cat_base = 0x0000000340000000ULL;
	pm->te_cat_base = 0x0000000350000000ULL;
	pm->alist_cat_base = 0x0000000360000000ULL;
	pm->rta_index = 2U;

	job->vdm_ctrl_stream_base = 0x0000000400000000ULL;
	job->vdm_call_stack_pointer = 0x0000000400010000ULL;
	job->vdm_store_task[0] = 0x1010ULL;
	job->vdm_store_task[1] = 0x2020ULL;
	job->vdm_store_task[2] = 0x3030ULL;
	job->vdm_resume_task[0] = 0x4040ULL;
	job->vdm_resume_task[1] = 0x5050ULL;
	job->vdm_resume_task[2] = 0x6060ULL;
	job->geom_tpu_border_colour_table = 0x0000000400020000ULL;
	job->ppp_ctrl = 0x00000005U;
	job->screen_pixel_max = 0x0437077FU;
	job->multi_sample_ctl = 0x8888888888888888ULL;
	job->te_psg = 0x00000001U;
	job->te_mtile1 = 0x00001000U;
	job->te_mtile2 = 0x00002000U;
	job->te_screen = 0x0021003BU;
	job->te_mtile_stride = 0x00000040U;
	job->rgn_header_dev_addr = 0x0000000410000000ULL;
	job->tail_ptrs_dev_addr = 0x0000000420000000ULL;
	job->geom_flags = PVR_GEOM_FLAG_FIRSTKICK | PVR_GEOM_FLAG_LASTKICK;

	job->usc_pixel_output_ctrl = 0x00000020U;
	job->isp_mtile_size = 0x0010001EU;
	job->rgn_header_size = 0x00000100U;
	job->isp_scissor_base = 0x0000000430000000ULL;
	job->isp_dbias_base = 0x0000000440000000ULL;
	job->isp_bgobjdepth = 0x3F800000U;
	job->isp_bgobjvals = 0x00000001U;
	job->isp_ctl = (5U << 12) | 0x3U; /* tiles_in_flight = 6 */
	job->isp_zlsctl = 0x0000000000000003ULL;
	job->isp_zload_store_base = 0x0000000450000000ULL;
	job->isp_stencil_load_store_base = 0x0000000460000000ULL;
	job->event_pixel_pds_data = 0x00003000U;
	job->event_pixel_pds_info = 0x00004000U;
	job->pbe_word0[0] = 0x0102030405060708ULL;
	job->pbe_word1[0] = 0x090A0B0C0D0E0F10ULL;
	job->frag_tpu_border_colour_table = 0x0000000470000000ULL;
	job->pds_bgnd[0] = 0x0000000480000000ULL;
	job->pds_bgnd[1] = 0x0000000480001000ULL;
	job->pds_bgnd[2] = 0x0000000480002000ULL;
}

static void test_e04_3d_geom_frag_pm(void)
{
	struct pvr_3d_job job;
	struct pvr_pm_state pm;

	mock_reset();
	init_sample_3d_job_and_pm(&job, &pm);

	/* Seed hardware PM ctx 0 store registers so LASTKICK save-back can be verified. */
	mock_regs[PVR_CR_PM_MLIST_STACK_PTR_STORE / 4U] = 0x44U;
	mock_write64_raw(PVR_CR_PM_ALIST_STACK_PTR_STORE, 0x0000000000000088ULL);
	mock_regs[PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX0 / 4U] = 96U;
	mock_regs[PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX0 / 4U] = 48U;
	mock_regs[PVR_CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX0 / 4U] = 6U;

	assert(pvr_engine_kick_geom(&job, &pm) == 0);
	assert(mock_vdm_starts == 1U);
	assert(mock_pm_fl_loads_ctx0 == 2U); /* local + global */
	assert(mock_read64_raw(PVR_CR_PM_VHEAP_TABLE) == pm.vheap_table_dev_addr);
	assert(mock_read64_raw(PVR_CR_VDM_CTRL_STREAM_BASE) == job.vdm_ctrl_stream_base);
	assert(mock_read64_raw(PVR_CR_VDM_CONTEXT_STORE_TASK0) == 0x1010ULL);
	assert(mock_read64_raw(PVR_CR_VDM_CONTEXT_RESUME_TASK2) == 0x6060ULL);
	assert(pm.mlist_stack_ptr == 0x44U);
	assert(pm.alist_stack_ptr == 0x88ULL);
	assert(pm.local_fl.current_stack_top == 96U);
	assert(pm.local_fl.allocated_page_count == 48U);
	assert(pm.local_fl.allocated_mmu_page_count == 6U);

	/* Seed hardware PM ctx 1 store registers simulating PM_3D_MEM_FREE recycling. */
	mock_regs[PVR_CR_PM_MLIST_STACK_PTR_STORE_CTX1 / 4U] = 0x00U;
	mock_write64_raw(PVR_CR_PM_ALIST_STACK_PTR_STORE_CTX1, 0x0000000000000000ULL);
	mock_regs[PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1 / 4U] = 128U;
	mock_regs[PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1 / 4U] = 0U;
	mock_regs[PVR_CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX1 / 4U] = 0U;

	assert(pvr_engine_kick_frag(&job, &pm) == 0);
	assert(mock_isp_starts == 1U);
	assert(mock_pm_fl_loads_ctx1 == 2U); /* local + global */
	assert(mock_regs[PVR_CR_PM_3D_CTRL3 / 4U] == 1U);
	assert(mock_regs[PVR_CR_PM_3D_RTA_IDX / 4U] == 2U);
	assert(mock_regs[PVR_CR_EVENT_PIXEL_PDS_CODE / 4U] == PVR_EVENT_PIXEL_PDS_CODE_3D_CONST);
	assert(mock_read64_raw(PVR_CR_ISP_ZLOAD_BASE) == job.isp_zload_store_base);
	assert(mock_read64_raw(PVR_CR_ISP_STENCIL_STORE_BASE) == job.isp_stencil_load_store_base);
	assert(mock_regs[PVR_CR_ISP_TILES_IN_FLIGHT / 4U] == 6U);
	assert(mock_regs[PVR_CR_PDS_PIXELMERGE_CTRL / 4U] == 31U);
	assert((mock_regs[PVR_CR_EVENT_STATUS / 4U] &
		(PVR_ENG_EVT_PIXELBE_END | PVR_ENG_EVT_PM_3D_MEM_FREE)) == 0U);

	/* Verify PM ctx 1 save-back after PM_3D_MEM_FREE recycling. */
	assert(pm.local_fl.current_stack_top == 128U);
	assert(pm.local_fl.allocated_page_count == 0U);
	assert(pm.local_fl.allocated_mmu_page_count == 0U);
	assert(pm.mlist_stack_ptr == 0U);

	printf("[PASS] E04: Full 3D GEOM + FRAG + PM freelist load/store + PM_3D_MEM_FREE recycling\n");
}

static void test_e05_pm_oom_spm_and_grow(void)
{
	struct pvr_3d_job job;
	struct pvr_pm_state pm;
	int rc;

	mock_reset();
	init_sample_3d_job_and_pm(&job, &pm);

	/* Case A: GEOM hits PM_OUT_OF_MEMORY -> grow freelist dynamically. */
	mock_inject_geom_oom = true;
	rc = pvr_engine_kick_geom(&job, &pm);
	assert(rc == -(int)LGPU_ERR_NOMEM);
	assert((mock_regs[PVR_CR_EVENT_STATUS / 4U] & PVR_ENG_EVT_PM_OUT_OF_MEMORY) != 0U);

	rc = pvr_engine_handle_pm_oom(&job, &pm, 64U, 0x0000000300040000ULL);
	assert(rc == PVR_OOM_GROWN);
	assert(pm.oom_count == 1U);
	assert(pm.partial_render_count == 0U);
	assert(pm.local_fl.current_pages == 192U);
	assert(pm.local_fl.current_stack_top == 192U);
	assert(pm.local_fl.current_dev_addr == 0x0000000300040000ULL);
	assert((mock_regs[PVR_CR_EVENT_STATUS / 4U] & PVR_ENG_EVT_PM_OUT_OF_MEMORY) == 0U);

	/* Case B: Freelist at max_pages -> OOM triggers Partial Render (SPM) flush. */
	pm.local_fl.current_pages = pm.local_fl.max_pages;
	mock_regs[PVR_CR_EVENT_STATUS / 4U] |= PVR_ENG_EVT_PM_OUT_OF_MEMORY;
	mock_regs[PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1 / 4U] = 256U;
	mock_regs[PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1 / 4U] = 0U;

	rc = pvr_engine_handle_pm_oom(&job, &pm, 64U, 0ULL);
	assert(rc == PVR_OOM_PARTIAL_RENDERED);
	assert(pm.oom_count == 2U);
	assert(pm.partial_render_count == 1U);
	assert(mock_isp_starts == 1U);
	assert(pm.local_fl.current_stack_top == 256U);
	assert(pm.local_fl.allocated_page_count == 0U);

	printf("[PASS] E05: PM OOM dynamic freelist grow + Partial Render (SPM) flush\n");
}

static void test_e06_preemption_vdm_cdm(void)
{
	uint64_t saved_csp = 0ULL;
	int rc;

	mock_reset();
	mock_cstore_need_resume = true;
	mock_write64_raw(PVR_CR_VDM_CALL_STACK_POINTER, 0x000000050000ABCDULL);

	/* Preempt in-flight VDM geometry job. */
	rc = pvr_engine_preempt_vdm(&saved_csp);
	assert(rc == 1);
	assert(mock_vdm_cstore_starts == 1U);
	assert(saved_csp == 0x000000050000ABCDULL);
	assert((mock_regs[PVR_CR_EVENT_STATUS / 4U] & PVR_ENG_EVT_TA_TERMINATE) == 0U);

	/* Resume preempted VDM geometry job. */
	mock_write64_raw(PVR_CR_VDM_CALL_STACK_POINTER, 0ULL);
	assert(pvr_engine_resume_vdm(saved_csp) == 0);
	assert(mock_read64_raw(PVR_CR_VDM_CALL_STACK_POINTER) == saved_csp);
	assert(mock_vdm_loads == 1U);

	/* Preempt in-flight CDM compute job. */
	rc = pvr_engine_preempt_cdm(0x0000000600008000ULL);
	assert(rc == 1);
	assert(mock_cdm_cstore_starts == 1U);
	assert(mock_read64_raw(PVR_CR_CDM_CONTEXT_STATE_BASE) == 0x0000000600008000ULL);

	/* Resume preempted CDM compute job via CDM_RESUME (not CDM_START). */
	assert(pvr_engine_resume_cdm(0x0000000600008000ULL) == 0);
	assert(mock_cdm_resumes == 1U);
	assert(mock_cdm_starts == 0U);

	printf("[PASS] E06: Mid-job VDM & CDM preemption context store + resume\n");
}

int main(void)
{
	test_e01_hw_init();
	test_e02_cdm_compute();
	test_e03_tq3d_transfer();
	test_e04_3d_geom_frag_pm();
	test_e05_pm_oom_spm_and_grow();
	test_e06_preemption_vdm_cdm();
	printf("ALL 6 POWERVR ENGINE TESTS PASSED.\n");
	return 0;
}
