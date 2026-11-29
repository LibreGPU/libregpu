/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host unit tests (H01..H05) for PowerVR Rogue MIPS async multi-engine IRQ
 * dispatch, HWR watchdog, BIF MMU fault-bank decoding, MIPS TLB/remap helpers,
 * and per-engine DVFS telemetry.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libregpu/lgpu_abi.h>
#include "lgpu_core.h"
#include "pvr_hwr_irq.h"
#include "pvr_regs.h"

#define MOCK_REG_WORDS (0x4000U / 4U)
#define PVR_CR_SOFT_RESET2 0x0108U

static uint32_t mock_regs[MOCK_REG_WORDS];
static uint32_t mock_slc_flushes;
static uint32_t mock_bif_invals;
static uint32_t mock_bifpm_invals;
static uint32_t mock_irq_signals;
static uint32_t mock_remap_writes;
static uint32_t mock_remap_fences;
static uint32_t mock_soft_reset_writes;
static uint64_t mock_soft_reset_seq[8];
static uint64_t mock_remap_log[8];
static bool     mock_soft_reset2_touched;

static void mock_reset(void)
{
	memset(mock_regs, 0, sizeof(mock_regs));
	mock_slc_flushes         = 0U;
	mock_bif_invals          = 0U;
	mock_bifpm_invals        = 0U;
	mock_irq_signals         = 0U;
	mock_remap_writes        = 0U;
	mock_remap_fences        = 0U;
	mock_soft_reset_writes   = 0U;
	mock_soft_reset2_touched = false;
	memset(mock_soft_reset_seq, 0, sizeof(mock_soft_reset_seq));
	memset(mock_remap_log, 0, sizeof(mock_remap_log));
}

void pvr_mock_write32(uint32_t off, uint32_t val)
{
	assert(off < sizeof(mock_regs));
	mock_regs[off / 4U] = val;

	if (off == PVR_CR_SOFT_RESET2 || off == PVR_CR_SOFT_RESET2 + 4U) {
		mock_soft_reset2_touched = true;
	} else if (off == PVR_CR_SLC_CTRL_FLUSH_INVAL) {
		mock_slc_flushes++;
		mock_regs[PVR_CR_SLC_STATUS0 / 4U] &= ~PVR_SLC_STATUS0_FLUSH_INVAL_PENDING;
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_BIF_CTRL_INVAL) {
		mock_bif_invals++;
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_BIFPM_CTRL_INVAL) {
		mock_bifpm_invals++;
		mock_regs[off / 4U] = 0U;
	} else if (off == PVR_CR_EVENT_CLEAR) {
		mock_regs[PVR_CR_EVENT_STATUS / 4U] &= ~val;
	} else if (off == PVR_CR_MIPS_WRAPPER_IRQ_ST && val == 1U) {
		mock_irq_signals++;
	}
}

void pvr_mock_write64(uint32_t off, uint64_t val)
{
	pvr_mock_write32(off, (uint32_t)(val & 0xFFFFFFFFULL));
	pvr_mock_write32(off + 4U, (uint32_t)(val >> 32));

	if (off == PVR_CR_SOFT_RESET && mock_soft_reset_writes < 8U) {
		mock_soft_reset_seq[mock_soft_reset_writes++] = val;
	} else if (off == PVR_CR_MIPS_ADDR_REMAP_RANGE_CONFIG &&
		   mock_remap_writes < 8U) {
		mock_remap_log[mock_remap_writes++] = val;
	}
}

uint32_t pvr_mock_read32(uint32_t off)
{
	assert(off < sizeof(mock_regs));
	if (off == PVR_CR_MIPS_ADDR_REMAP_RANGE_FENCE)
		mock_remap_fences++;
	return mock_regs[off / 4U];
}

void pvr_mock_barrier(void)
{
}

/* Completion callback recorder. */
struct done_record {
	uint32_t             count;
	enum pvr_async_engine eng[8];
	uint16_t             status[8];
	uint64_t             fence_val[8];
	uint64_t             start_ts[8];
	uint64_t             end_ts[8];
};

static void on_job_done(void *user_ctx, enum pvr_async_engine eng,
			const struct pvr_async_job *job, uint16_t status)
{
	struct done_record *rec = (struct done_record *)user_ctx;

	assert(rec->count < 8U);
	rec->eng[rec->count]       = eng;
	rec->status[rec->count]    = status;
	rec->fence_val[rec->count] = job->fence_val;
	rec->start_ts[rec->count]  = job->start_ts;
	rec->end_ts[rec->count]    = job->end_ts;
	rec->count++;
}

