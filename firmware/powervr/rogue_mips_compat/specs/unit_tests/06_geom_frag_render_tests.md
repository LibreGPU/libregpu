# Milestone M6 Unit Test Specification: Geometry, Fragment, TQ_3D, and Parameter Management

**Status**: DRAFT (Pending Auditor Review — Rev 3)
**Parent Spec**: `specs/06_geom_frag_render.md`
**Test Scope**: Host-side C unit tests using the simulated MMIO and shared-memory harness.

---

## 1. Test Cases

### T01: Combined GEOM + FRAG Kick with PM Freelist, VHEAP, PPP/TE, VDM, and ISP Programming
- **Setup**:
  - Allocate `rogue_fwif_fwrendercontext` with `geom_context`, `frag_context`, `static_render_context_state.ctxswitch_regs[0].geom_state[0]` (`store_task0 = 0x22001004`, `resume_task0 = 0x20001004`), and `geom_ctx_state` (`vdm_call_stack_pointer_init = 0x8000550000ULL`).
  - Allocate `hwrtdata` (`state = NONE`, `pm_mlist_dev_addr = 0x800187F000ULL`, `vheap_table_dev_addr = 0x8001876000ULL`, `rgn_header_dev_addr = 0x8001881000ULL`, `tail_ptrs_dev_addr = 0x8001882000ULL`, `rtc_dev_addr = 0`), `hwrtdata_common` (`screen_pixel_max = 0x0437077F`, `multi_sample_ctl = 0x8888888888888888ULL`, `teaa = 0`, `te_mtile1 = 0x00780000`, `te_mtile2 = 0`, `te_screen = 0x00043077`, `mtile_stride = 0x21C`, `rgn_header_size = 0x200`, `isp_mtile_size = 0x100`), local freelist (`current_dev_addr = 0x1875000`, `current_stack_top = 0x1F`), and global freelist (`current_dev_addr = 0x48900`, `current_stack_top = 0x1BF`).
  - Put `GEOM` (`FIRSTKICK | LASTKICK`, `ppp_ctrl = 2`, `te_psg = 0x20000`, `vdm_ctrl_stream_base = 0x8001888000ULL`) + `UPDATE(geom_ufo = 1)` into `geom_context` CCCB.
  - Put `FENCE_PR(geom_ufo == 1)` + `FRAG` (`isp_ctl = 0x1234`, `isp_aa = 0`, `isp_bgobjdepth = 0x3F800000`, `isp_bgobjvals = 0x55`, `event_pixel_pds_data = 0x2BC0`, `event_pixel_pds_info = 0x200`, `pbe_word[0][0] = 0xAA`, `pbe_word[0][1] = 0xBB`, `usc_clear_register[0..3] = {1,2,3,4}`) + `UPDATE(frag_ufo = 1)` into `frag_context` CCCB.
  - Submit `ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK`.
- **Action 1**: Call `fw_bg_dispatch()`.
  - **Check PM / Freelist**:
    - `0xCF8003D0 == 0x00000001_00000100ULL`.
    - Local FL (GEOM ctx 0): `0xCF800210 == 0x1875000`, `0xCF800220 == (0x1FULL << 32)`, `0xCF800208` pulsed.
    - Global FL (GEOM ctx 0): `0xCF8020B8 == 0x48900`, `0xCF8020C0 == 0x1BF`, `0xCF8020B0` pulsed.
    - `0xCF8002B0 == 3`.
    - `0xCF8002D8 == 0x800187F000ULL` (`PM_MLIST_BASE` ctx 0).
    - `0xCF800248 == 0x8001876000ULL` (`PM_VHEAP_TABLE`), `0xCF800258`, `0xCF800290`, `0xCF800198` pulsed.
  - **Check PPP / TE / VDM**:
    - `0xCF800C88 == 2` (`PPP_CTRL`), `0xCF800C98 == 0x0437077F` (`PPP_SCREEN`), `0xCF800C80 == 0x8888888888888888ULL` (`PPP_MULTISAMPLECTL`).
    - `0xCF800C00 == 0`, `0xCF800C08 == 0x00780000`, `0xCF800C18 == 0x00043077`, `0xCF800C20 == 0x21C`, `0xCF800C28 == 0x20000`, `0xCF800C38 == 0x8001881000ULL`, `0xCF800C40 == 0x8001882000ULL`.
    - `0xCF800C68` pulsed (`1`).
    - `0xCF800438 == 0x22001004`, `0xCF800450 == 0x20001004`.
    - `0xCF800408 == 0x8001888000ULL`, `0xCF800418 == 0x8000550000ULL`, `0xCF800400 == 1` (`VDM_START`).
  - **Check FRAG stalled**: `0xCFA00F00` not written yet; `hwrt->state == ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST (2)`.
