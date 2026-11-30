/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Client CCB ring parser, UFO sync fences, and single-context CDM compute DM.
 * Implements specs/05_cdm_compute.md.
 */

#include <stddef.h>
#include "fw_abi.h"
#include "mmio.h"

struct fw_active_cdm {
	bool                              active;
	volatile struct fw_commoncontext *ctx;
	uint32_t                          ctx_fw_addr;
	volatile struct fw_memcontext    *memctx;
	uint32_t                          next_read_offset;
};

static struct fw_active_cdm fw_cdm_state;
static uint32_t fw_cdm_last_cswitch_ctx;

void fw_cdm_reset_state(void)
{
	fw_cdm_state.active = false;
	fw_cdm_state.ctx = NULL;
	fw_cdm_state.ctx_fw_addr = 0U;
	fw_cdm_state.memctx = NULL;
	fw_cdm_state.next_read_offset = 0U;
	fw_cdm_last_cswitch_ctx = 0U;
}

static bool check_ufo_fence(const volatile struct fw_ufo *ufos, uint32_t count,
			    bool is_pr, volatile struct fw_commoncontext *ctx)
{
	for (; count != 0U; count--, ufos++) {
		uint32_t addr = ufos->addr;
		uint32_t target;
		uint32_t cur;
		bool ok;

		if (addr == 0U)
			continue;

		target = ufos->value;
		cur = *(volatile uint32_t *)fw_resolve_fw_addr(addr);
		ok = is_pr ? ((int32_t)(cur - target) >= 0) : (cur == target);

		if (!ok) {
			ctx->last_failed_ufo.addr = addr;
			ctx->last_failed_ufo.value = target;
			return false;
		}
	}

	return true;
}

static void execute_ufo_updates(const volatile struct fw_ufo *ufos, uint32_t count)
{
	for (; count != 0U; count--, ufos++) {
		uint32_t addr = ufos->addr;

		if (addr != 0U)
			*(volatile uint32_t *)fw_resolve_fw_addr(addr) = ufos->value;
	}
}

bool fw_cccb_drain_trailing(volatile struct fw_commoncontext *ctx,
			    volatile struct fw_cccb_ctl *ctl, uint32_t rd)
{
	uint32_t wrap_mask;
	volatile uint8_t *ring;
	bool updated_ufo = false;

	if (rd == ctl->write_offset) {
		ctl->read_offset = rd;
		return false;
	}

	wrap_mask = ctl->wrap_mask;
	ring = (volatile uint8_t *)fw_resolve_fw_addr(ctx->ccb_fw_addr);

	do {
		const volatile struct fw_ccb_cmd_header *hdr =
			(const volatile struct fw_ccb_cmd_header *)(ring + rd);
		uint32_t cmd_type = hdr->cmd_type;
		uint32_t cmd_size = hdr->cmd_size;
		uint32_t next_off = (rd + (uint32_t)sizeof(*hdr) + cmd_size) & wrap_mask;

		if (cmd_type == ROGUE_FWIF_CCB_CMD_TYPE_PADDING) {
			rd = next_off;
		} else if (cmd_type == ROGUE_FWIF_CCB_CMD_TYPE_UPDATE) {
			const volatile struct fw_ufo *ufos =
				(const volatile struct fw_ufo *)(ring + rd + sizeof(*hdr));
			execute_ufo_updates(ufos, cmd_size / (uint32_t)sizeof(struct fw_ufo));
			rd = next_off;
			updated_ufo = true;
		} else {
			break;
		}
	} while (rd != ctl->write_offset);

	ctl->read_offset = rd;
	return updated_ufo;
}

