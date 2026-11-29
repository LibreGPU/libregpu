/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BVNC 36.56.104.183) Async IRQ, HWR, MMU Fault,
 * MIPS TLB/Remap, and DVFS Telemetry Implementation.
 */

#include <stddef.h>
#include "pvr_hwr_irq.h"

static int pvr_hwr_poll_zero(uint32_t reg_off, uint32_t mask)
{
	uint32_t i;

	for (i = 0U; i < PVR_HWR_POLL_MAX_ITERS; i++) {
		if ((pvr_cr_read32(reg_off) & mask) == 0U)
			return 0;
	}
	return -(int)LGPU_ERR_TIMEOUT;
}

static void pvr_clear_job(struct pvr_async_job *job)
{
	job->active      = false;
	job->vm_id       = 0U;
	job->fence_id    = 0U;
	job->fence_val   = 0ULL;
	job->lgpu_engine = LGPU_ENGINE_NONE;
	job->start_ts    = 0ULL;
	job->end_ts      = 0ULL;
}

static void pvr_copy_job(struct pvr_async_job *dst, const struct pvr_async_job *src)
{
	dst->active      = src->active;
	dst->vm_id       = src->vm_id;
	dst->fence_id    = src->fence_id;
	dst->fence_val   = src->fence_val;
	dst->lgpu_engine = src->lgpu_engine;
	dst->start_ts    = src->start_ts;
	dst->end_ts      = src->end_ts;
}

static void pvr_clear_fault_info(struct pvr_mmu_fault_info *info)
{
	info->bank       = 0U;
	info->mmu_status = 0U;
	info->req_status = 0ULL;
	info->fault_iova = 0ULL;
	info->cat_base   = 0U;
	info->page_size  = 0U;
	info->fault_type = 0U;
	info->fault_ro   = 0U;
	info->is_read    = 0U;
	info->tag_sb     = 0U;
	info->tag_id     = 0U;
}

static void pvr_copy_fault_info(struct pvr_mmu_fault_info *dst,
				const struct pvr_mmu_fault_info *src)
{
	dst->bank       = src->bank;
	dst->mmu_status = src->mmu_status;
	dst->req_status = src->req_status;
	dst->fault_iova = src->fault_iova;
	dst->cat_base   = src->cat_base;
	dst->page_size  = src->page_size;
	dst->fault_type = src->fault_type;
	dst->fault_ro   = src->fault_ro;
	dst->is_read    = src->is_read;
	dst->tag_sb     = src->tag_sb;
	dst->tag_id     = src->tag_id;
}

static uint32_t pvr_calc_pct(uint64_t busy, uint64_t total)
{
	uint32_t pct;

	if (total == 0ULL || busy == 0ULL)
		return 0U;
	if (busy >= total)
		return 100U;

	/* Scale down to use 32-bit division and avoid libgcc __udivdi3. */
	while (total > 0x01FFFFFFULL) {
		busy >>= 1;
		total >>= 1;
	}
	if (total == 0ULL)
		return 0U;

	pct = (((uint32_t)busy * 100U) + ((uint32_t)total >> 1)) / (uint32_t)total;
	return (pct > 100U) ? 100U : pct;
}

void pvr_async_init(struct pvr_async_state *st, struct lgpu_fw_ctx *fw_ctx,
		    struct pvr_telemetry *telemetry, pvr_job_done_cb done_cb,
		    void *done_user_ctx, pvr_fault_cb fault_cb)
{
	uint32_t i;

	if (st == NULL)
		return;

	for (i = 0U; i < PVR_ASYNC_ENG_COUNT; i++)
		pvr_clear_job(&st->jobs[i]);

	st->active_mask     = 0U;
	st->irq_count       = 0U;
	st->hwr_count       = 0U;
	st->hwr_last_reason = PVR_HWR_REASON_NONE;
	pvr_clear_fault_info(&st->last_fault);
	st->telemetry       = telemetry;
	st->fw_ctx          = fw_ctx;
	st->done_cb         = done_cb;
	st->done_user_ctx   = done_user_ctx;
	st->fault_cb        = fault_cb;
}

