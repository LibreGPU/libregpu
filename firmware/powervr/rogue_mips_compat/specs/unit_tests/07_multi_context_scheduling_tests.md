# Milestone M7 Unit Test Specification: Multi-Context Scheduling and Concurrent DMs

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/07_multi_context_scheduling.md`
**Test Scope**: Host-side C unit tests using the simulated MMIO and shared-memory harness.

---

## 1. Test Cases

### T01: Back-to-Back Multi-Context CDM Queueing and Round-Robin Launch
- **Setup**: Create two compute contexts `cdm_ctx_a` and `cdm_ctx_b` with distinct `cdm_ctrl_stream_base` values (`0x100000` and `0x200000`) and UFOs `ufo_a`, `ufo_b`. Enqueue two `KCCB_CMD_KICK` commands back-to-back (`cdm_ctx_a`, then `cdm_ctx_b`).
- **Action 1**: Call `fw_bg_dispatch()`.
  - **Check**: `cdm_ctx_a` launches (`0x0480 == 0x100000`, `0x0478 = 1`); `cdm_ctx_b` is queued (`fw_sched_is_ctx_queued(cdm_ctx_b_addr) == true`) and does not overwrite `0x0480`.
  - **Check (deduplication)**: Re-kick `cdm_ctx_b` while queued -> queue count remains `1`.
- **Action 2**: Trigger `COMPUTE_FINISHED` (`0x00000004`) via `fw_irq_dispatch()`.
  - **Check**: `ufo_a` updated, `cdm_ctx_b` automatically launches (`0x0480 == 0x200000`, `0x0478 = 1`), and `dm_active_mask` keeps `BIT(PVR_FWIF_DM_CDM)` set.
- **Action 3**: Trigger second `COMPUTE_FINISHED` IRQ.
  - **Check**: `ufo_b` updated, `dm_active_mask == 0`, `sysdata->pow_state == ROGUE_FWIF_POW_IDLE (3)`.

### T02: Cross-DM Fence Wakeup (`GEOM` -> `FRAG`)
- **Setup**: Put `FENCE_PR(geom_ufo >= 5)` + `FRAG` + `UPDATE(frag_ufo = 5)` into `frag_ctx`, and `GEOM` + `UPDATE(geom_ufo = 5)` into `geom_ctx`. Kick `frag_ctx` first, then `geom_ctx`.
- **Action 1**: Call `fw_bg_dispatch()`.
  - **Check**: `frag_ctx` stalls on `FENCE_PR` and stays in the `FRAG` ready queue (`0x0F00` not written); `geom_ctx` launches (`0x0400 = 1`).
- **Action 2**: Trigger `TA_FINISHED` (`0x00000020`) via `fw_irq_dispatch()`.
  - **Check**: `geom_ufo == 5`; `fw_sched_on_ufo_update()` wakes `frag_ctx` and launches `FRAG` (`0xCFA00F00 = 1`) automatically.
- **Action 3**: Trigger `PIXELBE_END_RENDER` (`0x00000008`) via `fw_irq_dispatch()`.
  - **Check**: `frag_ufo == 5` and `dm_active_mask == 0`.

### T03: `CLEANUP` Returns `CLEANUP_BUSY` for Queued Context
- **Setup**: Kick `cdm_ctx_a` (active) and `cdm_ctx_b` (queued, not yet active).
- **Action 1**: Enqueue `ROGUE_FWIF_KCCB_CMD_CLEANUP` (`FWCOMMONCONTEXT`) for `cdm_ctx_b`. Run `fw_bg_dispatch()`.
  - **Check**: Return slot equals `CMD_EXECUTED | CLEANUP_BUSY` (`0x3`).
- **Action 2**: Complete `cdm_ctx_a` and `cdm_ctx_b` via two `COMPUTE_FINISHED` IRQs, then re-enqueue `CLEANUP` for `cdm_ctx_b`.
  - **Check**: Return slot equals `CMD_EXECUTED` (`0x1`).

### T04: Concurrent `GEOM` + `FRAG` + `CDM` with Deferred `POW_FORCED_IDLE`
- **Setup**: Kick independent `geom_ctx`, `frag_ctx` (`TQ_3D`), and `cdm_ctx` simultaneously.
- **Action 1**: Call `fw_bg_dispatch()`.
  - **Check**: All three DMs are active simultaneously: `dm_active_mask == (BIT(2) | BIT(3) | BIT(4))`, `sysdata->pow_state == ROGUE_FWIF_POW_ON (1)`.
- **Action 2**: Clear `*power_sync = 0`. Send `POW_FORCED_IDLE_REQ` (`FORCE_IDLE`). Run `fw_bg_dispatch()`.
  - **Check**: `fw_pow_can_schedule() == false`, `*power_sync == 0` (deferred while any DM is active).
- **Action 3**: Complete `GEOM` (`0x20`) -> `*power_sync` still `0`. Complete `FRAG` (`0x08`) -> `*power_sync` still `0`. Complete `CDM` (`0x04`) -> `dm_active_mask == 0`, `sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE (2)`, `*power_sync == 1`, host IRQ signaled.

### T05: HWR Aborts Faulted Context and Resumes Queued Context
- **Setup**: Kick `cdm_ctx_a` (active) and `cdm_ctx_b` (queued).
- **Action**: Call `fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_LOCKUP)`.
- **Check**: `cdm_ctx_a` is aborted (`read_offset` advanced), `SOFT_RESET` pulse runs, `ROGUE_FWIF_HWR_HARDWARE_OK` is restored, and `cdm_ctx_b` resumes and launches (`0x0480 == 0x200000`, `0x0478 = 1`).