int fw_cdm_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		const volatile struct fw_cmd_compute *cmd, uint32_t next_off)
{
	uint32_t memctx_addr;
	volatile struct fw_memcontext *memctx;
	const volatile struct fw_computecontext *fw_compute_ctx;
	const volatile struct fw_cdm_registers_cswitch *cswitch;

	if (ctx == NULL || cmd == NULL)
		return -1;

	memctx_addr = ctx->fw_mem_context_fw_addr;
	if (memctx_addr == 0U)
		return -1;

	memctx = (volatile struct fw_memcontext *)fw_resolve_fw_addr(memctx_addr);
	if (fw_bif_activate_memctx(memctx, memctx_addr, PVR_FWIF_DM_CDM) < 0)
		return -1;

	fw_cdm_state.ctx = ctx;
	fw_cdm_state.ctx_fw_addr = ctx_fw_addr;
	fw_cdm_state.memctx = memctx;
	fw_cdm_state.next_read_offset = next_off;
	fw_cdm_state.active = true;

	fw_pow_dm_start(PVR_FWIF_DM_CDM);

	fw_compute_ctx = (const volatile struct fw_computecontext *)ctx;
	cswitch = &fw_compute_ctx->ctxswitch_regs;

	/* Program CDM control registers via broadcast bank 0xCFA00000. */
	fw_cr_bcast_write64(CR_CDM_CTRL_STREAM_BASE, cmd->regs.cdm_ctrl_stream_base);
	fw_cr_bcast_write64(CR_TPU_BORDER_COLOUR_TABLE_CDM, cmd->regs.tpu_border_colour_table);
	fw_cr_bcast_write64(CR_CDM_CONTEXT_STATE_BASE, cmd->regs.cdm_context_state_base_addr);
	fw_cr_bcast_write32(CR_TPU_TAG_CDM_CTRL, cmd->regs.tpu_tag_cdm_ctrl);
	if (ctx_fw_addr == 0U || ctx_fw_addr != fw_cdm_last_cswitch_ctx) {
		fw_cr_bcast_write64(CR_CDM_CONTEXT_PDS0, cswitch->cdmreg_cdm_context_pds0);
		fw_cr_bcast_write32(CR_CDM_CONTEXT_PDS1, (uint32_t)cswitch->cdmreg_cdm_context_pds1);
		fw_cr_bcast_write64(CR_CDM_TERMINATE_PDS, cswitch->cdmreg_cdm_terminate_pds);
		fw_cr_bcast_write32(CR_CDM_TERMINATE_PDS1,
				    (uint32_t)cswitch->cdmreg_cdm_terminate_pds1);
		fw_cr_bcast_write64(CR_CDM_CONTEXT_LOAD_PDS0, cswitch->cdmreg_cdm_resume_pds0);
		fw_cdm_last_cswitch_ctx = ctx_fw_addr;
	}
	fw_cr_bcast_write32(CR_CDM_CONTEXT_LOAD_PDS1, cmd->regs.cdm_resume_pds1);

	/* Start fresh CDM compute kick via broadcast bank (0xCFA00478 = 1). */
	fw_cr_bcast_write32(CR_CDM_START, 1U);

	return 0;
}

__attribute__((weak))
int fw_cccb_handle_render_cmd(uint32_t cmd_type, volatile struct fw_commoncontext *ctx,
			      uint32_t ctx_fw_addr, const volatile uint8_t *payload,
			      uint32_t next_off)
{
	(void)cmd_type;
	(void)ctx;
	(void)ctx_fw_addr;
	(void)payload;
	(void)next_off;
	return -1;
}

__attribute__((weak))
int fw_render_irq_dm_hook(uint32_t dm, uint32_t dm_status)
{
	(void)dm;
	(void)dm_status;
	return 0;
}

__attribute__((weak))
int fw_render_cleanup_busy(uint32_t cleanup_type, uint32_t resource_fw_addr)
{
	(void)cleanup_type;
	(void)resource_fw_addr;
	return 0;
}

__attribute__((weak))
void fw_render_register_pending_frag(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr)
{
	(void)ctx;
	(void)ctx_fw_addr;
}

__attribute__((weak))
bool fw_sched_is_enabled(void)
{
	return false;
}

__attribute__((weak))
int fw_sched_enqueue(uint32_t dm, volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr)
{
	(void)dm;
	(void)ctx;
	(void)ctx_fw_addr;
	return 0;
}

__attribute__((weak))
bool fw_sched_is_ctx_queued(uint32_t ctx_fw_addr)
{
	(void)ctx_fw_addr;
	return false;
}

__attribute__((weak))
bool fw_sched_dm_is_empty(uint32_t dm)
{
	(void)dm;
	return true;
}

__attribute__((weak))
void fw_sched_run_dm(uint32_t dm)
{
	(void)dm;
}

__attribute__((weak))
void fw_sched_on_ufo_update(void)
{
}

__attribute__((weak))
void fw_sched_on_dm_complete(uint32_t dm, volatile struct fw_commoncontext *ctx,
			     uint32_t ctx_fw_addr)
{
	(void)dm;
	(void)ctx;
	(void)ctx_fw_addr;
}

