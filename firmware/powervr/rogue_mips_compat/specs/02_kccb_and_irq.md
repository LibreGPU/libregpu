# Milestone M2: KCCB Ring Processing, Power Handshake, and IRQ Dispatch

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/01_boot_and_init.md`
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183`
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Shared KCCB and Power Struct Layouts

All structs are little-endian and verified against mainline `pvr_rogue_fwif.h` and `pvr_rogue_fwif_check.h`.
All firmware addresses (`*_fw_addr`) are 32-bit virtual addresses in `0xC0000000..0xC0FFFFFF`.

### 1.1 `struct rogue_fwif_ccb_ctl` (144 Bytes)

Located at `osinit->kernel_ccbctl_fw_addr`. Mapped uncached by host.

| Offset | Type | Field | Owner |
|---:|---|---|---|
| `0` | `u32` | `write_offset` | Host writes; FW reads |
| `4` | `u32[31]` | `padding` | Reserved |
| `128` | `u32` | `read_offset` | FW writes; host reads |
| `132` | `u32` | `wrap_mask` | Host initializes to `(1 << kccb_size_log2) - 1` (`127` for 128 slots) |
| `136` | `u32` | `cmd_size` | Host initializes to `88` (`sizeof(struct rogue_fwif_kccb_cmd)`) |
| `140` | `u32` | `padding2` | Reserved |

### 1.2 `struct rogue_fwif_kccb_cmd` (88 Bytes)

Ring array located at `osinit->kernel_ccb_fw_addr`.
Command magic prefix: `ROGUE_CMD_MAGIC_DWORD_SHIFTED = 0x2ABC0000U`.

| Offset | Type | Field | Notes |
|---:|---|---|---|
| `0` | `u32` | `cmd_type` | `enum rogue_fwif_kccb_cmd_type` (`0x2ABC0000 \| id`) |
| `4` | `u32` | `kccb_flags` | Compatibility and command flags |
| `8` | `union` | `cmd_data` | 80-byte aligned(8) command payload |

Payload union variants (offsets relative to `cmd_data`, i.e., `+8` from command start):

1. **`pow_data`** (`struct rogue_fwif_power_request`, 8 bytes):
   - `+0`: `u32 pow_type` (`1 = ROGUE_FWIF_POW_OFF_REQ`, `2 = ROGUE_FWIF_POW_FORCED_IDLE_REQ`, `3 = ROGUE_FWIF_POW_NUM_UNITS_CHANGE`, `4 = ROGUE_FWIF_POW_APM_LATENCY_CHANGE`)
   - `+4`: `union power_req_data`: `u32 num_of_dusts`, `u32 forced` (4-byte `bool`), or `u32 pow_request_type` (`1 = FORCE_IDLE`, `2 = CANCEL_FORCED_IDLE`, `3 = HOST_TIMEOUT`)
2. **`mmu_cache_data`** (`struct rogue_fwif_mmucachedata`, 12 bytes):
   - `+0`: `u32 cache_flags` (`ROGUE_FWIF_MMUCACHEDATA_FLAGS_INTERRUPT = 0x04000000U`)
   - `+4`: `u32 mmu_cache_sync_fw_addr`
   - `+8`: `u32 mmu_cache_sync_update_value`
3. **`cleanup_data`** (`struct rogue_fwif_cleanup_request`, 8 bytes):
   - `+0`: `u32 cleanup_type` (`0 = FWCOMMONCONTEXT`, `1 = HWRTDATA`, `2 = FREELIST`, `3 = ZSBUFFER`)
   - `+4`: `u32 resource_fw_addr` (`context_fw_addr`, `hwrt_data_fw_addr`, `freelist_fw_addr`, or `zs_buffer_fw_addr`)
4. **`cmd_kick_data`** (`struct rogue_fwif_kccb_cmd_kick_data`, 32 bytes):
   - `+0`: `u32 context_fw_addr`
   - `+4`: `u32 client_woff_update`
   - `+8`: `u32 client_wrap_mask_update`
   - `+12`: `u32 num_cleanup_ctl`
   - `+16`: `u32 cleanup_ctl_fw_addr[3]`
   - `+28`: `u32 work_est_cmd_header_offset`
