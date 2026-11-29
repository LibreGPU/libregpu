# LibreGPU Control-Plane ABI v1.0 Specification

## 1. Goal
Define one vendor-neutral host-to-MCU control protocol for 2D, 3D, Compute, and Vulkan GPUs.
Keep shaders and pipeline state GPU-native (compiled by Mesa) while unifying rings, fences, MMU, power, and fault reporting.

## 2. Shared Control Region (16 KB)
Host allocates one contiguous, coherent 16 KB region (four 4 KB pages) mapped into MCU address space:

| Offset | Size | Contents |
| :--- | :--- | :--- |
| `+0x0000` | 4 KB | `struct lgpu_control_block` |
| `+0x1000` | 4 KB | `struct lgpu_cmd cmd_ring[64]` (Host -> MCU) |
| `+0x2000` | 4 KB | `struct lgpu_evt evt_ring[64]` (MCU -> Host) |
| `+0x3000` | 2 KB | `uint64_t fence_values[256]` (MCU-written timeline counters) |

## 3. Boot Handshake & Feature Discovery
1. Host loads MCU firmware binary and maps the 16 KB shared region.
2. Host zeroes `lgpu_control_block` and releases MCU reset.
3. MCU initializes hardware and populates `magic = 0x5550474C`, `abi_major = 1`, `abi_minor = 0`, `vendor_id`, `device_id`, `caps_engines`, `caps_features`, `limits`, `cmd_size = 64`, `evt_size = 64`.
4. MCU pushes `LGPU_EVT_READY`, executes a memory barrier, sets `fw_state = LGPU_STATE_READY`, and asserts the host IRQ.
5. Host driver reads `caps_engines`, `caps_features`, and `limits` to choose hardware paths, enable software fallbacks (such as CPU/compute 2D blits), or return `-EOPNOTSUPP` / `VK_ERROR_FEATURE_NOT_PRESENT` to callers.
6. If the host submits an unsupported opcode or engine, the MCU does not hang; it replies with `LGPU_ERR_UNSUP`.

## 4. Ring Protocol
- Rings use monotonic 32-bit `head` and `tail` counters indexed with `& 63U`.
- Producer writes the 64-byte slot, executes a write barrier, increments `tail`, and rings the doorbell (Host -> MCU) or host IRQ (MCU -> Host).
- Consumer reads slots while `head != tail`, executes a read barrier, processes packets in order, and updates `head`.

## 5. Commands (`enum lgpu_cmd_op`)
- `LGPU_OP_PING`: Echo `arg0` in `LGPU_EVT_PONG`.
- `LGPU_OP_VM_BIND`: Bind `vm_id` to page-directory physical address `arg0`.
- `LGPU_OP_VM_UNBIND`: Unbind `vm_id` and invalidate its TLB entries.
- `LGPU_OP_TLB_FLUSH`: Invalidate TLB/MMU caches for `vm_id` (or `LGPU_VM_ID_ALL`).
- `LGPU_OP_SUBMIT_COMPUTE`: Execute compute job at `arg0` under `vm_id`, flush caches, write `fence_values[fence_id] = fence_val`, emit `LGPU_EVT_FENCE_SIGNAL`.
- `LGPU_OP_SUBMIT_2D`: Execute 2D/transfer job at `arg0` under `vm_id`, flush caches, signal timeline fence.
- `LGPU_OP_SUBMIT_3D`: Execute 3D/Vulkan render job (`arg0` = geom, `arg1` = frag, `arg2` = render target) under `vm_id`, flush caches, signal timeline fence.
- `LGPU_OP_POWER_CTRL`: Quiesce and flush all caches (`LGPU_PWR_SUSPEND`), resume (`LGPU_PWR_RESUME`), or reset engines (`LGPU_PWR_RESET`); emit `LGPU_EVT_POWER_ACK`.

## 6. Fence & Fault Semantics
- Every job completion flushes GPU L1/L2/SLC caches to coherent DRAM before updating `fence_values[fence_id]` and raising the host IRQ.
- On MMU page fault or engine lockup, MCU aborts the faulted job, emits `LGPU_EVT_FAULT` with `vm_id`, `engine`, `fault_iova`, and `hw_status`, and sets `fw_state = LGPU_STATE_FAULT` until `LGPU_PWR_RESET`.
