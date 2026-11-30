# Milestone M4: Power Management, Idle Detection, and Hardware Reset Recovery

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/03_mmu_and_bif.md`
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183` (`LAYOUT_MARS = 1`)
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Active/Idle DM State Tracking

Firmware tracks active Data Masters in a bitmask `u32 dm_active_mask` using `BIT(dm)` for `PVR_FWIF_DM_TDM (1)`, `PVR_FWIF_DM_GEOM (2)`, `PVR_FWIF_DM_FRAG (3)`, and `PVR_FWIF_DM_CDM (4)`.
It also tracks `bool forced_idle_pending` and `bool power_off_active`.

### 1.1 DM Lifecycle Hooks

1. **`bool fw_pow_can_schedule(void)`**:
   - Returns `false` if `forced_idle_pending` is true, `power_off_active` is true, or `sysdata->pow_state` is `ROGUE_FWIF_POW_FORCED_IDLE` (`2`) or `ROGUE_FWIF_POW_OFF` (`0`).
   - Otherwise returns `true`.

2. **`void fw_pow_dm_start(u32 dm)`**:
   - Set `dm_active_mask |= (1U << dm)`.
   - Set `sysdata->pow_state = ROGUE_FWIF_POW_ON` (`1`).
   - Set `sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_DM_RUNNING_OK` (`BIT(4)`).

3. **`void fw_pow_dm_done(u32 dm)`**:
   - Clear `dm_active_mask &= ~(1U << dm)`.
   - If `dm_active_mask != 0`, return.
   - Clear `sysdata->hwr_state_flags &= ~ROGUE_FWIF_HWR_DM_RUNNING_OK`.
   - If `forced_idle_pending` is true:
     - Clear `forced_idle_pending = false`.
     - Set `sysdata->pow_state = ROGUE_FWIF_POW_FORCED_IDLE` (`2`).
     - Write `1` to `*power_sync` (if `osdata->power_sync_fw_addr != 0`).
     - Execute `fw_soc_barrier()` and call `fw_signal_host_irq()`.
   - Else if `sysdata->pow_state == ROGUE_FWIF_POW_ON`:
     - Set `sysdata->pow_state = ROGUE_FWIF_POW_IDLE` (`3`).

---

## 2. Power Request Sequences (`ROGUE_FWIF_KCCB_CMD_POW`)

### 2.1 `ROGUE_FWIF_POW_FORCED_IDLE_REQ` (`2`)

1. **`ROGUE_FWIF_POWER_FORCE_IDLE` (`1`)**:
   - If `dm_active_mask == 0`:
     - Clear `forced_idle_pending = false`.
     - Set `sysdata->pow_state = ROGUE_FWIF_POW_FORCED_IDLE` (`2`).
     - Write `1` to `*power_sync` (if non-zero).
   - Else (`dm_active_mask != 0`):
     - Set `forced_idle_pending = true`.
     - Do not write `*power_sync` yet; `fw_pow_dm_done()` completes the handshake when `dm_active_mask` reaches `0`.
   - Return `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED`.

2. **`ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE` (`2`)**:
   - Clear `forced_idle_pending = false`.
   - If `sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE`:
     - Set `sysdata->pow_state = (dm_active_mask != 0) ? ROGUE_FWIF_POW_ON : ROGUE_FWIF_POW_IDLE`.
   - Write `1` to `*power_sync` (if non-zero).
   - Return `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED`.

3. **`ROGUE_FWIF_POWER_HOST_TIMEOUT` (`3`)**:
   - Clear `forced_idle_pending = false`.
   - Set `sysdata->pow_state = (dm_active_mask != 0) ? ROGUE_FWIF_POW_ON : ROGUE_FWIF_POW_IDLE`.
   - Write `1` to `*power_sync` (if non-zero).
   - Return `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED`.

### 2.2 `ROGUE_FWIF_POW_OFF_REQ` (`1`) Hardware Flush and Quiesce Sequence