int pvr_async_job_start(struct pvr_async_state *st, enum pvr_async_engine eng,
			uint16_t vm_id, uint16_t fence_id, uint64_t fence_val,
			uint32_t lgpu_engine, uint64_t now_ts)
{
	struct pvr_async_job *job;

	if (st == NULL || eng >= PVR_ASYNC_ENG_COUNT)
		return -(int)LGPU_ERR_INVAL;

	job = &st->jobs[eng];
	if (job->active)
		return -(int)LGPU_ERR_BUSY;

	job->active      = true;
	job->vm_id       = vm_id;
	job->fence_id    = fence_id;
	job->fence_val   = fence_val;
	job->lgpu_engine = lgpu_engine;
	job->start_ts    = now_ts;
	job->end_ts      = 0ULL;
	st->active_mask |= (1U << (uint32_t)eng);

	return 0;
}

static void pvr_complete_engine_job(struct pvr_async_state *st,
				    enum pvr_async_engine eng, uint64_t now_ts)
{
	struct pvr_async_job *job = &st->jobs[eng];
	struct pvr_async_job snapshot;
	uint64_t busy;

	job->end_ts      = now_ts;
	job->active      = false;
	st->active_mask &= ~(1U << (uint32_t)eng);
	pvr_copy_job(&snapshot, job);

	if (st->telemetry != NULL && now_ts > job->start_ts) {
		uint64_t eff_start = job->start_ts;

		if (eff_start < st->telemetry->window_start_ts)
			eff_start = st->telemetry->window_start_ts;
		if (now_ts > eff_start) {
			busy = now_ts - eff_start;
			pvr_telemetry_record_busy(st->telemetry,
						  job->lgpu_engine, busy);
		}
	}

	if (st->done_cb != NULL)
		st->done_cb(st->done_user_ctx, eng, &snapshot, LGPU_OK);
}

bool pvr_mmu_decode_fault(struct pvr_mmu_fault_info *out)
{
	uint32_t bank;

	if (out == NULL)
		return false;

	for (bank = 0U; bank < 2U; bank++) {
		uint32_t mmu_reg = (bank == 0U) ? PVR_CR_BIF_FAULT_BANK0_MMU_STATUS
						: PVR_CR_BIF_FAULT_BANK1_MMU_STATUS;
		uint32_t req_reg = (bank == 0U) ? PVR_CR_BIF_FAULT_BANK0_REQ_STATUS
						: PVR_CR_BIF_FAULT_BANK1_REQ_STATUS;
		uint32_t mmu_st  = pvr_cr_read32(mmu_reg);
		uint64_t req_st;

		if ((mmu_st & 0x1U) == 0U)
			continue;

		req_st = pvr_cr_read64(req_reg);

		out->bank       = bank;
		out->mmu_status = mmu_st;
		out->req_status = req_st;
		out->fault_iova = req_st & 0x000000FFFFFFFFF0ULL;
		out->cat_base   = (mmu_st >> 12) & 0xFU;
		out->page_size  = (mmu_st >> 8) & 0x7U;
		out->fault_type = (mmu_st >> 5) & 0x3U;
		out->fault_ro   = (mmu_st >> 4) & 0x1U;
		out->is_read    = (uint32_t)((req_st >> 52) & 0x1ULL);
		out->tag_sb     = (uint32_t)((req_st >> 46) & 0x3FULL);
		out->tag_id     = (uint32_t)((req_st >> 40) & 0x3FULL);
		return true;
	}

	return false;
}