5. **`combined_geom_frag_cmd_kick_data`** (64 bytes):
   - `+0`: `struct rogue_fwif_kccb_cmd_kick_data geom_cmd_kick_data` (32 bytes)
   - `+32`: `struct rogue_fwif_kccb_cmd_kick_data frag_cmd_kick_data` (32 bytes)

### 1.3 Return Slots, `kccb_cmds_executed`, and `power_sync`

- **Return slot array**: `u32 *rtn_slots = (u32 *)osinit->kernel_ccb_rtn_slots_fw_addr`.
  Host clears `rtn_slots[slot] = 0` (`ROGUE_FWIF_KCCB_RTN_SLOT_NO_RESPONSE`) before advancing `write_offset`.
  Firmware writes a bitmask to `rtn_slots[slot]`:
  - `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED` (`BIT(0) = 0x1`)
  - `ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY` (`BIT(1) = 0x2`)
  - `ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE` (`BIT(2) = 0x4`)
- **Watchdog progress counter**: `osdata->kccb_cmds_executed` (`u32` at `osinit->fw_os_data_fw_addr + 568`).
  Mainline `pvr_watchdog_worker()` polls this counter every 500 ms.
- **Power sync word**: `u32 *power_sync = (u32 *)osdata->power_sync_fw_addr` (pointer at `osinit->fw_os_data_fw_addr + 572`).
  Host clears `*power_sync = 0` before sending `ROGUE_FWIF_KCCB_CMD_POW` and polls `*power_sync != 0` with a 1-second timeout.

---

## 2. KCCB Ring Consumption Protocol (`fw_bg_dispatch()`)

The host submits commands by writing `kccb[slot]`, updating `kccb_ctrl->write_offset = (slot + 1) & wrap_mask`, and writing `PVR_FWIF_DM_GP` (`0`) to `ROGUE_CR_MTS_SCHEDULE` (`0x0B00`).
MTS triggers HW1 (`0x9FC02500`), which invokes `fw_bg_dispatch()`.

Execute this loop in `fw_bg_dispatch()`:

1. Read `rd = kccb_ctrl->read_offset`, `wr = kccb_ctrl->write_offset`, and `mask = kccb_ctrl->wrap_mask`.
2. While `rd != wr`:
   a. Fetch `cmd = &kccb[rd]`.
   b. Dispatch `cmd` to its command handler (Section 3) and obtain `rtn_flags`. Ensure `rtn_flags` has `ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED` set.
   c. Write `rtn_slots[rd] = rtn_flags`.
   d. Compute `rd = (rd + 1U) & mask` and write `kccb_ctrl->read_offset = rd`.
   e. Increment `osdata->kccb_cmds_executed` by `1`.
   f. Execute `fw_soc_barrier()`.
   g. Call `fw_signal_host_irq()` (`ROGUE_CR_MIPS_WRAPPER_IRQ_STATUS` `0x08A8 = 1`).
   h. Re-read `wr = kccb_ctrl->write_offset`.
3. Return to the HW1 trampoline, which acknowledges MTS BGCTX (`0xCF800B08 = 0`, read back) and executes `eret`.

Ordering constraint: `rtn_slots[rd]`, `kccb_ctrl->read_offset`, `osdata->kccb_cmds_executed`, and any `*power_sync` update must all be written before `fw_soc_barrier()` and `fw_signal_host_irq()`.

---

## 3. KCCB Command Handlers

