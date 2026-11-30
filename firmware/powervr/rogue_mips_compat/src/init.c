/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Mainline v3 GPU hardware initialization and host boot handshake.
 * Implements specs/01_boot_and_init.md Section 4.2.
 */

#include "fw_abi.h"
#include "mmio.h"

#define FW_INIT_POLL_MAX_ITERS 100000U

static void init_poll32_zero(uint32_t reg_off, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < FW_INIT_POLL_MAX_ITERS; i++) {
		if ((fw_cr_read32(reg_off) & mask) == 0U)
			return;
	}
}

void fw_gpu_hw_init(void)
{
	uint32_t i;

	/* Dust cluster enable (num_dusts = 1 on BXM-4-64 MC1). */
	fw_cr_bcast_write32(0x0050U, 1U);

	/* Initial SLC, BIF, and BIFPM invalidation. */
	fw_cr_bcast_write32(CR_SLC_CTRL_FLUSH_INVAL, CR_SLC_CTRL_FLUSH_INVAL_DM_MMU_EN);
	init_poll32_zero(CR_SLC_STATUS0, CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN);
	fw_cr_bcast_write32(CR_BIF_CTRL_INVAL, 0x0CU);
	init_poll32_zero(CR_BIF_CTRL_INVAL, 0x0CU);
	fw_cr_bcast_write32(CR_BIFPM_CTRL_INVAL, 1U);
	init_poll32_zero(CR_BIFPM_CTRL_INVAL, 1U);

	/* Top-level init pulse. */
	fw_cr_bcast_write32(0x6000U, 1U);
	fw_cr_bcast_write32(0x6000U, 0U);

	/* TPU / MCU base config. */
	fw_cr_bcast_write32(0x18C0U, 0x007FC000U);
	fw_cr_bcast_write32(0x18C8U, 0x007FC000U);
	fw_cr_bcast_write32(0x18D0U, 0x007FC000U);
	fw_cr_bcast_write32(0x18E0U, 0x007FC000U);

	/* PDS global control and queue config. */
	fw_cr_bcast_write64(0x0600U, 0x0080000094939300ULL);
	fw_cr_bcast_write32(0x4050U, 0x00002000U);
	fw_cr_bcast_write32(0x06D8U, 0U);
	fw_cr_bcast_write32(0x0720U, 21U);
	fw_cr_bcast_write32(0x0640U, 7U);
	fw_cr_bcast_write32(0x0698U, 9U);
	fw_cr_bcast_write32(0x0630U, 1U);
	fw_cr_bcast_write32(0x0658U, 27U);
	fw_cr_bcast_write32(0x06C0U, 29U);
	fw_cr_bcast_write32(0x0648U, 1U);
	fw_cr_bcast_write32(0x0608U, 1U);

	/* USC state init pulse. */
	fw_cr_bcast_write32(0x4068U, 1U);
	init_poll32_zero(0x4068U, 1U);

	/* PDS / PPP init pulses. */
	fw_cr_bcast_write32(0x0660U, 1U);
	fw_cr_bcast_write32(0x0670U, 1U);
	fw_cr_bcast_write32(0x0CD8U, 1U);
	init_poll32_zero(0x0CD8U, 1U);

	/* TPU, PM, and BIFPM global config. */
	fw_cr_bcast_write32(0x18E8U, 7U);
	fw_cr_bcast_write32(0x18F0U, 7U);
	fw_cr_bcast_write32(0x18F8U, 7U);
	fw_cr_bcast_write32(0x1900U, 7U);

	fw_cr_bcast_write32(0x1498U, 1U);
	fw_cr_bcast_write32(0x0700U, 1U);
	fw_cr_bcast_write32(0x0358U, 5U);
	fw_cr_bcast_write32(0x20F8U, 1U);
	fw_cr_bcast_write32(0x2010U, 0U);
	fw_cr_bcast_write32(0x2100U, 0U);
	fw_cr_bcast_write32(0x13F8U, 7U);

	fw_cr_bcast_write32(0x17B8U, 0x0000000AU);
	fw_cr_bcast_write32(0x1850U, 0x0000000AU);
	fw_cr_bcast_write32(0x1858U, 0x0000000AU);

	fw_cr_bcast_write32(0x17C8U, 4U);
	fw_cr_bcast_write32(0x17D0U, 4U);
	fw_cr_bcast_write32(0x1800U, 32U);
	fw_cr_bcast_write32(0x1810U, 32U);
	fw_cr_bcast_write32(0x1780U, 33U);

	/* PPP, ISP, PBE, VDM, and PM thresholds. */
	fw_cr_bcast_write64(0x0C90U, 0x3089705F3089705FULL);
	fw_cr_bcast_write32(0x1500U, 128U);
	fw_cr_bcast_write64(0x1710U, 0x0000000090000000ULL);
	for (i = 0U; i < 8U; i++)
		fw_cr_bcast_write64(0x15A0U + i * 8U, 0ULL);

	fw_cr_bcast_write32(0x0C78U, 136U);
	fw_cr_bcast_write32(0x0708U, 1U);
	fw_cr_bcast_write32(0x0FA0U, 136U);
	fw_cr_bcast_write32(0x06B0U, 0U);
	fw_cr_bcast_write32(0x0470U, 0U);
	fw_cr_bcast_write64(0x0240U, 0x0000008000000000ULL);
	fw_cr_bcast_write64(0x1788U, 0x0000002000000020ULL);
	fw_cr_bcast_write64(0x1870U, 0x0000002000000020ULL);
	fw_cr_bcast_write64(0x1878U, 0x0000002000000020ULL);
}

