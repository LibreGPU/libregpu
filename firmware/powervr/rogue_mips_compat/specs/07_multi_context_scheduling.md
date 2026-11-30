# Milestone M7: Multi-Context Ready-Queue Scheduling and Concurrent DM Execution

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/06_geom_frag_render.md`
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183`
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Scope and DM Architecture

BVNC `36.56.104.183` has three hardware execution Data Masters:
- `PVR_FWIF_DM_GEOM` (`2`): Geometry / Tiling (TA)
- `PVR_FWIF_DM_FRAG` (`3`): Fragment / 3D and 3D Transfer (`TQ_3D`)
- `PVR_FWIF_DM_CDM` (`4`): Compute (CDM)

All three Data Masters can execute concurrently. Each DM runs at most one active context at a time and queues additional contexts in a bounded static ready queue.

---

## 2. Per-DM Static Ready Queues

Define `FW_SCHED_QUEUE_CAPACITY = 16` per DM. Use static storage only (zero dynamic allocation).

Each DM queue (`struct fw_sched_dm_queue`) stores:
- `struct rogue_fwif_fwcommoncontext *ctx[16]`
- `u32 ctx_fw_addr[16]`
- `u32 head` (`0..15`, next dequeue index)
- `u32 tail` (`0..15`, next enqueue index)
- `u32 count` (`0..16`, current occupancy)

### 2.1 Queue Operations

1. **`void fw_sched_init(void)`**:
   - Zero `head`, `tail`, `count`, and all entries for `GEOM`, `FRAG`, and `CDM`.

2. **`int fw_sched_enqueue(u32 dm, struct rogue_fwif_fwcommoncontext *ctx, u32 ctx_fw_addr)`**:
   - Reject invalid `dm` (not `GEOM`, `FRAG`, or `CDM`) or null `ctx` with `-1`.
   - Scan the `count` occupied slots starting at `head`. If `ctx_fw_addr` is already queued, return `0` without adding a duplicate entry.
   - If `count == FW_SCHED_QUEUE_CAPACITY`, return `-1` (queue full).
   - Store `(ctx, ctx_fw_addr)` at `tail`, set `tail = (tail + 1U) % FW_SCHED_QUEUE_CAPACITY`, increment `count`, and return `0`.

3. **`bool fw_sched_is_ctx_queued(u32 ctx_fw_addr)`**:
   - Scan all three DM queues (`GEOM`, `FRAG`, `CDM`). Return `true` if `ctx_fw_addr` is present in any queue; otherwise return `false`.

---

## 3. Round-Robin Scheduling and Cross-DM Fence Wakeup

### 3.1 KCCB Kick Integration

1. **`ROGUE_FWIF_KCCB_CMD_KICK`**:
   - Update `cccb_ctrl->write_offset = kick->client_woff_update` (and `wrap_mask` if `client_wrap_mask_update != 0`).
   - Call `fw_sched_enqueue(ctx->dm, ctx, kick->context_fw_addr)`.
   - Call `fw_sched_run_dm(ctx->dm)`.

2. **`ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK`**:
   - Update both GEOM and FRAG `cccb_ctrl->write_offset` (and `wrap_mask` if non-zero).
   - Enqueue the GEOM context into `PVR_FWIF_DM_GEOM` and the FRAG context into `PVR_FWIF_DM_FRAG`.
   - Call `fw_sched_run_dm(PVR_FWIF_DM_GEOM)` and `fw_sched_run_dm(PVR_FWIF_DM_FRAG)`.

### 3.2 `void fw_sched_run_dm(u32 dm)`

1. If `!fw_pow_can_schedule()`, return immediately.
2. If `(dm_active_mask & (1U << dm)) != 0`, return immediately (DM is busy).
3. Read `attempts = q->count`. Loop at most `attempts` times while `q->count > 0`:
   a. Pop `(ctx, ctx_fw_addr)` from `q->head`, advance `q->head = (q->head + 1U) % FW_SCHED_QUEUE_CAPACITY`, decrement `q->count`.
   b. Call `rc = fw_cccb_process(ctx, ctx_fw_addr)`:
      - `FW_CCCB_RUNNING`: DM launched a task. Stop the loop (DM is now active).
      - `FW_CCCB_STALLED`: context stalled on an unmet `FENCE`/`FENCE_PR`. Re-enqueue `(ctx, ctx_fw_addr)` at `q->tail` and continue to the next queued context.
      - `FW_CCCB_BUSY`: re-enqueue `(ctx, ctx_fw_addr)` at `q->tail` and stop the loop.
      - `FW_CCCB_IDLE` (`0`): context CCCB is empty (`read_offset == write_offset`). Do not re-enqueue; continue to the next queued context.

