# Milestone M5: Client CCB Parsing, Sync Fences, and CDM Compute Execution

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/04_power_and_hwr.md`
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183`
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Shared Context, CCCB, UFO, and Compute Struct Layouts

All structs are little-endian and verified against mainline `pvr_rogue_fwif.h`, `pvr_rogue_fwif_client.h`, `pvr_rogue_fwif_check.h`, `pvr_rogue_fwif_shared_check.h`, and `pvr_rogue_fwif_client_check.h`.

### 1.1 `struct rogue_fwif_fwcommoncontext` (152 Bytes)

| Offset | Type | Field | Notes |
|---:|---|---|---|
| `0` | `u32` | `ccbctl_fw_addr` | Points to `struct rogue_fwif_cccb_ctl` |
| `4` | `u32` | `ccb_fw_addr` | Base FW address of Client CCB ring buffer |
| `24` | `u32` | `context_state_addr` | Points to `struct rogue_fwif_compute_ctx_state` |
| `60` | `u32` | `dm` | Data Master (`PVR_FWIF_DM_CDM = 4`) |
| `128` | `struct rogue_fwif_ufo` | `last_failed_ufo` | Recorded on unmet sync fence |
| `136` | `u32` | `fw_mem_context_fw_addr` | Points to `struct rogue_fwif_fwmemcontext` |

### 1.2 `struct rogue_fwif_cccb_ctl` (32 Bytes)

| Offset | Type | Field | Owner |
|---:|---|---|---|
| `0` | `u32` | `write_offset` | Updated by FW on `KCCB_CMD_KICK` (`client_woff_update`) |
| `4` | `u32` | `read_offset` | Advanced by FW as CCCB commands complete |
| `8` | `u32` | `dep_offset` | Dependency offset (advanced past fences) |
| `12` | `u32` | `wrap_mask` | Ring byte mask (`32767` for 32 KB CCCB) |

### 1.3 `struct rogue_fwif_ccb_cmd_header` (40 Bytes) and `struct rogue_fwif_ufo` (8 Bytes)

- `struct rogue_fwif_ccb_cmd_header`: `cmd_type@0` (`u32`), `cmd_size@4` (`u32`, 8-byte aligned payload length), `ext_job_ref@8` (`u32`), `int_job_ref@12` (`u32`), `work_est_kick_data@16` (`24` bytes).
- Total command span in bytes: `40 + cmd_size`.
- `struct rogue_fwif_ufo`: `addr@0` (`u32` FW VA of 32-bit sync word), `value@4` (`u32` target value).

### 1.4 `struct rogue_fwif_cmd_compute` (96 Bytes)

| Offset | Type | Field | Notes |
|---:|---|---|---|
| `0` | `u64` | `common` | `frame_num` (`u32` at `+0`) |
| `8` | `struct rogue_fwif_compute_regs` | `regs` | 72-byte CDM register payload (offsets below relative to `regs`) |
| `80` | `u32` | `flags` | `BIT(2)` prevent overlap, `BIT(5)` single core |
| `84` | `u32` | `num_temp_regions` | Unused on `36.56.104.183` |
| `88` | `u32` | `stream_start_offset` | Unused on `36.56.104.183` |
| `92` | `u32` | `execute_count` | Multicore execution count |

`struct rogue_fwif_compute_regs` (72 bytes, at `cmd_compute + 8`):
- `+0`: `u64 tpu_border_colour_table`
- `+32`: `u64 cdm_ctrl_stream_base`
- `+40`: `u64 cdm_context_state_base_addr`
- `+52`: `u32 cdm_resume_pds1`
- `+56`: `u32 cdm_item`
- `+64`: `u32 tpu_tag_cdm_ctrl`

### 1.5 `struct rogue_fwif_fwcomputecontext` (232 Bytes)

Mainline `pvr_context.c` allocates `struct rogue_fwif_fwcomputecontext` for every compute queue and passes its base FW address as `context_fw_addr` in `KCCB_CMD_KICK`.
`struct rogue_fwif_fwcommoncontext cdm_context` occupies bytes `0..151`, followed immediately at offset `152` by `struct rogue_fwif_static_computecontext_state` (`struct rogue_fwif_cdm_registers_cswitch ctxswitch_regs`, 56 bytes, verified in `pvr_rogue_fwif_shared_check.h`):

