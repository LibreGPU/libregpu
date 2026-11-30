/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Kernel CCB (KCCB) ring consumer, command dispatch, and power state machine.
 * Implements specs/02_kccb_and_irq.md Sections 2 and 3.
 */

#include "fw_abi.h"
#include "mmio.h"

static uint32_t fw_cached_log_type;
static uint32_t fw_num_dusts;

uint32_t fw_get_log_type(void)
{
	return fw_cached_log_type;
}

uint32_t fw_get_num_dusts(void)
{
	return fw_num_dusts;
}

__attribute__((weak))
int fw_mmu_cache_op(const struct fw_mmucachedata *data)
{
	if (data->mmu_cache_sync_fw_addr != 0U) {
		volatile uint32_t *sync_word =
			(volatile uint32_t *)fw_resolve_fw_addr(data->mmu_cache_sync_fw_addr);
		*sync_word = data->mmu_cache_sync_update_value;
	}
	return 0;
}

__attribute__((weak))
int fw_cleanup_resource(uint32_t cleanup_type, uint32_t resource_fw_addr)
{
	(void)cleanup_type;
	(void)resource_fw_addr;
	return 0;
}

__attribute__((weak))
void fw_dm_kick(const struct fw_kccb_cmd_kick_data *kick)
{
	(void)kick;
}

static void copy_u32_words(void *dst, const volatile void *src, uint32_t words)
{
	uint32_t *d = (uint32_t *)dst;
	const volatile uint32_t *s = (const volatile uint32_t *)src;
	uint32_t i;

	for (i = 0U; i < words; i++)
		d[i] = s[i];
}

static void signal_power_sync(volatile struct fw_osdata *osdata)
{
	uint32_t ps_addr = osdata->power_sync_fw_addr;

	if (ps_addr != 0U) {
		volatile uint32_t *power_sync =
			(volatile uint32_t *)fw_resolve_fw_addr(ps_addr);
		*power_sync = 1U;
	}
}

__attribute__((weak))
uint32_t fw_pow_handle_request(const struct fw_power_request *req,
			       volatile struct fw_sysdata *sysdata,
			       volatile struct fw_osdata *osdata)
{
	switch (req->pow_type) {
	case ROGUE_FWIF_POW_FORCED_IDLE_REQ:
		if (req->power_req_data.pow_request_type == ROGUE_FWIF_POWER_FORCE_IDLE) {
			sysdata->pow_state = ROGUE_FWIF_POW_FORCED_IDLE;
		} else if (req->power_req_data.pow_request_type ==
			   ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE) {
			if (sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE)
				sysdata->pow_state = ROGUE_FWIF_POW_IDLE;
		} else {
			sysdata->pow_state = ROGUE_FWIF_POW_IDLE;
		}
		signal_power_sync(osdata);
		break;

	case ROGUE_FWIF_POW_OFF_REQ:
		sysdata->pow_state = ROGUE_FWIF_POW_OFF;
		signal_power_sync(osdata);
		break;

	case ROGUE_FWIF_POW_NUM_UNITS_CHANGE:
		fw_num_dusts = req->power_req_data.num_of_dusts;
		signal_power_sync(osdata);
		break;

	case ROGUE_FWIF_POW_APM_LATENCY_CHANGE:
		signal_power_sync(osdata);
		break;

	default:
		signal_power_sync(osdata);
		break;
	}

	return ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED;
}

