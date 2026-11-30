/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Power management, DM active/idle tracking, POW_OFF quiesce, and HWR recovery.
 * Implements specs/04_power_and_hwr.md.
 */

#include <stddef.h>
#include "fw_abi.h"
#include "mmio.h"

#ifndef FW_CR_POLL_MAX_ITERS
#define FW_CR_POLL_MAX_ITERS 100000U
#endif

static uint32_t fw_dm_active_mask;
static bool fw_forced_idle_pending;
static bool fw_power_off_active;
static uint32_t fw_pow_num_dusts;

static uint32_t fw_hwr_count;
static uint32_t fw_hwr_last_dm;
static uint32_t fw_hwr_last_reason;

static int poll32_zero(uint32_t reg_off, uint32_t mask, uint32_t max_iters)
{
	uint32_t i;

	for (i = 0U; i < max_iters; i++) {
		if ((fw_cr_read32(reg_off) & mask) == 0U)
			return 0;
	}
	return -1;
}

static int poll32_eq(uint32_t reg_off, uint32_t mask, uint32_t expected, uint32_t max_iters)
{
	uint32_t i;

	for (i = 0U; i < max_iters; i++) {
		if ((fw_cr_read32(reg_off) & mask) == expected)
			return 0;
	}
	return -1;
}

static volatile struct fw_sysdata *get_sysdata(void)
{
	volatile struct fw_sysinit *sysinit = fw_sysinit_ptr();

	if (sysinit == NULL || sysinit->fw_sys_data_fw_addr == 0U)
		return NULL;
	return (volatile struct fw_sysdata *)fw_resolve_fw_addr(sysinit->fw_sys_data_fw_addr);
}

static volatile struct fw_osdata *get_osdata(void)
{
	volatile struct fw_osinit *osinit = fw_osinit_ptr();

	if (osinit == NULL || osinit->fw_os_data_fw_addr == 0U)
		return NULL;
	return (volatile struct fw_osdata *)fw_resolve_fw_addr(osinit->fw_os_data_fw_addr);
}

static void write_power_sync(volatile struct fw_osdata *osdata)
{
	if (osdata != NULL && osdata->power_sync_fw_addr != 0U) {
		volatile uint32_t *ps =
			(volatile uint32_t *)fw_resolve_fw_addr(osdata->power_sync_fw_addr);
		*ps = 1U;
	}
}

void fw_pow_reset_state(void)
{
	fw_dm_active_mask = 0U;
	fw_forced_idle_pending = false;
	fw_power_off_active = false;
	fw_pow_num_dusts = 0U;
	fw_hwr_count = 0U;
	fw_hwr_last_dm = 0U;
	fw_hwr_last_reason = 0U;
}

uint32_t fw_pow_get_dm_active_mask(void)
{
	return fw_dm_active_mask;
}

uint32_t fw_hwr_get_count(void)
{
	return fw_hwr_count;
}

bool fw_pow_can_schedule(void)
{
	volatile struct fw_sysdata *sysdata = get_sysdata();

	if (fw_forced_idle_pending || fw_power_off_active)
		return false;

	if (sysdata != NULL) {
		uint32_t st = sysdata->pow_state;
		if (st == ROGUE_FWIF_POW_FORCED_IDLE || st == ROGUE_FWIF_POW_OFF)
			return false;
	}

	return true;
}

void fw_pow_dm_start(uint32_t dm)
{
	volatile struct fw_sysdata *sysdata = get_sysdata();

	fw_dm_active_mask |= (1U << dm);
	if (sysdata != NULL) {
		sysdata->pow_state = ROGUE_FWIF_POW_ON;
		sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_DM_RUNNING_OK;
	}
}

void fw_pow_dm_done(uint32_t dm)
{
	volatile struct fw_sysdata *sysdata = get_sysdata();
	volatile struct fw_osdata *osdata = get_osdata();

	fw_dm_active_mask &= ~(1U << dm);
	if (fw_dm_active_mask != 0U)
		return;

	if (sysdata != NULL)
		sysdata->hwr_state_flags &= ~ROGUE_FWIF_HWR_DM_RUNNING_OK;

	if (fw_forced_idle_pending) {
		fw_forced_idle_pending = false;
		if (sysdata != NULL)
			sysdata->pow_state = ROGUE_FWIF_POW_FORCED_IDLE;
		write_power_sync(osdata);
		fw_signal_host_irq();
	} else if (sysdata != NULL && sysdata->pow_state == ROGUE_FWIF_POW_ON) {
		sysdata->pow_state = ROGUE_FWIF_POW_IDLE;
	}
}

