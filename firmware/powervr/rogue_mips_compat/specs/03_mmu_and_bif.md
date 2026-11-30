# Milestone M3: MMU Page Catalog, BIF Memory Contexts, and Cache Invalidation

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/02_kccb_and_irq.md`
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183` (`ROGUEXE`, `XE_MEMORY_HIERARCHY`)
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Memory Context Struct (`struct rogue_fwif_fwmemcontext`, 32 Bytes)

Defined in mainline `pvr_rogue_fwif.h` and verified against `pvr_rogue_fwif_check.h`.
The host allocates one instance per user VM context and initializes `page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET` (`0xFFFFFFFFU`).

| Offset | Type | Field | Description |
|---:|---|---|---|
| `0` | `u64` | `pc_dev_paddr` | 4 KB-aligned 36-bit physical address of context Page Catalogue |
| `8` | `u32` | `page_cat_base_reg_set` | Assigned BIF PC register slot (`1..7`), or `0xFFFFFFFFU` when unallocated |
| `12` | `u32` | `breakpoint_addr` | Breakpoint virtual address (unused in minimal bring-up) |
| `16` | `u32` | `bp_handler_addr` | Breakpoint handler address (unused) |
| `20` | `u32` | `breakpoint_ctl` | Breakpoint control (unused) |
| `24` | `u32` | `fw_mem_ctx_flags` | Memory context flags |
| `28` | `u32` | `padding` | Alignment padding |

---

## 2. BIF Page Catalog Base Bank and Context Management

BVNC `36.56.104.183` uses the BIF Page Catalog register bank (`ROGUE_CR_BIF_CAT_BASE0..7` and `ROGUE_CR_BIF_CAT_BASE_INDEX`).
Do not write `ROGUE_CR_MMU_CBASE_MAPPING_CONTEXT` (`0xE140`) or `ROGUE_CR_MMU_CBASE_MAPPING` (`0xE148`); those registers belong to non-BIF cores.

### 2.1 Hardware Registers

1. **Page Catalog Base Registers (`ROGUE_CR_BIF_CAT_BASE0..7`)**:
   - Address: `0x1200 + slot * 8` (`0x1200..0x1238`), 64-bit register, written via broadcast bank `0xCFA00000`.
   - Encoding: `pc_dev_paddr & 0x000000FFFFFFF000ULL` (bits `[39:12]`, 4 KB aligned).
   - Slot `0` (`MMU_CONTEXT_MAPPING_FWPRIV`) stays reserved so reset-default `0` fields never alias user contexts.
   - Slots `1..7` form the 7-entry allocatable pool for user memory contexts.

2. **DM-to-PC-Slot Routing (`ROGUE_CR_BIF_CAT_BASE_INDEX`, `0x1240`, 64-bit)**:

| Data Master (`enum pvr_fwif_dm`) | Field | Bit Shift | Clear Mask (`u64`) |
|---|---|---:|---|
| `PVR_FWIF_DM_GEOM` (`2`) | `TA` (`[2:0]`) | `0` | `0xFFFFFFFFFFFFFFF8ULL` |
| `PVR_FWIF_DM_FRAG` (`3`) | `PIXEL` (`[10:8]`) | `8` | `0xFFFFFFFFFFFFF8FFULL` |
| `PVR_FWIF_DM_CDM` (`4`) | `CDM` (`[18:16]`) | `16` | `0xFFFFFFFFFFF8FFFFULL` |
| `PVR_FWIF_DM_TDM` (`1`) | `TDM` (`[21:19]`) | `19` | `0xFFFFFFFFFFC7FFFFULL` |

### 2.2 Slot State and Reference Counting

Maintain a static 8-entry table `fw_bif_pc_slot[8]`:
- `u32 memctx_fw_addr`: bound `rogue_fwif_fwmemcontext` FW address (`0` if free)
- `u64 pc_dev_paddr`: programmed Page Catalogue physical address
- `u32 ref_count`: count of active DM activations using this slot
- `u32 dm_mask`: bitmask of active DMs (`BIT(dm)`)

### 2.3 Activation, Deactivation, and Release