static uint32_t dispatch_kccb_cmd(const volatile struct fw_kccb_cmd *cmd,
				  volatile struct fw_sysinit *sysinit,
				  volatile struct fw_sysdata *sysdata,
				  volatile struct fw_osdata *osdata)
{
	uint32_t rtn = ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED;
	uint32_t cmd_type = cmd->cmd_type;

	switch (cmd_type) {
	case ROGUE_FWIF_KCCB_CMD_KICK: {
		struct fw_kccb_cmd_kick_data kick;

		copy_u32_words(&kick, &cmd->cmd_data.cmd_kick_data,
			       (uint32_t)(sizeof(kick) / sizeof(uint32_t)));
		fw_dm_kick(&kick);
		break;
	}

	case ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK: {
		struct fw_combined_geom_frag_kick_data kick;

		copy_u32_words(&kick, &cmd->cmd_data.combined_geom_frag_cmd_kick_data,
			       (uint32_t)(sizeof(kick) / sizeof(uint32_t)));
		fw_dm_kick(&kick.geom_cmd_kick_data);
		fw_dm_kick(&kick.frag_cmd_kick_data);
		break;
	}

	case ROGUE_FWIF_KCCB_CMD_MMUCACHE: {
		struct fw_mmucachedata mmu;

		copy_u32_words(&mmu, &cmd->cmd_data.mmu_cache_data,
			       (uint32_t)(sizeof(mmu) / sizeof(uint32_t)));
		if (fw_mmu_cache_op(&mmu) != 0)
			rtn |= ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE;
		break;
	}

	case ROGUE_FWIF_KCCB_CMD_CLEANUP: {
		struct fw_cleanup_request req;

		copy_u32_words(&req, &cmd->cmd_data.cleanup_data,
			       (uint32_t)(sizeof(req) / sizeof(uint32_t)));
		if (fw_cleanup_resource(req.cleanup_type, req.resource_fw_addr) != 0)
			rtn |= ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY;
		break;
	}

	case ROGUE_FWIF_KCCB_CMD_POW: {
		struct fw_power_request req;

		copy_u32_words(&req, &cmd->cmd_data.pow_data,
			       (uint32_t)(sizeof(req) / sizeof(uint32_t)));
		rtn |= fw_pow_handle_request(&req, sysdata, osdata);
		break;
	}

	case ROGUE_FWIF_KCCB_CMD_FREELIST_GROW_UPDATE:
	case ROGUE_FWIF_KCCB_CMD_HEALTH_CHECK:
		break;

	case ROGUE_FWIF_KCCB_CMD_LOGTYPE_UPDATE:
		if (sysinit->trace_buf_ctl_fw_addr != 0U) {
			volatile struct fw_tracebuf_ctl *tbuf =
				(volatile struct fw_tracebuf_ctl *)fw_resolve_fw_addr(
					sysinit->trace_buf_ctl_fw_addr);
			fw_cached_log_type = tbuf->log_type;
		}
		break;

	default:
		/* Safe fallback: acknowledge unknown command without hanging. */
		break;
	}

	return rtn;
}

void fw_kccb_process(void)
{
	volatile struct fw_osinit *osinit = fw_osinit_ptr();
	volatile struct fw_ccb_ctl *kccb_ctrl =
		(volatile struct fw_ccb_ctl *)fw_resolve_fw_addr(osinit->kernel_ccbctl_fw_addr);
	uint32_t rd = kccb_ctrl->read_offset;
	uint32_t wr = kccb_ctrl->write_offset;
	volatile struct fw_sysinit *sysinit;
	volatile struct fw_osdata *osdata;
	volatile struct fw_sysdata *sysdata;
	volatile struct fw_kccb_cmd *kccb;
	volatile uint32_t *rtn_slots;
	uint32_t mask;
	uint32_t cmds_exec;

	if (rd == wr)
		return;

	sysinit = fw_sysinit_ptr();
	osdata = (volatile struct fw_osdata *)fw_resolve_fw_addr(osinit->fw_os_data_fw_addr);
	sysdata = (volatile struct fw_sysdata *)fw_resolve_fw_addr(sysinit->fw_sys_data_fw_addr);
	kccb = (volatile struct fw_kccb_cmd *)fw_resolve_fw_addr(osinit->kernel_ccb_fw_addr);
	rtn_slots = (volatile uint32_t *)fw_resolve_fw_addr(osinit->kernel_ccb_rtn_slots_fw_addr);
	mask = kccb_ctrl->wrap_mask;
	cmds_exec = osdata->kccb_cmds_executed;

	do {
		uint32_t rtn_flags = dispatch_kccb_cmd(&kccb[rd], sysinit, sysdata, osdata);

		rtn_slots[rd] = rtn_flags | ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED;
		rd = (rd + 1U) & mask;
		kccb_ctrl->read_offset = rd;
		cmds_exec++;
		osdata->kccb_cmds_executed = cmds_exec;

		/*
		 * fw_signal_host_irq() executes fw_soc_barrier() before writing
		 * ROGUE_CR_MIPS_WRAPPER_IRQ_STATUS = 1, guaranteeing all shared
		 * memory updates are visible to the host before the IRQ fires.
		 */
		fw_signal_host_irq();

		wr = kccb_ctrl->write_offset;
	} while (rd != wr);
}