void fw_cdm_hwr_abort(void)
{
	fw_cdm_last_cswitch_ctx = 0U;

	if (!fw_cdm_state.active)
		return;

	if (fw_cdm_state.ctx != NULL) {
		volatile struct fw_cccb_ctl *ctl =
			(volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(
				fw_cdm_state.ctx->ccbctl_fw_addr);
		ctl->read_offset = fw_cdm_state.next_read_offset;
	}
	fw_bif_deactivate_memctx(fw_cdm_state.memctx, PVR_FWIF_DM_CDM);
	fw_cdm_state.active = false;
	fw_cdm_state.ctx = NULL;
	fw_cdm_state.ctx_fw_addr = 0U;
	fw_cdm_state.memctx = NULL;
}

int fw_cccb_process(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr)
{
	volatile struct fw_cccb_ctl *ctl;
	volatile uint8_t *ring;
	uint32_t ccbctl_addr;
	uint32_t ccb_addr;
	uint32_t rd;
	uint32_t wrap_mask;

	if (ctx == NULL)
		return FW_CCCB_IDLE;

	ccbctl_addr = ctx->ccbctl_fw_addr;
	ccb_addr = ctx->ccb_fw_addr;
	if (ccbctl_addr == 0U || ccb_addr == 0U)
		return FW_CCCB_IDLE;

	ctl = (volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(ccbctl_addr);
	rd = ctl->read_offset;
	if (rd == ctl->write_offset)
		return FW_CCCB_IDLE;

	wrap_mask = ctl->wrap_mask;
	ring = (volatile uint8_t *)fw_resolve_fw_addr(ccb_addr);

	do {
		const volatile struct fw_ccb_cmd_header *hdr =
			(const volatile struct fw_ccb_cmd_header *)(ring + rd);
		uint32_t cmd_type = hdr->cmd_type;
		uint32_t cmd_size = hdr->cmd_size;
		uint32_t next_off = (rd + (uint32_t)sizeof(*hdr) + cmd_size) & wrap_mask;
		const volatile uint8_t *payload = ring + rd + sizeof(*hdr);

		switch (cmd_type) {
		case ROGUE_FWIF_CCB_CMD_TYPE_PADDING:
		case ROGUE_FWIF_CCB_CMD_TYPE_FRAG_PR:
			rd = next_off;
			ctl->read_offset = rd;
			break;

		case ROGUE_FWIF_CCB_CMD_TYPE_FENCE:
		case ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR: {
			const volatile struct fw_ufo *ufos =
				(const volatile struct fw_ufo *)payload;
			uint32_t num_ufos = cmd_size / (uint32_t)sizeof(struct fw_ufo);
			bool is_pr = (cmd_type == ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR);

			if (!check_ufo_fence(ufos, num_ufos, is_pr, ctx))
				return FW_CCCB_STALLED;

			rd = next_off;
			ctl->dep_offset = rd;
			ctl->read_offset = rd;
			break;
		}

		case ROGUE_FWIF_CCB_CMD_TYPE_UPDATE: {
			const volatile struct fw_ufo *ufos =
				(const volatile struct fw_ufo *)payload;
			uint32_t num_ufos = cmd_size / (uint32_t)sizeof(struct fw_ufo);

			execute_ufo_updates(ufos, num_ufos);
			rd = next_off;
			ctl->read_offset = rd;
			fw_signal_host_irq();
			fw_sched_on_ufo_update();
			break;
		}

		case ROGUE_FWIF_CCB_CMD_TYPE_CDM: {
			const volatile struct fw_cmd_compute *cmd_comp =
				(const volatile struct fw_cmd_compute *)payload;

			if (!fw_pow_can_schedule() || fw_cdm_state.active)
				return FW_CCCB_BUSY;

			if (fw_cdm_kick(ctx, ctx_fw_addr, cmd_comp, next_off) != 0)
				return FW_CCCB_BUSY;

			return FW_CCCB_RUNNING;
		}

		case ROGUE_FWIF_CCB_CMD_TYPE_GEOM:
		case ROGUE_FWIF_CCB_CMD_TYPE_FRAG:
		case ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D: {
			int rc = fw_cccb_handle_render_cmd(cmd_type, ctx, ctx_fw_addr,
							   payload, next_off);
			if (rc >= 0)
				return rc;
			rd = next_off;
			ctl->read_offset = rd;
			break;
		}

		default:
			/* Unknown command: advance safely so the ring cannot wedge. */
			rd = next_off;
			ctl->read_offset = rd;
			break;
		}
	} while (rd != ctl->write_offset);

	return FW_CCCB_IDLE;
}

int fw_cdm_irq_complete(void)
{
	volatile struct fw_commoncontext *ctx;
	uint32_t ctx_fw_addr;
	uint32_t next_off;
	volatile struct fw_cccb_ctl *ctl;
	bool updated_ufo;

	if (!fw_cdm_state.active)
		return 0;

	/* Flush USC/PDS/TPU/MCU/SLC caches to DRAM before updating host UFO fence. */
	fw_caches_flushinval_dm(PVR_FWIF_DM_CDM);

	ctx = fw_cdm_state.ctx;
	ctx_fw_addr = fw_cdm_state.ctx_fw_addr;
	next_off = fw_cdm_state.next_read_offset;
	ctl = (volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(ctx->ccbctl_fw_addr);

	fw_bif_deactivate_memctx(fw_cdm_state.memctx, PVR_FWIF_DM_CDM);
	fw_cdm_state.active = false;

	/* Advance read_offset and drain trailing PADDING/UPDATE before host IRQ. */
	updated_ufo = fw_cccb_drain_trailing(ctx, ctl, next_off);

	fw_pow_dm_done(PVR_FWIF_DM_CDM);
	fw_signal_host_irq();
	fw_sched_on_dm_complete(PVR_FWIF_DM_CDM, ctx, ctx_fw_addr);
	if (updated_ufo)
		fw_sched_on_ufo_update();
	return 1;
}

/* Strong overrides for M2 KCCB/IRQ hooks. */
void fw_dm_kick(const struct fw_kccb_cmd_kick_data *kick)
{
	volatile struct fw_commoncontext *ctx;
	volatile struct fw_cccb_ctl *ctl;
	uint32_t dm;

	if (kick == NULL || kick->context_fw_addr == 0U)
		return;

	ctx = (volatile struct fw_commoncontext *)fw_resolve_fw_addr(kick->context_fw_addr);
	ctl = (volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(ctx->ccbctl_fw_addr);

	ctl->write_offset = kick->client_woff_update;
	if (kick->client_wrap_mask_update != 0U)
		ctl->wrap_mask = kick->client_wrap_mask_update;

	dm = ctx->dm;
	if (fw_sched_is_enabled()) {
		uint32_t irq_state = fw_irq_save();
		if (fw_sched_dm_is_empty(dm) &&
		    (fw_pow_get_dm_active_mask() & (1U << dm)) == 0U &&
		    fw_pow_can_schedule()) {
			int rc = fw_cccb_process(ctx, kick->context_fw_addr);
			if (rc == FW_CCCB_STALLED || rc == FW_CCCB_BUSY)
				(void)fw_sched_enqueue(dm, ctx, kick->context_fw_addr);
			fw_irq_restore(irq_state);
		} else {
			fw_irq_restore(irq_state);
			(void)fw_sched_enqueue(dm, ctx, kick->context_fw_addr);
			fw_sched_run_dm(dm);
		}
	} else {
		int rc = fw_cccb_process(ctx, kick->context_fw_addr);
		if (dm == PVR_FWIF_DM_FRAG && (rc == FW_CCCB_STALLED || rc == FW_CCCB_BUSY))
			fw_render_register_pending_frag(ctx, kick->context_fw_addr);
	}
}

int fw_irq_dm_hook(uint32_t dm, uint32_t dm_status)
{
	if (dm == PVR_FWIF_DM_CDM && (dm_status & CR_EVENT_STATUS_CDM_MASK) != 0U)
		return fw_cdm_irq_complete();
	return fw_render_irq_dm_hook(dm, dm_status);
}

int fw_cleanup_resource(uint32_t cleanup_type, uint32_t resource_fw_addr)
{
	if (fw_render_cleanup_busy(cleanup_type, resource_fw_addr) != 0)
		return -1;

	if (cleanup_type == ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT) {
		volatile struct fw_commoncontext *ctx;

		if (fw_cdm_state.active && fw_cdm_state.ctx_fw_addr == resource_fw_addr)
			return -1;
		if (fw_sched_is_ctx_queued(resource_fw_addr))
			return -1;
		if (fw_cdm_last_cswitch_ctx == resource_fw_addr)
			fw_cdm_last_cswitch_ctx = 0U;

		ctx = (volatile struct fw_commoncontext *)fw_resolve_fw_addr(resource_fw_addr);
		if (ctx != NULL) {
			uint32_t memctx_addr = ctx->fw_mem_context_fw_addr;

			if (memctx_addr != 0U) {
				volatile struct fw_memcontext *memctx =
					(volatile struct fw_memcontext *)fw_resolve_fw_addr(
						memctx_addr);
				return fw_bif_release_memctx(memctx, memctx_addr);
			}
		}
	}
	return 0;
}
