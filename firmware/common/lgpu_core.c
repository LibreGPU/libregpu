/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * LibreGPU Vendor-Neutral Firmware Core
 *
 * Implements the LibreGPU v1.0 control-plane ABI (cmd_ring, evt_ring,
 * 64-bit timeline fences, feature gating, and fault reporting).
 */

#include "lgpu_core.h"

#define LGPU_2D_FLAGS_KNOWN_MASK ( \
	LGPU_2D_FLAG_ALPHA_OVER | LGPU_2D_FLAG_SCALE_LINEAR | \
	LGPU_2D_FLAG_ROT_90 | LGPU_2D_FLAG_ROT_180 | LGPU_2D_FLAG_ROT_270 | \
	LGPU_2D_FLAG_SRGB_SRC | LGPU_2D_FLAG_SRGB_DST | \
	LGPU_2D_FLAG_YUV_NV12 | LGPU_2D_FLAG_YUV_YUYV | LGPU_2D_FLAG_YUV_P010 | \
	LGPU_2D_FLAG_DAMAGE_CLIP | LGPU_2D_FLAG_TILED_SRC | LGPU_2D_FLAG_TILED_DST | \
	LGPU_2D_FLAG_SUBPIXEL_MASK | LGPU_2D_FLAG_SOLID_FILL)

uint16_t lgpu_fw_validate_2d_flags(uint64_t caps_features, uint32_t flags_2d)
{
	uint64_t required = 0ULL;

	if (flags_2d == 0U)
		return LGPU_OK;

	if ((flags_2d & ~LGPU_2D_FLAGS_KNOWN_MASK) != 0U)
		return LGPU_ERR_UNSUP;

	if (flags_2d & LGPU_2D_FLAG_ALPHA_OVER)
		required |= LGPU_FEAT_ALPHA_BLEND_2D;
	if (flags_2d & LGPU_2D_FLAG_SCALE_LINEAR)
		required |= LGPU_FEAT_HW_SCALE_2D;
	if (flags_2d & (LGPU_2D_FLAG_ROT_90 | LGPU_2D_FLAG_ROT_180 | LGPU_2D_FLAG_ROT_270))
		required |= LGPU_FEAT_HW_ROTATE_2D;
	if (flags_2d & (LGPU_2D_FLAG_SRGB_SRC | LGPU_2D_FLAG_SRGB_DST))
		required |= LGPU_FEAT_SRGB;
	if (flags_2d & LGPU_2D_FLAG_YUV_NV12)
		required |= LGPU_FEAT_YUV_NV12;
	if (flags_2d & LGPU_2D_FLAG_YUV_YUYV)
		required |= LGPU_FEAT_YUV_YUYV;
	if (flags_2d & LGPU_2D_FLAG_YUV_P010)
		required |= LGPU_FEAT_YUV_P010;
	if (flags_2d & LGPU_2D_FLAG_DAMAGE_CLIP)
		required |= LGPU_FEAT_DAMAGE_CLIP_2D;
	if (flags_2d & (LGPU_2D_FLAG_TILED_SRC | LGPU_2D_FLAG_TILED_DST))
		required |= LGPU_FEAT_MOD_TILED;
	if (flags_2d & LGPU_2D_FLAG_SUBPIXEL_MASK)
		required |= LGPU_FEAT_DUAL_SRC_BLEND;
	if (flags_2d & LGPU_2D_FLAG_SOLID_FILL)
		required |= LGPU_FEAT_SOLID_FILL_2D;

	if ((caps_features & required) != required)
		return LGPU_ERR_UNSUP;

	return LGPU_OK;
}

uint16_t lgpu_fw_validate_subpixel_order(uint8_t order)
{
	return (order <= (uint8_t)LGPU_SUBPIXEL_VBGR) ? LGPU_OK : LGPU_ERR_INVAL;
}

static void lgpu_zero(volatile void *dst, uint32_t len)
{
	volatile uint32_t *p = (volatile uint32_t *)dst;
	uint32_t words = len >> 2;
	uint32_t i;

	for (i = 0U; i < words; i++)
		p[i] = 0U;
}