| Offset from `ctx` | Type | Field | Target Hardware Register |
|---:|---|---|---|
| `152` (`+0`) | `u64` | `cdmreg_cdm_context_pds0` | `ROGUE_CR_CDM_CONTEXT_PDS0` (`0x04A8`, 64-bit) |
| `160` (`+8`) | `u64` | `cdmreg_cdm_context_pds1` | `ROGUE_CR_CDM_CONTEXT_PDS1` (`0x04B0`, low 32 bits) |
| `168` (`+16`) | `u64` | `cdmreg_cdm_terminate_pds` | `ROGUE_CR_CDM_TERMINATE_PDS` (`0x04B8`, 64-bit) |
| `176` (`+24`) | `u64` | `cdmreg_cdm_terminate_pds1` | `ROGUE_CR_CDM_TERMINATE_PDS1` (`0x04C0`, low 32 bits) |
| `184` (`+32`) | `u64` | `cdmreg_cdm_resume_pds0` | `ROGUE_CR_CDM_CONTEXT_LOAD_PDS0` (`0x04D8`, 64-bit) |
| `192` (`+40`) | `u64` | `cdmreg_cdm_context_pds0_b` | Alternate A/B store PDS0 |
| `200` (`+48`) | `u64` | `cdmreg_cdm_resume_pds0_b` | Alternate A/B resume PDS0 |

---

## 2. Client CCB Ring Consumer (`fw_cccb_process()`)

### 2.1 Supported CCCB Command Types (`pvr_rogue_fwif.h`)

| Macro | Value | Behavior |
|---|---:|---|
| `ROGUE_FWIF_CCB_CMD_TYPE_PADDING` | `0x2ABC00DD` (`221`) | Advance `read_offset = (read_offset + 40 + cmd_size) & wrap_mask`. |
| `ROGUE_FWIF_CCB_CMD_TYPE_FENCE` | `0x2ABC00D4` (`212`) | Check `num = cmd_size / 8` UFOs: require `*(u32 *)ufo.addr == ufo.value`. |
| `ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR` | `0x2ABC00D7` (`215`) | Check `num = cmd_size / 8` UFOs: require `(s32)(*(u32 *)ufo.addr - ufo.value) >= 0`. |
| `ROGUE_FWIF_CCB_CMD_TYPE_UPDATE` | `0x2ABC00D5` (`213`) | For `num = cmd_size / 8` UFOs with `addr != 0`, write `*(u32 *)ufo.addr = ufo.value`; advance `read_offset`; barrier + host IRQ. |
| `ROGUE_FWIF_CCB_CMD_TYPE_CDM` | `0x2ABC80CD` (`205 \| TASK`) | Launch single-context CDM job via `fw_cdm_kick()` and stop loop until IRQ completion. |

### 2.2 Processing Rules

1. On `ROGUE_FWIF_KCCB_CMD_KICK`, update `cccb_ctrl->write_offset = kick->client_woff_update` (and `cccb_ctrl->wrap_mask = kick->client_wrap_mask_update` if non-zero), then call `fw_cccb_process(ctx, kick->context_fw_addr)`.
2. While `cccb_ctrl->read_offset != cccb_ctrl->write_offset`:
   - Fetch `hdr` at `ccb_fw_addr + read_offset`.
   - Compute `next_off = (read_offset + 40U + hdr->cmd_size) & cccb_ctrl->wrap_mask`.
   - **PADDING**: write `cccb_ctrl->read_offset = next_off` and continue.
   - **FENCE / FENCE_PR**: check every UFO in the payload.
     - If any UFO is unmet: store `ctx->last_failed_ufo = ufo`, leave `read_offset` unchanged, and return `FW_CCCB_STALLED` (`1`).
     - If all UFOs pass: write `cccb_ctrl->dep_offset = next_off`, `cccb_ctrl->read_offset = next_off`, and continue.
   - **UPDATE**: write every UFO with `addr != 0`, advance `cccb_ctrl->read_offset = next_off`, execute `fw_soc_barrier()`, call `fw_signal_host_irq()`, and continue.
   - **CDM**: if `!fw_pow_can_schedule()` or a CDM job is already active, return `FW_CCCB_BUSY` (`2`). Otherwise call `fw_cdm_kick(ctx, ctx_fw_addr, cmd_compute, next_off)` and return `FW_CCCB_RUNNING` (`3`). Leave `read_offset` at the `CDM` command until hardware completion.
   - **Unknown command**: advance `cccb_ctrl->read_offset = next_off` safely and continue.

---

## 3. Single-Context CDM Compute Kick (`fw_cdm_kick()`)

Execute these steps in order when launching `struct rogue_fwif_cmd_compute`:

1. **Activate BIF memory context**:
   - Resolve `memctx = (struct rogue_fwif_fwmemcontext *)ctx->fw_mem_context_fw_addr`.
   - Call `fw_bif_activate_memctx(memctx, ctx->fw_mem_context_fw_addr, PVR_FWIF_DM_CDM)`.
   - If activation fails (`< 0`), return `-1`.
2. **Mark CDM active**:
   - Record `active_cdm.ctx = ctx`, `active_cdm.ctx_fw_addr = ctx_fw_addr`, `active_cdm.memctx = memctx`, `active_cdm.memctx_fw_addr = ctx->fw_mem_context_fw_addr`, `active_cdm.next_read_offset = next_off`, and `active_cdm.active = true`.
   - Call `fw_pow_dm_start(PVR_FWIF_DM_CDM)`.