Mainline `pvr_fw_stop()` (`pvr_fw_startstop.c`) polls `ROGUE_CR_BIF_STATUS_MMU` (`0x1358`), `ROGUE_CR_BIFPM_STATUS_MMU` (`0x1350`), `ROGUE_CR_BIF_READS_EXT_STATUS` (`0x1320`), `ROGUE_CR_BIFPM_READS_EXT_STATUS` (`0x1338`), `ROGUE_CR_SLC_STATUS1` (`0x3870`), `ROGUE_CR_MARS_IDLE` (`0x08F8`, `CPU_EN | MH_SYSARB0_EN`), and on non-MARS cores `ROGUE_CR_SIDEKICK_IDLE` (`0x03C8`) and `ROGUE_CR_SLC_IDLE` (`0x3898`).

Execute these steps in order on `ROGUE_FWIF_POW_OFF_REQ`:

1. Set `power_off_active = true` and `forced_idle_pending = false`.
2. **Flush and invalidate SLC**:
   - Write `ROGUE_CR_SLC_CTRL_FLUSH_INVAL_ALL_EN` (`0x00000001U`) to `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`).
   - Poll `ROGUE_CR_SLC_STATUS0` (`0xCF803820`) until `(val & 0x00000004U) == 0` (`FLUSH_INVAL_PENDING_EN`), bounded by `FW_CR_POLL_MAX_ITERS`.
3. **Wait for SLC idle**:
   - Poll `ROGUE_CR_SLC_IDLE` (`0xCF803898`) until `(val & 0x000000FFU) == 0x000000FFU` (`ROGUE_CR_SLC_IDLE_MASKFULL`), bounded by `FW_CR_POLL_MAX_ITERS`.
4. **Disable GPU event generation**:
   - Write `0` to `ROGUE_CR_MTS_DM0_INTERRUPT_ENABLE` (`0xCF800B58`), `DM2` (`0xCF800B68`), `DM3` (`0xCF800B70`), and `DM4` (`0xCF800B78`).
   - Write `0x41FC` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
5. **Update shared state**:
   - Set `sysdata->pow_state = ROGUE_FWIF_POW_OFF` (`0`).
   - Write `1` to `*power_sync` (if `osdata->power_sync_fw_addr != 0`).
6. Return `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED` (or `| ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE` if any poll timed out).
7. The KCCB loop completes `rtn_slots`, `read_offset`, `kccb_cmds_executed`, `fw_soc_barrier()`, and `fw_signal_host_irq()`, then returns cleanly to the HW1 trampoline (`0xCF800B08 = 0`) and enters the MIPS `wait` idle loop with zero further bus traffic.

---

## 3. Basic Hardware Recovery (`fw_hwr_trigger()`)

### 3.1 Trigger Reasons and State Flags

| Reason Constant | Value | Meaning |
|---|---:|---|
| `FW_HWR_REASON_LOCKUP` | `1` | DM execution timeout or lockup |
| `FW_HWR_REASON_MMU_FAULT` | `2` | GPU MMU page fault interrupt |

Relevant `sysdata->hwr_state_flags` bits (`pvr_rogue_fwif.h`):
- `ROGUE_FWIF_HWR_HARDWARE_OK` (`BIT(0) = 0x01`)
- `ROGUE_FWIF_HWR_RESET_IN_PROGRESS` (`BIT(1) = 0x02`)
- `ROGUE_FWIF_HWR_GENERAL_LOCKUP` (`BIT(3) = 0x08`)
- `ROGUE_FWIF_HWR_DM_RUNNING_OK` (`BIT(4) = 0x10`)
- `ROGUE_FWIF_HWR_DM_STALLING` (`BIT(5) = 0x20`)
- `ROGUE_FWIF_HWR_FW_FAULT` (`BIT(6) = 0x40`)
- `ROGUE_FWIF_HWR_RESTART_REQUESTED` (`BIT(7) = 0x80`)

### 3.2 Ordered Recovery Sequence (`int fw_hwr_trigger(u32 dm, u32 reason)`)

