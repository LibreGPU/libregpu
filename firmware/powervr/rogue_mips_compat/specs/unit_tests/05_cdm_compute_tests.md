# Milestone M5 Unit Test Specification: Client CCB, Sync Fences, and CDM Compute

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/05_cdm_compute.md`
**Test Scope**: Host-side C unit tests using the simulated MMIO and shared-memory harness.

---

## 1. Test Fixture Setup

Create a simulated compute context:
- `memctx` (`struct rogue_fwif_fwmemcontext`): `pc_dev_paddr = 0x000180000000ULL`, `page_cat_base_reg_set = 0xFFFFFFFFU`.
- `cccb_ctrl` (`struct rogue_fwif_cccb_ctl`): `write_offset = 0`, `read_offset = 0`, `dep_offset = 0`, `wrap_mask = 4095` (4 KB test ring).
- `cccb_buf[4096]` and `compute_ctx` (`struct rogue_fwif_fwcomputecontext`, 232 bytes) with `cdm_context.dm = PVR_FWIF_DM_CDM (4)` and populated `static_compute_context_state.ctxswitch_regs` (`cdmreg_cdm_context_pds0 = 0x112233445566ULL`, `cdmreg_cdm_context_pds1 = 0xAAAA1111ULL`, `cdmreg_cdm_terminate_pds = 0x223344556677ULL`, `cdmreg_cdm_terminate_pds1 = 0xBBBB2222ULL`, `cdmreg_cdm_resume_pds0 = 0x334455667788ULL`).
- Simulated 32-bit UFO words `fence_ufo` and `done_ufo`.

---

## 2. Test Cases

### T01: CCCB Padding Wrap and Sync Fence Stall/Proceed
- **Setup**: Place `read_offset = 4048`. Write a `PADDING` command (`0x2ABC00DD`, `cmd_size = 8`, total 48 bytes -> wraps `read_offset` to `0`), followed at offset `0` by a `FENCE_PR` (`0x2ABC00D7`, `cmd_size = 8`, `ufo = { &fence_ufo, 5 }`). Set `fence_ufo = 4` (unmet). Set `write_offset = 48`.
- **Action 1**: Call `fw_cccb_process(&ctx, ctx_fw_addr)`.
  - **Check**: Consumes `PADDING` (`read_offset` wraps to `0`), stalls at `FENCE_PR`, returns `FW_CCCB_STALLED`, leaves `read_offset == 0`, and records `ctx.last_failed_ufo.value == 5`.
- **Action 2**: Set `fence_ufo = 5` (met) and call `fw_cccb_process(&ctx, ctx_fw_addr)`.
  - **Check**: Advances `dep_offset == 48` and `read_offset == 48`.

### T02: Full CDM Compute Kick (BIF + CDM CRs + `0x0478` Start)
- **Setup**: Append a `ROGUE_FWIF_CCB_CMD_TYPE_CDM` (`0x2ABC80CD`, `cmd_size = 96`) with `cdm_ctrl_stream_base = 0x0000001000200000ULL`, `tpu_border_colour_table = 0x0000001000300000ULL`, `cdm_context_state_base_addr = 0x0000001000400000ULL`, `cdm_resume_pds1 = 0x1234`, `tpu_tag_cdm_ctrl = 0x5678`, followed by an `UPDATE` (`0x2ABC00D5`, `ufo = { &done_ufo, 7 }`). Submit via `KCCB_CMD_KICK`.
- **Action**: Call `fw_bg_dispatch()`.
- **Check**: `ROGUE_CR_BIF_CAT_BASE1` (`0xCFA01208`) written with `0x000180000000ULL` and `ROGUE_CR_BIF_CAT_BASE_INDEX` (`0xCFA01240`) sets `CDM` bits `[18:16] == 1`.
- **Check**: `0xCFA00480` == `0x1000200000ULL`, `0xCFA017A8` == `0x1000300000ULL`, `0xCFA00498` == `0x1000400000ULL`, `0xCFA01858` == `0x5678`, `0xCFA004A8` == `0x112233445566ULL`, `0xCFA004B0` == `0xAAAA1111`, `0xCFA004B8` == `0x223344556677ULL`, `0xCFA004C0` == `0xBBBB2222`, `0xCFA004D8` == `0x334455667788ULL`, `0xCFA004E0` == `0x1234`.
- **Check**: `0xCFA00478` written with `1` strictly after all CDM config register writes (`0x0490` is NOT written for a fresh kick).
- **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_ON (1)`, `dm_active_mask` has `BIT(PVR_FWIF_DM_CDM)` set, `done_ufo == 0` (not written before IRQ).

### T03: CDM Completion IRQ (`COMPUTE_FINISHED`)
- **Setup**: Continuing from T02 with CDM active. Set `ROGUE_CR_EVENT_STATUS = 0x00000004` (`COMPUTE_FINISHED`).
- **Action**: Call `fw_irq_dispatch()`.
- **Check**: `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`) written with `0x00000004`.
- **Check**: `done_ufo == 7` (trailing `UPDATE` executed).
- **Check**: `cccb_ctrl.read_offset == cccb_ctrl.write_offset`.
- **Check**: `dm_active_mask == 0`, `sysdata->pow_state == ROGUE_FWIF_POW_IDLE (3)`.
- **Check**: Barrier read `0x0020` and host IRQ `0x08A8 = 1` issued; `ROGUE_CR_MTS_SCHEDULE` (`0x0B00`) kicked with `0`.

### T04: Context Cleanup Busy vs. Executed
- **Case A (CDM active)**: With CDM active from T02, enqueue `ROGUE_FWIF_KCCB_CMD_CLEANUP` (`cleanup_type = FWCOMMONCONTEXT`, `context_fw_addr = ctx_fw_addr`). Run `fw_bg_dispatch()`.
  - **Check**: Return slot equals `CMD_EXECUTED | CLEANUP_BUSY` (`0x3`).
- **Case B (After CDM completion)**: Trigger `COMPUTE_FINISHED` IRQ (T03), then re-enqueue `CLEANUP`. Run `fw_bg_dispatch()`.
  - **Check**: Return slot equals `CMD_EXECUTED` (`0x1`) and `memctx.page_cat_base_reg_set == 0xFFFFFFFFU`.