uint32_t fw_pow_handle_request(const struct fw_power_request *req,
			       volatile struct fw_sysdata *sysdata,
			       volatile struct fw_osdata *osdata)
{
	uint32_t rtn = ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED;

	switch (req->pow_type) {
	case ROGUE_FWIF_POW_FORCED_IDLE_REQ:
		if (req->power_req_data.pow_request_type == ROGUE_FWIF_POWER_FORCE_IDLE) {
			if (fw_dm_active_mask == 0U) {
				fw_forced_idle_pending = false;
				sysdata->pow_state = ROGUE_FWIF_POW_FORCED_IDLE;
				write_power_sync(osdata);
			} else {
				/* Defer power_sync until active DMs complete. */
				fw_forced_idle_pending = true;
			}
		} else if (req->power_req_data.pow_request_type ==
			   ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE) {
			fw_forced_idle_pending = false;
			if (sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE) {
				sysdata->pow_state = (fw_dm_active_mask != 0U)
							     ? ROGUE_FWIF_POW_ON
							     : ROGUE_FWIF_POW_IDLE;
			}
			write_power_sync(osdata);
		} else {
			fw_forced_idle_pending = false;
			sysdata->pow_state = (fw_dm_active_mask != 0U) ? ROGUE_FWIF_POW_ON
								       : ROGUE_FWIF_POW_IDLE;
			write_power_sync(osdata);
		}
		break;

	case ROGUE_FWIF_POW_OFF_REQ: {
		int poll_err = 0;

		fw_power_off_active = true;
		fw_forced_idle_pending = false;

		/* 2. Flush and invalidate SLC. */
		fw_cr_bcast_write32(CR_SLC_CTRL_FLUSH_INVAL, CR_SLC_CTRL_FLUSH_INVAL_ALL_EN);
		if (poll32_zero(CR_SLC_STATUS0, CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN,
				FW_CR_POLL_MAX_ITERS) != 0) {
			poll_err = -1;
		}

		/* 3. Wait for SLC idle. */
		if (poll32_eq(CR_SLC_IDLE, CR_SLC_IDLE_MASKFULL, CR_SLC_IDLE_MASKFULL,
			      FW_CR_POLL_MAX_ITERS) != 0) {
			poll_err = -1;
		}

		/* 4. Disable GPU event generation. */
		fw_cr_write32(CR_MTS_DM0_INTERRUPT_ENABLE, 0U);
		fw_cr_write32(CR_MTS_DM2_INTERRUPT_ENABLE, 0U);
		fw_cr_write32(CR_MTS_DM3_INTERRUPT_ENABLE, 0U);
		fw_cr_write32(CR_MTS_DM4_INTERRUPT_ENABLE, 0U);
		fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_INIT_2);

		/* 5. Update shared state. */
		sysdata->pow_state = ROGUE_FWIF_POW_OFF;
		write_power_sync(osdata);

		if (poll_err != 0)
			rtn |= ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE;
		break;
	}

	case ROGUE_FWIF_POW_NUM_UNITS_CHANGE:
		fw_pow_num_dusts = req->power_req_data.num_of_dusts;
		(void)fw_pow_num_dusts;
		write_power_sync(osdata);
		break;

	case ROGUE_FWIF_POW_APM_LATENCY_CHANGE:
		write_power_sync(osdata);
		break;

	default:
		write_power_sync(osdata);
		break;
	}

	return rtn;
}

__attribute__((weak))
void fw_hwr_abort_dm(uint32_t dm)
{
	(void)dm;
}

__attribute__((weak))
void fw_hwr_resume_queues(void)
{
}

__attribute__((weak))
void fw_gpu_hw_init(void)
{
}

