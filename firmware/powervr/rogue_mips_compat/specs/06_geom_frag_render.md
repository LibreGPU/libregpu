# Milestone M6 Specification: Geometry, Fragment, TQ_3D, and Parameter Management

**Status**: DRAFT (Pending Auditor Review — Rev 13, BVNC 36.56.104.183 Verified + FW v1.1 GS RTA)
**Target BVNC**: `36.56.104.183` (IMG BXM-4-64 MC1)
**Depends On**: `specs/00_architecture_and_v3_format.md` through `specs/05_cdm_compute.md`

---

## 1. Scope

This specification defines Geometry (`GEOM` / `TA`), Fragment (`FRAG` / `3D`), 3D Transfer (`TQ_3D`), and Parameter Management (`PM` / Freelist) execution on BVNC `36.56.104.183`.

BVNC `36.56.104.183` has no TDM hardware block. 2D/transfer jobs run as `TQ_3D` commands on `PVR_FWIF_DM_FRAG`.

---

## 2. Shared Data Structures (`pvr_rogue_fwif.h` and `pvr_rogue_fwif_client.h`)

### 2.1 Render Context (`struct rogue_fwif_fwrendercontext`, 680 bytes)
- `geom_context` at offset `0` (`struct rogue_fwif_fwcommoncontext`, 152 bytes).
- `frag_context` at offset `152` (`struct rogue_fwif_fwcommoncontext`, 152 bytes).
- `static_render_context_state` at offset `304` (368 bytes).
  - `ctxswitch_regs[0].geom_state[0]` holds `vdm_context_store_task0..2` (`+328`, `+336`, `+344`, 64-bit each) and `vdm_context_resume_task0..2` (`+352`, `+360`, `+368`, 64-bit each).
- `geom_context.context_state_addr` points to `struct rogue_fwif_geom_ctx_state` (`geom_core[0].geom_reg_vdm_call_stack_pointer_init` at offset `+8`, 64-bit).

### 2.2 Freelist (`struct rogue_fwif_freelist`)
- `current_dev_addr` (offset `8`, `u64`): Base GPU VA of freelist page table.
- `current_stack_top` (offset `16`, `u32`): Current stack top page index.
- `max_pages` (offset `20`, `u32`), `grow_pages` (offset `24`, `u32`), `current_pages` (offset `28`, `u32`).
- `allocated_page_count` (offset `32`, `u32`), `allocated_mmu_page_count` (offset `36`, `u32`).

### 2.3 Hardware Render Target Data (`struct rogue_fwif_hwrtdata` and `struct rogue_fwif_hwrtdata_common`)
- `hwrt->pm_mlist_dev_addr` (`u64`): PM MLIST buffer GPU VA.
- `hwrt->vce_cat_base[0]`, `hwrt->te_cat_base[0]`, `hwrt->alist_cat_base` (`u64`): BIFPM page catalog bases.
- `hwrt->pm_alist_stack_pointer` (`u64`) and `hwrt->pm_mlist_stack_pointer` (`u32`): Saved PM stack pointers.
- `hwrt->hwrt_data_common_fw_addr` (`u32`): FW VA of `struct rogue_fwif_hwrtdata_common`.
- `hwrt->state` (`enum rogue_fwif_rtdata_state`): `NONE (0)`, `KICK_GEOM (1)`, `KICK_GEOM_FIRST (2)`, `GEOM_FINISHED (3)`, `KICK_FRAG (4)`, `FRAG_FINISHED (5)`.
- `hwrt->freelists_fw_addr[0]` = local freelist FW VA; `hwrt->freelists_fw_addr[1]` = global freelist FW VA.
- `hwrt->vheap_table_dev_addr`, `hwrt->tail_ptrs_dev_addr`, `hwrt->macrotile_array_dev_addr`, `hwrt->rgn_header_dev_addr`, `hwrt->rtc_dev_addr` (`u64`).
- `hwrt->rta_ctl` (`struct rogue_fwif_rta_ctl`, 32 bytes at offset `208`):
  - `render_target_index` (`+0`, `u32`): Current `FRAG` render pass index (`0 .. active_render_targets - 1`).
  - `current_render_target` (`+4`, `u32`): Current layer ID in the Render Target Array (`0 .. max_rts - 1`).
  - `active_render_targets` (`+8`, `u32`): Active render target count produced by `GEOM` (read from `0xCF800D20`).
  - `cumul_active_render_targets` (`+12`, `u32`): Cumulative active render targets across partial renders.
  - `valid_render_targets_fw_addr` (`+16`, `u32`): FW VA of Shadow Render Target Cache (`u32[max_rts]`, 4 bytes/layer).
  - `rta_num_partial_renders_fw_addr` (`+20`, `u32`): FW VA of Renders Accumulation Array (`u32[max_rts]`, 4 bytes/layer).
  - `max_rts` (`+24`, `u32`): Total layers in the Render Target Array (`1` for single-layer, `> 1` for GS RTA).
- `common->screen_pixel_max`, `common->multi_sample_ctl`, `common->tpc_stride`, `common->tpc_size`, `common->te_screen`, `common->mtile_stride`, `common->teaa`, `common->te_mtile1`, `common->te_mtile2`, `common->rgn_header_size`, `common->isp_mtile_size`.