static void lgpu_push_evt(struct lgpu_fw_ctx *ctx, const struct lgpu_evt *evt)
{
	volatile struct lgpu_control_block *cb = ctx->cb;
	const struct lgpu_hw_ops *ops = ctx->ops;
	uint32_t tail = cb->evt_tail;
	volatile struct lgpu_evt *slot = &ctx->evt_ring[tail & LGPU_EVT_RING_MASK];

	slot->op        = evt->op;
	slot->status    = evt->status;
	slot->vm_id     = evt->vm_id;
	slot->fence_id  = evt->fence_id;
	slot->fence_val = evt->fence_val;
	slot->engine    = evt->engine;
	slot->seq       = ++ctx->evt_seq;
	slot->arg0      = evt->arg0;
	slot->arg1      = evt->arg1;
	slot->arg2      = evt->arg2;
	slot->arg3      = evt->arg3;
	slot->reserved  = 0ULL;

	if (ops->mem_barrier)
		ops->mem_barrier();

	cb->evt_tail = tail + 1U;
	cb->irq_pending = 1U;

	if (ops->mem_barrier)
		ops->mem_barrier();
	if (ops->signal_host_irq)
		ops->signal_host_irq();
}

static void lgpu_signal_fence(struct lgpu_fw_ctx *ctx, uint16_t vm_id, uint32_t engine,
			      uint16_t fence_id, uint64_t fence_val, uint16_t status)
{
	struct lgpu_evt evt;

	if (status == LGPU_OK && ctx->ops->cache_flush)
		ctx->ops->cache_flush(engine);

	if (ctx->ops->mem_barrier)
		ctx->ops->mem_barrier();

	if (status == LGPU_OK && fence_id < LGPU_MAX_FENCES &&
	    fence_val > ctx->fences[fence_id])
		ctx->fences[fence_id] = fence_val;

	if (status == LGPU_OK)
		ctx->cb->jobs_completed++;

	evt.op        = LGPU_EVT_FENCE_SIGNAL;
	evt.status    = status;
	evt.vm_id     = vm_id;
	evt.fence_id  = fence_id;
	evt.fence_val = fence_val;
	evt.engine    = engine;
	evt.seq       = 0U;
	evt.arg0      = 0ULL;
	evt.arg1      = 0ULL;
	evt.arg2      = 0ULL;
	evt.arg3      = 0ULL;
	evt.reserved  = 0ULL;
	lgpu_push_evt(ctx, &evt);
}

int lgpu_fw_init(struct lgpu_fw_ctx *ctx, void *shm_base, const struct lgpu_hw_ops *ops)
{
	uint8_t *base = (uint8_t *)shm_base;
	struct lgpu_evt ready;
	int rc;

	if (!ctx || !shm_base || !ops || !ops->hw_init)
		return -(int)LGPU_ERR_INVAL;

	ctx->cb       = (volatile struct lgpu_control_block *)(base + LGPU_SHM_CTRL_OFFSET);
	ctx->cmd_ring = (volatile struct lgpu_cmd *)(base + LGPU_SHM_CMD_OFFSET);
	ctx->evt_ring = (volatile struct lgpu_evt *)(base + LGPU_SHM_EVT_OFFSET);
	ctx->fences   = (volatile uint64_t *)(base + LGPU_SHM_FENCE_OFFSET);
	ctx->ops      = ops;
	ctx->evt_seq  = 0U;

	lgpu_zero(ctx->cb, sizeof(struct lgpu_control_block));
	lgpu_zero(ctx->fences, LGPU_MAX_FENCES * sizeof(uint64_t));

	ctx->cb->fw_state  = LGPU_STATE_BOOTING;
	ctx->cb->magic     = LGPU_ABI_MAGIC;
	ctx->cb->abi_major = LGPU_ABI_MAJOR;
	ctx->cb->abi_minor = LGPU_ABI_MINOR;
	ctx->cb->cmd_size  = LGPU_CMD_RING_ENTRIES;
	ctx->cb->evt_size  = LGPU_EVT_RING_ENTRIES;

	rc = ops->hw_init(ctx->cb);
	if (rc != 0) {
		ctx->cb->fw_state = LGPU_STATE_FAULT;
		return rc;
	}

	if (ops->mem_barrier)
		ops->mem_barrier();

	ctx->cb->fw_state = LGPU_STATE_READY;

	ready.op        = LGPU_EVT_READY;
	ready.status    = LGPU_OK;
	ready.vm_id     = 0U;
	ready.fence_id  = 0U;
	ready.fence_val = 0ULL;
	ready.engine    = LGPU_ENGINE_NONE;
	ready.seq       = 0U;
	ready.arg0      = ctx->cb->caps_engines;
	ready.arg1      = ctx->cb->caps_features;
	ready.arg2      = ctx->cb->device_id;
	ready.arg3      = 0ULL;
	ready.reserved  = 0ULL;
	lgpu_push_evt(ctx, &ready);
	return 0;
}

