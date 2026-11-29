# LibreGPU Desktop Composition Specification

## 1. Goal
Support low-latency Wayland desktop composition on LibreGPU v1.0.
Preempt background 3D and compute jobs with compositor frames.
Validate 2D composition features and return `LGPU_ERR_UNSUP` for software fallback.

## 2. Priority Queues (`LGPU_CMD_PRIO_*`)
Bits `[1:0]` of `struct lgpu_cmd.flags` encode four command priority levels:

| Level | Value | Typical Workload |
| :--- | :--- | :--- |
| `LGPU_CMD_PRIO_LOW` | `0` | Background compute and batch transfers |
| `LGPU_CMD_PRIO_NORMAL` | `1` | Standard 3D and application rendering |
| `LGPU_CMD_PRIO_HIGH` | `2` | Interactive UI and damage blits |
| `LGPU_CMD_PRIO_REALTIME` | `3` | Wayland compositor vblank-critical frames |

Scheduler rules in `lgpu_fw_poll_commands()`:
1. Snapshot all pending commands in `cmd_ring` between `cmd_head` and `cmd_tail`.
2. Execute commands in strict priority order: `REALTIME` (3), `HIGH` (2), `NORMAL` (1), then `LOW` (0).
3. Preserve strict FIFO order within each priority level.
4. Advance `cmd_head` after the batch completes.

Firmware advertises `LGPU_FEAT_PRIORITY_QUEUES` when this scheduler is active.

## 3. 2D Composition Descriptor (`struct lgpu_2d_comp_desc`)
`struct lgpu_2d_comp_desc` is a 64-byte vendor-neutral descriptor for `LGPU_OP_SUBMIT_2D`:
- `src_iova`, `src_uv_iova`, `dst_iova`: Source plane 0, source UV plane, and destination IOVAs.
- `flags`: Bitmask of `LGPU_2D_FLAG_*` operations.
- `src_stride`, `dst_stride`: Row pitches in bytes.
- `src_w`, `src_h`, `dst_x`, `dst_y`, `dst_w`, `dst_h`: Source and destination rectangles.
- `clip_x`, `clip_y`, `clip_w`, `clip_h`: Damage-clip scissor rectangle.
- `global_alpha`: Constant alpha factor (`0..255`).
- `subpixel_order`: LCD panel layout (`enum lgpu_subpixel_order`: `NONE=0`, `RGB=1`, `BGR=2`, `VRGB=3`, `VBGR=4`).

For `LGPU_OP_SUBMIT_2D`, the host places `desc.flags` in `cmd->arg2`.
Firmware calls `lgpu_fw_validate_2d_flags(cb->caps_features, flags_2d)` before hardware dispatch.
Firmware validates `subpixel_order` with `lgpu_fw_validate_subpixel_order(order)` (`LGPU_OK` for `0..4`, else `LGPU_ERR_INVAL`).

| `LGPU_2D_FLAG_*` | Required `LGPU_FEAT_*` |
| :--- | :--- |
| `LGPU_2D_FLAG_ALPHA_OVER` | `LGPU_FEAT_ALPHA_BLEND_2D` |
| `LGPU_2D_FLAG_SCALE_LINEAR` | `LGPU_FEAT_HW_SCALE_2D` |
| `LGPU_2D_FLAG_ROT_90` / `ROT_180` / `ROT_270` | `LGPU_FEAT_HW_ROTATE_2D` |
| `LGPU_2D_FLAG_SRGB_SRC` / `SRGB_DST` | `LGPU_FEAT_SRGB` |
| `LGPU_2D_FLAG_YUV_NV12` | `LGPU_FEAT_YUV_NV12` |
| `LGPU_2D_FLAG_YUV_YUYV` | `LGPU_FEAT_YUV_YUYV` |
| `LGPU_2D_FLAG_YUV_P010` | `LGPU_FEAT_YUV_P010` |
| `LGPU_2D_FLAG_DAMAGE_CLIP` | `LGPU_FEAT_DAMAGE_CLIP_2D` |
| `LGPU_2D_FLAG_TILED_SRC` / `TILED_DST` | `LGPU_FEAT_MOD_TILED` |
| `LGPU_2D_FLAG_SUBPIXEL_MASK` | `LGPU_FEAT_DUAL_SRC_BLEND` |
| `LGPU_2D_FLAG_SOLID_FILL` | `LGPU_FEAT_SOLID_FILL_2D` |

## 4. Software-Fallback Rules (`LGPU_ERR_UNSUP`)
1. Check `cb->caps_features` at startup to select hardware or fallback paths.
2. Firmware rejects any unadvertised or unknown `LGPU_2D_FLAG_*` bit with `LGPU_ERR_UNSUP`.
3. On rejection, firmware does not kick hardware and does not advance `fence_values[fence_id]`.
4. Firmware emits `LGPU_EVT_FENCE_SIGNAL` with `status = LGPU_ERR_UNSUP` and continues processing remaining commands.
5. Userspace or kernel driver falls back to 3D shader composition or CPU blitting on `LGPU_ERR_UNSUP`.
