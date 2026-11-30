/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Multi-context ready-queue scheduler and concurrent DM dispatcher
 * for open-rgx-fw (PowerVR Rogue BVNC 36.56.104.183).
 * Implements specs/07_multi_context_scheduling.md.
 */

#include <stddef.h>
#include "fw_abi.h"
#include "mmio.h"

#define FW_SCHED_DM_COUNT  3U
#define FW_SCHED_IDX_MASK  (FW_SCHED_QUEUE_CAPACITY - 1U)

_Static_assert(PVR_FWIF_DM_FRAG == PVR_FWIF_DM_GEOM + 1U &&
	       PVR_FWIF_DM_CDM == PVR_FWIF_DM_GEOM + 2U,
	       "DM IDs must be contiguous for queue indexing");

struct fw_sched_dm_queue {
	volatile struct fw_commoncontext *ctx[FW_SCHED_QUEUE_CAPACITY];
	uint32_t                          ctx_fw_addr[FW_SCHED_QUEUE_CAPACITY];
	uint32_t                          head;
	uint32_t                          tail;
	uint32_t                          count;
};

static struct fw_sched_dm_queue fw_sched_queues[FW_SCHED_DM_COUNT];

static int dm_to_queue_idx(uint32_t dm)
{
	uint32_t idx = dm - PVR_FWIF_DM_GEOM;

	return (idx < FW_SCHED_DM_COUNT) ? (int)idx : -1;
}

static int sched_enqueue_locked(struct fw_sched_dm_queue *q,
				volatile struct fw_commoncontext *ctx,
				uint32_t ctx_fw_addr)
{
	uint32_t count = q->count;
	uint32_t slot = q->head;
	uint32_t i;

	/* Deduplicate: if already queued, succeed without inserting a duplicate. */
	for (i = 0U; i < count; i++) {
		if (q->ctx_fw_addr[slot] == ctx_fw_addr)
			return 0;
		slot = (slot + 1U) & FW_SCHED_IDX_MASK;
	}

	if (count >= FW_SCHED_QUEUE_CAPACITY)
		return -1;

	slot = q->tail;
	q->ctx[slot] = ctx;
	q->ctx_fw_addr[slot] = ctx_fw_addr;
	q->tail = (slot + 1U) & FW_SCHED_IDX_MASK;
	q->count = count + 1U;
	return 0;
}

bool fw_sched_is_enabled(void)
{
	return true;
}

void fw_sched_init(void)
{
	uint32_t q;

	for (q = 0U; q < FW_SCHED_DM_COUNT; q++) {
		fw_sched_queues[q].head = 0U;
		fw_sched_queues[q].tail = 0U;
		fw_sched_queues[q].count = 0U;
	}
}

int fw_sched_enqueue(uint32_t dm, volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr)
{
	int qidx = dm_to_queue_idx(dm);
	uint32_t flags;
	int rc;

	if (qidx < 0 || ctx == NULL || ctx_fw_addr == 0U)
		return -1;

	flags = fw_irq_save();
	rc = sched_enqueue_locked(&fw_sched_queues[qidx], ctx, ctx_fw_addr);
	fw_irq_restore(flags);
	return rc;
}

bool fw_sched_is_ctx_queued(uint32_t ctx_fw_addr)
{
	uint32_t flags;
	uint32_t qidx;

	if (ctx_fw_addr == 0U)
		return false;

	if ((fw_sched_queues[0].count | fw_sched_queues[1].count | fw_sched_queues[2].count) == 0U)
		return false;

	flags = fw_irq_save();
	for (qidx = 0U; qidx < FW_SCHED_DM_COUNT; qidx++) {
		const struct fw_sched_dm_queue *q = &fw_sched_queues[qidx];
		uint32_t slot = q->head;
		uint32_t i;

		for (i = 0U; i < q->count; i++) {
			if (q->ctx_fw_addr[slot] == ctx_fw_addr) {
				fw_irq_restore(flags);
				return true;
			}
			slot = (slot + 1U) & FW_SCHED_IDX_MASK;
		}
	}
	fw_irq_restore(flags);
	return false;
}

bool fw_sched_dm_is_empty(uint32_t dm)
{
	int qidx = dm_to_queue_idx(dm);

	if (qidx < 0)
		return true;
	return fw_sched_queues[qidx].count == 0U;
}

uint32_t fw_sched_queue_count(uint32_t dm)
{
	int qidx = dm_to_queue_idx(dm);

	if (qidx < 0)
		return 0U;
	return fw_sched_queues[qidx].count;
}

void fw_sched_run_dm(uint32_t dm)
{
	int qidx = dm_to_queue_idx(dm);
	struct fw_sched_dm_queue *q;
	uint32_t flags;
	uint32_t attempts;
	uint32_t i;

	if (qidx < 0)
		return;

	q = &fw_sched_queues[qidx];
	if (q->count == 0U)
		return;

	flags = fw_irq_save();
	if (q->count == 0U || !fw_pow_can_schedule() ||
	    (fw_pow_get_dm_active_mask() & (1U << dm)) != 0U) {
		fw_irq_restore(flags);
		return;
	}

	attempts = q->count;

	for (i = 0U; i < attempts && q->count > 0U; i++) {
		uint32_t head = q->head;
		volatile struct fw_commoncontext *ctx = q->ctx[head];
		uint32_t ctx_fw_addr = q->ctx_fw_addr[head];
		int rc;

		q->head = (head + 1U) & FW_SCHED_IDX_MASK;
		q->count--;

		rc = fw_cccb_process(ctx, ctx_fw_addr);
		if (rc == FW_CCCB_RUNNING) {
			break;
		} else if (rc == FW_CCCB_STALLED) {
			(void)sched_enqueue_locked(q, ctx, ctx_fw_addr);
		} else if (rc == FW_CCCB_BUSY) {
			(void)sched_enqueue_locked(q, ctx, ctx_fw_addr);
			break;
		}
		/* FW_CCCB_IDLE: context CCCB drained; do not re-enqueue. */
	}

	fw_irq_restore(flags);
}

void fw_sched_on_ufo_update(void)
{
	if (fw_sched_queues[0].count != 0U)
		fw_sched_run_dm(PVR_FWIF_DM_GEOM);
	if (fw_sched_queues[1].count != 0U)
		fw_sched_run_dm(PVR_FWIF_DM_FRAG);
	if (fw_sched_queues[2].count != 0U)
		fw_sched_run_dm(PVR_FWIF_DM_CDM);
}

void fw_sched_on_dm_complete(uint32_t dm, volatile struct fw_commoncontext *ctx,
			     uint32_t ctx_fw_addr)
{
	if (ctx != NULL) {
		uint32_t ctl_addr = ctx->ccbctl_fw_addr;

		if (ctl_addr != 0U) {
			volatile struct fw_cccb_ctl *ctl =
				(volatile struct fw_cccb_ctl *)fw_resolve_fw_addr(ctl_addr);
			if (ctl->read_offset != ctl->write_offset)
				(void)fw_sched_enqueue(dm, ctx, ctx_fw_addr);
		}
	}

	fw_sched_run_dm(dm);
}

void fw_hwr_abort_dm(uint32_t dm)
{
	if (dm == PVR_FWIF_DM_CDM)
		fw_cdm_hwr_abort();
	else
		fw_render_hwr_abort(dm);
}

void fw_hwr_resume_queues(void)
{
	fw_sched_on_ufo_update();
}