### 2.4 Client CCB Command Types
- `ROGUE_FWIF_CCB_CMD_TYPE_GEOM (0x2ABC80C9)` -> `struct rogue_fwif_cmd_geom`.
- `ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D (0x2ABC80CA)` -> `struct rogue_fwif_cmd_transfer`.
- `ROGUE_FWIF_CCB_CMD_TYPE_FRAG (0x2ABC80CB)` -> `struct rogue_fwif_cmd_frag`.
- `ROGUE_FWIF_CCB_CMD_TYPE_FRAG_PR (0x2ABC80CC)` -> Partial render; skip cleanly on non-OOM path.

### 2.5 KCCB Commands
- `ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK (0x2ABC0075)`: Kick both `geom_context` and `frag_context` from `kccb_cmd.cmd_data.combined_geom_frag_cmd_kick_data`.
- `ROGUE_FWIF_KCCB_CMD_FREELIST_GROW_UPDATE (0x2ABC006E)`: Acknowledge freelist growth (`CMD_EXECUTED`).
- `ROGUE_FWIF_KCCB_CMD_CLEANUP (0x2ABC006A)`:
  - `ROGUE_FWIF_CLEANUP_HWRTDATA (1)`: Return `CLEANUP_BUSY` if active on GEOM or FRAG, else `CMD_EXECUTED`.
  - `ROGUE_FWIF_CLEANUP_FREELIST (2)`: Return `CLEANUP_BUSY` if referenced by an active `hwrtdata`, else `CMD_EXECUTED`.

---

## 3. Parameter Management (PM) Setup and Store Sequence

All unicast register writes below use base `0xCF800000`. Broadcast writes use base `0xCFA00000`.

### 3.1 Freelist Loading (`fw_pm_load_freelists`)
1. **PM Context Control (`0x03D0`, 64-bit)**:
   - For `GEOM` (PM context `0`): write `0x00000001_00000100ULL` (`lo = 0x00000100`, `hi = 0x00000001`) to `0xCF8003D0`.
   - For `FRAG` (PM context `1`): write `0x00000101_00010100ULL` (`lo = 0x00010100`, `hi = 0x00000101`, selecting PM context `1` in both bit `16` and bit `40`) to `0xCFA003D0`.
2. **Local Freelist (`hwrt->freelists_fw_addr[0]`)**: If non-zero:
   - For `GEOM` (PM context `0`):
     - Write `local_fl->current_dev_addr` (64-bit) to `0xCF800210`.
     - Write `((u64)local_fl->current_stack_top) << 32` (64-bit) to `0xCF800220`.
     - Write `local_fl->allocated_page_count` (lo) and `local_fl->allocated_mmu_page_count` (hi) (64-bit) to `0xCF800390`.
     - Write `1` to `0xCF800208` and poll bit `0` until `0` (bounded timeout).
   - For `FRAG` (PM context `1`):
     - Write `local_fl->current_dev_addr` (64-bit) to `0xCF800218`.
     - Write `((u64)local_fl->current_stack_top) << 22` (64-bit) to `0xCF800230`.
     - Write `local_fl->allocated_page_count` (lo) and `local_fl->allocated_mmu_page_count` (hi) (64-bit) to `0xCF800398`.
     - Write `1` to `0xCF800200` and poll bit `0` until `0` (bounded timeout).
3. **Global Freelist (`hwrt->freelists_fw_addr[1]`)**: If non-zero:
   - For `GEOM` (PM context `0`):
     - Write `global_fl->current_dev_addr` (64-bit) to `0xCF8020B8`.
     - Write `global_fl->current_stack_top` (32-bit, unshifted) to `0xCF8020C0`.
     - Write `global_fl->allocated_page_count` (lo) and `global_fl->allocated_mmu_page_count` (hi) (64-bit) to `0xCF8020D0`.
     - Write `1` to `0xCF8020B0` and poll bit `0` until `0` (bounded timeout).
   - For `FRAG` (PM context `1`):
     - Write `global_fl->current_dev_addr` (64-bit) to `0xCF802078`.
     - Write `global_fl->current_stack_top` (32-bit, unshifted) to `0xCF802080`.
     - Write `global_fl->allocated_page_count` (lo) and `global_fl->allocated_mmu_page_count` (hi) (64-bit) to `0xCF802090`.
     - Write `1` to `0xCF8020A8` and poll bit `0` until `0` (bounded timeout).
4. **Freelist Enable (`0x02B0`, 32-bit)**:
   - Write `0x00000003U` (bits `0` and `1` set: enable both global and local freelists) to `0xCF8002B0`.

### 3.2 PM MLIST, BIFPM Page Catalog Bases, and Stack Pointers (`fw_pm_load_context`)
1. **BIFPM Cache Invalidation**:
   - Write `1U` to `0xCFA01348` (`BIFPM_CTRL_INVAL`), then poll `0xCF801348` bit `0` until `0` (bounded timeout).