/* Fault callback recorder (lgpu_fw_report_fault compatible). */
struct fault_record {
	uint32_t count;
	uint16_t vm_id;
	uint32_t engine;
	uint64_t fault_iova;
	uint64_t hw_status;
};

static struct fault_record g_fault_rec;

static void on_fault(struct lgpu_fw_ctx *fw_ctx, uint16_t vm_id,
		     uint32_t engine, uint64_t fault_iova, uint64_t hw_status)
{
	(void)fw_ctx;
	g_fault_rec.count++;
	g_fault_rec.vm_id      = vm_id;
	g_fault_rec.engine     = engine;
	g_fault_rec.fault_iova = fault_iova;
	g_fault_rec.hw_status  = hw_status;
}

static void test_h01_concurrent_async_irq(void)
{
	struct pvr_async_state st;
	struct pvr_telemetry tel;
	struct done_record rec;
	uint32_t done;

	mock_reset();
	memset(&rec, 0, sizeof(rec));
	memset(&g_fault_rec, 0, sizeof(g_fault_rec));

	pvr_telemetry_init(&tel, 0ULL);
	pvr_async_init(&st, NULL, &tel, on_job_done, &rec, on_fault);

	/* Start GEOM, FRAG (2D), and CDM concurrently. */
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_GEOM, 1U, 10U, 101ULL,
				   LGPU_ENGINE_3D, 100ULL) == 0);
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_FRAG, 2U, 11U, 202ULL,
				   LGPU_ENGINE_2D, 120ULL) == 0);
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_CDM,  3U, 12U, 303ULL,
				   LGPU_ENGINE_COMPUTE, 150ULL) == 0);

	/* Duplicate start on an active engine must fail with -LGPU_ERR_BUSY. */
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_GEOM, 1U, 10U, 102ULL,
				   LGPU_ENGINE_3D, 160ULL) == -(int)LGPU_ERR_BUSY);
	assert(st.active_mask == (PVR_IRQ_DONE_GEOM | PVR_IRQ_DONE_FRAG | PVR_IRQ_DONE_CDM));

	/* Complete CDM first (out of submission order). */
	mock_regs[PVR_CR_EVENT_STATUS / 4U] = PVR_IRQ_EVT_CDM_FINISHED;
	done = pvr_irq_handle_events(&st, 250ULL);
	assert(done == PVR_IRQ_DONE_CDM);
	assert(mock_regs[PVR_CR_EVENT_STATUS / 4U] == 0U);
	assert(st.active_mask == (PVR_IRQ_DONE_GEOM | PVR_IRQ_DONE_FRAG));
	assert(rec.count == 1U);
	assert(rec.eng[0] == PVR_ASYNC_ENG_CDM && rec.status[0] == LGPU_OK);
	assert(rec.fence_val[0] == 303ULL);
	assert(rec.start_ts[0] == 150ULL && rec.end_ts[0] == 250ULL);

	/* Complete GEOM and FRAG simultaneously in one IRQ. */
	mock_regs[PVR_CR_EVENT_STATUS / 4U] =
		PVR_IRQ_EVT_TA_FINISHED | PVR_IRQ_EVT_PIXELBE_END | PVR_IRQ_EVT_PM_3D_MEM_FREE;
	done = pvr_irq_handle_events(&st, 400ULL);
	assert(done == (PVR_IRQ_DONE_GEOM | PVR_IRQ_DONE_FRAG));
	assert(mock_regs[PVR_CR_EVENT_STATUS / 4U] == 0U);
	assert(st.active_mask == 0U);
	assert(rec.count == 3U);

	assert(rec.eng[1] == PVR_ASYNC_ENG_GEOM && rec.status[1] == LGPU_OK);
	assert(rec.start_ts[1] == 100ULL && rec.end_ts[1] == 400ULL);

	assert(rec.eng[2] == PVR_ASYNC_ENG_FRAG && rec.status[2] == LGPU_OK);
	assert(rec.start_ts[2] == 120ULL && rec.end_ts[2] == 400ULL);

	assert(g_fault_rec.count == 0U);
	printf("[PASS] H01: Concurrent GEOM + FRAG + CDM async IRQ completion\n");
}

