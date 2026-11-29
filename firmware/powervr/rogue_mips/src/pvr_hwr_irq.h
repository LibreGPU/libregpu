/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BVNC 36.56.104.183) Async IRQ, HWR, MMU Fault,
 * MIPS TLB/Remap, and DVFS Telemetry Helpers.
 */

#ifndef LIBREGPU_PVR_HWR_IRQ_H
#define LIBREGPU_PVR_HWR_IRQ_H

#include <stdbool.h>
#include <stdint.h>
#include <libregpu/lgpu_abi.h>
#include "lgpu_core.h"
#include "pvr_regs.h"

/* Audited Rogue MIPS register offsets (BVNC 36.56.104.183). */
#define PVR_CR_SOFT_RESET                    0x0100U
#define PVR_CR_EVENT_ENABLE                  0x0128U
#define PVR_CR_TIMER                         0x0160U

#define PVR_CR_MIPS_ADDR_REMAP_RANGE_CONFIG  0x0878U
#define PVR_CR_MIPS_ADDR_REMAP_RANGE_FENCE   0x087CU

#define PVR_CR_BIF_FAULT_BANK0_MMU_STATUS    0x12B0U
#define PVR_CR_BIF_FAULT_BANK0_REQ_STATUS    0x12B8U
#define PVR_CR_BIF_FAULT_BANK1_MMU_STATUS    0x12C0U
#define PVR_CR_BIF_FAULT_BANK1_REQ_STATUS    0x12C8U

#define PVR_CR_SLC_STATUS0                   0x3820U

/* Soft-reset 3-stage sequence (keeps MIPS, MMU, BIF1, SLC alive). */
#define PVR_CR_SOFT_RESET_ASSERT_VAL         0xFFEFFFF8F3FFFC1DULL
#define PVR_CR_SOFT_RESET_STAGE1_VAL         0xFFEFFE0013FFFC1DULL
#define PVR_CR_SOFT_RESET_STAGE2_VAL         0x0000000000000000ULL

/* Audited CR_EVENT_STATUS / CR_EVENT_CLEAR bitmasks. */
#define PVR_IRQ_EVT_CDM_FINISHED             0x00000004U
#define PVR_IRQ_EVT_PIXELBE_END              0x00000008U
#define PVR_IRQ_EVT_TA_FINISHED              0x00000020U
#define PVR_IRQ_EVT_GEOM_MASK                0x000000E0U
#define PVR_IRQ_EVT_PM_3D_MEM_FREE           0x00000100U
#define PVR_IRQ_EVT_MMU_PAGE_FAULT           0x00000200U
#define PVR_IRQ_EVT_FRAG_MASK                0x00004118U
#define PVR_IRQ_EVT_CLEAR_ALL                0x000041FCU

/* SLC status and poll limits. */
#define PVR_SLC_STATUS0_FLUSH_INVAL_PENDING  0x00000004U
#define PVR_HWR_POLL_MAX_ITERS               100000U

/* HWR trigger reasons. */
#define PVR_HWR_REASON_NONE                  0U
#define PVR_HWR_REASON_LOCKUP                1U
#define PVR_HWR_REASON_MMU_FAULT             2U

/* MIPS wrapper remap region size encodings (4 KB << (2 * enc)). */
#define PVR_MIPS_REMAP_SIZE_4K               0U
#define PVR_MIPS_REMAP_SIZE_16K              1U
#define PVR_MIPS_REMAP_SIZE_64K              2U
#define PVR_MIPS_REMAP_SIZE_256K             3U
#define PVR_MIPS_REMAP_SIZE_1M               4U
#define PVR_MIPS_REMAP_SIZE_4M               5U
#define PVR_MIPS_REMAP_SIZE_16M              6U

/* MIPS EntryLo attribute flags and masks. */
#define PVR_MIPS_ENTRYLO_DVG_UNCACHED        0x00000017U
#define PVR_MIPS_ENTRYLO_XI_UNCACHED         0x40000017U
#define PVR_MIPS_ENTRYLO_DVG_WB              0x0000001FU
#define PVR_MIPS_ENTRYLO_ATTR_MASK           0xC000003FU
#define PVR_MIPS_PTE_PFN_MASK                0x3FFFFFC0U
#define PVR_MIPS_PTE_VALID_BIT               0x00000002U

/* Async engine slots that execute concurrently. */
enum pvr_async_engine {
	PVR_ASYNC_ENG_GEOM  = 0U,
	PVR_ASYNC_ENG_FRAG  = 1U,
	PVR_ASYNC_ENG_CDM   = 2U,
	PVR_ASYNC_ENG_COUNT = 3U,
};

/* Return bitmask flags from pvr_irq_handle_events(). */
#define PVR_IRQ_DONE_GEOM                    (1U << PVR_ASYNC_ENG_GEOM)
#define PVR_IRQ_DONE_FRAG                    (1U << PVR_ASYNC_ENG_FRAG)
#define PVR_IRQ_DONE_CDM                     (1U << PVR_ASYNC_ENG_CDM)
#define PVR_IRQ_DONE_MMU_FAULT               (1U << 3)