2. **PM MLIST Base**:
   - For `GEOM` (PM context `0`): write `hwrt->pm_mlist_dev_addr` (64-bit) to `0xCF8002D8`.
   - For `FRAG` (PM context `1`): write `hwrt->pm_mlist_dev_addr` (64-bit) to `0xCFA002E0`.
3. **BIFPM Page Catalog Bases**:
   - For `GEOM` (PM context `0`):
     - `0xCF801248` (64-bit) = `hwrt->vce_cat_base[0]` (`ROGUE_CR_BIF_PM_CAT_BASE_VCE0`).
     - `0xCF801250` (64-bit) = `hwrt->te_cat_base[0]` (`ROGUE_CR_BIF_PM_CAT_BASE_TE0`).
     - `0xCF801260` (64-bit) = `hwrt->alist_cat_base` (`ROGUE_CR_BIF_PM_CAT_BASE_ALIST0`).
   - For `FRAG` (PM context `1`):
     - `0xCFA01268` (64-bit) = `hwrt->vce_cat_base[0]` (`ROGUE_CR_BIF_PM_CAT_BASE_VCE1`).
     - `0xCFA01270` (64-bit) = `hwrt->te_cat_base[0]` (`ROGUE_CR_BIF_PM_CAT_BASE_TE1`).
     - `0xCFA01280` (64-bit) = `hwrt->alist_cat_base` (`ROGUE_CR_BIF_PM_CAT_BASE_ALIST1`).
4. **PM Stack Pointers**:
   - On `FIRSTKICK` (`hwrt->state == ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST`): **skip** stack pointer loading here. Hardware initializes fresh PM stacks during Section 4.1 Step 3.
   - On non-`FIRSTKICK` `GEOM` (PM context `0`):
     - Write `hwrt->pm_mlist_stack_pointer` (32-bit) to `0xCF8002B8`.
     - Write `hwrt->pm_alist_stack_pointer` (64-bit) to `0xCF800268`.
     - Write `1` to `0xCF800190` and poll bit `0` until `0`.
     - Write `1` to `0xCF800288` and poll bit `0` until `0`.
   - On `FRAG` (PM context `1`):
     - Write `hwrt->pm_mlist_stack_pointer` (32-bit) to `0xCF8002C8`.
     - Write `hwrt->pm_alist_stack_pointer` (64-bit) to `0xCF800278`.
     - Write `1` to `0xCF800190` and poll bit `0` until `0`.
     - Write `1` to `0xCF800288` and poll bit `0` until `0`.

### 3.3 PM Context Store (`fw_pm_store_context`)
Save PM context state back into `hwrt`:
- For `GEOM` (PM context `0`, on `TA_FINISHED` with `LASTKICK`):
  1. `hwrt->pm_mlist_stack_pointer = read32(0xCF8002C0)`.
  2. `hwrt->pm_alist_stack_pointer = read64(0xCF800270)`.
  3. `hwrt->vce_cat_base[0] = read64(0xCF801248)`.
  4. `hwrt->te_cat_base[0] = read64(0xCF801250)`.
  5. `hwrt->alist_cat_base = read64(0xCF801260)`.
- For `FRAG` (PM context `1`, on `PIXELBE_END_RENDER` after `PM_3D_MEM_FREE`):
  1. `hwrt->pm_mlist_stack_pointer = read32(0xCF8002D0)`.
  2. `hwrt->pm_alist_stack_pointer = read64(0xCF800280)`.
  3. `hwrt->vce_cat_base[0] = read64(0xCF801268)`.
  4. `hwrt->te_cat_base[0] = read64(0xCF801270)`.
  5. `hwrt->alist_cat_base = read64(0xCF801280)`.

### 3.4 Freelist Store (`fw_pm_store_freelists`)
Save live hardware freelist stack tops and page counts back into `struct rogue_fwif_freelist` after each `GEOM` or `FRAG` completion so consecutive kicks never overwrite hardware with stale counts:
1. **Local Freelist (`hwrt->freelists_fw_addr[0]`)**: If non-zero:
   - For `GEOM` (PM context `0`):
     - `local_fl->current_stack_top = read32(0xCF800348)`.
     - `local_fl->allocated_page_count = read32(0xCF8003A0)`.
     - `local_fl->allocated_mmu_page_count = read32(0xCF802000)`.
   - For `FRAG` (PM context `1`, called after `PM_3D_MEM_FREE`):
     - `local_fl->current_stack_top = read32(0xCF800350)`.
     - `local_fl->allocated_page_count = read32(0xCF8003A8)`.
     - `local_fl->allocated_mmu_page_count = read32(0xCF802008)`.
2. **Global Freelist (`hwrt->freelists_fw_addr[1]`)**: If non-zero:
   - For `GEOM` (PM context `0`):
     - `global_fl->current_stack_top = read32(0xCF8020C8)`.
     - `global_fl->allocated_page_count = read32(0xCF8020D8)`.
     - `global_fl->allocated_mmu_page_count = read32(0xCF8020E0)`.
   - For `FRAG` (PM context `1`, called after `PM_3D_MEM_FREE`):
     - `global_fl->current_stack_top = read32(0xCF802088)`.
     - `global_fl->allocated_page_count = read32(0xCF802098)`.
     - `global_fl->allocated_mmu_page_count = read32(0xCF8020A0)`.

