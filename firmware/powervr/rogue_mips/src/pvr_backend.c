/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BXM-4-64 MC1) Backend for LibreGPU Control-Plane ABI v1.0
 */

#include "pvr_backend.h"
#include "pvr_regs.h"
#ifndef LGPU_HOST_TEST
#include "pvr_hw_init.h"
#include "pvr_engines.h"
#endif

#ifndef LGPU_VERSION_MAJOR
#define LGPU_VERSION_MAJOR 1U
#endif
#ifndef LGPU_VERSION_MINOR
#define LGPU_VERSION_MINOR 0U
#endif
#ifndef LGPU_VERSION_PATCH
#define LGPU_VERSION_PATCH 0U
#endif

#ifndef LGPU_PVR_BVNC_B
#define LGPU_PVR_BVNC_B 36ULL
#endif
#ifndef LGPU_PVR_BVNC_V
#define LGPU_PVR_BVNC_V 56ULL
#endif
#ifndef LGPU_PVR_BVNC_N
#define LGPU_PVR_BVNC_N 104ULL
#endif
#ifndef LGPU_PVR_BVNC_C
#define LGPU_PVR_BVNC_C 183ULL
#endif
#ifndef LGPU_PVR_NUM_CLUSTERS
#define LGPU_PVR_NUM_CLUSTERS 1U
#endif
#ifndef LGPU_PVR_SLC_KB
#define LGPU_PVR_SLC_KB 64U
#endif

#define PVR_CAT_BASE_SLOTS  8U
#define PVR_POLL_MAX_ITERS  100000U

/* BIF catalog base index register (routes GEOM/FRAG/CDM/2D DMs to CAT_BASE[0..7]). */
#define PVR_CR_BIF_CAT_BASE_INDEX       0x1240U
#define PVR_BIF_CAT_BASE_INDEX_GEOM_SH  0U
#define PVR_BIF_CAT_BASE_INDEX_FRAG_SH  8U
#define PVR_BIF_CAT_BASE_INDEX_CDM_SH   16U
#define PVR_BIF_CAT_BASE_INDEX_2D_SH    24U

struct pvr_vm_slot {
	uint64_t pgd_pa;
	uint16_t vm_id;
	uint8_t  valid;
};

static struct pvr_vm_slot pvr_slots[PVR_CAT_BASE_SLOTS];
static uint64_t pvr_pm_vce_cat_pa;
static uint64_t pvr_pm_te_cat_pa;
static uint64_t pvr_pm_alist_cat_pa;

#ifndef LGPU_HOST_TEST
#define PVR_PM_LFL_VA                   0xF000000000ULL
#define PVR_PM_GFL_VA                   0xF000001000ULL
#define PVR_PM_FL_PAGES                 512U

#define PVR_CR_MIPS_ADDR_REMAP4_CFG1    0x0848U
#define PVR_CR_MIPS_ADDR_REMAP4_CFG2    0x0850U
#define PVR_REMAP4_PHYS_BASE            0x1FC20000ULL
#define PVR_REMAP4_VA_BASE              0xBFC20000U
#define PVR_REMAP4_PAGE_MASK            0x000000FFFFFFF000ULL
#define PVR_REMAP4_POW2_4K              12ULL

static struct pvr_cdm_job  pvr_cdm_job_buf;
static struct pvr_tq3d_job pvr_tq3d_job_buf;
static struct pvr_3d_job   pvr_3d_job_buf;
static struct pvr_pm_state pvr_pm_state_buf;

static void pvr_zero_u32(void *dst, uint32_t bytes)
{
	uint32_t *p = (uint32_t *)dst;
	uint32_t words = bytes >> 2;
	uint32_t i;

	for (i = 0U; i < words; i++)
		p[i] = 0U;
}

