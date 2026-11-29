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
	volatile uint8_t *p = (volatile uint8_t *)dst;
	uint32_t i;

	for (i = 0U; i < len; i++)
		p[i] = 0U;
}

static void lgpu_push_evt(struct lgpu_fw_ctx *ctx, const struct lgpu_evt *evt)
{
	uint32_t tail = ctx->cb->evt_tail;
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

	if (ctx->ops->mem_barrier)
		ctx->ops->mem_barrier();

	ctx->cb->evt_tail = tail + 1U;
	ctx->cb->irq_pending = 1U;

	if (ctx->ops->mem_barrier)
		ctx->ops->mem_barrier();
	if (ctx->ops->signal_host_irq)
		ctx->ops->signal_host_irq();
}

static void lgpu_signal_fence(struct lgpu_fw_ctx *ctx, uint16_t vm_id, uint32_t engine,
			      uint16_t fence_id, uint64_t fence_val, uint16_t status)
{
	struct lgpu_evt evt;

	if (status == LGPU_OK && ctx->ops->cache_flush)
		ctx->ops->cache_flush(engine);

	if (ctx->ops->mem_barrier)
		ctx->ops->mem_barrier();

	if (status == LGPU_OK && fence_id < LGPU_MAX_FENCES)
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
	struct lgpu_evt evt;
	uint16_t st = LGPU_OK;

	ctx->cb->heartbeat++;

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
		evt.arg1      = (uint64_t)ctx->cb->heartbeat;
		evt.arg2      = 0ULL;
		evt.arg3      = 0ULL;
		evt.reserved  = 0ULL;
		lgpu_push_evt(ctx, &evt);
		return;

	case LGPU_OP_VM_BIND:
		if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if (!ctx->ops->vm_bind)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ctx->ops->vm_bind(cmd->vm_id, cmd->arg0));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_MMU,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_VM_UNBIND:
		if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if (!ctx->ops->vm_unbind)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ctx->ops->vm_unbind(cmd->vm_id));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_MMU,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_TLB_FLUSH:
		if (cmd->vm_id != LGPU_VM_ID_ALL && cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if (!ctx->ops->tlb_flush)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ctx->ops->tlb_flush(cmd->vm_id, cmd->arg0, cmd->arg1));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_MMU,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_SUBMIT_COMPUTE:
		if ((ctx->cb->caps_engines & LGPU_CAP_COMPUTE) == 0ULL || !ctx->ops->submit_compute)
			st = LGPU_ERR_UNSUP;
		else if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else
			st = lgpu_map_rc(ctx->ops->submit_compute(cmd->vm_id, cmd->arg0, cmd->arg1));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_COMPUTE,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_SUBMIT_2D:
		if ((ctx->cb->caps_engines & LGPU_CAP_2D) == 0ULL || !ctx->ops->submit_2d)
			st = LGPU_ERR_UNSUP;
		else if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else if ((cmd->arg2 >> 32) != 0ULL ||
			 lgpu_fw_validate_2d_flags(ctx->cb->caps_features,
						   (uint32_t)cmd->arg2) != LGPU_OK)
			st = LGPU_ERR_UNSUP;
		else
			st = lgpu_map_rc(ctx->ops->submit_2d(cmd->vm_id, cmd->arg0, cmd->arg1));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_2D,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_SUBMIT_3D:
		if ((ctx->cb->caps_engines & LGPU_CAP_3D) == 0ULL || !ctx->ops->submit_3d)
			st = LGPU_ERR_UNSUP;
		else if (cmd->vm_id >= LGPU_MAX_VMS)
			st = LGPU_ERR_INVAL;
		else
			st = lgpu_map_rc(ctx->ops->submit_3d(cmd->vm_id, cmd->arg0,
							     cmd->arg1, cmd->arg2));
		lgpu_signal_fence(ctx, cmd->vm_id, LGPU_ENGINE_3D,
				  cmd->fence_id, cmd->fence_val, st);
		return;

	case LGPU_OP_POWER_CTRL:
		if (!ctx->ops->power_ctrl) {
			st = LGPU_ERR_UNSUP;
		} else {
			st = lgpu_map_rc(ctx->ops->power_ctrl(cmd->flags));
			if (st == LGPU_OK) {
				if (cmd->flags == LGPU_PWR_SUSPEND)
					ctx->cb->fw_state = LGPU_STATE_IDLE;
				else if (cmd->flags == LGPU_PWR_RESUME ||
					 cmd->flags == LGPU_PWR_RESET)
					ctx->cb->fw_state = LGPU_STATE_READY;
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

uint32_t lgpu_fw_poll_commands(struct lgpu_fw_ctx *ctx)
{
	uint32_t processed = 0U;

	while (ctx->cb->cmd_head != ctx->cb->cmd_tail) {
		uint32_t head = ctx->cb->cmd_head;
		uint32_t tail = ctx->cb->cmd_tail;
		uint32_t count = tail - head;
		uint32_t prio;

		if (count > LGPU_CMD_RING_ENTRIES)
			count = LGPU_CMD_RING_ENTRIES;

		if (ctx->ops->mem_barrier)
			ctx->ops->mem_barrier();

		for (prio = LGPU_CMD_PRIO_REALTIME + 1U; prio > 0U; prio--) {
			uint32_t target = prio - 1U;
			uint32_t i;

			for (i = 0U; i < count; i++) {
				volatile struct lgpu_cmd *slot =
					&ctx->cmd_ring[(head + i) & LGPU_CMD_RING_MASK];
				struct lgpu_cmd cmd;

				if (((uint32_t)slot->flags & LGPU_CMD_PRIO_MASK) != target)
					continue;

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
				processed++;
			}
		}

		ctx->cb->cmd_head = head + count;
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