---

## 4. Geometry (`GEOM` / `TA`) Kick and Completion

### 4.1 Geometry Kick Sequence
1. Map `geom_context` memory context onto `PVR_FWIF_DM_GEOM` via `fw_bif_activate_memctx()`.
2. Set `hwrt->state`:
   - If `cmd->flags & ROGUE_GEOM_FLAGS_FIRSTKICK`: `hwrt->state = ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST (2)`.
   - Else: `hwrt->state = ROGUE_FWIF_RTDATA_STATE_KICK_GEOM (1)`.
3. Run `fw_pm_load_freelists(hwrt, /*is_frag=*/false)` and `fw_pm_load_context(hwrt, /*is_frag=*/false)`.
4. Program PM VHEAP table and reset/resume PM stacks:
   - Write `hwrt->vheap_table_dev_addr` (64-bit) to `0xCF800248`.
   - If `FIRSTKICK`:
     - Write `1` to `0xCF800258` and poll bit `0` until `0`.
     - Write `0x00000001_00000100ULL` to `0xCF8003D0`.
     - Write `1` to `0xCF800290` and `1` to `0xCF800198`.
   - Else (non-`FIRSTKICK`):
     - Write `1` to `0xCF800250` and poll bit `0` until `0`.
5. Program PPP, TE, TPU, and USC geometry registers (unicast `0xCF800000`):
   - `0x0C88` (32-bit) = `cmd->regs.ppp_ctrl` (`PPP_CTRL`).
   - `0x0C98` (32-bit) = `common->screen_pixel_max` (`PPP_SCREEN`).
   - `0x0C80` (64-bit) = `common->multi_sample_ctl` (`PPP_MULTISAMPLECTL`).
   - `0x0C28` (32-bit) = `cmd->regs.te_psg` (`TE_PSG`).
   - `0x0C38` (64-bit) = `hwrt->rgn_header_dev_addr` (`TE_PSGREGION_ADDR`).
   - `0x0C40` (64-bit) = `hwrt->tail_ptrs_dev_addr` (`TE_TPC_ADDR`).
   - `0x0C00` (32-bit) = `common->teaa` (`TE_AA`).
   - `0x0C08` (32-bit) = `common->te_mtile1` (`TE_MTILE1`).
   - `0x0C10` (32-bit) = `common->te_mtile2` (`TE_MTILE2`).
   - `0x0C18` (32-bit) = `common->te_screen` (`TE_SCREEN`).
   - `0x0C20` (32-bit) = `common->mtile_stride` (`TE_MTILE`).
   - `0x4098` (8-bit write or 32-bit low byte) = `cmd->regs.view_idx & 0xFFU`.
   - `0x17A0` (64-bit) = `cmd->regs.tpu_border_colour_table` (`TPU_BORDER_COLOUR_TABLE_VDM`).
6. Program RTA / RTC registers:
   - If `hwrt->rtc_dev_addr == 0` (non-RTA):
     - `0x0CE0` (32-bit) = `1` if `FIRSTKICK`, else `3`.
     - `0x0D20` (32-bit) = `0`.
     - `0x0CB0` (64-bit) = `0`.
     - `0x0CB8` (32-bit) = `1`.
     - `0x0D20` (32-bit) = `0`.
   - Else (RTA, `hwrt->rtc_dev_addr != 0`):
     - If `FIRSTKICK`: reset `hwrt->rta_ctl.render_target_index = 0`, `hwrt->rta_ctl.current_render_target = 0`, `hwrt->rta_ctl.active_render_targets = 0`, `hwrt->rta_ctl.cumul_active_render_targets = 0`, and zero the `u32[max_rts]` array at `hwrt->rta_ctl.rta_num_partial_renders_fw_addr` if non-zero.
     - `0x0CB0` (64-bit) = `hwrt->rtc_dev_addr` (`TA_RTC_ADDR_BASE`).
     - `0x0C48` (32-bit) = `common->tpc_stride` (`TE_TPC_STRIDE`).
     - `0x0CE0` (32-bit) = `0` (`TE_RTA_CTRL`, enables hardware RTA mode).
     - `0x0CB8` (32-bit) = `1` (`TA_RTC_CTRL`, enables RTC).
     - `0x0D20` (32-bit) = `FIRSTKICK ? 0 : hwrt->rta_ctl.active_render_targets` (`TA_RTA_ACTIVE`).
7. Write `0` to `0xCF8040A8` (twice).
8. If `FIRSTKICK`: write `1` to `0xCF800C68` and poll bit `0` until `0` (clears TE/TPC state).
9. Program VDM context switch registers from `fw_rendercontext->static_render_context_state.ctxswitch_regs[0].geom_state[0]`:
   - `0x0438` (64-bit) = `vdm_context_store_task0`
   - `0x0440` (64-bit) = `vdm_context_store_task1`
   - `0x0448` (64-bit) = `vdm_context_store_task2`
   - `0x0450` (64-bit) = `vdm_context_resume_task0`
   - `0x0458` (64-bit) = `vdm_context_resume_task1`
   - `0x0460` (64-bit) = `vdm_context_resume_task2`