int pvr_hwr_recover(struct pvr_async_state *st, uint32_t reason,
		    uint32_t fault_engine, uint16_t fault_vm_id,
		    uint64_t fault_iova, uint64_t hw_status)
{
	uint32_t i;
	uint16_t abort_status;
	int rc = 0;

	if (st == NULL)
		return -(int)LGPU_ERR_INVAL;

	abort_status = (reason == PVR_HWR_REASON_MMU_FAULT)
			       ? LGPU_ERR_FAULT
			       : LGPU_ERR_TIMEOUT;

	/* 1. Abort all active engine jobs. */
	for (i = 0U; i < PVR_ASYNC_ENG_COUNT; i++) {
		if (st->jobs[i].active) {
			struct pvr_async_job snapshot;

			pvr_copy_job(&snapshot, &st->jobs[i]);
			st->jobs[i].active = false;
			if (st->done_cb != NULL) {
				st->done_cb(st->done_user_ctx,
					    (enum pvr_async_engine)i,
					    &snapshot, abort_status);
			}
		}
	}
	st->active_mask = 0U;

	/* 2. Flush and invalidate SLC. */
	pvr_mem_barrier();
	pvr_cr_write32(PVR_CR_SLC_CTRL_FLUSH_INVAL, PVR_SLC_FLUSH_ALL);
	if (pvr_hwr_poll_zero(PVR_CR_SLC_STATUS0,
			      PVR_SLC_STATUS0_FLUSH_INVAL_PENDING) != 0) {
		rc = -(int)LGPU_ERR_TIMEOUT;
	}

	/* 3. Invalidate BIF and BIFPM MMU caches. */
	pvr_cr_write32(PVR_CR_BIF_CTRL_INVAL, PVR_BIF_INVAL_ALL);
	if (pvr_hwr_poll_zero(PVR_CR_BIF_CTRL_INVAL, PVR_BIF_INVAL_ALL) != 0)
		rc = -(int)LGPU_ERR_TIMEOUT;

	pvr_cr_write32(PVR_CR_BIFPM_CTRL_INVAL, 1U);
	if (pvr_hwr_poll_zero(PVR_CR_BIFPM_CTRL_INVAL, 1U) != 0)
		rc = -(int)LGPU_ERR_TIMEOUT;

	/* 4. Pulse 3-stage GPU soft-reset (keep MIPS, MMU, BIF1, SLC alive). */
	pvr_cr_write64(PVR_CR_SOFT_RESET, PVR_CR_SOFT_RESET_ASSERT_VAL);
	(void)pvr_cr_read32(PVR_CR_SOFT_RESET);

	pvr_cr_write64(PVR_CR_SOFT_RESET, PVR_CR_SOFT_RESET_STAGE1_VAL);
	(void)pvr_cr_read32(PVR_CR_SOFT_RESET);

	pvr_cr_write64(PVR_CR_SOFT_RESET, PVR_CR_SOFT_RESET_STAGE2_VAL);
	(void)pvr_cr_read32(PVR_CR_SOFT_RESET);

	/* 5. Clear pending GPU events and record HWR telemetry. */
	pvr_cr_write32(PVR_CR_EVENT_CLEAR,
		       PVR_IRQ_EVT_CLEAR_ALL | PVR_IRQ_EVT_MMU_PAGE_FAULT);
	(void)pvr_cr_read32(PVR_CR_EVENT_STATUS);
	pvr_mem_barrier();

	st->hwr_count++;
	st->hwr_last_reason = reason;

	/* 6. Report fault via lgpu_fw_report_fault-compatible callback. */
	if (st->fault_cb != NULL) {
		st->fault_cb(st->fw_ctx, fault_vm_id, fault_engine,
			     fault_iova, hw_status);
	}

	/* 7. Signal host IRQ. */
	pvr_cr_write32(PVR_CR_MIPS_WRAPPER_IRQ_ST, 1U);

	return rc;
}

uint32_t pvr_irq_handle_events(struct pvr_async_state *st, uint64_t now_ts)
{
	uint32_t status;
	uint32_t handled = 0U;
	uint32_t done_mask = 0U;

	if (st == NULL)
		return 0U;

	status = pvr_cr_read32(PVR_CR_EVENT_STATUS);
	if (status == 0U)
		return 0U;

	st->irq_count++;

	/* Handle MMU page fault first: decode fault bank and trigger HWR. */
	if ((status & PVR_IRQ_EVT_MMU_PAGE_FAULT) != 0U) {
		struct pvr_mmu_fault_info fault;
		uint16_t vm_id = 0U;
		uint64_t iova = 0ULL;
		uint64_t hw_st = (uint64_t)status;

		if (pvr_mmu_decode_fault(&fault)) {
			pvr_copy_fault_info(&st->last_fault, &fault);
			vm_id          = (uint16_t)fault.cat_base;
			iova           = fault.fault_iova;
			hw_st          = ((uint64_t)fault.mmu_status << 32) |
					 (fault.req_status >> 32);
		}

		(void)pvr_hwr_recover(st, PVR_HWR_REASON_MMU_FAULT,
				      LGPU_ENGINE_MMU, vm_id, iova, hw_st);
		return PVR_IRQ_DONE_MMU_FAULT;
	}

	/* Dispatch GEOM (TA_FINISHED) independently. */
	if ((status & PVR_IRQ_EVT_TA_FINISHED) != 0U) {
		if (st->jobs[PVR_ASYNC_ENG_GEOM].active) {
			pvr_complete_engine_job(st, PVR_ASYNC_ENG_GEOM, now_ts);
			done_mask |= PVR_IRQ_DONE_GEOM;
		}
		handled |= (status & PVR_IRQ_EVT_GEOM_MASK);
	}

	/* Dispatch FRAG / 2D (PIXELBE_END) independently. */
	if ((status & PVR_IRQ_EVT_PIXELBE_END) != 0U) {
		if (st->jobs[PVR_ASYNC_ENG_FRAG].active) {
			pvr_complete_engine_job(st, PVR_ASYNC_ENG_FRAG, now_ts);
			done_mask |= PVR_IRQ_DONE_FRAG;
		}
		handled |= (status & (PVR_IRQ_EVT_PIXELBE_END |
				      PVR_IRQ_EVT_PM_3D_MEM_FREE));
	}

	/* Dispatch CDM (CDM_FINISHED) independently. */
	if ((status & PVR_IRQ_EVT_CDM_FINISHED) != 0U) {
		if (st->jobs[PVR_ASYNC_ENG_CDM].active) {
			pvr_complete_engine_job(st, PVR_ASYNC_ENG_CDM, now_ts);
			done_mask |= PVR_IRQ_DONE_CDM;
		}
		handled |= PVR_IRQ_EVT_CDM_FINISHED;
	}

	if (handled != 0U) {
		pvr_cr_write32(PVR_CR_EVENT_CLEAR, handled);
		(void)pvr_cr_read32(PVR_CR_EVENT_STATUS);
	}

	return done_mask;
}

