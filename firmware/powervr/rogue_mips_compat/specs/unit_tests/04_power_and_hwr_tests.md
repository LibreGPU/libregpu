# Milestone M4 Unit Test Specification: Power Management, Idle Detection, and HWR

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/04_power_and_hwr.md`
**Test Scope**: Host-side C unit tests using the simulated MMIO and shared-memory harness.

---

## 1. Test Cases

### T01: `POW_OFF_REQ` Hardware Flush, Idle Poll, and Quiesce Sequence
- **Setup**: Configure `ROGUE_CR_SLC_STATUS0` (`0x3820`) to clear bit `2` (`0x4`) after 2 polls, and `ROGUE_CR_SLC_IDLE` (`0x3898`) to read `0xFF` after 2 polls. Clear `*power_sync = 0`. Enqueue `ROGUE_FWIF_KCCB_CMD_POW` (`pow_type = 1`, `forced = 1`).
- **Action**: Call `fw_bg_dispatch()`.
- **Check**: Ordered MMIO log verifies:
  1. `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`) written with `0x1`.
  2. `ROGUE_CR_SLC_STATUS0` (`0xCF803820`) polled until bit `2` clears.
  3. `ROGUE_CR_SLC_IDLE` (`0xCF803898`) polled until `0xFF` is set.
  4. `ROGUE_CR_MTS_DM0/DM2/DM3/DM4_INTERRUPT_ENABLE` (`0x0B58/0x0B68/0x0B70/0x0B78`) written with `0`.
  5. `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`) written with `0x41FC`.
- **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_OFF (0)`, `*power_sync == 1`, `rtn_slots[slot] == 0x1`, barrier read `0x0020`, and host IRQ `0x08A8 = 1` issued.
- **Check**: `fw_pow_can_schedule() == false`.

### T02: `POW_FORCED_IDLE_REQ` Deferred While DM Active, Completes on DM Idle
- **Setup**: Call `fw_pow_dm_start(PVR_FWIF_DM_CDM)`.
  - **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_ON (1)`, `sysdata->hwr_state_flags & ROGUE_FWIF_HWR_DM_RUNNING_OK` is set.
- **Action 1**: Clear `*power_sync = 0`. Enqueue `POW` (`pow_type = 2`, `pow_request_type = 1` = `FORCE_IDLE`). Call `fw_bg_dispatch()`.
  - **Check**: `rtn_slots[slot] == 0x1` (KCCB slot consumed), `fw_pow_can_schedule() == false`, `sysdata->pow_state == ROGUE_FWIF_POW_ON (1)`, and `*power_sync == 0` (deferred until DM finishes).
- **Action 2**: Call `fw_pow_dm_done(PVR_FWIF_DM_CDM)`.
  - **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE (2)`, `*power_sync == 1`, `ROGUE_FWIF_HWR_DM_RUNNING_OK` cleared, barrier + host IRQ `0x08A8 = 1` issued.
- **Action 3**: Send `CANCEL_FORCED_IDLE` (`pow_request_type = 2`).
  - **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_IDLE (3)`, `fw_pow_can_schedule() == true`, `*power_sync == 1`.

### T03: `fw_hwr_trigger()` Lockup and MMU Fault Recovery Sequence
- **Setup**: Mark `CDM` active (`fw_pow_dm_start(PVR_FWIF_DM_CDM)`). Configure `0x3820` and `0x12A0` to clear after 2 polls.
- **Action**: Call `fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_LOCKUP)`.
- **Check**: Returns `0`.
- **Check**: Ordered MMIO log verifies:
  1. `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`) = `0x1`, poll `0x3820`.
  2. `ROGUE_CR_BIF_CTRL_INVAL` (`0xCFA012A0`) = `0x0F`, poll `0x12A0`.
  3. `ROGUE_CR_SOFT_RESET` (`0xCFA00100`) 3-step pulse (`0xFFEFFFF8F3FFFC1DULL`, `0xFFEFFE0013FFFC1DULL`, `0x0ULL`), each followed by read-back fence of `0xCF800100`.
  4. `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`) = `0x41FC`.
  5. Barrier read `0x0020` and host IRQ `0x08A8 = 1`.
- **Check**: `sysdata->hwr_state_flags` has `ROGUE_FWIF_HWR_HARDWARE_OK | ROGUE_FWIF_HWR_GENERAL_LOCKUP` set, and `RESET_IN_PROGRESS`, `DM_RUNNING_OK`, `DM_STALLING` clear.
- **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_IDLE (3)` and `dm_active_mask == 0`.
- **Fault variant**: Repeat with `FW_HWR_REASON_MMU_FAULT` -> verify `ROGUE_FWIF_HWR_FW_FAULT` set.

### T04: `fw_hwr_trigger()` Poll-Timeout Error Handling Without Infinite Hang
- **Setup**: Force `ROGUE_CR_SLC_STATUS0` (`0x3820`) to remain `0x4` indefinitely.
- **Action**: Call `fw_hwr_trigger(PVR_FWIF_DM_CDM, FW_HWR_REASON_LOCKUP)`.
- **Check**: Returns `-1` in bounded iterations (does not hang).
- **Check**: `ROGUE_CR_SOFT_RESET` 3-step pulse still executes to restore hardware.
- **Check**: `sysdata->hwr_state_flags` has `ROGUE_FWIF_HWR_HARDWARE_OK` cleared and `ROGUE_FWIF_HWR_RESTART_REQUESTED` (`BIT(7)`) set.
- **Check**: Host IRQ `0x08A8 = 1` signaled.