### 3.3 DM Completion IRQ and Round-Robin Re-Queue

In `fw_geom_irq_complete()`, `fw_frag_irq_complete()`, and `fw_cdm_irq_complete()`:
1. Advance `cccb_ctrl->read_offset`, deactivate `fwmemcontext`, clear active DM state, and drain trailing `PADDING`/`UPDATE` commands.
2. If `cccb_ctrl->read_offset != cccb_ctrl->write_offset`, call `fw_sched_enqueue(dm, ctx, ctx_fw_addr)` to append the context to the tail of its DM queue for round-robin fairness.
3. Call `fw_pow_dm_done(dm)`.
4. Call `fw_sched_run_dm(dm)` (if `fw_pow_can_schedule()` is true) so the next queued context launches immediately without waiting for an extra host kick.

### 3.4 Cross-DM UFO Wakeup (`void fw_sched_on_ufo_update(void)`)

Whenever any `ROGUE_FWIF_CCB_CMD_TYPE_UPDATE` command writes a UFO value:
- Call `fw_sched_run_dm(PVR_FWIF_DM_GEOM)`, `fw_sched_run_dm(PVR_FWIF_DM_FRAG)`, and `fw_sched_run_dm(PVR_FWIF_DM_CDM)`.
- Any context stalled in a ready queue whose `FENCE`/`FENCE_PR` UFO is now satisfied launches immediately if its DM is idle and `fw_pow_can_schedule()` is true.

---

## 4. `CLEANUP` and `HWR` Integration

### 4.1 `KCCB_CMD_CLEANUP` (`ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT`)

`fw_cleanup_resource(ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT, ctx_fw_addr)` returns `-1` (`CLEANUP_BUSY`) if:
- `ctx_fw_addr` is currently active on `GEOM`, `FRAG`, or `CDM`, OR
- `fw_sched_is_ctx_queued(ctx_fw_addr)` returns `true`.

Otherwise it releases the context's `fwmemcontext` (if idle) and returns `0` (`CMD_EXECUTED`).

### 4.2 `fw_hwr_trigger(u32 dm, u32 reason)`

When HWR triggers on a faulted DM:
1. Abort the faulted DM's active context: advance its `cccb_ctrl->read_offset = next_read_offset`, deactivate its `fwmemcontext`, set `hwrt->state = ROGUE_FWIF_RTDATA_STATE_HWR` (`9`) if an `hwrtdata` was active, and clear the DM's active state.
2. Run the M4 hardware recovery sequence (SLC flush -> BIF inval -> 3-step `SOFT_RESET` -> event clear -> `hwr_state_flags` update).
3. Leave unaffected queued contexts in the ready queues intact. If recovery succeeds (`ROGUE_FWIF_HWR_HARDWARE_OK`), invoke `fw_sched_run_dm()` for `GEOM`, `FRAG`, and `CDM` so queued contexts resume cleanly.

---

## 5. `BGCTX`/`INTCTX` Concurrency and Lost-Wakeup Prevention

Because `INTCTX` (HW2) can preempt `BGCTX` (HW1) at any instruction when a DM completion interrupt fires, ready-queue operations must be atomic with respect to `INTCTX`.

### 5.1 Interrupt-Masked Critical Section (`fw_irq_save()` / `fw_irq_restore()`)

- Define `u32 fw_irq_save(void)` and `void fw_irq_restore(u32 saved_status)` in `mmio.h`:
  - On MIPS32 (`!FW_HOST_TEST`): `fw_irq_save()` disables MIPS interrupts atomically (`di` returning previous `CP0 Status`) with an execution hazard barrier (`ehb`); `fw_irq_restore(saved_status)` restores `CP0 Status` (`mtc0` + `ehb`) so nested calls preserve prior `IE` state.
  - Under `FW_HOST_TEST`: both helpers compile to no-ops (`fw_irq_save()` returns `0`).
- Wrap `fw_sched_enqueue()`, `fw_sched_is_ctx_queued()`, and `fw_sched_run_dm()` in `fw_irq_save()` / `fw_irq_restore()`.
- This guarantees `INTCTX` cannot preempt `BGCTX` between dequeuing a context, checking its UFO fence, and re-enqueueing it on stall, eliminating lost UFO wakeups and ready-queue corruption.

### 5.2 `fw_bg_dispatch()` Queue Drain

- At the end of `fw_bg_dispatch()`, after `fw_kccb_process()` and `fw_render_poll_pending()`, call `fw_sched_on_ufo_update()`.
- This guarantees all pending `GEOM`, `FRAG`, and `CDM` ready queues are re-evaluated on every `BGCTX` kick.