10. Program VDM stream and start:
    - `0x0408` (64-bit) = `cmd->regs.vdm_ctrl_stream_base` (`VDM_CTRL_STREAM_BASE`).
    - `0x0418` (64-bit) = `geom_ctx_state->geom_core[0].geom_reg_vdm_call_stack_pointer_init` if `geom_context.context_state_addr != 0`, else `0` (`VDM_CALL_STACK_POINTER`).
    - Mark `PVR_FWIF_DM_GEOM` active via `fw_pow_dm_start(PVR_FWIF_DM_GEOM)`.
    - Write `1` to `0xCF800400` (`VDM_START`).

### 4.2 Geometry Completion (`ROGUE_CR_EVENT_STATUS` bit 5 = `0x00000020`, `TA_FINISHED`)
1. Clear event bit: write `0x00000020U` to `ROGUE_CR_EVENT_CLEAR` (`0x0138`).
2. If not `LASTKICK`: write `1` to `0xCF800260` and poll bit `0` until `0`.
3. If `hwrt->rtc_dev_addr != 0` (RTA):
   - Read active render target count: `active_rts = read32(0xCF800D20)`.
   - If `hwrt->rta_ctl.max_rts > 0 && active_rts > hwrt->rta_ctl.max_rts`, clamp `active_rts = hwrt->rta_ctl.max_rts`.
   - Store `hwrt->rta_ctl.active_render_targets = active_rts`.
   - Flush RTC cache: write `2U` to `0xCF800CB8` and poll bit `1` (`0x2`) until `0` (bounded timeout).
   - If `LASTKICK`: reset `hwrt->rta_ctl.render_target_index = 0` and `hwrt->rta_ctl.current_render_target = 0`.
4. Flush TPC cache: write `0x40000000U` (`BIT(30)`) to `0xCF800C50` and poll bit `30` until `0`.
5. If `LASTKICK`:
   - Call `fw_pm_store_context(hwrt, /*is_frag=*/false)` (Section 3.3) so `FRAG` sees the updated BIFPM catalog bases and PM stack pointers.
   - Call `fw_pm_store_freelists(hwrt, /*is_frag=*/false)` (Section 3.4) so `FRAG` loads the updated freelist stack tops and page counts.
   - Set `hwrt->state = ROGUE_FWIF_RTDATA_STATE_GEOM_FINISHED (3)`.
6. Flush GPU caches for `GEOM`: call `fw_caches_flushinval_dm(PVR_FWIF_DM_GEOM)` (Section 5.4).
7. Advance `geom_context` CCCB `read_offset`, process trailing `UPDATE` commands, and signal host IRQ.
8. Call `fw_pow_dm_done(PVR_FWIF_DM_GEOM)` and release BIF mapping via `fw_bif_deactivate_memctx()`.

---

## 5. Fragment (`FRAG` / `3D`) and `TQ_3D` Kick and Completion

### 5.1 Fragment (`FRAG`) Kick Sequence
All broadcast writes below use base `0xCFA00000`. Unicast writes use base `0xCF800000`.
1. Map `frag_context` memory context onto `PVR_FWIF_DM_FRAG` via `fw_bif_activate_memctx()`.
2. Set `hwrt->state = ROGUE_FWIF_RTDATA_STATE_KICK_FRAG (4)`.
3. Run `fw_pm_load_freelists(hwrt, /*is_frag=*/true)` and `fw_pm_load_context(hwrt, /*is_frag=*/true)`.
4. Program USC registers (broadcast `0xCFA00000`):
   - `0x4070` (32-bit) = `cmd->regs.usc_pixel_output_ctrl`.
   - `0x4078`, `0x4080`, `0x4088`, `0x4090` (32-bit each, 8-byte stride) = `cmd->regs.usc_clear_register[0..3]`.
   - `0x40A0` (8-bit write or 32-bit low byte) = `cmd->regs.view_idx & 0xFFU`.
5. Program ISP region, screen, AA, scissor, and depth-bias registers (broadcast `0xCFA00000`):
   - Compute active layer index for GS RTA:
     - `active_rts = hwrt->rta_ctl.active_render_targets > 0U ? hwrt->rta_ctl.active_render_targets : 1U`.
     - `rt_idx = hwrt->rta_ctl.render_target_index`.
     - `hwrt->rta_ctl.current_render_target = rt_idx`.
     - `is_last_rt = (rt_idx + 1U >= active_rts)`.
     - `rgn_stride_bytes = (((u64)common->rgn_header_size * 6U) + 4095ULL) & ~4095ULL`.
   - `0x0F20` (64-bit) = `hwrt->rgn_header_dev_addr + (u64)rt_idx * rgn_stride_bytes` (`ISP_RGN_BASE`).
   - `0x3E40` (32-bit) = `common->screen_pixel_max` (`PBE_SCREEN` / `ISP_SCREEN`).
   - `0x0F18` (32-bit) = `common->isp_mtile_size` (`ISP_MTILE_SIZE`).
   - `0x0FA8` (64-bit) = `common->multi_sample_ctl` (`ISP_MULTISAMPLECTL`).
   - `0x0FB0` (64-bit) = `cmd->regs.isp_scissor_base` (`ISP_SCISSOR_BASE`).
   - `0x0FB8` (64-bit) = `cmd->regs.isp_dbias_base` (`ISP_DBIAS_BASE`).
   - `0x0F80` (32-bit) = `cmd->regs.isp_bgobjdepth` (`ISP_BGOBJDEPTH`).
   - `0x0F30` (32-bit) = `cmd->regs.isp_aa` (`ISP_AA`).
   - `0x0F28` (32-bit) = `common->rgn_header_size` (`ISP_RGN_STRIDE`).
   - `0x0F08` (32-bit) = `0` (`ISP_RENDER`).
   - `0x0F10` (32-bit) = `0` (`ISP_RGN`).
   - `0x0FC8` (64-bit) = `0` (`ISP_RENDER_ORIGIN`).
