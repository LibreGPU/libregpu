# Milestone M2 Unit Test Specification: KCCB Ring, Power Handshake, and IRQ Dispatch

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/02_kccb_and_irq.md`
**Test Scope**: Host-side C unit tests using the simulated MMIO and shared-memory harness from M1.

---

## 1. Test Fixture Setup

Initialize a simulated KCCB environment matching mainline Linux 7.3:
- `kccb_ctrl` (`struct rogue_fwif_ccb_ctl`): `write_offset = 0`, `read_offset = 0`, `wrap_mask = 127`, `cmd_size = 88`.
- `kccb[128]` (`struct rogue_fwif_kccb_cmd`), `rtn_slots[128]` (`u32`, zeroed).
- `osinit`, `osdata` (`kccb_cmds_executed = 0`, `power_sync_fw_addr` pointing to `power_sync`), `sysinit`, `sysdata` (`pow_state = ROGUE_FWIF_POW_IDLE`), `tracebuf_ctl`.
- Mockable hooks for `fw_mmu_cache_op()`, `fw_cleanup_resource()`, `fw_dm_kick()`, `fw_irq_mmu_fault_hook()`, and `fw_irq_dm_hook()`.

---

## 2. Test Cases

### T01: KCCB Ring Consumption Across Wrap-Around Boundary
- **Setup**: Set `kccb_ctrl->read_offset = 126`, `kccb_ctrl->write_offset = 126`. Enqueue 4 `HEALTH_CHECK` commands at slots `126`, `127`, `0`, `1`, advancing `write_offset` to `2` (`(126 + 4) & 127`). Clear `rtn_slots[126, 127, 0, 1] = 0`.
- **Action**: Call `fw_bg_dispatch()`.
- **Check**: `kccb_ctrl->read_offset == 2`.
- **Check**: `rtn_slots[126]`, `rtn_slots[127]`, `rtn_slots[0]`, and `rtn_slots[1]` all equal `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED` (`0x1`).
- **Check**: `osdata->kccb_cmds_executed == 4`.
- **Check**: `ROGUE_CR_MIPS_WRAPPER_IRQ_STATUS` (`0x08A8`) received `1` after each command, preceded by the barrier read of `0x0020`.

### T02: `HEALTH_CHECK` Watchdog Ping
- **Setup**: Enqueue 1 `ROGUE_FWIF_KCCB_CMD_HEALTH_CHECK` (`0x2ABC0073`) at slot `0`.
- **Action**: Call `fw_bg_dispatch()`.
- **Check**: `rtn_slots[0] == 0x1`, `read_offset == 1`, `osdata->kccb_cmds_executed == 1`.
- **Check**: Ordering log confirms `rtn_slots[0]` write -> `read_offset` write -> `kccb_cmds_executed` increment -> barrier read `0x0020` -> `0x08A8 = 1`.

### T03: `POW` State Machine (`IDLE -> FORCED_IDLE -> CANCEL -> IDLE -> FORCED_IDLE -> OFF`)
- **Step 1 (`FORCE_IDLE`)**: Clear `*power_sync = 0`. Enqueue `ROGUE_FWIF_KCCB_CMD_POW` with `pow_type = 2`, `pow_request_type = 1`. Run `fw_bg_dispatch()`.
  - **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE (2)`, `*power_sync == 1`, `rtn_slots[slot] == 0x1`.
- **Step 2 (`CANCEL_FORCED_IDLE`)**: Clear `*power_sync = 0`. Enqueue `POW` with `pow_type = 2`, `pow_request_type = 2`. Run `fw_bg_dispatch()`.
  - **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_IDLE (3)`, `*power_sync == 1`, `rtn_slots[slot] == 0x1`.
- **Step 3 (`FORCE_IDLE` then `POW_OFF`)**:
  - Send `FORCE_IDLE` -> verify `pow_state == 2`, `*power_sync == 1`.
  - Clear `*power_sync = 0`. Send `POW` with `pow_type = 1` (`POW_OFF_REQ`), `forced = 1`. Run `fw_bg_dispatch()`.
  - **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_OFF (0)`, `*power_sync == 1`, `rtn_slots[slot] == 0x1`, `read_offset` advanced, host IRQ signaled.