struct pvr_async_job {
	bool     active;
	uint16_t vm_id;
	uint16_t fence_id;
	uint64_t fence_val;
	uint32_t lgpu_engine;
	uint64_t start_ts;
	uint64_t end_ts;
};

struct pvr_mmu_fault_info {
	uint32_t bank;
	uint32_t mmu_status;
	uint64_t req_status;
	uint64_t fault_iova;
	uint32_t cat_base;
	uint32_t page_size;
	uint32_t fault_type;
	uint32_t fault_ro;
	uint32_t is_read;
	uint32_t tag_sb;
	uint32_t tag_id;
};

struct pvr_telemetry {
	uint64_t window_start_ts;
	uint64_t last_sample_ts;
	uint64_t busy_cycles_3d;
	uint64_t busy_cycles_2d;
	uint64_t busy_cycles_compute;
	uint64_t total_cycles;
	uint32_t util_3d_pct;
	uint32_t util_2d_pct;
	uint32_t util_compute_pct;
	uint32_t util_overall_pct;
};

typedef void (*pvr_job_done_cb)(void *user_ctx, enum pvr_async_engine eng,
				const struct pvr_async_job *job, uint16_t status);

/* Compatible with lgpu_fw_report_fault(). */
typedef void (*pvr_fault_cb)(struct lgpu_fw_ctx *fw_ctx, uint16_t vm_id,
			     uint32_t engine, uint64_t fault_iova,
			     uint64_t hw_status);

struct pvr_async_state {
	struct pvr_async_job      jobs[PVR_ASYNC_ENG_COUNT];
	uint32_t                  active_mask;
	uint32_t                  irq_count;
	uint32_t                  hwr_count;
	uint32_t                  hwr_last_reason;
	struct pvr_mmu_fault_info last_fault;
	struct pvr_telemetry     *telemetry;
	struct lgpu_fw_ctx       *fw_ctx;
	pvr_job_done_cb           done_cb;
	void                     *done_user_ctx;
	pvr_fault_cb              fault_cb;
};

static inline uint64_t pvr_cr_read64(uint32_t off)
{
	uint64_t lo = (uint64_t)pvr_cr_read32(off);
	uint64_t hi = (uint64_t)pvr_cr_read32(off + 4U);

	return lo | (hi << 32);
}

static inline uint64_t pvr_read_timer(void)
{
	return pvr_cr_read64(PVR_CR_TIMER);
}

/* Async multi-engine state and IRQ dispatch. */
void     pvr_async_init(struct pvr_async_state *st, struct lgpu_fw_ctx *fw_ctx,
			struct pvr_telemetry *telemetry, pvr_job_done_cb done_cb,
			void *done_user_ctx, pvr_fault_cb fault_cb);
int      pvr_async_job_start(struct pvr_async_state *st, enum pvr_async_engine eng,
			     uint16_t vm_id, uint16_t fence_id, uint64_t fence_val,
			     uint32_t lgpu_engine, uint64_t now_ts);
uint32_t pvr_irq_handle_events(struct pvr_async_state *st, uint64_t now_ts);

/* HWR watchdog and BIF MMU fault-bank decoding. */
bool pvr_mmu_decode_fault(struct pvr_mmu_fault_info *out);
int  pvr_hwr_recover(struct pvr_async_state *st, uint32_t reason,
		     uint32_t fault_engine, uint16_t fault_vm_id,
		     uint64_t fault_iova, uint64_t hw_status);
int  pvr_hwr_poll_watchdog(struct pvr_async_state *st, uint64_t now_ts,
			   uint64_t timeout_ticks);

/* MIPS wrapper remap and TLB EntryLo helpers. */
uint64_t pvr_mips_remap_encode(uint64_t phys_addr, uint32_t vaddr,
			       uint32_t entry_idx, uint32_t region_size_enc,
			       uint32_t os_id, bool enable);
void     pvr_mips_remap_write(uint64_t phys_addr, uint32_t vaddr,
			      uint32_t entry_idx, uint32_t region_size_enc,
			      uint32_t os_id, bool enable);
uint32_t pvr_mips_tlb_entry_encode(uint64_t phys_or_va, uint32_t flags);
void     pvr_mips_remap_init_heap16m(uint64_t heap_pa, uint32_t heap_va,
				     uint32_t base_entry_idx, uint32_t os_id);

/* GPU utilization and DVFS telemetry. */
void pvr_telemetry_init(struct pvr_telemetry *tel, uint64_t start_ts);
void pvr_telemetry_record_busy(struct pvr_telemetry *tel, uint32_t lgpu_engine,
			       uint64_t busy_cycles);
void pvr_telemetry_sample(struct pvr_telemetry *tel,
			  const struct pvr_async_state *st,
			  uint64_t now_ts, bool reset_window);

#endif /* LIBREGPU_PVR_HWR_IRQ_H */