6. Program Event Pixel PDS registers (broadcast `0xCFA00000`):
   - `0x0618` (32-bit) = `0x00000080U` (`EVENT_PIXEL_PDS_CODE`, fixed `128` for `FRAG`).
   - `0x0620` (32-bit) = `cmd->regs.event_pixel_pds_data` (`EVENT_PIXEL_PDS_DATA`).
   - `0x0628` (32-bit) = `cmd->regs.event_pixel_pds_info` (`EVENT_PIXEL_PDS_INFO`).
7. Program PBE MRT registers (broadcast `0xCFA00000`, `mrt = 0..7`):
   - `0x1510 + mrt * 8` (64-bit) = `cmd->regs.pbe_word[mrt][0]`.
   - `0x1550 + mrt * 8` (64-bit) = `cmd->regs.pbe_word[mrt][1]`.
8. Program TPU, ISP control, ZLS, and PDS background registers (broadcast `0xCFA00000`):
   - `0x1790` (64-bit) = `cmd->regs.tpu_border_colour_table`.
   - `tiles_in_flight = ((cmd->regs.isp_ctl >> 12) & 0xFU) + 1U`; clamp to `6U`; write to `0x0FD8` (32-bit).
   - `0x0F48` (64-bit) = `cmd->regs.isp_zlsctl`.
   - `0x0F38` (32-bit) = `cmd->regs.isp_ctl`.
   - `0x0F88` (32-bit) = `cmd->regs.isp_bgobjvals`.
   - `0x0F50` (64-bit) = `cmd->regs.isp_zload_store_base + (u64)rt_idx * (u64)cmd->zls_stride`.
   - `0x0F58` (64-bit) = `cmd->regs.isp_zload_store_base + (u64)rt_idx * (u64)cmd->zls_stride`.
   - `0x0F60` (64-bit) = `cmd->regs.isp_stencil_load_store_base + (u64)rt_idx * (u64)cmd->sls_stride`.
   - `0x0F68` (64-bit) = `cmd->regs.isp_stencil_load_store_base + (u64)rt_idx * (u64)cmd->sls_stride`.
   - `0x06D0` (32-bit) = `127U` if `(cmd->flags & ROGUE_FRAG_FLAGS_DISABLE_PIXELMERGE)`, else `31U`.
   - `0x06A0` (64-bit) = `cmd->regs.pds_bgnd[0]`.
   - `0x06A8` (64-bit) = `cmd->regs.pds_bgnd[1]`.
   - `0x06B8` (64-bit) = `cmd->regs.pds_bgnd[2]`.
9. Program PM 3D control registers and start render:
   - `0xCFA00388` (32-bit) = `is_last_rt ? 1U : 0U` (enables PM 3D parameter memory deallocation only on the final active RTA layer; earlier layers write `0` to preserve shared PM parameter memory).
   - `0xCFA003D8` (32-bit) = `rt_idx` (`PM_3D_RTA_IDX`).
   - `0xCF8003E0` (32-bit) = `is_last_rt ? 1U : 0U`.
   - `0xCF8001C0` (32-bit) = `0`, `0xCF800298` (32-bit) = `0`, `0xCF8001C8` (32-bit) = `0`.
   - Mark `PVR_FWIF_DM_FRAG` active via `fw_pow_dm_start(PVR_FWIF_DM_FRAG)`.
   - Write `1` to `0xCFA00F00` (`ISP_START_RENDER`).

### 5.2 `TQ_3D` Kick Sequence
`TQ_3D` (`struct rogue_fwif_cmd_transfer`, 192 bytes; `regs` at offset `8`, `struct rogue_fwif_transfer_regs`, 176 bytes; `flags` at offset `184`) executes on `PVR_FWIF_DM_FRAG` without `hwrtdata` or PM freelist loading. All register writes use broadcast base `0xCFA00000`.

1. Map `frag_context` memory context onto `PVR_FWIF_DM_FRAG` via `fw_bif_activate_memctx()`.
2. Program all `TQ_3D` hardware registers (broadcast `0xCFA00000`):