int fw_hwr_trigger(uint32_t dm, uint32_t reason)
{
	volatile struct fw_sysdata *sysdata = get_sysdata();
	int poll_err = 0;

	/* 0. Abort faulted DM's active context (M7 hook). */
	fw_hwr_abort_dm(dm);

	/* 1. Mark recovery in progress. */
	if (sysdata != NULL) {
		sysdata->hwr_state_flags &= ~ROGUE_FWIF_HWR_HARDWARE_OK;
		sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_RESET_IN_PROGRESS;
		if (reason == FW_HWR_REASON_MMU_FAULT) {
			sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_FW_FAULT;
		} else {
			sysdata->hwr_state_flags |=
				(ROGUE_FWIF_HWR_GENERAL_LOCKUP | ROGUE_FWIF_HWR_DM_STALLING);
		}
	}

	/* 2. Flush and invalidate SLC. */
	fw_cr_bcast_write32(CR_SLC_CTRL_FLUSH_INVAL, CR_SLC_CTRL_FLUSH_INVAL_ALL_EN);
	if (poll32_zero(CR_SLC_STATUS0, CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN,
			FW_CR_POLL_MAX_ITERS) != 0) {
		poll_err = -1;
	}

	/* 3. Invalidate BIF MMU caches. */
	fw_cr_bcast_write32(CR_BIF_CTRL_INVAL, CR_BIF_CTRL_INVAL_ALL);
	if (poll32_zero(CR_BIF_CTRL_INVAL, CR_BIF_CTRL_INVAL_ALL, FW_CR_POLL_MAX_ITERS) != 0)
		poll_err = -1;

	/*
	 * 4. Pulse GPU soft-reset (keeping MIPS, MMU, BIF1, SLC, TLA, SYSARB alive).
	 * Writes lo then hi 32-bit words via broadcast bank, followed by a 32-bit
	 * core-0 fence read of 0xCF800100. Never writes CR_SOFT_RESET2 (0x0108).
	 */
	fw_cr_bcast_write64(CR_SOFT_RESET, CR_SOFT_RESET_ASSERT_VAL);
	(void)fw_cr_read32(CR_SOFT_RESET);

	fw_cr_bcast_write64(CR_SOFT_RESET, CR_SOFT_RESET_STAGE1_VAL);
	(void)fw_cr_read32(CR_SOFT_RESET);

	fw_cr_bcast_write64(CR_SOFT_RESET, CR_SOFT_RESET_STAGE2_VAL);
	(void)fw_cr_read32(CR_SOFT_RESET);

	/* 5. Restore global GPU base registers, re-init pipeline, clear events, reset DM tracking. */
	{
		volatile struct fw_sysinit *sysinit = fw_sysinit_ptr();
		if (sysinit != NULL) {
			fw_cr_bcast_write64(CR_BIF_FAULT_READ, sysinit->fault_phys_addr);
			fw_cr_bcast_write64(CR_PDS_EXEC_BASE, sysinit->pds_exec_base);
			fw_cr_bcast_write64(CR_USC_CODE_BASE_VERTEX, sysinit->usc_exec_base);
			fw_cr_bcast_write64(CR_USC_CODE_BASE_PIXEL, sysinit->usc_exec_base);
			fw_cr_bcast_write64(CR_USC_CODE_BASE_COMPUTE, sysinit->usc_exec_base);
		}
	}
	fw_gpu_hw_init();
	fw_cr_bcast_write32(CR_EVENT_CLEAR, CR_EVENT_CLEAR_INIT_2);
	fw_dm_active_mask = 0U;
	fw_forced_idle_pending = false;

	/* 6. Finalize HWR state. */
	if (sysdata != NULL) {
		sysdata->hwr_state_flags &= ~(ROGUE_FWIF_HWR_RESET_IN_PROGRESS |
					      ROGUE_FWIF_HWR_DM_RUNNING_OK |
					      ROGUE_FWIF_HWR_DM_STALLING);
		if (poll_err == 0) {
			sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_HARDWARE_OK;
			sysdata->pow_state = ROGUE_FWIF_POW_IDLE;
		} else {
			sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_RESTART_REQUESTED;
		}
	}

	fw_hwr_last_dm = dm;
	fw_hwr_last_reason = reason;
	(void)fw_hwr_last_dm;
	(void)fw_hwr_last_reason;
	fw_hwr_count++;

	/* 7. Notify host (barrier + host IRQ). */
	fw_signal_host_irq();

	/* 8. Resume unaffected queued contexts on successful recovery. */
	if (poll_err == 0)
		fw_hwr_resume_queues();

	return (poll_err == 0) ? 0 : -1;
}
