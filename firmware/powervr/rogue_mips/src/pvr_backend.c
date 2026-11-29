/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BXM-4-64 MC1) Backend for LibreGPU Control-Plane ABI v1.0
 */

#include "pvr_backend.h"
#include "pvr_regs.h"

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

struct pvr_vm_slot {
	uint64_t pgd_pa;
	uint16_t vm_id;
	uint8_t  valid;
};

static struct pvr_vm_slot pvr_slots[PVR_CAT_BASE_SLOTS];

static int pvr_poll_set(uint32_t reg, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < PVR_POLL_MAX_ITERS; i++) {
		if ((pvr_cr_read32(reg) & mask) == mask)
			return 0;
	}
	return -(int)LGPU_ERR_TIMEOUT;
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
#define PVR_SLC_FLUSH_DM_PIXEL   0x00000002U
#define PVR_SLC_FLUSH_DM_VERTEX  0x00000004U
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

	/* Enable host IRQ delivery, USC dust cluster(s), and flush MMU + SLC. */
	pvr_cr_write32(PVR_CR_MIPS_WRAPPER_IRQ_EN, 1U);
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
	cb->fw_version = (1U << 16) | (0U << 8) | 0U;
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
	cb->limits.tile_size_x              = 32U;
	cb->limits.tile_size_y              = 32U;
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
		if (pvr_slots[slot].pgd_pa == pgd_pa)
			return 0;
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
	pvr_tlb_inval_all();
	return 0;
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

static int pvr_kick_and_wait(uint32_t start_reg, uint32_t evt_bit, uint32_t clear_bits)
{
	int rc;

	pvr_cr_write32(start_reg, 1U);
	rc = pvr_poll_set(PVR_CR_EVENT_STATUS, evt_bit);
	if (rc == 0)
		pvr_cr_write32(PVR_CR_EVENT_CLEAR, clear_bits);
	return rc;
}

static int pvr_submit_compute(uint16_t vm_id, uint64_t desc_iova, uint64_t size)
{
	(void)size;
	if (desc_iova == 0ULL || pvr_find_slot(vm_id) < 0)
		return -(int)LGPU_ERR_INVAL;

	return pvr_kick_and_wait(PVR_CR_CDM_START, PVR_EVT_CDM_FINISHED,
				 PVR_EVT_CDM_FINISHED);
}

static int pvr_submit_2d(uint16_t vm_id, uint64_t desc_iova, uint64_t size)
{
	(void)size;
	if (desc_iova == 0ULL || pvr_find_slot(vm_id) < 0)
		return -(int)LGPU_ERR_INVAL;

	pvr_cr_write32(PVR_CR_PM_3D_CTRL3, 0U);
	return pvr_kick_and_wait(PVR_CR_ISP_START_RENDER, PVR_EVT_PIXELBE_END,
				 PVR_EVT_PIXELBE_END);
}

static int pvr_submit_3d(uint16_t vm_id, uint64_t geom_iova, uint64_t frag_iova, uint64_t rt_iova)
{
	int rc;

	if (pvr_find_slot(vm_id) < 0 || (geom_iova == 0ULL && frag_iova == 0ULL))
		return -(int)LGPU_ERR_INVAL;
	(void)rt_iova;

	if (geom_iova != 0ULL) {
		rc = pvr_kick_and_wait(PVR_CR_VDM_START, PVR_EVT_TA_FINISHED,
				       PVR_EVT_TA_FINISHED);
		if (rc != 0)
			return rc;
	}

	if (frag_iova != 0ULL) {
		pvr_cr_write32(PVR_CR_PM_3D_CTRL3, 1U);
		rc = pvr_kick_and_wait(PVR_CR_ISP_START_RENDER, PVR_EVT_PIXELBE_END,
				       PVR_EVT_PIXELBE_END | PVR_EVT_PM_3D_MEM_FREE);
		if (rc != 0)
			return rc;
	}

	return 0;
}

static int pvr_power_ctrl(uint16_t pwr_op)
{
	switch (pwr_op) {
	case LGPU_PWR_SUSPEND:
		pvr_slc_flush_inval(LGPU_ENGINE_NONE);
		return 0;
	case LGPU_PWR_RESUME:
	case LGPU_PWR_RESET:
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
};