| CR Offset | Width | Source / Value | Hardware Register |
|---:|---:|---|---|
| `0x4070` | 32-bit | `regs.usc_pixel_output_ctrl` | `USC_PIXEL_OUTPUT_CTRL` |
| `0x4078` | 32-bit | `regs.usc_clear_register0` | `USC_CLEAR_REGISTER0` |
| `0x4080` | 32-bit | `regs.usc_clear_register1` | `USC_CLEAR_REGISTER1` |
| `0x4088` | 32-bit | `regs.usc_clear_register2` | `USC_CLEAR_REGISTER2` |
| `0x4090` | 32-bit | `regs.usc_clear_register3` | `USC_CLEAR_REGISTER3` |
| `0x3E40` | 32-bit | `regs.frag_screen` | `PBE_SCREEN` / `ISP_SCREEN` |
| `0x0F18` | 32-bit | `regs.isp_mtile_size` | `ISP_MTILE_SIZE` |
| `0x0F20` | 64-bit | `regs.isp_mtile_base` | `ISP_MTILE_BASE` / `ISP_RGN_BASE` |
| `0x0F28` | 32-bit | `0U` | `ISP_RGN_STRIDE` |
| `0x0F08` | 32-bit | `regs.isp_render` | `ISP_RENDER` |
| `0x0F10` | 32-bit | `regs.isp_rgn` | `ISP_RGN` |
| `0x0FC8` | 64-bit | `(u64)regs.isp_render_origin` | `ISP_RENDER_ORIGIN` |
| `0x0FD8` | 32-bit | `min(((regs.isp_ctl >> 12) & 0xFU) + 1U, 6U)` | `ISP_TILES_IN_FLIGHT` |
| `0x0F38` | 32-bit | `regs.isp_ctl` | `ISP_CTL` |
| `0x0F30` | 32-bit | `regs.isp_aa` | `ISP_AA` |
| `0x0F88` | 32-bit | `regs.isp_bgobjvals` | `ISP_BGOBJVALS` |
| `0x0FA8` | 64-bit | `0x8888888888888888ULL` | `ISP_MULTISAMPLECTL` |
| `0x0F48` | 64-bit | `0ULL` | `ISP_ZLSCTL` |
| `0x06A0` | 64-bit | `regs.pds_bgnd0_base` | `PDS_BGND0_BASE` |
| `0x06A8` | 64-bit | `regs.pds_bgnd1_base` | `PDS_BGND1_BASE` |
| `0x06B8` | 64-bit | `regs.pds_bgnd3_sizeinfo` | `PDS_BGND3_SIZEINFO` |
| `0x0618` | 32-bit | `regs.event_pixel_pds_code` | `EVENT_PIXEL_PDS_CODE` |
| `0x0620` | 32-bit | `regs.event_pixel_pds_data` | `EVENT_PIXEL_PDS_DATA` |
| `0x0628` | 32-bit | `regs.event_pixel_pds_info` | `EVENT_PIXEL_PDS_INFO` |
| `0x1510 + mrt * 8` | 64-bit | `regs.pbe_wordx_mrty[mrt * 3 + 0]` (`mrt = 0..2`) | `PBE_WORD0_MRT0..2` |
| `0x1550 + mrt * 8` | 64-bit | `regs.pbe_wordx_mrty[mrt * 3 + 1]` (`mrt = 0..2`) | `PBE_WORD1_MRT0..2` |
| `0x0388` | 32-bit | `0U` | `PM_3D_DEALLOCATE_ENABLE` (disabled for `TQ_3D`) |

   - `regs.isp_xtp_pipe_enable` is unused on BVNC `36.56.104.183` (no `S7_TOP_INFRASTRUCTURE`).
   - `regs.pbe_wordx_mrty[mrt * 3 + 2]` (word 2) is unused on BVNC `36.56.104.183` (only 2 hardware 64-bit PBE words per MRT).
3. Mark `PVR_FWIF_DM_FRAG` active via `fw_pow_dm_start(PVR_FWIF_DM_FRAG)`.
4. Write `1U` to `0xCFA00F00` (`ISP_START_RENDER`).