static void test_h02_bif_mmu_fault_decode_and_callback(void)
{
	struct pvr_async_state st;
	struct pvr_mmu_fault_info info;
	struct done_record rec;
	uint32_t mmu_st;
	uint64_t req_st;
	uint32_t done;

	mock_reset();
	memset(&rec, 0, sizeof(rec));
	memset(&g_fault_rec, 0, sizeof(g_fault_rec));

	/* No fault active yet. */
	assert(!pvr_mmu_decode_fault(&info));

	/* Program Bank 0: cat_base=3, page_size=2, data_type=1, fault_ro=1, valid=1. */
	mmu_st = (3U << 12) | (2U << 8) | (1U << 5) | (1U << 4) | 1U;
	/* 40-bit IOVA = 0x1234567890, RnW=1 (read), tag_sb=5, tag_id=9. */
	req_st = (1ULL << 52) | (5ULL << 46) | (9ULL << 40) | 0x0000001234567890ULL;

	mock_regs[PVR_CR_BIF_FAULT_BANK0_MMU_STATUS / 4U] = mmu_st;
	mock_regs[PVR_CR_BIF_FAULT_BANK0_REQ_STATUS / 4U] = (uint32_t)(req_st & 0xFFFFFFFFULL);
	mock_regs[(PVR_CR_BIF_FAULT_BANK0_REQ_STATUS + 4U) / 4U] = (uint32_t)(req_st >> 32);

	assert(pvr_mmu_decode_fault(&info));
	assert(info.bank == 0U);
	assert(info.fault_iova == 0x0000001234567890ULL);
	assert(info.cat_base == 3U);
	assert(info.page_size == 2U);
	assert(info.fault_type == 1U);
	assert(info.fault_ro == 1U);
	assert(info.is_read == 1U);
	assert(info.tag_sb == 5U);
	assert(info.tag_id == 9U);

	/* Now verify IRQ dispatch on MMU_PAGE_FAULT invokes HWR and fault_cb. */
	pvr_async_init(&st, NULL, NULL, on_job_done, &rec, on_fault);
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_CDM, 3U, 4U, 55ULL,
				   LGPU_ENGINE_COMPUTE, 1000ULL) == 0);

	mock_regs[PVR_CR_EVENT_STATUS / 4U] = PVR_IRQ_EVT_MMU_PAGE_FAULT;
	done = pvr_irq_handle_events(&st, 1050ULL);
	assert(done == PVR_IRQ_DONE_MMU_FAULT);
	assert(st.active_mask == 0U);
	assert(st.hwr_count == 1U && st.hwr_last_reason == PVR_HWR_REASON_MMU_FAULT);
	assert(rec.count == 1U && rec.status[0] == LGPU_ERR_FAULT);
	assert(g_fault_rec.count == 1U);
	assert(g_fault_rec.vm_id == 3U);
	assert(g_fault_rec.engine == LGPU_ENGINE_MMU);
	assert(g_fault_rec.fault_iova == 0x0000001234567890ULL);
	assert(mock_slc_flushes >= 1U && mock_bif_invals >= 1U && mock_bifpm_invals >= 1U);
	assert(mock_irq_signals == 1U);

	/* Also test Bank 1 decode (write fault: RnW=0, cat_base=6, 40-bit IOVA). */
	mock_regs[PVR_CR_BIF_FAULT_BANK0_MMU_STATUS / 4U] = 0U;
	mmu_st = (6U << 12) | (0U << 8) | (2U << 5) | (0U << 4) | 1U;
	req_st = (0ULL << 52) | (12ULL << 46) | (21ULL << 40) | 0x000000FEDCBA9870ULL;
	mock_regs[PVR_CR_BIF_FAULT_BANK1_MMU_STATUS / 4U] = mmu_st;
	mock_regs[PVR_CR_BIF_FAULT_BANK1_REQ_STATUS / 4U] = (uint32_t)(req_st & 0xFFFFFFFFULL);
	mock_regs[(PVR_CR_BIF_FAULT_BANK1_REQ_STATUS + 4U) / 4U] = (uint32_t)(req_st >> 32);

	assert(pvr_mmu_decode_fault(&info));
	assert(info.bank == 1U);
	assert(info.fault_iova == 0x000000FEDCBA9870ULL);
	assert(info.cat_base == 6U);
	assert(info.fault_type == 2U);
	assert(info.is_read == 0U);
	assert(info.tag_sb == 12U && info.tag_id == 21U);

	printf("[PASS] H02: BIF MMU fault-bank decoding (40-bit IOVA, RnW, cat_base) + callback\n");
}