### T04: `MMUCACHE` Command and Sync Word Update
- **Setup**: Enqueue `ROGUE_FWIF_KCCB_CMD_MMUCACHE` (`0x2ABC0066`) with `cache_flags = 0x04000001`, `mmu_cache_sync_fw_addr` pointing to `sync_word` (`0`), `mmu_cache_sync_update_value = 0x42`.
- **Action**: Call `fw_bg_dispatch()`.
- **Check**: `fw_mmu_cache_op()` called with exact payload; `sync_word == 0x42`; `rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED (0x1)`.
- **Error path**: Configure mock `fw_mmu_cache_op()` to return `-1`. Re-run.
  - **Check**: `rtn_slots[slot] == (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE)` (`0x5`).

### T05: `CLEANUP` Command (Executed and Busy Paths)
- **Case A (Executed)**: Configure mock `fw_cleanup_resource()` to return `0`. Enqueue `CLEANUP` (`0x2ABC006A`) for `FWCOMMONCONTEXT (0)`, `HWRTDATA (1)`, and `FREELIST (2)`. Run `fw_bg_dispatch()`.
  - **Check**: Mock receives exact `(cleanup_type, resource_fw_addr)` pairs; all 3 return slots equal `0x1`.
- **Case B (Busy)**: Configure mock `fw_cleanup_resource()` to return `-1`. Enqueue `CLEANUP`. Run `fw_bg_dispatch()`.
  - **Check**: Return slot equals `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY` (`0x3`).

### T06: `LOGTYPE_UPDATE`, `KICK`, `COMBINED_GEOM_FRAG_KICK`, and Unknown Command
- **`LOGTYPE_UPDATE` (`0x2ABC00CE`)**: Set `tracebuf_ctl->log_type = 0x00000003`. Enqueue `LOGTYPE_UPDATE`. Run `fw_bg_dispatch()`.
  - **Check**: Firmware cached log type equals `0x00000003`; `rtn_slots[slot] == 0x1`.
- **`KICK` (`0x2ABC0065`)**: Enqueue `KICK` with `context_fw_addr = 0xC0100000`, `client_woff_update = 64`. Run `fw_bg_dispatch()`.
  - **Check**: `fw_dm_kick()` invoked once with matching struct; `rtn_slots[slot] == 0x1`.
- **`COMBINED_GEOM_FRAG_KICK` (`0x2ABC0075`)**: Enqueue combined kick with distinct geom and frag contexts. Run `fw_bg_dispatch()`.
  - **Check**: `fw_dm_kick()` invoked twice in order (geom first, frag second); `rtn_slots[slot] == 0x1`.
- **Unknown command (`0x2ABC00FF`)**: Enqueue unknown `cmd_type`. Run `fw_bg_dispatch()`.
  - **Check**: Does not hang; `rtn_slots[slot] == 0x1`, `read_offset` advances, `kccb_cmds_executed` increments.

### T07: `fw_irq_dispatch()` Event Dispatch and Clear
- **Case A (Empty status)**: Set `ROGUE_CR_EVENT_STATUS = 0`. Call `fw_irq_dispatch()`.
  - **Check**: No hooks called; `ROGUE_CR_EVENT_CLEAR` (`0x0138`) not written.
- **Case B (Multi-DM + MMU fault)**: Set `ROGUE_CR_EVENT_STATUS = 0x0000022C` (`COMPUTE_FINISHED | PIXELBE_END_RENDER | TA_FINISHED | MMU_PAGE_FAULT`). Configure DM hooks to return `1` (request BG kick). Call `fw_irq_dispatch()`.
  - **Check**: `fw_irq_mmu_fault_hook()` called with `0x022C`.
  - **Check**: `fw_irq_dm_hook()` called for `GEOM` (`0x0020`), `FRAG` (`0x0008`), and `CDM` (`0x0004`).
  - **Check**: `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`) written with `0x0000022C`, followed by a fence read of `ROGUE_CR_EVENT_STATUS` (`0xCF800130`).
  - **Check**: `ROGUE_CR_MTS_SCHEDULE` (`0xCF800B00`) written with `0` (`PVR_FWIF_DM_GP`).