3. **Program CDM hardware registers (broadcast bank `0xCFA00000`)**:
   Cast `ctx` to `const struct rogue_fwif_fwcomputecontext *fw_compute_ctx` and read `cswitch = &fw_compute_ctx->static_compute_context_state.ctxswitch_regs` (offset `152`).

| Register Offset | Width | Source / Value | Purpose |
|---:|---|---|---|
| `0x0480` | 64-bit | `cmd->regs.cdm_ctrl_stream_base` | CDM control stream base GPU VA |
| `0x17A8` | 64-bit | `cmd->regs.tpu_border_colour_table` | TPU border colour table GPU VA |
| `0x0498` | 64-bit | `cmd->regs.cdm_context_state_base_addr` | CDM context state base GPU VA |
| `0x1858` | 32-bit | `cmd->regs.tpu_tag_cdm_ctrl` | TPU tag CDM control |
| `0x04A8` | 64-bit | `cswitch->cdmreg_cdm_context_pds0` | `ROGUE_CR_CDM_CONTEXT_PDS0` |
| `0x04B0` | 32-bit | `(u32)cswitch->cdmreg_cdm_context_pds1` | `ROGUE_CR_CDM_CONTEXT_PDS1` |
| `0x04B8` | 64-bit | `cswitch->cdmreg_cdm_terminate_pds` | `ROGUE_CR_CDM_TERMINATE_PDS` |
| `0x04C0` | 32-bit | `(u32)cswitch->cdmreg_cdm_terminate_pds1` | `ROGUE_CR_CDM_TERMINATE_PDS1` |
| `0x04D8` | 64-bit | `cswitch->cdmreg_cdm_resume_pds0` | `ROGUE_CR_CDM_CONTEXT_LOAD_PDS0` |
| `0x04E0` | 32-bit | `cmd->regs.cdm_resume_pds1` | `ROGUE_CR_CDM_CONTEXT_LOAD_PDS1` |

4. **Start CDM execution**:
   - Write `1` (32-bit) to CDM start register `0x0478` (`0xCFA00478`) to launch a fresh compute kick on BVNC `36.56.104.183`.
   - Do not write `0x0490` for a fresh kick (`0x0490` is the CDM resume pulse for context-stored jobs and causes CDM to read context state from `0x0498`).

---

## 4. CDM Completion IRQ and Context Cleanup

### 4.1 `fw_cdm_irq_complete()` (Called from `fw_irq_dm_hook(PVR_FWIF_DM_CDM, status)`)

Triggered when `ROGUE_CR_EVENT_STATUS` bit `2` (`0x0004`, `ROGUE_CR_EVENT_STATUS_COMPUTE_FINISHED_EN`) fires.
MTS routes bit `2` to HW2 INTCTX via `ROGUE_CR_MTS_DM4_INTERRUPT_ENABLE` (`0x0B78 = 0x0004`) and `ROGUE_CR_MTS_INTCTX_THREAD0_DM_ASSOC` (`0x0B40 = 0xFFFF`); `0x0128` remains `0`.

1. If `!active_cdm.active`, return `0`.
2. Call `fw_caches_flushinval_dm(PVR_FWIF_DM_CDM)` (defined in `specs/06_geom_frag_render.md` Section 5.4: USC/PDS/MCU + SLC `0xCFA03818 = 0x08`) so compute outputs reach DRAM before updating the host UFO fence.
3. Advance `cccb_ctrl->read_offset = active_cdm.next_read_offset`.
4. Call `fw_bif_deactivate_memctx(active_cdm.memctx, PVR_FWIF_DM_CDM)`.
5. Save `ctx = active_cdm.ctx`, `ctx_fw_addr = active_cdm.ctx_fw_addr`, and set `active_cdm.active = false`.
6. Drain trailing non-task commands (`PADDING` and `UPDATE` UFOs) in `ctx`'s CCCB so the job's timeline `done_fence` UFO updates before host notification.
7. Call `fw_pow_dm_done(PVR_FWIF_DM_CDM)`.
8. Execute `fw_soc_barrier()` and call `fw_signal_host_irq()`.
9. Return `1` to `fw_irq_dispatch()` so BGCTX schedules any remaining CCCB work.

### 4.2 Context Cleanup Integration (`ROGUE_FWIF_KCCB_CMD_CLEANUP`)

When `fw_cleanup_resource(ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT, ctx_fw_addr)` executes:
1. If `active_cdm.active && active_cdm.ctx_fw_addr == ctx_fw_addr`, return `-1` (KCCB returns `CMD_EXECUTED | CLEANUP_BUSY`).
2. Otherwise call `fw_bif_release_memctx()` for the context's `fwmemcontext` (if idle) and return `0` (`CMD_EXECUTED`).
