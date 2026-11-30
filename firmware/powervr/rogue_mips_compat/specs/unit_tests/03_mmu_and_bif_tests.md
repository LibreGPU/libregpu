# Milestone M3 Unit Test Specification: MMU Page Catalog, BIF Contexts, and Cache Invalidation

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/03_mmu_and_bif.md`
**Test Scope**: Host-side C unit tests using the simulated MMIO and shared-memory harness.

---

## 1. Test Fixture Setup

Initialize the M1/M2 simulated MMIO bus with:
- Programmable read/write backing for `ROGUE_CR_BIF_CAT_BASE0..7` (`0x1200..0x1238`), `ROGUE_CR_BIF_CAT_BASE_INDEX` (`0x1240`), `ROGUE_CR_BIF_CTRL_INVAL` (`0x12A0`), BIFPM invalidation (`0x1348`), `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0x3818`), `ROGUE_CR_SLC_STATUS0` (`0x3820`), and `ROGUE_CR_BIF_FAULT_BANK0/1_*` (`0x12B0..0x12C8`).
- Configurable self-clearing behavior for `ROGUE_CR_SLC_STATUS0`, `ROGUE_CR_BIF_CTRL_INVAL`, and `0x1348` (clear after `N` polls, or stay stuck non-zero to test timeout).

---

## 2. Test Cases

### T01: PC Slot Allocation, `CAT_BASE` Programming, and DM Routing
- **Setup**: Create `memctx_a` with `pc_dev_paddr = 0x000123456000ULL`, `page_cat_base_reg_set = 0xFFFFFFFFU`.
- **Action**: Call `fw_bif_activate_memctx(&memctx_a, 0xC0200000, PVR_FWIF_DM_CDM)`.
- **Check**: Returns slot `1` (slot `0` remains reserved). `memctx_a.page_cat_base_reg_set == 1`.
- **Check**: `ROGUE_CR_BIF_CAT_BASE1` (`0xCFA01208`) written with `0x000123456000ULL`.
- **Check**: `ROGUE_CR_BIF_CAT_BASE_INDEX` (`0xCFA01240`) has `CDM` bits `[18:16] == 1`, followed by a fence read of `0xCF801240`.

### T02: Multi-DM Reference Counting and Reuse Across DMs
- **Setup**: `memctx_a` active on `CDM` (slot `1`, `ref_count == 1`).
- **Action**: Activate `memctx_a` on `PVR_FWIF_DM_GEOM` and `PVR_FWIF_DM_FRAG`.
- **Check**: Both calls reuse slot `1` without rewriting `CAT_BASE1`; `ref_count == 3`; `CAT_BASE_INDEX` has `TA == 1`, `PIXEL == 1`, `CDM == 1`.
- **Action**: Deactivate `CDM` (`ref_count == 2`), then attempt `fw_bif_release_memctx(&memctx_a, 0xC0200000)`.
- **Check**: Release returns `-1` (busy) while `ref_count > 0`.
- **Action**: Deactivate `GEOM` and `FRAG` (`ref_count == 0`). Call `fw_bif_release_memctx()`.
- **Check**: Release returns `0` and sets `memctx_a.page_cat_base_reg_set == 0xFFFFFFFFU`.

### T03: Slot Pool Exhaustion and Idle Slot Eviction
- **Setup**: Activate 7 distinct contexts (`memctx_1..7`) across slots `1..7` (all `ref_count == 1`).
- **Action**: Attempt to activate `memctx_8` on `CDM`.
- **Check**: Returns `-1` (all 7 slots busy).
- **Action**: Deactivate `memctx_3` (`ref_count == 0`), then activate `memctx_8`.
- **Check**: Evicts slot `3`, sets `memctx_3.page_cat_base_reg_set == 0xFFFFFFFFU`, triggers BIF invalidation (`0x12A0`), programs `CAT_BASE3` with `memctx_8.pc_dev_paddr`, and returns slot `3`.

### T04: `fw_mmu_cache_op()` Single-Context PT/PD/PC/TLB/PMTLB Invalidation
- **Setup**: Configure `0x3820`, `0x12A0`, and `0x1348` to clear after 2 polls. Build `mmu_cache_data` with `cache_flags = PT | PD | PC | TLB | INTERRUPT` (`0x0400001F`), `mmu_cache_sync_fw_addr` pointing to `sync_word = 0`, `mmu_cache_sync_update_value = 0x99`.
- **Action**: Call `fw_mmu_cache_op(&data)`.
- **Check**: Returns `0`.
- **Check**: Ordered MMIO log verifies:
  1. `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`) written with `0x10`.
  2. `ROGUE_CR_SLC_STATUS0` (`0xCF803820`) polled until bit `2` (`0x4`) clears.
  3. `ROGUE_CR_BIF_CTRL_INVAL` (`0xCFA012A0`) written with `0x0F`.
  4. `ROGUE_CR_BIF_CTRL_INVAL` (`0xCF8012A0`) polled until `0x0F` clears.
  5. BIFPM invalidation (`0xCFA01348`) written with `0x01` and polled until bit `0` clears.
  6. `fw_mips_tlb_flush_dynamic(true)` executed: dynamic TLB slots `Wired..15` invalidated, wrapper remap entries `Wired..15` and `(Wired+16)..31` disabled (`MODE_ENABLE = 0`), fence read of `0xCF80087C`, and D-cache flush invoked.
  7. `sync_word == 0x99`.

### T07: GPU BIF Invalidation on Released Slot Reuse
- **Setup**: Activate `memctx_a` on `CDM` (slot `1`), deactivate `CDM`, and release `memctx_a` via `fw_bif_release_memctx()`.
- **Action**: Activate a new `memctx_b` (different `pc_dev_paddr`) on `CDM`.
- **Check**: Reuses slot `1`, programs `ROGUE_CR_BIF_CAT_BASE1` (`0xCFA01208`) with `memctx_b.pc_dev_paddr`, flushes SLC MMU (`0xCFA03818 = 0x10`), and invalidates BIF MMU (`ROGUE_CR_BIF_CTRL_INVAL` `0xCFA012A0 = 0x0F`).

### T05: `fw_mmu_cache_op()` `CTX_ALL` and Poll-Timeout `POLL_FAILURE`
- **Case A (`CTX_ALL`)**: Send `cache_flags = ROGUE_FWIF_MMUCACHEDATA_FLAGS_CTX_ALL` (`0x800`) only.
  - **Check**: `ROGUE_CR_BIF_CTRL_INVAL` (`0xCFA012A0`) receives `0x0F` (all levels); `0x1348` is not written; returns `0`.
- **Case B (SLC poll timeout)**: Force `ROGUE_CR_SLC_STATUS0` (`0x3820`) to remain `0x4`. Run `fw_mmu_cache_op()` via KCCB `MMUCACHE`.
  - **Check**: `fw_mmu_cache_op()` returns `-1` without hanging; `sync_word` is unchanged; KCCB return slot equals `CMD_EXECUTED | POLL_FAILURE` (`0x5`).
- **Case C (BIF poll timeout)**: Force `ROGUE_CR_BIF_CTRL_INVAL` (`0x12A0`) to remain `0x1`.
  - **Check**: Returns `-1` and KCCB return slot equals `0x5`.

### T06: `fw_irq_mmu_fault_hook()` Fault Bank Decoding
- **Setup**: Set `ROGUE_CR_BIF_FAULT_BANK0_MMU_STATUS` (`0x12B0`) = `(3U << 12) | (0U << 8) | (1U << 5) | (1U << 4) | 1U` (slot 3, read-only fault, `FAULT_EN = 1`) and `ROGUE_CR_BIF_FAULT_BANK0_REQ_STATUS` (`0x12B8`) = `(1ULL << 52) | (5ULL << 46) | (9ULL << 40) | 0x0000001234567890ULL`. Leave Bank 1 status `0`.
- **Action**: Call `fw_irq_mmu_fault_hook(0x0200)`.
- **Check**: Fault counter increments by `1`.
- **Check**: Recorded fault matches `bank == 0`, `cat_base == 3`, `fault_ro == 1`, `fault_addr == 0x0000001234567890ULL`, `rnw == 1`, `tag_sb == 5`, `tag_id == 9`.
- **Check**: `sysdata->hwr_state_flags & ROGUE_FWIF_HWR_FW_FAULT` is set.