static uint16_t lgpu_map_rc(int rc)
{
	if (rc == 0)
		return LGPU_OK;
	if (rc < 0 && (-rc) <= (int)LGPU_ERR_UNSUP)
		return (uint16_t)(-rc);
	return LGPU_ERR_FAULT;
}

static void lgpu_exec_cmd(struct lgpu_fw_ctx *ctx, const struct lgpu_cmd *cmd)
{
	volatile struct lgpu_control_block *cb = ctx->cb;
	const struct lgpu_hw_ops *ops = ctx->ops;
	struct lgpu_evt evt;
	uint32_t hb = cb->heartbeat + 1U;
	uint16_t st = LGPU_OK;

	cb->heartbeat = hb;

	switch (cmd->op) {
	case LGPU_OP_NOP:
		return;

	case LGPU_OP_PING:
		evt.op        = LGPU_EVT_PONG;
		evt.status    = LGPU_OK;
		evt.vm_id     = cmd->vm_id;
		evt.fence_id  = 0U;
		evt.fence_val = 0ULL;
		evt.engine    = LGPU_ENGINE_NONE;
		evt.seq       = 0U;
		evt.arg0      = cmd->arg0;
		evt.arg1      = (uint64_t)hb;
		evt.arg2      = 0ULL;
		evt.arg3      = 0ULL;
		evt.reserved  = 0ULL;
		lgpu_push_evt(ctx, &evt);
		return;

	case LGPU_OP_VM_BIND:
		if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if (ops->vm_bind_ext)
			st = lgpu_map_rc(ops->vm_bind_ext(cmd->vm_id, cmd->arg0,
							  cmd->arg1, cmd->arg2,
							  cmd->arg3));
		else if (!ops->vm_bind)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ops->vm_bind(cmd->vm_id, cmd->arg0));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_MMU,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_VM_UNBIND:
		if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if (!ops->vm_unbind)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ops->vm_unbind(cmd->vm_id));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_MMU,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_TLB_FLUSH:
		if (cmd->vm_id != LGPU_VM_ID_ALL && cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if (!ops->tlb_flush)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ops->tlb_flush(cmd->vm_id, cmd->arg0, cmd->arg1));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_MMU,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_SUBMIT_COMPUTE:
		if ((cb->caps_engines & LGPU_CAP_COMPUTE) == 0ULL || !ops->submit_compute)
			st = LGPU_ERR_UNSUP;
		else if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else
			st = lgpu_map_rc(ops->submit_compute(cmd->vm_id, cmd->arg0, cmd->arg1));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_COMPUTE,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_SUBMIT_2D:
		if ((cb->caps_engines & LGPU_CAP_2D) == 0ULL || !ops->submit_2d)
			st = LGPU_ERR_UNSUP;
		else if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if ((cmd->arg2 >> 32) != 0ULL ||
			 lgpu_fw_validate_2d_flags(cb->caps_features,
						   (uint32_t)cmd->arg2) != LGPU_OK)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ops->submit_2d(cmd->vm_id, cmd->arg0, cmd->arg1));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_2D,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_SUBMIT_3D:
		if ((cb->caps_engines & LGPU_CAP_3D) == 0ULL || !ops->submit_3d)
			st = LGPU_ERR_UNSUP;
		else if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else
			st = lgpu_map_rc(ops->submit_3d(cmd->vm_id, cmd->arg0,
							cmd->arg1, cmd->arg2));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_3D,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_POWER_CTRL:
		if (!ops->power_ctrl) {
			st = LGPU_ERR_UNSUP;
		} else {
			st = lgpu_map_rc(ops->power_ctrl(cmd->flags));
			if (st == LGPU_OK) {
				if (cmd->flags == LGPU_PWR_SUSPEND)
					cb->fw_state = LGPU_STATE_IDLE;
				else if (cmd->flags == LGPU_PWR_RESUME ||
					 cmd->flags == LGPU_PWR_RESET)
					cb->fw_state = LGPU_STATE_READY;
			}
		}
		evt.op        = LGPU_EVT_POWER_ACK;
		evt.status    = st;
		evt.vm_id     = 0U;
		evt.fence_id  = 0U;
		evt.fence_val = 0ULL;
		evt.engine    = LGPU_ENGINE_NONE;
		evt.seq       = 0U;
		evt.arg0      = cmd->arg0;
		evt.arg1      = (uint64_t)cmd->flags;
		evt.arg2      = 0ULL;
		evt.arg3      = 0ULL;
		evt.reserved  = 0ULL;
		lgpu_push_evt(ctx, &evt);
		return;

	default:
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_NONE,
				  cmd->fence_id, cmd->fence_val, LGPU_ERR_UNSUP);
		return;
	}
}