static void pvr_remap4_read(uint64_t pa, void *dst, uint32_t n_bytes)
{
	uint32_t *out = (uint32_t *)dst;
	uint32_t rem_words = n_bytes >> 2;
	uint64_t cur_pa = pa;

	while (rem_words > 0U) {
		uint32_t page_off = (uint32_t)(cur_pa & 0xFFFU);
		uint32_t avail_words = (0x1000U - page_off) >> 2;
		uint32_t chunk = (rem_words < avail_words) ? rem_words : avail_words;
		const volatile uint32_t *src =
			(const volatile uint32_t *)(PVR_REMAP4_VA_BASE + page_off);
		uint32_t i;

		pvr_cr_write64(PVR_CR_MIPS_ADDR_REMAP4_CFG2,
			       (cur_pa & PVR_REMAP4_PAGE_MASK) | PVR_REMAP4_POW2_4K);
		pvr_cr_write64(PVR_CR_MIPS_ADDR_REMAP4_CFG1,
			       PVR_REMAP4_PHYS_BASE | 1ULL);
		(void)pvr_cr_read32(PVR_CR_MIPS_ADDR_REMAP4_CFG1);
		pvr_mem_barrier();

		for (i = 0U; i < chunk; i++)
			out[i] = src[i];

		out += chunk;
		cur_pa += (uint64_t)chunk << 2;
		rem_words -= chunk;
	}

	pvr_cr_write64(PVR_CR_MIPS_ADDR_REMAP4_CFG1, 0ULL);
	(void)pvr_cr_read32(PVR_CR_MIPS_ADDR_REMAP4_CFG1);
	pvr_mem_barrier();
}
#else
static int pvr_poll_set(uint32_t reg, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < PVR_POLL_MAX_ITERS; i++) {
		if ((pvr_cr_read32(reg) & mask) == mask)
			return 0;
	}
	return -(int)LGPU_ERR_TIMEOUT;
}
#endif

static void pvr_bif_select_slot(int slot)
{
	uint32_t s = (uint32_t)slot & 0x7U;
	uint32_t idx = (s << PVR_BIF_CAT_BASE_INDEX_GEOM_SH) |
		       (s << PVR_BIF_CAT_BASE_INDEX_FRAG_SH) |
		       (s << PVR_BIF_CAT_BASE_INDEX_CDM_SH) |
		       (s << PVR_BIF_CAT_BASE_INDEX_2D_SH);

	pvr_cr_write32(PVR_CR_BIF_CAT_BASE_INDEX, idx);
}

static int pvr_poll_zero(uint32_t reg, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < PVR_POLL_MAX_ITERS; i++) {
		if ((pvr_cr_read32(reg) & mask) == 0U)
			return 0;
	}
	return -(int)LGPU_ERR_TIMEOUT;
}

static int pvr_find_slot(uint16_t vm_id)
{
	uint32_t i;

	for (i = 0U; i < PVR_CAT_BASE_SLOTS; i++) {
		if (pvr_slots[i].valid && pvr_slots[i].vm_id == vm_id)
			return (int)i;
	}
	return -1;
}

static void pvr_tlb_inval_all(void)
{
	pvr_cr_write32(PVR_CR_BIF_CTRL_INVAL, PVR_BIF_INVAL_ALL);
	(void)pvr_poll_zero(PVR_CR_BIF_CTRL_INVAL, PVR_BIF_INVAL_ALL);
	pvr_cr_write32(PVR_CR_BIFPM_CTRL_INVAL, PVR_BIF_INVAL_ALL);
	(void)pvr_poll_zero(PVR_CR_BIFPM_CTRL_INVAL, PVR_BIF_INVAL_ALL);
}

/* Targeted Rogue CR_SLC_CTRL_FLUSH_INVAL Data Master bitmasks. */
#define PVR_SLC_FLUSH_DM_VERTEX  0x00000002U
#define PVR_SLC_FLUSH_DM_PIXEL   0x00000004U
#define PVR_SLC_FLUSH_DM_COMPUTE 0x00000008U
#define PVR_SLC_FLUSH_DM_MMU     0x00000010U
#define PVR_SLC_FLUSH_DM_3D      (PVR_SLC_FLUSH_DM_PIXEL | PVR_SLC_FLUSH_DM_VERTEX)