int pvr_hwr_poll_watchdog(struct pvr_async_state *st, uint64_t now_ts,
			  uint64_t timeout_ticks)
{
	uint32_t i;

	if (st == NULL || timeout_ticks == 0ULL)
		return 0;

	for (i = 0U; i < PVR_ASYNC_ENG_COUNT; i++) {
		const struct pvr_async_job *job = &st->jobs[i];
		uint64_t elapsed;

		if (!job->active || now_ts <= job->start_ts)
			continue;

		elapsed = now_ts - job->start_ts;
		if (elapsed >= timeout_ticks) {
			struct pvr_mmu_fault_info fault;
			uint32_t reason = PVR_HWR_REASON_LOCKUP;
			uint32_t engine = job->lgpu_engine;
			uint16_t vm_id  = job->vm_id;
			uint64_t iova   = 0ULL;
			uint64_t hw_st  = ((uint64_t)i << 32) |
					  (elapsed & 0xFFFFFFFFULL);
			int rc;

			if (pvr_mmu_decode_fault(&fault)) {
				pvr_copy_fault_info(&st->last_fault, &fault);
				reason         = PVR_HWR_REASON_MMU_FAULT;
				engine         = LGPU_ENGINE_MMU;
				vm_id          = (uint16_t)fault.cat_base;
				iova           = fault.fault_iova;
				hw_st          = ((uint64_t)fault.mmu_status << 32) |
						 (fault.req_status >> 32);
			}

			rc = pvr_hwr_recover(st, reason, engine, vm_id,
					     iova, hw_st);
			return (rc == 0) ? 1 : rc;
		}
	}

	return 0;
}

uint64_t pvr_mips_remap_encode(uint64_t phys_addr, uint32_t vaddr,
			       uint32_t entry_idx, uint32_t region_size_enc,
			       uint32_t os_id, bool enable)
{
	return ((((phys_addr >> 12) & 0x0FFFFFFFULL) << 36) |
		(((uint64_t)(os_id & 0x7U)) << 32) |
		((uint64_t)(vaddr & 0xFFFFF000U)) |
		(((uint64_t)(region_size_enc & 0xFU)) << 7) |
		(((uint64_t)(entry_idx & 0x1FU)) << 1) |
		(enable ? 1ULL : 0ULL));
}

void pvr_mips_remap_write(uint64_t phys_addr, uint32_t vaddr,
			  uint32_t entry_idx, uint32_t region_size_enc,
			  uint32_t os_id, bool enable)
{
	uint64_t val = pvr_mips_remap_encode(phys_addr, vaddr, entry_idx,
					     region_size_enc, os_id, enable);

	pvr_cr_write64(PVR_CR_MIPS_ADDR_REMAP_RANGE_CONFIG, val);
	(void)pvr_cr_read32(PVR_CR_MIPS_ADDR_REMAP_RANGE_FENCE);
}

uint32_t pvr_mips_tlb_entry_encode(uint64_t phys_or_va, uint32_t flags)
{
	uint32_t pfn = (uint32_t)((phys_or_va >> 12) & 0x00FFFFFFULL);

	return (pfn << 6) | (flags & PVR_MIPS_ENTRYLO_ATTR_MASK);
}