- **Action 2**: Simulate hardware updating `0xCF801248 = 0x10001ULL`, `0xCF8002C0 = 0x44`, `0xCF800270 = 0x88ULL`, `0xCF800348 = 0x08`, `0xCF8003A0 = 0x0E`, `0xCF802000 = 4`, `0xCF8020C8 = 0x1B0`. Trigger `TA_FINISHED` (`EVENT_STATUS = 0x00000020`) via `fw_irq_dispatch()`.
  - **Check GEOM completion**:
    - `0xCF800C50` pulsed with `0x40000000U`.
    - `0xCFA03818` flushed with `0x00000002U` (`DM_TA`).
    - `hwrt->vce_cat_base[0] == 0x10001ULL`, `hwrt->pm_mlist_stack_pointer == 0x44`, `hwrt->pm_alist_stack_pointer == 0x88ULL`.
    - `local_fl->current_stack_top == 0x08`, `local_fl->allocated_page_count == 0x0E`, `local_fl->allocated_mmu_page_count == 4`, `global_fl->current_stack_top == 0x1B0`.
    - `geom_ufo == 1`.
  - **Check FRAG auto-launch**:
    - `0xCFA003D0 == 0x00000101_00010100ULL`, `0xCFA002E0 == 0x800187F000ULL`, `0xCFA01268 == 0x10001ULL`.
    - `0xCF8002C8 == 0x44`, `0xCF800278 == 0x88ULL`, `0xCF800190` and `0xCF800288` pulsed.
    - `0xCFA04078 == 1`, `0xCFA04080 == 2`, `0xCFA04088 == 3`, `0xCFA04090 == 4`.
    - `0xCFA00F20 == 0x8001881000ULL`, `0xCFA00F18 == 0x100`, `0xCFA00F30 == 0`, `0xCFA00F38 == 0x1234`, `0xCFA00F80 == 0x3F800000`, `0xCFA00F88 == 0x55`.
    - `0xCFA00618 == 0x80`, `0xCFA00620 == 0x2BC0`, `0xCFA00628 == 0x200`, `0xCFA01510 == 0xAA`, `0xCFA01550 == 0xBB`.
    - `0xCFA00388 == 1`, `0xCFA00F00 == 1` (`ISP_START_RENDER`).
- **Action 3**: Simulate hardware deallocating (`0xCF800350 = 0x1F`, `0xCF8003A8 = 0`, `0xCF802008 = 0`, `0xCF802088 = 0x1BF`). Trigger `PIXELBE_END_RENDER | PM_3D_MEM_FREE` (`EVENT_STATUS = 0x00000108`) via `fw_irq_dispatch()`.
  - **Check**: `0xCFA00138` cleared `0x100` and `0x18`, `0xCFA03818` flushed with `0x00000006U` (`DM_PIXEL | DM_TA`), `local_fl->current_stack_top == 0x1F`, `global_fl->current_stack_top == 0x1BF`, `frag_ufo == 1`, `hwrt->state == ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED (5)`, `dm_active_mask == 0`.

### T02: `TQ_3D` Execution on `PVR_FWIF_DM_FRAG`
- **Setup**: Put `ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D` (`isp_bgobjvals = 0x3FF`, `isp_render = 0x40`, `isp_render_origin = 0x00100020`, `isp_ctl = 0x2000`, `isp_mtile_base = 0x8001881000ULL`, `pds_bgnd0_base = 0x1000ULL`, `pds_bgnd1_base = 0x2000ULL`, `pds_bgnd3_sizeinfo = 0x3000ULL`, `event_pixel_pds_code = 0x333`, `event_pixel_pds_data = 0x444`, `event_pixel_pds_info = 0x555`, `pbe_wordx_mrty[0] = 0x11`, `pbe_wordx_mrty[1] = 0x22`) + `UPDATE(tq_ufo = 7)` into a transfer context CCCB. Kick via `KCCB_CMD_KICK`.
- **Action 1**: Call `fw_bg_dispatch()`.
  - **Check**: `0xCFA00F88 == 0x3FF`, `0xCFA00F08 == 0x40`, `0xCFA00FC8 == 0x00100020ULL`, `0xCFA00F20 == 0x8001881000ULL`, `0xCFA00F28 == 0`, `0xCFA00FD8 == 3`, `0xCFA006A0 == 0x1000ULL`, `0xCFA006A8 == 0x2000ULL`, `0xCFA006B8 == 0x3000ULL`, `0xCFA00618 == 0x333`, `0xCFA00620 == 0x444`, `0xCFA00628 == 0x555`, `0xCFA01510 == 0x11`, `0xCFA01550 == 0x22`, `0xCFA00388 == 0`, `0xCFA00F00 == 1` (`ISP_START_RENDER`), no PM freelist writes.