1. **`int fw_bif_activate_memctx(struct rogue_fwif_fwmemcontext *memctx, u32 memctx_fw_addr, u32 dm)`**:
   - Reject invalid `dm` (not `GEOM`, `FRAG`, `CDM`, or `TDM`) or null `memctx` with `-1`.
   - Check if `memctx->page_cat_base_reg_set` is in `1..7` and `slots[slot].memctx_fw_addr == memctx_fw_addr`:
     - If already bound, increment `slots[slot].ref_count` and set `slots[slot].dm_mask |= (1U << dm)`.
   - Otherwise allocate a slot `slot` in `1..7`:
     - First search for a free slot (`memctx_fw_addr == 0`).
     - If none is free, search for an idle cached slot (`ref_count == 0`). Evict it: set the previous context's `page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET` and clear the slot.
     - If every slot `1..7` has `ref_count > 0`, return `-1` (busy).
     - Write `memctx->pc_dev_paddr & 0x000000FFFFFFF000ULL` to `ROGUE_CR_BIF_CAT_BASE(slot)` (`0xCFA01200 + slot * 8`).
     - Flush SLC MMU (`0xCFA03818 = 0x10`, poll `0xCF803820` bit `2`) and invalidate all GPU BIF MMU caches (`ROGUE_CR_BIF_CTRL_INVAL` `0xCFA012A0 = 0x0F`, poll `0xCF8012A0`) whenever a slot is programmed with a new `pc_dev_paddr` (whether the slot was free, previously released, or evicted).
     - Set `memctx->page_cat_base_reg_set = slot`, `slots[slot].memctx_fw_addr = memctx_fw_addr`, `slots[slot].pc_dev_paddr = memctx->pc_dev_paddr`, `slots[slot].ref_count = 1`, `slots[slot].dm_mask = (1U << dm)`.
   - Read `ROGUE_CR_BIF_CAT_BASE_INDEX` (`0xCF801240`), clear the DM's 3-bit field using its `clrmsk`, OR in `((u64)slot << shift)`, write to `0xCFA01240`, and perform a 64-bit fence read of `0xCF801240`.
   - Return `slot` (`1..7`).

2. **`void fw_bif_deactivate_memctx(struct rogue_fwif_fwmemcontext *memctx, u32 dm)`**:
   - Read `slot = memctx->page_cat_base_reg_set`. If `slot < 1 || slot > 7` or `slots[slot].ref_count == 0`, return.
   - Decrement `slots[slot].ref_count`.
   - Clear `slots[slot].dm_mask &= ~(1U << dm)`.
   - Leave `memctx_fw_addr` and `pc_dev_paddr` cached in `slots[slot]` so subsequent kicks on the same context reuse the slot without eviction.

3. **`int fw_bif_release_memctx(struct rogue_fwif_fwmemcontext *memctx, u32 memctx_fw_addr)`**:
   - Used during context cleanup.
   - Read `slot = memctx->page_cat_base_reg_set`. If `slot == ROGUE_FW_BIF_INVALID_PCSET`, return `0`.
   - If `slot >= 1 && slot <= 7 && slots[slot].memctx_fw_addr == memctx_fw_addr`:
     - If `slots[slot].ref_count > 0`, return `-1` (busy).
     - Clear `slots[slot].memctx_fw_addr = 0`, `slots[slot].pc_dev_paddr = 0`, `slots[slot].dm_mask = 0`.
     - Set `memctx->page_cat_base_reg_set = ROGUE_FW_BIF_INVALID_PCSET`.
   - Return `0`.

---

## 3. MMU and SLC Cache Invalidation (`fw_mmu_cache_op()`)

Replaces the M2 stub for `ROGUE_FWIF_KCCB_CMD_MMUCACHE` (`0x2ABC0066`).

### 3.1 `cache_flags` Bitmask (`pvr_rogue_fwif.h`)

| Macro | Bitmask | Hardware Target |
|---|---:|---|
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_PT` | `0x00000001` | `ROGUE_CR_BIF_CTRL_INVAL_PT_EN` (bit `0`) |
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_PD` | `0x00000002` | `ROGUE_CR_BIF_CTRL_INVAL_PD_EN` (bit `1`) |
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_PC` | `0x00000004` | `ROGUE_CR_BIF_CTRL_INVAL_PC_EN` (bit `2`) |
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_TLB` | `0x00000018` | `TLB1_EN` (bit `3`) \| `PMTLB` (bit `4`) |
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_PMTLB` | `0x00000010` | BIFPM TLB invalidation (`0x1348` bit `0`) |
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_CTX_ALL` | `0x00000800` | Invalidate all MMU cache levels (`PT\|PD\|PC\|TLB1`) |
| `ROGUE_FWIF_MMUCACHEDATA_FLAGS_INTERRUPT` | `0x04000000` | Host interrupt notification (always sent by KCCB completion) |

### 3.2 Ordered Hardware Sequence

Use a bounded poll helper `fw_cr_poll32_zero(reg, mask, max_iters)` that reads `0xCF800000 + reg` until `(val & mask) == 0`, returning `0` on match or `-1` on timeout (`max_iters`, e.g. `100000`).

1. **SLC MMU Flush/Invalidate**:
   - Write `ROGUE_CR_SLC_CTRL_FLUSH_INVAL_DM_MMU_EN` (`0x00000010U`) to `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`).
   - Poll `ROGUE_CR_SLC_STATUS0` (`0xCF803820`) for `ROGUE_CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN` (`0x00000004U`) to clear to `0`.
   - On timeout, return `-1` (caller sets `ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE`).