static void test_h03_hwr_watchdog_recovery(void)
{
	struct pvr_async_state st;
	struct done_record rec;
	int rc;

	mock_reset();
	memset(&rec, 0, sizeof(rec));
	memset(&g_fault_rec, 0, sizeof(g_fault_rec));

	pvr_async_init(&st, NULL, NULL, on_job_done, &rec, on_fault);

	/* Start GEOM at t=1000 and FRAG at t=1100. */
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_GEOM, 4U, 1U, 10ULL,
				   LGPU_ENGINE_3D, 1000ULL) == 0);
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_FRAG, 5U, 2U, 20ULL,
				   LGPU_ENGINE_2D, 1100ULL) == 0);

	/* Before timeout (elapsed 499 < 500): watchdog must not fire. */
	assert(pvr_hwr_poll_watchdog(&st, 1499ULL, 500ULL) == 0);
	assert(st.hwr_count == 0U);
	assert(st.active_mask == (PVR_IRQ_DONE_GEOM | PVR_IRQ_DONE_FRAG));

	/* At timeout (elapsed 500 >= 500): watchdog detects lockup and recovers. */
	mock_regs[PVR_CR_SLC_STATUS0 / 4U] = PVR_SLC_STATUS0_FLUSH_INVAL_PENDING;
	rc = pvr_hwr_poll_watchdog(&st, 1500ULL, 500ULL);
	assert(rc == 1);
	assert(st.hwr_count == 1U);
	assert(st.hwr_last_reason == PVR_HWR_REASON_LOCKUP);
	assert(st.active_mask == 0U);

	/* Both active engines aborted with LGPU_ERR_TIMEOUT. */
	assert(rec.count == 2U);
	assert(rec.status[0] == LGPU_ERR_TIMEOUT && rec.status[1] == LGPU_ERR_TIMEOUT);

	/* Verify SLC flush, BIF/BIFPM inval, and 3-stage soft-reset sequence. */
	assert(mock_slc_flushes == 1U);
	assert(mock_bif_invals == 1U);
	assert(mock_bifpm_invals == 1U);
	assert(mock_soft_reset_writes == 3U);
	assert(mock_soft_reset_seq[0] == PVR_CR_SOFT_RESET_ASSERT_VAL);
	assert(mock_soft_reset_seq[1] == PVR_CR_SOFT_RESET_STAGE1_VAL);
	assert(mock_soft_reset_seq[2] == PVR_CR_SOFT_RESET_STAGE2_VAL);
	assert(!mock_soft_reset2_touched);

	/* Fault callback notified for the stalled VM and engine. */
	assert(g_fault_rec.count == 1U);
	assert(g_fault_rec.vm_id == 4U && g_fault_rec.engine == LGPU_ENGINE_3D);
	assert(mock_irq_signals == 1U);

	/* Engine slots are clean and accept new jobs after recovery. */
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_GEOM, 4U, 1U, 11ULL,
				   LGPU_ENGINE_3D, 2000ULL) == 0);
	assert(st.active_mask == PVR_IRQ_DONE_GEOM);

	printf("[PASS] H03: HWR lockup watchdog detection, abort, SLC/BIF flush, and recovery\n");
}

static void test_h04_mips_remap_and_tlb_encoding(void)
{
	uint64_t phys_40b = 0x0000009A87654000ULL;
	uint32_t vaddr    = 0xC0000000U;
	uint64_t cfg;
	uint32_t pte_wb;
	uint32_t pte_xi;

	mock_reset();

	/* Verify 40-bit PA -> CR_MIPS_ADDR_REMAP_RANGE_CONFIG (0x0878) encoding. */
	cfg = pvr_mips_remap_encode(phys_40b, vaddr, 5U, PVR_MIPS_REMAP_SIZE_4M, 2U, true);
	assert(((cfg >> 36) & 0x0FFFFFFFULL) == ((phys_40b >> 12) & 0x0FFFFFFFULL));
	assert(((cfg >> 32) & 0x7ULL) == 2ULL);
	assert((uint32_t)(cfg & 0xFFFFF000ULL) == vaddr);
	assert(((cfg >> 7) & 0xFULL) == (uint64_t)PVR_MIPS_REMAP_SIZE_4M);
	assert(((cfg >> 1) & 0x1FULL) == 5ULL);
	assert((cfg & 1ULL) == 1ULL);

	/* Verify 16 MB cached heap helper programs 4x 4 MB remap windows + fences. */
	pvr_mips_remap_init_heap16m(0x0000008100000000ULL, 0xC0000000U, 8U, 0U);
	assert(mock_remap_writes == 4U);
	assert(mock_remap_fences == 4U);
	for (uint32_t i = 0U; i < 4U; i++) {
		uint64_t expected_pa = 0x0000008100000000ULL + ((uint64_t)i * 0x400000ULL);
		uint32_t expected_va = 0xC0000000U + (i * 0x400000U);
		uint64_t expected = pvr_mips_remap_encode(expected_pa, expected_va,
							  8U + i, PVR_MIPS_REMAP_SIZE_4M,
							  0U, true);
		assert(mock_remap_log[i] == expected);
	}

	/* Verify MIPS EntryLo PTE encoding for cached WB heap and XI uncached MMIO. */
	pte_wb = pvr_mips_tlb_entry_encode(0xC0038000ULL, PVR_MIPS_ENTRYLO_DVG_WB);
	assert(pte_wb == (((0xC0038000U >> 12) << 6) | PVR_MIPS_ENTRYLO_DVG_WB));
	assert((pte_wb & PVR_MIPS_PTE_VALID_BIT) != 0U);

	pte_xi = pvr_mips_tlb_entry_encode(0xCF800000ULL, PVR_MIPS_ENTRYLO_XI_UNCACHED);
	assert(pte_xi == (((0xCF800000U >> 12) << 6) | PVR_MIPS_ENTRYLO_XI_UNCACHED));
	assert((pte_xi & 0x40000000U) != 0U);

	printf("[PASS] H04: MIPS wrapper remap (0x0878) and TLB EntryLo 40-bit encoding\n");
}