- **Action 2**: Trigger `PIXELBE_END_RENDER` (`0x00000008`) via `fw_irq_dispatch()`.
  - **Check**: `0xCFA00138` cleared `0x18` (no `PM_3D_MEM_FREE` wait), `0xCFA03818` flushed with `0x00000006U`, `tq_ufo == 7`, `dm_active_mask == 0`.

### T03: `KCCB_CMD_CLEANUP` for `HWRTDATA` and `FREELIST`
- **Setup**: Launch `GEOM` on `hwrtdata` (active).
- **Action 1**: Submit `CLEANUP(HWRTDATA)` and `CLEANUP(FREELIST)` while `GEOM` is active.
  - **Check**: Both return `CMD_EXECUTED | CLEANUP_BUSY` (`0x3`).
- **Action 2**: Complete `GEOM`, re-submit both `CLEANUP` commands.
  - **Check**: Both return `CMD_EXECUTED` (`0x1`).

### T04: `KCCB_CMD_FREELIST_GROW_UPDATE`
- **Setup**: Submit `ROGUE_FWIF_KCCB_CMD_FREELIST_GROW_UPDATE (0x2ABC006E)`.
- **Action**: Call `fw_bg_dispatch()`.
- **Check**: Return slot equals `CMD_EXECUTED` (`0x1`).

### T05: Multi-Layer GS RTA (`GEOM` + 3-Layer `FRAG` Loop)
- **Setup**:
  - Configure `hwrtdata` with `rtc_dev_addr = 0x8001900000ULL`, `rgn_header_dev_addr = 0x8001881000ULL`, `rta_ctl.max_rts = 3`, `common->tpc_stride = 0x10`, `common->rgn_header_size = 0x200` (stride `((0x200 * 6) + 4095) & ~4095 = 0x1000` bytes/layer).
  - Put `GEOM` (`FIRSTKICK | LASTKICK`) + `UPDATE(geom_ufo = 1)` into `geom_context`, and `FENCE_PR(geom_ufo == 1)` + `FRAG` (`isp_zload_store_base = 0x8002000000ULL`, `zls_stride = 0x4000`, `isp_stencil_load_store_base = 0x8003000000ULL`, `sls_stride = 0x2000`) + `UPDATE(frag_ufo = 1)` into `frag_context`.
- **Action 1**: Call `fw_bg_dispatch()`.
  - **Check GEOM RTA setup**: `0xCF800CB0 == 0x8001900000ULL`, `0xCF800C48 == 0x10`, `0xCF800CE0 == 0`, `0xCF800CB8 == 1`, `0xCF800D20 == 0`.
- **Action 2**: Simulate hardware writing `0xCF800D20 = 3` (3 active layers). Trigger `TA_FINISHED` (`0x20`).
  - **Check GEOM completion**: `hwrt->rta_ctl.active_render_targets == 3`, `0xCF800CB8` flushed (`2`), `geom_ufo == 1`.
  - **Check FRAG layer 0 auto-launch**: `0xCFA00F20 == 0x8001881000ULL`, `0xCFA00F50 == 0x8002000000ULL`, `0xCFA00F60 == 0x8003000000ULL`, `0xCFA003D8 == 0`, `0xCFA00388 == 0` (no PM free yet), `0xCFA00F00 == 1`.
- **Action 3**: Trigger `PIXELBE_END_RENDER` (`0x08`) for layer 0.
  - **Check layer 1 re-kick**: `frag_ufo == 0` (not done yet), `hwrt->rta_ctl.render_target_index == 1`, `0xCFA00F20 == 0x8001882000ULL`, `0xCFA00F50 == 0x8002004000ULL`, `0xCFA00F60 == 0x8003002000ULL`, `0xCFA003D8 == 1`, `0xCFA00388 == 0`, `0xCFA00F00 == 1`.
- **Action 4**: Trigger `PIXELBE_END_RENDER` (`0x08`) for layer 1.
  - **Check layer 2 (final) re-kick**: `frag_ufo == 0`, `hwrt->rta_ctl.render_target_index == 2`, `0xCFA00F20 == 0x8001883000ULL`, `0xCFA00F50 == 0x8002008000ULL`, `0xCFA00F60 == 0x8003004000ULL`, `0xCFA003D8 == 2`, `0xCFA00388 == 1` (PM free enabled on final layer), `0xCFA00F00 == 1`.
- **Action 5**: Trigger `PIXELBE_END_RENDER | PM_3D_MEM_FREE` (`0x108`) for layer 2.
  - **Check completion**: `frag_ufo == 1`, `hwrt->rta_ctl.render_target_index == 0`, `hwrt->state == ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED (5)`, `dm_active_mask == 0`.