### 5.3 Fragment / `TQ_3D` Completion (`ROGUE_CR_EVENT_STATUS` bit 3 = `0x00000008`, `PIXELBE_END_RENDER`)
1. If `hwrt` is non-NULL (`FRAG`):
   - Compute `active_rts = hwrt->rta_ctl.active_render_targets > 0U ? hwrt->rta_ctl.active_render_targets : 1U`.
   - **Multi-layer RTA continuation**: if `hwrt->rta_ctl.render_target_index + 1U < active_rts`:
     - Clear `PIXELBE_END_RENDER | ISP_END_MACROTILE`: write `0x00000018U` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`). Do not wait for `PM_3D_MEM_FREE` (`0x100`).
     - Increment `hwrt->rta_ctl.render_target_index++`.
     - Re-kick the next RTA layer (`rt_idx = hwrt->rta_ctl.render_target_index`, `is_last_rt = (rt_idx + 1U >= active_rts)`) on `PVR_FWIF_DM_FRAG` by reprogramming `0xCFA00F20` (`ISP_RGN_BASE`), `0xCFA00F50..0x0F68` (ZLS/SLS bases with `zls_stride`/`sls_stride`), `0xCFA003D8` (`rt_idx`), `0xCFA00388` (`is_last_rt ? 1U : 0U`), `0xCF8003E0` (`is_last_rt ? 1U : 0U`), and writing `1U` to `0xCFA00F00` (`ISP_START_RENDER`).
     - Return without advancing `frag_context` CCCB `read_offset` or signaling the host UFO.
   - **Final layer completion**:
     - Poll `ROGUE_CR_EVENT_STATUS` (`0xCF800130`) bit `8` (`0x00000100`, `PM_3D_MEM_FREE`) until `1` (bounded timeout).
     - Clear `PM_3D_MEM_FREE`: write `0x00000100U` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
     - Clear `PIXELBE_END_RENDER | ISP_END_MACROTILE`: write `0x00000018U` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
     - Reset `hwrt->rta_ctl.render_target_index = 0` and `hwrt->rta_ctl.current_render_target = 0`.
     - Call `fw_pm_store_context(hwrt, /*is_frag=*/true)` (Section 3.3) to save post-deallocation PM context `1` state back to `hwrt`.
     - Call `fw_pm_store_freelists(hwrt, /*is_frag=*/true)` (Section 3.4) to save the deallocated freelist stack tops and page counts back to `struct rogue_fwif_freelist`.
     - Set `hwrt->state = ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED (5)`.
2. Else (`TQ_3D`):
   - Clear `PIXELBE_END_RENDER | ISP_END_MACROTILE`: write `0x00000018U` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
3. **Flush GPU caches to DRAM (required before updating host UFO fence for non-coherent display scanout)**:
   - Call `fw_caches_flushinval_dm(PVR_FWIF_DM_FRAG)` (Section 5.4).
4. Advance `frag_context` CCCB `read_offset`, process trailing `UPDATE` commands, and signal host IRQ.
5. Call `fw_pow_dm_done(PVR_FWIF_DM_FRAG)` and release BIF mapping via `fw_bif_deactivate_memctx()`.

### 5.4 Per-DM GPU Cache Flush and Invalidation (`fw_caches_flushinval_dm(u32 dm)`)
Flush USC, PDS, TPU/MCU, and SLC caches to DRAM before signaling host completion:
1. **USC and PDS cache invalidate**:
   - Write `1U` to `0xCFA04000` (32-bit).
   - Write `pds_mask` to `0xCFA00688` (32-bit) and poll `0xCF800688` with `pds_mask` until `0` (bounded timeout):
     - `PVR_FWIF_DM_GEOM`: `pds_mask = 1U`.
     - `PVR_FWIF_DM_FRAG`: `pds_mask = 2U`.
     - `PVR_FWIF_DM_CDM`: `pds_mask = 4U`.
2. **TPU and MCU flush/invalidate**:
   - Write `1U` to `0xCFA01488` (32-bit).
   - Write 64-bit fence descriptor to `0xCFA01740` (`lo = 0`, `hi = mcu_hi`):
     - `PVR_FWIF_DM_GEOM`: `mcu_hi = 0x0080U` (`128`).
     - `PVR_FWIF_DM_FRAG`: `mcu_hi = 0x0180U` (`384`).
     - `PVR_FWIF_DM_CDM`: `mcu_hi = 0x0280U` (`640`).
   - Write `mcu_ctrl` to `0xCFA01720` (32-bit) and poll `0xCF801728` bit `0` (`0x1`) until `0` (bounded timeout):
     - `PVR_FWIF_DM_GEOM`: `mcu_ctrl = 0x27U` (`39`).
     - `PVR_FWIF_DM_FRAG`: `mcu_ctrl = 0x2BU` (`43`).
     - `PVR_FWIF_DM_CDM`: `mcu_ctrl = 0x33U` (`51`).
3. **MIPS-to-SoC fence**:
   - Execute `fw_soc_barrier()`.
4. **SLC flush and invalidate to DRAM**:
   - Write `slc_dm_mask` to `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`, 32-bit), then poll `ROGUE_CR_SLC_STATUS0` (`0xCF803820`) bit `2` (`0x00000004`, `INVAL_PENDING`) until `0` (bounded timeout):
     - `PVR_FWIF_DM_GEOM`: `slc_dm_mask = 0x00000002U` (`DM_TA`).
     - `PVR_FWIF_DM_FRAG`: `slc_dm_mask = 0x00000006U` (`DM_PIXEL | DM_TA`).
     - `PVR_FWIF_DM_CDM`: `slc_dm_mask = 0x00000008U` (`DM_CDM`).

---

## 6. Interrupt Mask Verification

- `GEOM` completion uses `ROGUE_CR_EVENT_STATUS` bit 5 (`0x00000020`, `TA_FINISHED`), routed via `ROGUE_CR_MTS_DM2_INTERRUPT_ENABLE` (`0x0B68 = 0x00A0`).
- `FRAG` / `TQ_3D` completion uses `ROGUE_CR_EVENT_STATUS` bit 3 (`0x00000008`, `PIXELBE_END_RENDER`), routed via `ROGUE_CR_MTS_DM3_INTERRUPT_ENABLE` (`0x0B70 = 0x0008`).