| Command Enum | Numeric Value | Handler Behavior |
|---|---:|---|
| `ROGUE_FWIF_KCCB_CMD_KICK` | `0x2ABC0065` (101) | Call `fw_dm_kick(&cmd->cmd_data.cmd_kick_data)`. Return `CMD_EXECUTED`. |
| `ROGUE_FWIF_KCCB_CMD_MMUCACHE` | `0x2ABC0066` (102) | Call `fw_mmu_cache_op(&cmd->cmd_data.mmu_cache_data)`. Return `CMD_EXECUTED` (or `\| POLL_FAILURE` on error). |
| `ROGUE_FWIF_KCCB_CMD_CLEANUP` | `0x2ABC006A` (106) | Call `fw_cleanup_resource(type, addr)`. Return `CMD_EXECUTED` (or `\| CLEANUP_BUSY` if busy). |
| `ROGUE_FWIF_KCCB_CMD_POW` | `0x2ABC006B` (107) | Run power state machine (Section 3.1). Return `CMD_EXECUTED`. |
| `ROGUE_FWIF_KCCB_CMD_HEALTH_CHECK` | `0x2ABC0073` (115) | No payload action. Return `CMD_EXECUTED`. |
| `ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK` | `0x2ABC0075` (117) | Call `fw_dm_kick(&geom_cmd_kick_data)`, then `fw_dm_kick(&frag_cmd_kick_data)`. Return `CMD_EXECUTED`. |
| `ROGUE_FWIF_KCCB_CMD_LOGTYPE_UPDATE` | `0x2ABC00CE` (206) | Read `tracebuf_ctl->log_type` (offset `0` of `sysinit->trace_buf_ctl_fw_addr`) into firmware trace state. Return `CMD_EXECUTED`. |
| Any other `cmd_type` | — | Safe fallback: do not hang. Return `CMD_EXECUTED`. |

### 3.1 Power Management State Machine (`ROGUE_FWIF_KCCB_CMD_POW`)

`sysdata->pow_state` uses `enum rogue_fwif_pow_state`:
`0 = ROGUE_FWIF_POW_OFF`, `1 = ROGUE_FWIF_POW_ON`, `2 = ROGUE_FWIF_POW_FORCED_IDLE`, `3 = ROGUE_FWIF_POW_IDLE`.

1. **`ROGUE_FWIF_POW_FORCED_IDLE_REQ` (`2`)**:
   - If `pow_request_type == ROGUE_FWIF_POWER_FORCE_IDLE` (`1`):
     - Set `sysdata->pow_state = ROGUE_FWIF_POW_FORCED_IDLE` (`2`).
   - Else if `pow_request_type == ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE` (`2`):
     - If `sysdata->pow_state == ROGUE_FWIF_POW_FORCED_IDLE`, set `sysdata->pow_state = ROGUE_FWIF_POW_IDLE` (`3`).
   - Else (`ROGUE_FWIF_POWER_HOST_TIMEOUT` `3`):
     - Set `sysdata->pow_state = ROGUE_FWIF_POW_IDLE` (`3`).
   - Write `1` to `*power_sync` (if `osdata->power_sync_fw_addr != 0`).

2. **`ROGUE_FWIF_POW_OFF_REQ` (`1`)**:
   - Set `sysdata->pow_state = ROGUE_FWIF_POW_OFF` (`0`).
   - Write `1` to `*power_sync` (if `osdata->power_sync_fw_addr != 0`).
   - Complete the KCCB slot (`rtn_slots`, `read_offset`, `kccb_cmds_executed`, `fw_soc_barrier()`, `fw_signal_host_irq()`), acknowledge MTS BGCTX (`0x0B08 = 0`), and return cleanly to the `wait` idle loop with zero further bus traffic.
   - Mainline `pvr_fw_stop()` then clears `ROGUE_CR_MTS_INTCTX_THREAD0_DM_ASSOC` (`0x0B40`) and `ROGUE_CR_MTS_BGCTX_THREAD0_DM_ASSOC` (`0x0B30`), polls MMU/BIF/SLC idle status, polls `ROGUE_CR_MARS_IDLE` (`0x08F8`) for `CPU_EN | MH_SYSARB0_EN` (`LAYOUT_MARS = 1`), and asserts `ROGUE_CR_SOFT_RESET`.