void pvr_mips_remap_init_heap16m(uint64_t heap_pa, uint32_t heap_va,
				 uint32_t base_entry_idx, uint32_t os_id)
{
	uint32_t i;

	/* Map 16 MB firmware heap as four contiguous 4 MB remap windows. */
	for (i = 0U; i < 4U; i++) {
		uint64_t pa = heap_pa + ((uint64_t)i * 0x400000ULL);
		uint32_t va = heap_va + (i * 0x400000U);

		pvr_mips_remap_write(pa, va, base_entry_idx + i,
				     PVR_MIPS_REMAP_SIZE_4M, os_id, true);
	}
}

void pvr_telemetry_init(struct pvr_telemetry *tel, uint64_t start_ts)
{
	if (tel == NULL)
		return;

	tel->window_start_ts     = start_ts;
	tel->last_sample_ts      = start_ts;
	tel->busy_cycles_3d      = 0ULL;
	tel->busy_cycles_2d      = 0ULL;
	tel->busy_cycles_compute = 0ULL;
	tel->total_cycles        = 0ULL;
	tel->util_3d_pct         = 0U;
	tel->util_2d_pct         = 0U;
	tel->util_compute_pct    = 0U;
	tel->util_overall_pct    = 0U;
}

void pvr_telemetry_record_busy(struct pvr_telemetry *tel, uint32_t lgpu_engine,
			       uint64_t busy_cycles)
{
	if (tel == NULL || busy_cycles == 0ULL)
		return;

	switch (lgpu_engine) {
	case LGPU_ENGINE_3D:
		tel->busy_cycles_3d += busy_cycles;
		break;
	case LGPU_ENGINE_2D:
		tel->busy_cycles_2d += busy_cycles;
		break;
	case LGPU_ENGINE_COMPUTE:
		tel->busy_cycles_compute += busy_cycles;
		break;
	default:
		break;
	}
}

void pvr_telemetry_sample(struct pvr_telemetry *tel,
			  const struct pvr_async_state *st,
			  uint64_t now_ts, bool reset_window)
{
	uint64_t total;
	uint64_t busy_3d;
	uint64_t busy_2d;
	uint64_t busy_comp;
	uint32_t max_pct;

	if (tel == NULL)
		return;

	total     = (now_ts > tel->window_start_ts)
			    ? (now_ts - tel->window_start_ts)
			    : 0ULL;
	busy_3d   = tel->busy_cycles_3d;
	busy_2d   = tel->busy_cycles_2d;
	busy_comp = tel->busy_cycles_compute;

	/* Include active in-flight job cycles within the current window. */
	if (st != NULL) {
		uint32_t i;

		for (i = 0U; i < PVR_ASYNC_ENG_COUNT; i++) {
			const struct pvr_async_job *job = &st->jobs[i];
			uint64_t eff_start;
			uint64_t inflight;

			if (!job->active || now_ts <= job->start_ts)
				continue;

			eff_start = (job->start_ts > tel->window_start_ts)
					    ? job->start_ts
					    : tel->window_start_ts;
			if (now_ts <= eff_start)
				continue;

			inflight = now_ts - eff_start;
			if (job->lgpu_engine == LGPU_ENGINE_3D)
				busy_3d += inflight;
			else if (job->lgpu_engine == LGPU_ENGINE_2D)
				busy_2d += inflight;
			else if (job->lgpu_engine == LGPU_ENGINE_COMPUTE)
				busy_comp += inflight;
		}
	}

	tel->total_cycles     = total;
	tel->last_sample_ts   = now_ts;
	tel->util_3d_pct      = pvr_calc_pct(busy_3d, total);
	tel->util_2d_pct      = pvr_calc_pct(busy_2d, total);
	tel->util_compute_pct = pvr_calc_pct(busy_comp, total);

	max_pct = tel->util_3d_pct;
	if (tel->util_2d_pct > max_pct)
		max_pct = tel->util_2d_pct;
	if (tel->util_compute_pct > max_pct)
		max_pct = tel->util_compute_pct;
	tel->util_overall_pct = max_pct;

	if (reset_window) {
		tel->window_start_ts     = now_ts;
		tel->busy_cycles_3d      = 0ULL;
		tel->busy_cycles_2d      = 0ULL;
		tel->busy_cycles_compute = 0ULL;
	}
}