static void pvr_slc_flush_inval(uint32_t engine)
{
	static const uint8_t dm_mask[5] = {
		PVR_SLC_FLUSH_ALL,        /* LGPU_ENGINE_NONE    (0) */
		PVR_SLC_FLUSH_DM_COMPUTE, /* LGPU_ENGINE_COMPUTE (1) */
		PVR_SLC_FLUSH_DM_PIXEL,   /* LGPU_ENGINE_2D      (2) */
		PVR_SLC_FLUSH_DM_3D,      /* LGPU_ENGINE_3D      (3) */
		PVR_SLC_FLUSH_DM_MMU,     /* LGPU_ENGINE_MMU     (4) */
	};
	uint32_t mask = (engine < 5U) ? (uint32_t)dm_mask[engine] : PVR_SLC_FLUSH_ALL;

#ifndef LGPU_HOST_TEST
	if (engine != LGPU_ENGINE_NONE && engine != LGPU_ENGINE_MMU)
		return;
#endif

	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_SLC_CTRL_FLUSH_INVAL, mask);
	(void)pvr_poll_zero(PVR_CR_SLC_CTRL_FLUSH_INVAL, mask);
	pvr_mem_barrier();
}

static int pvr_hw_init(volatile struct lgpu_control_block *cb)
{
	uint32_t i;

	for (i = 0U; i < PVR_CAT_BASE_SLOTS; i++) {
		pvr_slots[i].valid  = 0U;
		pvr_slots[i].vm_id  = 0U;
		pvr_slots[i].pgd_pa = 0ULL;
	}
	pvr_pm_vce_cat_pa   = 0ULL;
	pvr_pm_te_cat_pa    = 0ULL;
	pvr_pm_alist_cat_pa = 0ULL;

	/* Enable host IRQ delivery, USC dust cluster(s), and flush MMU + SLC. */
	pvr_cr_write32(PVR_CR_MIPS_WRAPPER_IRQ_EN, 1U);
#ifndef LGPU_HOST_TEST
	pvr_gpu_hw_init();
	/* Program PDS and USC execution base addresses matching LibreGPU VA heaps (>512 GiB). */
	pvr_cr_write64(0x0610U, 0x000000DA00000000ULL); /* CR_PDS_EXEC_BASE */
	pvr_cr_write64(0x4008U, 0x000000E000000000ULL); /* CR_USC_CODE_BASE_VERTEX */
	pvr_cr_write64(0x4010U, 0x000000E000000000ULL); /* CR_USC_CODE_BASE_PIXEL */
	pvr_cr_write64(0x4028U, 0x000000E000000000ULL); /* CR_USC_CODE_BASE_COMPUTE */
#endif
	pvr_cr_write32(PVR_CR_DUST_ENABLE, (1U << LGPU_PVR_NUM_CLUSTERS) - 1U);
	pvr_tlb_inval_all();
	pvr_slc_flush_inval(LGPU_ENGINE_NONE);

	/* Advertise identity, supported engines, granular features, and limits. */
	cb->vendor_id  = LGPU_VENDOR_POWERVR;
	cb->arch_id    = 0x00030001U; /* Rogue MIPS */
	cb->device_id  = ((uint64_t)LGPU_PVR_BVNC_B << 48) |
			 ((uint64_t)LGPU_PVR_BVNC_V << 32) |
			 ((uint64_t)LGPU_PVR_BVNC_N << 16) |
			  (uint64_t)LGPU_PVR_BVNC_C;
	cb->fw_version = ((uint32_t)LGPU_VERSION_MAJOR << 16) |
			 ((uint32_t)LGPU_VERSION_MINOR << 8) |
			  (uint32_t)LGPU_VERSION_PATCH;
	cb->num_cores  = LGPU_PVR_NUM_CLUSTERS;
	cb->va_bits    = 40U;
	cb->pa_bits    = 40U;

	cb->caps_engines =
		LGPU_CAP_2D |
		LGPU_CAP_3D |
		LGPU_CAP_COMPUTE |
		LGPU_CAP_VULKAN_1_0 |
		LGPU_CAP_VULKAN_1_1;

	/* Explicitly advertise hardware-backed features; omitted bits signal SW fallback. */
	cb->caps_features =
		LGPU_FEAT_DEPTH_BUFFER |
		LGPU_FEAT_STENCIL_BUFFER |
		LGPU_FEAT_MRT |
		LGPU_FEAT_MSAA_2X |
		LGPU_FEAT_MSAA_4X |
		LGPU_FEAT_SHARED_MEM |
		LGPU_FEAT_HW_BLIT_2D |
		LGPU_FEAT_HW_SCALE_2D |
		LGPU_FEAT_TIMELINE_FENCES |
		LGPU_FEAT_POWER_GATING |
		LGPU_FEAT_MMU_40BIT |
		LGPU_FEAT_YUV_NV12 |
		LGPU_FEAT_SRGB |
		LGPU_FEAT_ALPHA_BLEND_2D |
		LGPU_FEAT_DAMAGE_CLIP_2D |
		LGPU_FEAT_DMABUF_IMPORT |
		LGPU_FEAT_PRIORITY_QUEUES |
		LGPU_FEAT_MOD_LINEAR |
		LGPU_FEAT_MOD_TILED |
		LGPU_FEAT_DUAL_SRC_BLEND |
		LGPU_FEAT_HDR_10BIT |
		LGPU_FEAT_SOLID_FILL_2D |
		LGPU_FEAT_KAWASE_BLUR;

	cb->limits.max_render_targets       = 8U;
	cb->limits.max_msaa_samples         = 4U;
	cb->limits.max_texture_dim_2d       = 8192U;
	cb->limits.max_compute_wg_size      = 512U;
	cb->limits.max_compute_shared_bytes = 16384U;
	cb->limits.tile_size_x              = 16U;
	cb->limits.tile_size_y              = 16U;
	cb->limits.slc_size_kb              = LGPU_PVR_SLC_KB;
	cb->limits.max_vms                  = PVR_CAT_BASE_SLOTS;
	cb->limits.max_fences               = LGPU_MAX_FENCES;

	return 0;
}