3. **`ROGUE_FWIF_POW_NUM_UNITS_CHANGE` (`3`)** and **`ROGUE_FWIF_POW_APM_LATENCY_CHANGE` (`4`)**:
   - Record updated `num_of_dusts` (for `NUM_UNITS_CHANGE`) and write `1` to `*power_sync`.

### 3.2 Extension Hooks for M3, M5, and M6

- `int fw_mmu_cache_op(const struct rogue_fwif_mmucachedata *data)`:
  - Default M2 behavior: if `data->mmu_cache_sync_fw_addr != 0`, write `*(u32 *)data->mmu_cache_sync_fw_addr = data->mmu_cache_sync_update_value`. Return `0`.
  - M3 replaces this hook with hardware MMU/SLC cache invalidation.
- `int fw_cleanup_resource(u32 cleanup_type, u32 resource_fw_addr)`:
  - Returns `0` when cleanup succeeds, or `-1` when the resource is still busy.
  - Default M2 behavior: return `0`.
- `void fw_dm_kick(const struct rogue_fwif_kccb_cmd_kick_data *kick)`:
  - Default M2 behavior: no-op.
  - M5/M6 replace this hook with CCCB consumption and DM scheduling.

---

## 4. Interrupt Context Dispatcher (`fw_irq_dispatch()`, HW2 INTCTX)

MTS routes enabled GPU events to HW2 (`0x9FC02600`), which invokes `fw_irq_dispatch()`.

Execute this sequence in `fw_irq_dispatch()`:

1. Read `status = cr_read32(ROGUE_CR_EVENT_STATUS)` (`0xCF800130`).
2. If `status == 0`, return immediately.
3. Initialize `handled = 0` and `need_bg_kick = false`:
   - **MMU Page Fault** (`BIT(9) = 0x0200`, `ROGUE_CR_EVENT_STATUS_MMU_PAGE_FAULT_EN`):
     - Call `fw_irq_mmu_fault_hook(status)`.
     - `handled |= 0x00000200U`.
   - **Geometry DM** (`BIT(5) | BIT(6) | BIT(7) = 0x00E0`: `TA_FINISHED`, `TA_TERMINATE`, `PM_OUT_OF_MEMORY`):
     - If `fw_irq_dm_hook(PVR_FWIF_DM_GEOM, status & 0x00E0U)` returns non-zero, set `need_bg_kick = true`.
     - `handled |= status & 0x00E0U`.
   - **Fragment DM** (`BIT(3) | BIT(4) | BIT(8) | BIT(14) = 0x4118`: `PIXELBE_END_RENDER`, `ISP_END_MACROTILE`, `PM_3D_MEM_FREE`, `ZLS_FINISHED`):
     - If `fw_irq_dm_hook(PVR_FWIF_DM_FRAG, status & 0x4118U)` returns non-zero, set `need_bg_kick = true`.
     - `handled |= status & 0x4118U`.
   - **Compute DM** (`BIT(2) = 0x0004`: `COMPUTE_FINISHED`):
     - If `fw_irq_dm_hook(PVR_FWIF_DM_CDM, status & 0x0004U)` returns non-zero, set `need_bg_kick = true`.
     - `handled |= 0x00000004U`.
   - **Other enabled events** (`0x00089000U`: `GPIO_REQ` `BIT(12)`, `USC_TRIGGER` `BIT(15)`, `SLAVE_REQ` `BIT(19)`):
     - Include `status & 0x00089000U` in `handled` so unhandled secondary events do not storm.
4. If `handled != 0`, write `handled` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`) and perform a 32-bit fence read of `ROGUE_CR_EVENT_STATUS` (`0xCF800130`).
5. If `need_bg_kick` is true, write `0` (`PVR_FWIF_DM_GP`) to `ROGUE_CR_MTS_SCHEDULE` (`0xCF800B00`).
6. Return to the HW2 trampoline, which acknowledges MTS INTCTX (`0xCF800B08 = 2`, read back) and executes `eret`.
