# Milestone M1 Unit Test Specification: Boot, TLB, Exceptions, and Host Init Handshake

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/01_boot_and_init.md`
**Test Scope**: Host-side C unit tests using a simulated MMIO, CP0/TLB, wrapper remap, and shared-memory harness.

---

## 1. Test Harness Requirements

Provide a deterministic host-side C test harness simulating:
- **GPU CR MMIO bus**: records every 32-bit and 64-bit read/write with `(bank_offset, reg_offset, width, value)` in an ordered log, and supports programmable read responses (for `ROGUE_CR_MULTICORE_SYSTEM`, `0x3970`, `ROGUE_CR_TIMER`, `ROGUE_CR_SOFT_RESET`).
- **32-entry MIPS wrapper remap table**: captures writes to `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0x0878`) and verifies fence reads of `0x087C` before `tlbwi`.
- **16-entry MIPS TLB and CP0 register file**: models `Status`, `Cause`, `EBase`, `IntCtl`, `Wired`, `Random`, `Index`, `PageMask`, `EntryHi`, `EntryLo0`, `EntryLo1`.
- **Shared memory regions**: simulated `rogue_mipsfw_boot_data`, 16 KB MIPS page table (`4096` × `u32`), `rogue_fwif_osinit`, `rogue_fwif_sysinit`, `rogue_fwif_osdata`, `rogue_fwif_sysdata`, and boot scratch page (`0xBFC01000`).

---

## 2. Test Cases

### T01: Wired TLB and Remap Setup (`pt_num_pages = 4`, 36-bit PAs)
- **Setup**: Populate `boot_data` with `pt_num_pages = 4`, `pt_log2_page_size = 12`, `reg_base = 0x000001800000ULL`, `stack_phys_addr = 0x000123456000ULL` (> 4 GB, 36-bit PA), `pt_phys_addr[0..3]` above 4 GB, and valid PTEs at `0xCF0000E0`/`0xCF0000E4` for `0xC0038000`/`0xC0039000`.
- **Check**: `CP0 Wired == 5`.
- **Check**: TLB slot `0` maps `0xCF800000` (4 MB, `PageMask = 0x007FF800`, `EntryLo0 = 0x40000017 | ((0xCF800000 >> 12) << 6)`), remap entry `0` has `BASE_ADDR_IN = 0xCF800000`, `ADDR_OUT = reg_base >> 12`, `REGION_SIZE = 5` (4 MB), `OS_ID = 0`, `MODE_ENABLE = 1`.
- **Check**: TLB slots `1` and `2` map `0xCF000000..0xCF003FFF` to `pt_phys_addr[0..3]` via remap entries `1, 17, 2, 18` with full 36-bit `ADDR_OUT` bits `[63:36]`.
- **Check**: TLB slot `3` maps `0xCF600000` (even) to `stack_phys_addr` via remap entry `3`; odd remap entry `19` has `MODE_ENABLE = 0`.
- **Check**: TLB slot `4` maps `0xC0038000`/`0xC0039000` via remap entries `4` and `20`.
- **Check**: Dynamic slots `5..15` have `EntryLo0 = 0`, `EntryLo1 = 0`, `EntryHi = 0xF0000000 + (i << 13)`, and remap entries `i` and `i + 16` disabled (`MODE_ENABLE = 0`).

### T02: Wired TLB Setup (`pt_num_pages = 2`)
- **Setup**: Set `boot_data.pt_num_pages = 2`.
- **Check**: `CP0 Wired == 4`.
- **Check**: TLB slot `1` maps `pt_phys_addr[0..1]`, slot `2` maps `0xCF600000` (`MIPS_STACK`), slot `3` maps `0xC0038000..0xC0039FFF`, and slots `4..15` are invalidated.

### T03: TLB Refill PTE Decoding and Even/Odd Remap Pairing
- **Setup**: Populate PTEs for `0xC0FF0000` (`pte_even` with 36-bit PA `0x0009ABCD0000ULL`, uncached `D|V|G = 0x17`) and `0xC0FF1000` (`pte_odd = 0`, invalid). Set `CP0 EntryHi = 0xC0FF0000`, `CP0 Random = 7`.
- **Action**: Run the TLB refill logic.
- **Check**: Remap entry `7` programmed with `BASE_ADDR_IN = 0xC0FF0000`, `ADDR_OUT = 0x0009ABCD0ULL`, `REGION_SIZE = 0` (4 KB), `OS_ID = 0`, `MODE_ENABLE = 1`.
- **Check**: Remap entry `23` (`7 + 16`) programmed with `MODE_ENABLE = 0`.
- **Check**: Fence read of `0xCF80087C` occurred strictly after both `0x0878` writes and before `tlbwi`.
- **Check**: TLB slot `7` has `EntryLo0 == ((0xC0FF0000 >> 12) << 6) | 0x17` and `EntryLo1 == ((0xC0FF1000 >> 12) << 6) | 0`.

### T04: GPU Hardware Init Register Write Sequence and Ordering
- **Setup**: `ROGUE_CR_MULTICORE_SYSTEM = 1`, SLC size reg `0x3970 = 16` (16 KB), `sysinit->fault_phys_addr = 0x000100004000ULL`, `sysinit->pds_exec_base = 0x0000DA00000000ULL`, `sysinit->usc_exec_base = 0x0000D800000000ULL`, `sysdata->config_flags = 0`.
- **Action**: Run `fw_init()`.
- **Check**: `ROGUE_CR_XPU_BROADCAST` (`0x0890`) written with `1` before broadcast writes.
- **Check**: `ROGUE_CR_MIPS_WRAPPER_IRQ_ENABLE` (`0x08A0`) written with `1`.
- **Check**: `ROGUE_CR_BIF_FAULT_READ` (`0xCFA013E0`) written with `0x000100004000ULL`.
- **Check**: `0xCFA00610` written with `0x0000DA00000000ULL` (PDS exec base), and `0xCFA04008`, `0xCFA04010`, `0xCFA04028` all written with `0x0000D800000000ULL` (USC code bases).
- **Check**: `ROGUE_CR_SOFT_RESET` (`0x0100`) and `ROGUE_CR_SOFT_RESET2` (`0x0108`) are NOT written during cold boot.
- **Check**: `ROGUE_CR_SLC_CTRL_BYPASS` (`0xCFA03828`/`0xCFA0382C`) sets both `BIT_ULL(24)` and `BIT_ULL(45)` for `slc_kb = 16`.
- **Check**: Re-run with `slc_kb = 64` -> `BIT_ULL(24)` set, `BIT_ULL(45)` clear.
- **Check**: Re-run with `slc_kb = 128` -> both `BIT_ULL(24)` and `BIT_ULL(45)` clear.
- **Check**: MTS event clear and interrupt enable writes occur in order:
  - `ROGUE_CR_EVENT_CLEAR` (`0x0138`): `0x3000`, `0x41FC`
  - `ROGUE_CR_MTS_DM0_INTERRUPT_ENABLE` (`0x0B58`): `0x00089200`
  - `ROGUE_CR_MTS_DM2_INTERRUPT_ENABLE` (`0x0B68`): `0x000000A0`
  - `ROGUE_CR_MTS_DM3_INTERRUPT_ENABLE` (`0x0B70`): `0x00000008`
  - `ROGUE_CR_MTS_DM4_INTERRUPT_ENABLE` (`0x0B78`): `0x00000004`
  - `ROGUE_CR_MTS_INTCTX_THREAD0_DM_ASSOC` (`0x0B40`): `0x0000FFFF`
  - `ROGUE_CR_MTS_BGCTX_THREAD0_DM_ASSOC` (`0x0B30`): `0x00000001`

### T05: Mainline v3 `firmware_started`, `pow_state`, and `align_checks` Handshake
- **Setup**: Initialize `sysinit` with `align_checks = 0`, `firmware_started = 0`, `marker_val = 1`, `ROGUE_CR_TIMER = 0x12345678`.
- **Action**: Run `fw_init()`.
- **Check**: `sysdata->hwr_state_flags == ROGUE_FWIF_HWR_HARDWARE_OK (1)`.
- **Check**: `sysdata->pow_state == ROGUE_FWIF_POW_IDLE (3)` before `sysinit->firmware_started` transitions to `1`.
- **Check**: `sysinit->firmware_started_timestamp == 0x12345678`.
- **Check**: `sysinit->marker_val == 1` (preserved).
- **Check**: `sysinit->firmware_started == 1`.
- **Check**: Memory barrier read of `0xCF800020` occurs before and after `firmware_started = 1`.
- **Negative check**: Set `sysinit->align_checks = 0xDEADBEEF` -> `fw_init()` returns error and leaves `sysinit->firmware_started == 0`.

### T06: Host IRQ Signaling and MTS Completion Acks
- **Action**: Invoke `fw_signal_host_irq()`.
- **Check**: Uncached scratch word `0xBFC01800` written with `1` and read back, `0xCF800020` read, and then `1` written to `ROGUE_CR_MIPS_WRAPPER_IRQ_STATUS` (`0xCF8008A8`) in that exact order.
- **Action**: Invoke BGCTX completion ack helper and INTCTX completion ack helper.
- **Check**: BGCTX writes `0` to `0xCF800B08` followed by a read of `0xCF800B08`.
- **Check**: INTCTX writes `2` to `0xCF800B08` followed by a read of `0xCF800B08`.