static int pvr_vm_bind(uint16_t vm_id, uint64_t pgd_pa)
{
	int slot = pvr_find_slot(vm_id);
	uint32_t i;

	if ((pgd_pa & 0xFFFULL) != 0ULL)
		return -(int)LGPU_ERR_INVAL;

	if (slot >= 0) {
		/* Fast-path: identical (vm_id, pgd_pa) is already active. */
		if (pvr_slots[slot].pgd_pa == pgd_pa) {
			pvr_bif_select_slot(slot);
			return 0;
		}
	} else {
		for (i = 0U; i < PVR_CAT_BASE_SLOTS; i++) {
			if (!pvr_slots[i].valid) {
				slot = (int)i;
				break;
			}
		}
		if (slot < 0)
			return -(int)LGPU_ERR_NOMEM;
		pvr_slots[slot].valid = 1U;
		pvr_slots[slot].vm_id = vm_id;
	}

	pvr_slots[slot].pgd_pa = pgd_pa;

	pvr_cr_write64(PVR_CR_BIF_CAT_BASE0 + ((uint32_t)slot << 3), pgd_pa);
	pvr_bif_select_slot(slot);
	pvr_tlb_inval_all();
	return 0;
}

static int pvr_vm_bind_ext(uint16_t vm_id, uint64_t pgd_pa,
			   uint64_t arg1, uint64_t arg2, uint64_t arg3)
{
	int rc = pvr_vm_bind(vm_id, pgd_pa);

	if (rc == 0 && arg1 != 0ULL) {
		pvr_pm_vce_cat_pa   = arg1;
		pvr_pm_te_cat_pa    = arg2;
		pvr_pm_alist_cat_pa = arg3;
	}
	return rc;
}

static int pvr_vm_unbind(uint16_t vm_id)
{
	int slot = pvr_find_slot(vm_id);

	if (slot < 0)
		return -(int)LGPU_ERR_INVAL;

	pvr_slots[slot].valid  = 0U;
	pvr_slots[slot].vm_id  = 0U;
	pvr_slots[slot].pgd_pa = 0ULL;
	pvr_cr_write64(PVR_CR_BIF_CAT_BASE0 + (uint32_t)slot * 8U, 0ULL);
	pvr_tlb_inval_all();
	return 0;
}

