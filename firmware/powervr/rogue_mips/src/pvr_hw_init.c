/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BXM-4-64 MC1, BVNC 36.56.104.183) Hardware Pipeline Init
 */

#include "pvr_hw_init.h"
#include "pvr_regs.h"

#define PVR_HW_INIT_POLL_MAX 100000U

static void hw_init_poll32_zero(uint32_t reg_off, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < PVR_HW_INIT_POLL_MAX; i++) {
		if ((pvr_cr_read32(reg_off) & mask) == 0U)
			return;
	}
}

void pvr_gpu_set_exec_bases(uint64_t fault_pa, uint64_t pds_exec_base,
			    uint64_t usc_exec_base)
{
	pvr_cr_write64(PVR_CR_BIF_FAULT_READ, fault_pa);
	pvr_cr_write64(PVR_CR_PDS_EXEC_BASE, pds_exec_base);
	pvr_cr_write64(PVR_CR_USC_CODE_BASE_VERTEX, usc_exec_base);
	pvr_cr_write64(PVR_CR_USC_CODE_BASE_PIXEL, usc_exec_base);
	pvr_cr_write64(PVR_CR_USC_CODE_BASE_COMPUTE, usc_exec_base);
}

void pvr_gpu_hw_init(void)
{
	uint32_t i;

	/* Dust cluster enable (1 dust on BXM-4-64 MC1). */
	pvr_cr_write32(PVR_CR_DUST_ENABLE, 1U);

	/* Initial SLC, BIF, and BIFPM invalidations. */
	pvr_cr_write32(PVR_CR_SLC_CTRL_FLUSH_INVAL, PVR_SLC_FLUSH_INVAL_DM_MMU);
	hw_init_poll32_zero(PVR_CR_SLC_STATUS0, PVR_SLC_STATUS0_PENDING);
	pvr_cr_write32(PVR_CR_BIF_CTRL_INVAL, PVR_BIF_INVAL_INIT_MASK);
	hw_init_poll32_zero(PVR_CR_BIF_CTRL_INVAL, PVR_BIF_INVAL_INIT_MASK);
	pvr_cr_write32(PVR_CR_BIFPM_CTRL_INVAL, 1U);
	hw_init_poll32_zero(PVR_CR_BIFPM_CTRL_INVAL, 1U);

	/* Top-level init pulse. */
	pvr_cr_write32(0x6000U, 1U);
	pvr_cr_write32(0x6000U, 0U);

	/* TPU / MCU base config. */
	pvr_cr_write32(0x18C0U, 0x007FC000U);
	pvr_cr_write32(0x18C8U, 0x007FC000U);
	pvr_cr_write32(0x18D0U, 0x007FC000U);
	pvr_cr_write32(0x18E0U, 0x007FC000U);

	/* PDS global control and queue config. */
	pvr_cr_write64(0x0600U, 0x0080000094939300ULL);
	pvr_cr_write32(0x4050U, 0x00002000U);
	pvr_cr_write32(0x06D8U, 0U);
	pvr_cr_write32(0x0720U, 21U);
	pvr_cr_write32(0x0640U, 7U);
	pvr_cr_write32(0x0698U, 9U);
	pvr_cr_write32(0x0630U, 1U);
	pvr_cr_write32(0x0658U, 27U);
	pvr_cr_write32(0x06C0U, 29U);
	pvr_cr_write32(0x0648U, 1U);
	pvr_cr_write32(0x0608U, 1U);

	/* USC state init pulse. */
	pvr_cr_write32(0x4068U, 1U);
	hw_init_poll32_zero(0x4068U, 1U);

	/* PDS / PPP init pulses. */
	pvr_cr_write32(0x0660U, 1U);
	pvr_cr_write32(0x0670U, 1U);
	pvr_cr_write32(0x0CD8U, 1U);
	hw_init_poll32_zero(0x0CD8U, 1U);

	/* TPU, PM, and BIFPM global config. */
	pvr_cr_write32(0x18E8U, 7U);
	pvr_cr_write32(0x18F0U, 7U);
	pvr_cr_write32(0x18F8U, 7U);
	pvr_cr_write32(0x1900U, 7U);

	pvr_cr_write32(0x1498U, 1U);
	pvr_cr_write32(0x0700U, 1U);
	pvr_cr_write32(0x0358U, 5U);
	pvr_cr_write32(0x20F8U, 1U);
	pvr_cr_write32(0x2010U, 0U);
	pvr_cr_write32(0x2100U, 0U);
	pvr_cr_write32(0x13F8U, 7U);

	/* TPU tag control (0xA). */
	pvr_cr_write32(0x17B8U, 0x0000000AU);
	pvr_cr_write32(0x1850U, 0x0000000AU);
	pvr_cr_write32(0x1858U, 0x0000000AU);

	/* MCU / TPU / PBE fifo thresholds. */
	pvr_cr_write32(0x17C8U, 4U);
	pvr_cr_write32(0x17D0U, 4U);
	pvr_cr_write32(0x1800U, 32U);
	pvr_cr_write32(0x1810U, 32U);
	pvr_cr_write32(0x1780U, 33U);

	/* PPP, ISP, PBE, VDM, and PM thresholds. */
	pvr_cr_write64(0x0C90U, 0x3089705F3089705FULL);
	pvr_cr_write32(0x1500U, 128U);
	pvr_cr_write64(0x1710U, 0x0000000090000000ULL);
	for (i = 0U; i < 8U; i++)
		pvr_cr_write64(0x15A0U + i * 8U, 0ULL);

	pvr_cr_write32(0x0C78U, 136U);
	pvr_cr_write32(0x0708U, 1U);
	pvr_cr_write32(0x0FA0U, 136U);
	pvr_cr_write32(0x06B0U, 0U);
	pvr_cr_write32(0x0470U, 0U);
	pvr_cr_write64(0x0240U, 0x0000008000000000ULL);
	pvr_cr_write64(0x1788U, 0x0000002000000020ULL);
	pvr_cr_write64(0x1870U, 0x0000002000000020ULL);
	pvr_cr_write64(0x1878U, 0x0000002000000020ULL);

	pvr_mem_barrier();
}