static void test_h05_dvfs_telemetry(void)
{
	struct pvr_async_state st;
	struct pvr_telemetry tel;

	mock_reset();
	pvr_telemetry_init(&tel, 1000ULL);
	pvr_async_init(&st, NULL, &tel, NULL, NULL, NULL);

	/* Idle window: 0% utilization across all engines. */
	pvr_telemetry_sample(&tel, &st, 2000ULL, true);
	assert(tel.total_cycles == 1000ULL);
	assert(tel.util_3d_pct == 0U && tel.util_2d_pct == 0U &&
	       tel.util_compute_pct == 0U && tel.util_overall_pct == 0U);

	/* Record 25% 3D, 50% 2D, and 75% COMPUTE over a 10000-cycle window. */
	pvr_telemetry_record_busy(&tel, LGPU_ENGINE_3D,      2500ULL);
	pvr_telemetry_record_busy(&tel, LGPU_ENGINE_2D,      5000ULL);
	pvr_telemetry_record_busy(&tel, LGPU_ENGINE_COMPUTE, 7500ULL);
	pvr_telemetry_sample(&tel, &st, 12000ULL, true);

	assert(tel.total_cycles == 10000ULL);
	assert(tel.util_3d_pct == 25U);
	assert(tel.util_2d_pct == 50U);
	assert(tel.util_compute_pct == 75U);
	assert(tel.util_overall_pct == 75U);

	/* Verify in-flight job cycles are counted in live sample. */
	assert(pvr_async_job_start(&st, PVR_ASYNC_ENG_CDM, 0U, 0U, 1ULL,
				   LGPU_ENGINE_COMPUTE, 12000ULL) == 0);
	pvr_telemetry_sample(&tel, &st, 13000ULL, false);
	assert(tel.total_cycles == 1000ULL);
	assert(tel.util_compute_pct == 100U);
	assert(tel.util_overall_pct == 100U);

	/* Verify huge 64-bit cycle counts (> 2^40) scale cleanly without overflow. */
	pvr_telemetry_init(&tel, 0ULL);
	pvr_telemetry_record_busy(&tel, LGPU_ENGINE_3D, 300000000000ULL);
	pvr_telemetry_record_busy(&tel, LGPU_ENGINE_2D, 900000000000ULL);
	pvr_telemetry_sample(&tel, NULL, 1000000000000ULL, true);
	assert(tel.util_3d_pct == 30U);
	assert(tel.util_2d_pct == 90U);
	assert(tel.util_overall_pct == 90U);

	printf("[PASS] H05: Per-engine busy-cycle DVFS utilization telemetry (0..100%%)\n");
}

int main(void)
{
	test_h01_concurrent_async_irq();
	test_h02_bif_mmu_fault_decode_and_callback();
	test_h03_hwr_watchdog_recovery();
	test_h04_mips_remap_and_tlb_encoding();
	test_h05_dvfs_telemetry();
	printf("All 5 PowerVR HWR/IRQ/TLB/telemetry tests (H01..H05) passed.\n");
	return 0;
}