static int pvr_tlb_flush(uint16_t vm_id, uint64_t iova, uint64_t size)
{
	(void)iova;
	(void)size;

	if (vm_id != LGPU_VM_ID_ALL && pvr_find_slot(vm_id) < 0)
		return -(int)LGPU_ERR_INVAL;

	pvr_tlb_inval_all();
	return 0;
}

#ifdef LGPU_HOST_TEST
static int pvr_kick_and_wait(uint32_t start_reg, uint32_t evt_bit, uint32_t clear_bits)
{
	int rc;

	pvr_cr_write32(start_reg, 1U);
	rc = pvr_poll_set(PVR_CR_EVENT_STATUS, evt_bit);
	if (rc == 0)
		pvr_cr_write32(PVR_CR_EVENT_CLEAR, clear_bits);
	return rc;
}
#endif

static int pvr_submit_compute(uint16_t vm_id, uint64_t desc_iova, uint64_t size)
{
	int slot = pvr_find_slot(vm_id);

	(void)size;
	if (desc_iova == 0ULL || slot < 0)
		return -(int)LGPU_ERR_INVAL;

	pvr_bif_select_slot(slot);
#ifndef LGPU_HOST_TEST
	pvr_zero_u32(&pvr_cdm_job_buf, (uint32_t)sizeof(pvr_cdm_job_buf));
	pvr_cdm_job_buf.ctrl_stream_base = desc_iova;
	pvr_cdm_job_buf.tpu_border_colour_table = size;
	pvr_cdm_job_buf.tpu_tag_cdm_ctrl = 0x0000000AU;
	return pvr_engine_kick_cdm(&pvr_cdm_job_buf);
#else
	return pvr_kick_and_wait(PVR_CR_CDM_START, PVR_EVT_CDM_FINISHED,
				 PVR_EVT_CDM_FINISHED);
#endif
}

static int pvr_submit_2d(uint16_t vm_id, uint64_t desc_pa, uint64_t size)
{
	int slot = pvr_find_slot(vm_id);

	(void)size;
	if (desc_pa == 0ULL || slot < 0)
		return -(int)LGPU_ERR_INVAL;

	pvr_bif_select_slot(slot);
#ifndef LGPU_HOST_TEST
	pvr_remap4_read(desc_pa, &pvr_tq3d_job_buf,
			(uint32_t)sizeof(pvr_tq3d_job_buf));
	return pvr_engine_kick_tq3d(&pvr_tq3d_job_buf);
#else
	pvr_cr_write32(PVR_CR_PM_3D_CTRL3, 0U);
	return pvr_kick_and_wait(PVR_CR_ISP_START_RENDER, PVR_EVT_PIXELBE_END,
				 PVR_EVT_PIXELBE_END);
#endif
}