1. **Mark recovery in progress**:
   - Clear `ROGUE_FWIF_HWR_HARDWARE_OK` in `sysdata->hwr_state_flags`.
   - Set `ROGUE_FWIF_HWR_RESET_IN_PROGRESS`.
   - If `reason == FW_HWR_REASON_MMU_FAULT`, set `ROGUE_FWIF_HWR_FW_FAULT`; else set `ROGUE_FWIF_HWR_GENERAL_LOCKUP | ROGUE_FWIF_HWR_DM_STALLING`.
2. **Flush and invalidate SLC**:
   - Write `ROGUE_CR_SLC_CTRL_FLUSH_INVAL_ALL_EN` (`0x1`) to `ROGUE_CR_SLC_CTRL_FLUSH_INVAL` (`0xCFA03818`).
   - Poll `ROGUE_CR_SLC_STATUS0` (`0xCF803820`) for bit `2` (`0x4`) to clear (bounded poll). Track `poll_err`.
3. **Invalidate BIF MMU caches**:
   - Write `0x0000000FU` (`PT | PD | PC | TLB1`) to `ROGUE_CR_BIF_CTRL_INVAL` (`0xCFA012A0`).
   - Poll `ROGUE_CR_BIF_CTRL_INVAL` (`0xCF8012A0`) for `0x0F` to clear (bounded poll). Track `poll_err`.
4. **Pulse GPU soft-reset (keeping MIPS, MMU, BIF1, SLC, TLA, SYSARB alive)**:
   - Write each 64-bit value to `ROGUE_CR_SOFT_RESET` via broadcast bank (`0xCFA00100` low 32 bits, then `0xCFA00104` high 32 bits), followed by a 32-bit fence read of `0xCF800100` (core 0 bank). Do not write `ROGUE_CR_SOFT_RESET2` (`0x0108`) on BVNC `36.56.104.183`.
   - Step A (assert): `0xFFEFFFF8F3FFFC1DULL` (`lo = 0xF3FFFC1D`, `hi = 0xFFEFFFF8`), fence read `0xCF800100`.
   - Step B (release Rascal/Dust): `0xFFEFFE0013FFFC1DULL` (`lo = 0x13FFFC1D`, `hi = 0xFFEFFE00`), fence read `0xCF800100`.
   - Step C (release all): `0x0000000000000000ULL` (`lo = 0`, `hi = 0`), fence read `0xCF800100`.
5. **Restore global GPU base registers, clear stale events, and reset DM tracking**:
   - Re-program `ROGUE_CR_BIF_FAULT_READ` (`0xCFA013E0`) from `sysinit->fault_phys_addr`, PDS execution base (`0xCFA00610`) from `sysinit->pds_exec_base`, and USC code bases (`0xCFA04008`, `0xCFA04010`, `0xCFA04028`) from `sysinit->usc_exec_base` (each 64-bit, low 32 bits then high 32 bits).
   - Write `0x41FC` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
   - Set `dm_active_mask = 0` and `forced_idle_pending = false`.
6. **Finalize HWR state**:
   - Clear `ROGUE_FWIF_HWR_RESET_IN_PROGRESS`, `ROGUE_FWIF_HWR_DM_RUNNING_OK`, and `ROGUE_FWIF_HWR_DM_STALLING`.
   - If `poll_err == 0`:
     - Set `sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_HARDWARE_OK`.
     - Set `sysdata->pow_state = ROGUE_FWIF_POW_IDLE` (`3`).
   - Else (`poll_err != 0`):
     - Leave `ROGUE_FWIF_HWR_HARDWARE_OK` clear.
     - Set `sysdata->hwr_state_flags |= ROGUE_FWIF_HWR_RESTART_REQUESTED`.
   - Record `(dm, reason)` and increment `hwr_count`.
7. **Notify host**:
   - Execute `fw_soc_barrier()` and call `fw_signal_host_irq()`.
   - Return `poll_err == 0 ? 0 : -1`.