2. **BIF MMU Cache Invalidate**:
   - Compute `bif_mask = data->cache_flags & 0x0FU`.
   - If `data->cache_flags & ROGUE_FWIF_MMUCACHEDATA_FLAGS_CTX_ALL`, set `bif_mask |= 0x0FU`.
   - If `bif_mask != 0`:
     - Write `bif_mask` to `ROGUE_CR_BIF_CTRL_INVAL` (`0xCFA012A0`).
     - Poll `ROGUE_CR_BIF_CTRL_INVAL` (`0xCF8012A0`) for `bif_mask` to self-clear to `0`.
     - On timeout, return `-1`.

3. **BIFPM TLB Invalidate**:
   - If `data->cache_flags & ROGUE_FWIF_MMUCACHEDATA_FLAGS_PMTLB`:
     - Write `0x00000001U` to BIFPM invalidation register (`0xCFA01348`).
     - Poll `0xCF801348` for `0x00000001U` to self-clear to `0`.
     - On timeout, return `-1`.

4. **MIPS Dynamic TLB, Wrapper Remap, and D-Cache Flush**:
   - Mainline Linux `pvr_vm_mips_map()` and `pvr_vm_mips_unmap()` invoke `ROGUE_FWIF_KCCB_CMD_MMUCACHE` after modifying the 16 KB MIPS page table (`0xCF000000..0xCF003FFF`).
   - Execute `fw_soc_barrier()`, then call `fw_mips_tlb_flush_dynamic(true)` (placed in `.exc.text` at `0x9FC02000` so it executes via fixed `REMAP3` without dynamic TLB faults):
     a. Save `CP0 Status.IE`, disable interrupts (`Status &= ~1`), and execute `ehb`.
     b. Read `wired = CP0 Wired ($6, 0)`. For every dynamic slot `i` in `wired .. 15`:
        - Write `EntryHi = 0xF0000000 + (i << 13)`, `EntryLo0 = 0`, `EntryLo1 = 0`, `Index = i`, and execute `tlbwi`.
        - Disable wrapper remap entries `i` and `i + 16` via `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0xCF800878 = (entry << 1)`, `0xCF80087C = 0`).
     c. Perform a 32-bit fence read of `0xCF80087C`.
     d. Restore `CP0 Status.IE` and execute `ehb`.
     e. Flush/invalidate all 128 lines of the 2 KB MIPS D-cache (`0x80000000..0x800007F0`, 16-byte stride, Index Writeback Invalidate D-cache `cache 0x01`) so the TLB refill handler reads updated PTEs from DRAM instead of stale cached page-table lines.
   - Note: Execute Step 4 even if an earlier GPU poll returned timeout, before returning `-1`.

5. **Sync Update**:
   - If `data->mmu_cache_sync_fw_addr != 0`, write `data->mmu_cache_sync_update_value` to `*(u32 *)data->mmu_cache_sync_fw_addr`.
   - Return `0`.

---

## 4. MMU Page Fault Inspection (`fw_irq_mmu_fault_hook()`)

Invoked by `fw_irq_dispatch()` when `ROGUE_CR_EVENT_STATUS` bit `9` (`ROGUE_CR_EVENT_STATUS_MMU_PAGE_FAULT_EN`) is set.

### 4.1 Fault Bank Registers

| Bank | Status Register (32-bit) | Request Register (64-bit) |
|---|---|---|
| Bank 0 | `ROGUE_CR_BIF_FAULT_BANK0_MMU_STATUS` (`0x12B0`) | `ROGUE_CR_BIF_FAULT_BANK0_REQ_STATUS` (`0x12B8`) |
| Bank 1 | `ROGUE_CR_BIF_FAULT_BANK1_MMU_STATUS` (`0x12C0`) | `ROGUE_CR_BIF_FAULT_BANK1_REQ_STATUS` (`0x12C8`) |

### 4.2 Decoding and Recording

For each bank (`0` and `1`):
1. Read `mmu_status` (`0x12B0` or `0x12C0`).
2. If `(mmu_status & 0x1U) == 0` (`FAULT_EN`), skip the bank.
3. Read `req_status` (`0x12B8` or `0x12C8`, 64-bit).
4. Decode fields (`XE_MEMORY_HIERARCHY` layout from `pvr_rogue_cr_defs.h`):
   - `cat_base = (mmu_status >> 12) & 0xFU`
   - `page_size = (mmu_status >> 8) & 0x7U`
   - `data_type = (mmu_status >> 5) & 0x3U`
   - `fault_ro = (mmu_status >> 4) & 0x1U`
   - `fault_addr = req_status & 0x000000FFFFFFFFF0ULL` (40-bit GPU VA, 16-byte aligned)
   - `rnw = (u32)((req_status >> 52) & 0x1ULL)` (`1` = read, `0` = write)
   - `tag_sb = (u32)((req_status >> 46) & 0x3FULL)`
   - `tag_id = (u32)((req_status >> 40) & 0x3FULL)`
5. Store `(bank, mmu_status, req_status, fault_addr, cat_base, rnw)` into the firmware's last-fault state record and increment the fault counter.
6. Set `sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_FW_FAULT` (`BIT(6)`) if `sysdata` is bound.