static int pvr_submit_3d(uint16_t vm_id, uint64_t geom_pa, uint64_t frag_pa, uint64_t pm_pa)
{
	int slot = pvr_find_slot(vm_id);
	int rc;

	if (slot < 0 || (geom_pa == 0ULL && frag_pa == 0ULL))
		return -(int)LGPU_ERR_INVAL;

	pvr_bif_select_slot(slot);
#ifndef LGPU_HOST_TEST
	if (pm_pa != 0ULL)
		pvr_remap4_read(pm_pa, &pvr_pm_state_buf,
				(uint32_t)sizeof(pvr_pm_state_buf));
	else
		pvr_zero_u32(&pvr_pm_state_buf, (uint32_t)sizeof(pvr_pm_state_buf));

	if (pvr_pm_vce_cat_pa != 0ULL) {
		pvr_pm_state_buf.vce_cat_base   = 0ULL;
		pvr_pm_state_buf.te_cat_base    = 0ULL;
		pvr_pm_state_buf.alist_cat_base = 0ULL;

		pvr_pm_state_buf.local_fl.base_dev_addr            = PVR_PM_LFL_VA;
		pvr_pm_state_buf.local_fl.current_dev_addr         = PVR_PM_LFL_VA;
		pvr_pm_state_buf.local_fl.current_pages            = PVR_PM_FL_PAGES;
		pvr_pm_state_buf.local_fl.max_pages                = PVR_PM_FL_PAGES;
		pvr_pm_state_buf.local_fl.current_stack_top        = PVR_PM_FL_PAGES - 1U;
		pvr_pm_state_buf.local_fl.allocated_page_count     = 0U;
		pvr_pm_state_buf.local_fl.allocated_mmu_page_count = 0U;

		pvr_pm_state_buf.global_fl.base_dev_addr            = PVR_PM_GFL_VA;
		pvr_pm_state_buf.global_fl.current_dev_addr         = PVR_PM_GFL_VA;
		pvr_pm_state_buf.global_fl.current_pages            = PVR_PM_FL_PAGES;
		pvr_pm_state_buf.global_fl.max_pages                = PVR_PM_FL_PAGES;
		pvr_pm_state_buf.global_fl.current_stack_top        = PVR_PM_FL_PAGES - 1U;
		pvr_pm_state_buf.global_fl.allocated_page_count     = 0U;
		pvr_pm_state_buf.global_fl.allocated_mmu_page_count = 0U;
	}

	if (geom_pa != 0ULL) {
		pvr_remap4_read(geom_pa, &pvr_3d_job_buf,
				(uint32_t)sizeof(pvr_3d_job_buf));
		rc = pvr_engine_kick_geom(&pvr_3d_job_buf, &pvr_pm_state_buf);
		if (rc != 0)
			return rc;
	}

	if (frag_pa != 0ULL) {
		if (frag_pa != geom_pa)
			pvr_remap4_read(frag_pa, &pvr_3d_job_buf,
					(uint32_t)sizeof(pvr_3d_job_buf));
		rc = pvr_engine_kick_frag(&pvr_3d_job_buf, &pvr_pm_state_buf);
		if (rc != 0)
			return rc;
	}

	return 0;
#else
	(void)pm_pa;

	if (geom_pa != 0ULL) {
		rc = pvr_kick_and_wait(PVR_CR_VDM_START, PVR_EVT_TA_FINISHED,
				       PVR_EVT_TA_FINISHED);
		if (rc != 0)
			return rc;
	}

	if (frag_pa != 0ULL) {
		pvr_cr_write32(PVR_CR_PM_3D_CTRL3, 1U);
		rc = pvr_kick_and_wait(PVR_CR_ISP_START_RENDER, PVR_EVT_PIXELBE_END,
				       PVR_EVT_PIXELBE_END | PVR_EVT_PM_3D_MEM_FREE);
		if (rc != 0)
			return rc;
	}

	return 0;
#endif
}

static int pvr_power_ctrl(uint16_t pwr_op)
{
	switch (pwr_op) {
	case LGPU_PWR_SUSPEND:
		pvr_slc_flush_inval(LGPU_ENGINE_NONE);
		return 0;
	case LGPU_PWR_RESUME:
	case LGPU_PWR_RESET:
#ifndef LGPU_HOST_TEST
		pvr_gpu_hw_init();
#endif
		pvr_cr_write32(PVR_CR_DUST_ENABLE, (1U << LGPU_PVR_NUM_CLUSTERS) - 1U);
		pvr_tlb_inval_all();
		pvr_slc_flush_inval(LGPU_ENGINE_NONE);
		return 0;
	default:
		return -(int)LGPU_ERR_INVAL;
	}
}

static void pvr_signal_host_irq(void)
{
	pvr_cr_write32(PVR_CR_MIPS_WRAPPER_IRQ_ST, 1U);
}

const struct lgpu_hw_ops lgpu_pvr_hw_ops = {
	.hw_init         = pvr_hw_init,
	.vm_bind         = pvr_vm_bind,
	.vm_unbind       = pvr_vm_unbind,
	.tlb_flush       = pvr_tlb_flush,
	.submit_compute  = pvr_submit_compute,
	.submit_2d       = pvr_submit_2d,
	.submit_3d       = pvr_submit_3d,
	.power_ctrl      = pvr_power_ctrl,
	.cache_flush     = pvr_slc_flush_inval,
	.mem_barrier     = pvr_mem_barrier,
	.signal_host_irq = pvr_signal_host_irq,
	.vm_bind_ext     = pvr_vm_bind_ext,
};