static void lgpu_read_and_exec_slot(struct lgpu_fw_ctx *ctx,
				    volatile const struct lgpu_cmd *slot)
{
	struct lgpu_cmd cmd;

	cmd.op             = slot->op;
	cmd.flags          = slot->flags;
	cmd.vm_id          = slot->vm_id;
	cmd.fence_id       = slot->fence_id;
	cmd.fence_val      = slot->fence_val;
	cmd.wait_fence_val = slot->wait_fence_val;
	cmd.wait_fence_id  = slot->wait_fence_id;
	cmd.seq            = slot->seq;
	cmd.arg0           = slot->arg0;
	cmd.arg1           = slot->arg1;
	cmd.arg2           = slot->arg2;
	cmd.arg3           = slot->arg3;

	lgpu_exec_cmd(ctx, &cmd);
}

uint32_t lgpu_fw_poll_commands(struct lgpu_fw_ctx *ctx)
{
	volatile struct lgpu_control_block *cb = ctx->cb;
	volatile struct lgpu_cmd *ring = ctx->cmd_ring;
	uint32_t head = cb->cmd_head;
	uint32_t tail;
	uint32_t processed = 0U;

	while ((tail = cb->cmd_tail) != head) {
		uint32_t pending = tail - head;

		if (pending > LGPU_CMD_RING_ENTRIES)
			pending = LGPU_CMD_RING_ENTRIES;

		if (ctx->ops->mem_barrier)
			ctx->ops->mem_barrier();

		if (pending == 1U) {
			/* O(1) fast-path for single pending command. */
			lgpu_read_and_exec_slot(ctx, &ring[head & LGPU_CMD_RING_MASK]);
		} else {
			uint32_t prio_mask = 0U;
			uint32_t i;

			for (i = 0U; i < pending; i++) {
				uint32_t p = (uint32_t)ring[(head + i) & LGPU_CMD_RING_MASK].flags &
					     LGPU_CMD_PRIO_MASK;
				prio_mask |= (1U << p);
			}

			if ((prio_mask & (prio_mask - 1U)) == 0U) {
				/* All pending commands share one priority: single FIFO pass. */
				for (i = 0U; i < pending; i++)
					lgpu_read_and_exec_slot(ctx,
								&ring[(head + i) & LGPU_CMD_RING_MASK]);
			} else {
				uint32_t prio;

				for (prio = LGPU_CMD_PRIO_REALTIME + 1U; prio > 0U; prio--) {
					uint32_t target = prio - 1U;

					if ((prio_mask & (1U << target)) == 0U)
						continue;

					for (i = 0U; i < pending; i++) {
						volatile struct lgpu_cmd *slot =
							&ring[(head + i) & LGPU_CMD_RING_MASK];

						if (((uint32_t)slot->flags & LGPU_CMD_PRIO_MASK) != target)
							continue;

						lgpu_read_and_exec_slot(ctx, slot);
					}
				}
			}
		}

		processed += pending;
		head += pending;
		cb->cmd_head = head;
	}

	return processed;
}

void lgpu_fw_report_fault(struct lgpu_fw_ctx *ctx, uint16_t vm_id, uint32_t engine,
			  uint64_t fault_iova, uint64_t hw_status)
{
	struct lgpu_evt evt;

	ctx->cb->faults_count++;
	ctx->cb->fw_state = LGPU_STATE_FAULT;

	evt.op        = LGPU_EVT_FAULT;
	evt.status    = LGPU_ERR_FAULT;
	evt.vm_id     = vm_id;
	evt.fence_id  = 0U;
	evt.fence_val = 0ULL;
	evt.engine    = engine;
	evt.seq       = 0U;
	evt.arg0      = fault_iova;
	evt.arg1      = hw_status;
	evt.arg2      = 0ULL;
	evt.arg3      = 0ULL;
	evt.reserved  = 0ULL;
	lgpu_push_evt(ctx, &evt);
}
