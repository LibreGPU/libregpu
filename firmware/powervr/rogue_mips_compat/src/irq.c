/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * MIPS-to-SoC memory barrier, host IRQ signaling, MTS context acks,
 * and BGCTX/INTCTX dispatchers.
 * Implements specs/01_boot_and_init.md Section 3 and specs/02_kccb_and_irq.md Section 4.
 */

#include <stdbool.h>
#include "fw_abi.h"
#include "mmio.h"

#ifndef FW_HOST_TEST
extern void fw_soc_barrier_asm(void);
#endif

void fw_soc_barrier(void)
{
#ifndef FW_HOST_TEST
	fw_soc_barrier_asm();
#else
	fw_scratch_write32(FW_BOOT_BARRIER_OFF, 1U);
	fw_sync();
	(void)fw_scratch_read32(FW_BOOT_BARRIER_OFF);
	(void)fw_cr_read32(CR_CORE_ID__PBVNC);
#endif
}

void fw_signal_host_irq(void)
{
	fw_soc_barrier();
	fw_cr_write32(CR_MIPS_WRAPPER_IRQ_STATUS, 1U);
}

void fw_mts_bgctx_ack(void)
{
	fw_cr_write32(CR_MTS_CTX_ACK, 0U);
	(void)fw_cr_read32(CR_MTS_CTX_ACK);
}

void fw_mts_intctx_ack(void)
{
	fw_cr_write32(CR_MTS_CTX_ACK, 2U);
	(void)fw_cr_read32(CR_MTS_CTX_ACK);
}

__attribute__((weak))
void fw_render_poll_pending(void)
{
}

__attribute__((weak))
void fw_sched_on_ufo_update(void)
{
}

void fw_bg_dispatch(void)
{
	fw_kccb_process();
	fw_render_poll_pending();
	fw_sched_on_ufo_update();
}

__attribute__((weak))
void fw_irq_mmu_fault_hook(uint32_t status)
{
	(void)status;
}

__attribute__((weak))
int fw_irq_dm_hook(uint32_t dm, uint32_t dm_status)
{
	(void)dm;
	(void)dm_status;
	return 0;
}

void fw_irq_dispatch(void)
{
	uint32_t status = fw_cr_read32(CR_EVENT_STATUS);
	uint32_t handled = 0U;
	bool need_bg_kick = false;

	uint32_t bits;

	if (status == 0U)
		return;

	if ((status & CR_EVENT_STATUS_MMU_PAGE_FAULT) != 0U) {
		fw_irq_mmu_fault_hook(status);
		handled |= CR_EVENT_STATUS_MMU_PAGE_FAULT;
	}

	bits = status & CR_EVENT_STATUS_GEOM_MASK;
	if (bits != 0U) {
		if (fw_irq_dm_hook(PVR_FWIF_DM_GEOM, bits) != 0)
			need_bg_kick = true;
		handled |= bits;
	}

	bits = status & CR_EVENT_STATUS_FRAG_MASK;
	if (bits != 0U) {
		if (fw_irq_dm_hook(PVR_FWIF_DM_FRAG, bits) != 0)
			need_bg_kick = true;
		handled |= bits;
	}

	bits = status & CR_EVENT_STATUS_CDM_MASK;
	if (bits != 0U) {
		if (fw_irq_dm_hook(PVR_FWIF_DM_CDM, bits) != 0)
			need_bg_kick = true;
		handled |= bits;
	}

	handled |= (status & CR_EVENT_STATUS_OTHER_MASK);

	if (handled != 0U) {
		fw_cr_bcast_write32(CR_EVENT_CLEAR, handled);
		(void)fw_cr_read32(CR_EVENT_STATUS);
	}

	if (need_bg_kick)
		fw_cr_write32(CR_MTS_SCHEDULE, PVR_FWIF_DM_GP);
}