int fw_init(void)
{
	volatile struct fw_sysinit *sysinit = fw_sysinit_ptr();
	volatile struct fw_osinit *osinit = fw_osinit_ptr();
	volatile struct fw_sysdata *sysdata;
	volatile struct fw_osdata *osdata;
	uint32_t num_cores;
	uint32_t core;
	uint32_t slc_kb;
	uint32_t bypass_lo;
	uint32_t bypass_hi;

	/* Step 1: Validate sysinit/osinit pointers and align_checks. */
	if (sysinit->align_checks != 0U)
		return -1;

	sysdata = (volatile struct fw_sysdata *)fw_resolve_fw_addr(sysinit->fw_sys_data_fw_addr);
	osdata = (volatile struct fw_osdata *)fw_resolve_fw_addr(osinit->fw_os_data_fw_addr);
	(void)osdata;

	fw_scratch_write32(FW_BOOT_FAULT_PFN_OFF, (uint32_t)(sysinit->fault_phys_addr >> 12));

	/* Step 2: Enable wrapper host IRQ and core 0 broadcast. */
	fw_cr_write32(CR_XPU_BROADCAST, 1U);
	(void)fw_cr_read32(CR_XPU_BROADCAST);
	fw_cr_write32(CR_MIPS_WRAPPER_IRQ_ENABLE, 1U);

	/* Step 3: Multicore discovery and secure bus init. */
	num_cores = fw_cr_read32(CR_MULTICORE_SYSTEM);
	if (num_cores < 1U)
		num_cores = 1U;

	if (num_cores >= 2U) {
		uint32_t all_mask = (1U << num_cores) - 1U;

		fw_cr_write32(CR_XPU_BROADCAST, all_mask & ~1U);
		fw_cr_bcast_write32(CR_SYS_BUS_SECURE, 0U);
		(void)fw_cr_core_read32(1U, CR_SYS_BUS_SECURE);
		fw_cr_write32(CR_XPU_BROADCAST, all_mask);
	}

	for (core = 0U; core < num_cores; core++) {
		fw_cr_core_write32(core, CR_MULTICORE_CORE_ID0, core);
		fw_cr_core_write32(core, CR_MULTICORE_CORE_ID1, core);
	}

	/*
	 * Step 4: Global GPU base registers and dynamic SLC bypass via broadcast bank.
	 * Host pvr_fw_start() already executed the full GPU soft-reset before
	 * releasing MIPS; do not write CR_SOFT_RESET or CR_SOFT_RESET2 here.
	 */
	fw_cr_bcast_write64(CR_BIF_FAULT_READ, sysinit->fault_phys_addr);
	fw_cr_bcast_write64(CR_PDS_EXEC_BASE, sysinit->pds_exec_base);
	fw_cr_bcast_write64(CR_USC_CODE_BASE_VERTEX, sysinit->usc_exec_base);
	fw_cr_bcast_write64(CR_USC_CODE_BASE_PIXEL, sysinit->usc_exec_base);
	fw_cr_bcast_write64(CR_USC_CODE_BASE_COMPUTE, sysinit->usc_exec_base);

	/* Dynamic SLC bypass using 32-bit split reads (core 0) and writes (broadcast). */
	slc_kb = fw_cr_read32(CR_SLC_STATUS_SIZE_KB);
	bypass_lo = fw_cr_read32(CR_SLC_CTRL_BYPASS);
	bypass_hi = fw_cr_read32(CR_SLC_CTRL_BYPASS_HI);
	if (slc_kb == 0U || slc_kb <= 32U) {
		bypass_lo |= CR_SLC_BYPASS_REQ_TPU_LO;
		bypass_hi |= CR_SLC_BYPASS_REQ_TCU_HI;
	} else if (slc_kb < 128U) {
		bypass_lo |= CR_SLC_BYPASS_REQ_TPU_LO;
		bypass_hi &= ~CR_SLC_BYPASS_REQ_TCU_HI;
	} else {
		bypass_lo &= ~CR_SLC_BYPASS_REQ_TPU_LO;
		bypass_hi &= ~CR_SLC_BYPASS_REQ_TCU_HI;
	}
	fw_cr_bcast_write32(CR_SLC_CTRL_BYPASS, bypass_lo);
	fw_cr_bcast_write32(CR_SLC_CTRL_BYPASS_HI, bypass_hi);

	/* Optional force clocks on. */
	if ((sysdata->config_flags & FW_CONFIG_FLAG_FORCE_CLOCKS_ON) != 0U) {
		fw_cr_bcast_write64(CR_CLK_CTRL, CR_CLK_CTRL_FORCE_ON);
		fw_cr_bcast_write32(CR_CLK_CTRL2, CR_CLK_CTRL2_FORCE_ON);
	}

	/* Global pipeline hardware init (VDM/PDS/USC/PPP/TE/PM/BIFPM/ISP/PBE/TPU). */
	fw_gpu_hw_init();

	/* Step 5: Configure events and MTS interrupt routing. */
	fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_INIT_1);
	fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_INIT_2);
	fw_cr_write32(CR_MTS_DM0_INTERRUPT_ENABLE, CR_MTS_DM0_IRQ_EN_VAL);
	fw_cr_write32(CR_MTS_DM2_INTERRUPT_ENABLE, CR_MTS_DM2_IRQ_EN_VAL);
	fw_cr_write32(CR_MTS_DM3_INTERRUPT_ENABLE, CR_MTS_DM3_IRQ_EN_VAL);
	fw_cr_write32(CR_MTS_DM4_INTERRUPT_ENABLE, CR_MTS_DM4_IRQ_EN_VAL);
	fw_cr_write32(CR_EVENT_ENABLE, 0U);
	fw_cr_write32(CR_MTS_INTCTX_THREAD0_DM_ASSOC, CR_MTS_INTCTX_DM_ASSOC_VAL);
	fw_cr_write32(CR_MTS_BGCTX_THREAD0_DM_ASSOC, CR_MTS_BGCTX_DM_ASSOC_VAL);

	/* Step 6: Signal firmware ready to host. */
	sysdata->hwr_state_flags = ROGUE_FWIF_HWR_HARDWARE_OK;
	sysdata->pow_state = ROGUE_FWIF_POW_IDLE;
	sysinit->firmware_started_timestamp = fw_cr_read32(CR_TIMER);
	/* Preserve sysinit->marker_val as initialized by host. */

	fw_dcache_flush_range(FW_SYSINIT_BASE, (uint32_t)sizeof(*sysinit));
	fw_soc_barrier();

	sysinit->firmware_started = 1U;

	fw_dcache_flush_range(FW_SYSINIT_BASE, (uint32_t)sizeof(*sysinit));
	fw_soc_barrier();

	return 0;
}
