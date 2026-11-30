# Milestone M1: Boot, Exceptions, TLB, and Host Init Handshake

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/00_architecture_and_v3_format.md`
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183`
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Entry Point and Cold Boot vs. NMI Dispatch (`.boot.text` at `0xBFC00000`)

The host releases `ROGUE_CR_SOFT_RESET` (`0x0100`) to `0x0` after programming `ROGUE_CR_MIPS_WRAPPER_CONFIG` (`0x0810 = 0x0001CF80`) and fixed boot remaps `REMAP1..REMAP3` (plus `REMAP5`).
The MIPS core starts execution at `0xBFC00000` in microMIPS ISA mode.

### 1.1 Reset vs. NMI Detection

1. Save `gp` into CP0 `DESAVE` (`$31, sel 0`).
2. Read CP0 `Status` (`$12, sel 0`) and test bit `19` (`NMI`).
3. If `Status.NMI == 1`, branch to the NMI handler (Section 1.2).
4. If `Status.NMI == 0`, execute the cold boot path (Section 1.3).

### 1.2 NMI Handler Behavior

When `Status.NMI == 1`:
1. Save `sp` to CP0 `UserLocal` (`$4, sel 2`) and load temporary stack `sp = 0xBFC019FC`.
2. Save caller-saved GPRs, `Status`, and `ra` onto the temporary stack.
3. Populate `struct rogue_mips_state` in the NMI dump region (`0xBFC01100` / `0xCFC00000`):
   - Capture CP0 `ErrorEPC`, `Status`, `Cause`, `BadVAddr`, `EPC`, saved `sp`, `Debug`, `DEPC`, and `BadInstr`.
   - Capture `ROGUE_CR_MIPS_ADDR_REMAP_UNMAPPED_STATUS` (`0x0868`) and clear it via `ROGUE_CR_MIPS_ADDR_REMAP_UNMAPPED_CLEAR` (`0x0870 = 1`).
   - Dump all 16 TLB entries (`PageMask`, `EntryHi`, `EntryLo0`, `EntryLo1`).
   - Dump all 32 wrapper remap entries via `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_READ` (`0x0880`) and `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_DATA` (`0x0888`).
4. Set `error_state = ROGUE_MIPSFW_NMI_ERROR_STATE_SET` (`1`) and signal the NMI sync flag at `0xBFC01100`.
5. Execute the MIPS-to-SoC memory barrier (Section 3.4).
6. Clear `Status` bits `19` (`NMI`), `21` (`TS`), and `22` (`BEV`), restore registers, and execute `eret`.

### 1.3 Cold Boot Sequence

When `Status.NMI == 0`:
1. Zero general-purpose registers (`at`, `t0..t9`, `s0..s8`, `ra`).
2. Set temporary boot stack `sp = 0xBFC019FC` (inside uncached `MIPS_BOOT_DATA` page `0xBFC01000..0xBFC01FFF`).
3. Initialize CP0 control registers:
   - `CP0 Status ($12, 0) = 0x00001C00`: enable `IM2` (HW0), `IM3` (HW1), `IM4` (HW2); clear `BEV`, `ERL`, `EXL`, `IE`.
   - `CP0 Cause ($13, 0) = 0x00800000`: set `IV = 1` (vectored interrupt mode).
   - `CP0 IntCtl ($12, 1)`: set `VS = 8` (256-byte interrupt vector spacing).
   - `CP0 EBase ($15, 1) = 0x9FC02000`: point exception base to cached `.exc.text`.
   - `CP0 Count ($9, 0) = 0`, `CP0 Compare ($11, 0) = 0xFFFFFFFF`.
   - `CP0 Config ($16, 0)`: set `K0[2:0] = 3` (write-back cacheable `kseg0`).
   - `CP0 TagLo ($28, 0) = 0`.
4. Initialize 2 KB I-cache and 2 KB D-cache:
   - Invalidate I-cache lines covering the cache-init helper in `.exc.text` using Index Store Tag (`cache 0x08`, 16-byte stride).
   - Loop across all 128 lines (`0x80000000..0x800007F0`, 16-byte stride) executing Index Store Tag for I-cache (`0x08`) and D-cache (`0x09`).
5. Initialize wired TLB entries, wrapper remap table, and invalidate dynamic TLB slots (Section 2).
6. Zero the `.bss` range (`__bss_start` to `__bss_end`) in `MIPS_PRIVATE_DATA` (`0xC0038000+`).
7. Switch to permanent stack `sp = 0xCF600FF8` (`ROGUE_MIPSFW_STACK_VIRTUAL_BASE + 4096 - 8`).
8. Zero argument registers `a0..a3`, execute `sync`, and jump to the C entry point in `.text.startup` using `jr.hb` (address has bit `0` set for microMIPS).

---

## 2. Wired TLB, Wrapper Remap Table, and TLB Refill

### 2.1 Remap Range Programming Helper

Every TLB slot `i` (`0..15`) pairs with two wrapper remap entries via `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0x0878`, 64-bit write):
- Even page (`EntryLo0`): remap entry `i` (`0..15`).
- Odd page (`EntryLo1`): remap entry `i + 16` (`16..31`).

64-bit value formula for `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0x0878`):

```
val = (((u64)(phys_addr >> 12) & 0x0FFFFFFFULL) << 36)
    | (((u64)(os_id & 0x7U)) << 32)
    | ((u64)(vaddr & 0xFFFFF000U))
    | (((u64)(region_size_enc & 0xFU)) << 7)
    | (((u64)(entry_idx & 0x1FU)) << 1)
    | (enable ? 1ULL : 0ULL)
```

Field notes:
- `OS_ID` occupies bits `[34:32]` (`0` for primary OS).
- `region_size_enc`: `0` = 4 KB, `1` = 16 KB, `2` = 64 KB, `3` = 256 KB, `4` = 1 MB, `5` = 4 MB.
- Ordering constraint: after writing `0x0878`, perform a 32-bit fence read of `0xCF80087C` before executing `tlbwi`.

### 2.2 Wired TLB Layout

Boot reads `struct rogue_mipsfw_boot_data` from `0xBFC01000` (or cached `0x9FC01000`).
`EntryLo` stores identity PFN (`vaddr >> 12`) shifted left by `6`, combined with attribute bits.

| TLB Slot | Virtual Base | `PageMask` / Page Size | `EntryLo` Flags | Remap Target (`ADDR_OUT`) |
|---:|---|---|---|---|
| `0` (even) | `0xCF800000` | `0x007FF800` (4 MB) | `0x40000017` (`XI`, Uncached, `D,V,G`) | `boot_data.reg_base` (GPU CR MMIO) |
| `0` (odd) | `0xCFC00000` | `0x007FF800` (4 MB) | `0x40000017` (`XI`, Uncached, `D,V,G`) | `0` initially (disabled until NMI dump) |
| `1` | `0xCF000000` | `0x00001800` (4 KB pair) | `0x0000001F` (WB Cached, `D,V,G`) | `boot_data.pt_phys_addr[0]`, `pt_phys_addr[1]` |
| `2` *(if `pt_num_pages > 2`)* | `0xCF002000` | `0x00001800` (4 KB pair) | `0x0000001F` (WB Cached, `D,V,G`) | `boot_data.pt_phys_addr[2]`, `pt_phys_addr[3]` |
| `2` (or `3`) | `0xCF600000` | `0x00001800` (4 KB, even only) | `0x0000001F` (WB Cached, `D,V,G`) | `boot_data.stack_phys_addr` (odd disabled) |
| `3` (or `4`) | `0xC0038000` | `0x00001800` (4 KB pair) | `0x0000001F` (WB Cached, `D,V,G`) | PAs decoded from PTEs at `0xCF0000E0`, `0xCF0000E4` |

Set `CP0 Wired ($6, 0)`:
- `Wired = 4` when `boot_data.pt_num_pages <= 2`.
- `Wired = 5` when `boot_data.pt_num_pages > 2` (standard mainline 4-page 16 KB page table).

### 2.3 Dynamic Slot Invalidation (`Wired..15`)

For every slot `i` from `Wired` to `15`:
1. Disable remap entries `i` and `i + 16` via `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`MODE_ENABLE = 0`).
2. Set `CP0 Index = i`, `PageMask = 0x00001800` (4 KB), `EntryHi = 0xF0000000 + (i << 13)`, `EntryLo0 = 0`, `EntryLo1 = 0`.
3. Execute `tlbwi`.

### 2.4 TLB Refill Algorithm (Vector `0x9FC02000`)

Triggered on TLB miss for FW heap addresses in `0xC0000000..0xC0FFFFFF`:
1. Read `CP0 EntryHi ($10, 0)`. Extract 8 KB-aligned even VA: `va_even = EntryHi & 0xFFFFE000`.
2. Compute even PTE address in the wired MIPS page table:
   ```
   pte_addr = 0xCF000000 + ((va_even & 0x00FFFFFF) >> 10)
   ```
3. Load `pte_even = *(u32 *)(pte_addr)` and `pte_odd = *(u32 *)(pte_addr + 4)`.
4. Read victim slot `idx = CP0 Random ($1, 0)` (hardware guarantees `Wired <= idx <= 15`).
5. Program remap entry `idx` for `va_even` using `phys_pfn_even = (pte_even & 0x3FFFFFC0) >> 6`, `enable = (pte_even & 0x2) != 0`, `region_size = 0` (4 KB).
6. Program remap entry `idx + 16` for `va_even + 0x1000` using `phys_pfn_odd = (pte_odd & 0x3FFFFFC0) >> 6`, `enable = (pte_odd & 0x2) != 0`, `region_size = 0` (4 KB).
7. Fence with a 32-bit read of `0xCF80087C`.
8. Build identity `EntryLo0` and `EntryLo1`:
   ```
   lo0 = ((va_even >> 12) << 6) | (pte_even & 0xC000003F)
   lo1 = (((va_even + 0x1000) >> 12) << 6) | (pte_odd & 0xC000003F)
   ```
9. Write `CP0 Index = idx`, `PageMask = 0x00001800`, `EntryLo0 = lo0`, `EntryLo1 = lo1`.
10. Execute `ehb`, `tlbwi`, `ehb`, and `eret`.

---

## 3. Exception and Interrupt Vectors (`.exc.text` at `0x9FC02000`)

With `EBase = 0x9FC02000`, `Cause.IV = 1`, and `IntCtl.VS = 8` (256-byte vector spacing):

| Offset | Virtual Address | Source | Behavior |
|---:|---|---|---|
| `+0x000` | `0x9FC02000` | TLB Refill | Inline refill handler (Section 2.4). |
| `+0x180` | `0x9FC02180` | General Exception | TLB fault recovery or fatal halt (Section 3.1). |
| `+0x400` | `0x9FC02400` | HW0 (`IM2`, CP0 Timer) | Set pending timer flag, write `0` to `ROGUE_CR_MTS_SCHEDULE` (`0x0B00`), acknowledge `CP0 Compare`, `eret`. |
| `+0x500` | `0x9FC02500` | HW1 (`IM3`, MTS BGCTX) | Background context trampoline (Section 3.2). |
| `+0x600` | `0x9FC02600` | HW2 (`IM4`, MTS INTCTX) | Interrupt context trampoline (Section 3.3). |

### 3.1 General Exception and TLB Fault Recovery (`+0x180`)

1. Set exception active marker `*(u32 *)0xBFC01100 = 1`.
2. Decode `exc_code = (CP0_Cause >> 2) & 0x1F`.
3. If `exc_code` is `1` (TLB Mod), `2` (TLB Load), or `3` (TLB Store):
   - Record `BadVAddr`, `EntryLo0`, `EntryLo1`, and `exc_code` in private fault record at `0xBFC01814..0xBFC01820`.
   - Find the matching dynamic TLB slot (`Wired..15`) for `BadVAddr & 0xFFFFE000`.
   - Remap the faulting half-page (even if `(BadVAddr & 0x1000) == 0`, else odd) to the dummy fault page PA stored at `0xBFC01810` with valid/dirty/global flags (`0x3F`).
   - Signal page fault event bit `9` (`0x200`, `ROGUE_CR_EVENT_STATUS_MMU_PAGE_FAULT_EN`) in `ROGUE_CR_EVENT_STATUS` (`0x0130`).
   - Clear `*(u32 *)0xBFC01100 = 0` and execute `eret`.
4. For any other `exc_code`, disable interrupts (`di`) and enter a permanent `wait` halt loop.

### 3.2 HW1 MTS Background Context (`+0x500`, BGCTX)

1. Save GPR context, `Status`, and `EPC` onto stack.
2. Mask `IE`, `EXL`, `IM2`, and `IM3` (`Status &= ~0x0C03`), then re-enable `IE` (`ei`) so HW2 (INTCTX) can preempt BGCTX.
3. Call the C background dispatcher (`fw_bg_dispatch()`).
4. Acknowledge MTS BGCTX completion: write `0` to `0xCF800B08` (32-bit) and read `0xCF800B08` back to fence.
5. Disable interrupts (`di`), restore `Status`, `EPC`, and GPRs, and execute `eret`.

### 3.3 HW2 MTS Interrupt Context (`+0x600`, INTCTX)

1. Save full GPR context, `Status`, and `EPC` onto stack.
2. Clear `IE` and `EXL` (`Status &= ~0x0003`); keep `IE = 0` throughout INTCTX execution.
3. Call the C interrupt dispatcher (`fw_irq_dispatch()`).
4. Acknowledge MTS INTCTX completion: write `2` to `0xCF800B08` (32-bit) and read `0xCF800B08` back to fence.
5. Restore `Status`, `EPC`, and GPRs, and execute `eret`.

### 3.4 MIPS-to-SoC Barrier and Host IRQ Signaling

Before notifying the host (setting `firmware_started`, updating `*power_sync`, or asserting a host IRQ), execute the MIPS-to-SoC memory barrier:
1. Write `1` to uncached scratch word `0xBFC01800`.
2. Execute `ehb` and `sync`.
3. Read back `0xBFC01800`.
4. Perform a 32-bit read of `ROGUE_CR_CORE_ID__PBVNC` (`0xCF800020`) to drain the SOCIF write buffer.

To assert a host interrupt:
1. Execute the MIPS-to-SoC memory barrier.
2. Write `1` (`ROGUE_CR_MIPS_WRAPPER_IRQ_STATUS_EVENT_EN`) to `ROGUE_CR_MIPS_WRAPPER_IRQ_STATUS` (`0xCF8008A8`).
The host reads `0x08A8` and clears it by writing `1` to `ROGUE_CR_MIPS_WRAPPER_IRQ_CLEAR` (`0x08B0`).

---

## 4. Mainline Linux v3 Firmware Initialization Sequence

### 4.1 Shared Configuration Heap Structs

The host maps two shared structs in the config heap (all fields little-endian, verified against `pvr_rogue_fwif_check.h`):

1. **`struct rogue_fwif_osinit` at `0xC0FE0000` (104 bytes)**:
   - `0x00`: `u32 kernel_ccbctl_fw_addr`
   - `0x04`: `u32 kernel_ccb_fw_addr`
   - `0x08`: `u32 kernel_ccb_rtn_slots_fw_addr`
   - `0x0C`: `u32 firmware_ccbctl_fw_addr`
   - `0x10`: `u32 firmware_ccb_fw_addr`
   - `0x1C`: `u32 rogue_fwif_hwr_info_buf_ctl_fw_addr`
   - `0x24`: `u32 fw_os_data_fw_addr` -> points to `struct rogue_fwif_osdata` (584 bytes; `kccb_cmds_executed` at `+568`, `power_sync_fw_addr` at `+572`)

2. **`struct rogue_fwif_sysinit` at `0xC0FF0000` (544 bytes)**:
   - `0x000`: `u64 fault_phys_addr` (4 KB fault page DMA address)
   - `0x008`: `u64 pds_exec_base`
   - `0x010`: `u64 usc_exec_base`
   - `0x13C` (`316`): `u32 runtime_cfg_fw_addr`
   - `0x140` (`320`): `u32 trace_buf_ctl_fw_addr`
   - `0x144` (`324`): `u32 fw_sys_data_fw_addr` -> points to `struct rogue_fwif_sysdata` (3624 bytes; `config_flags` at `+0`, `pow_state` at `+8`, `hwr_state_flags` at `+3576`)
   - `0x148` (`328`): `u32 gpu_util_fw_cb_ctl_fw_addr`
   - `0x154` (`340`): `u32 align_checks` (`0` in mainline `pvr_fw.c`; skip alignment checks when `0`)
   - `0x158` (`344`): `u32 initial_core_clock_speed`
   - `0x160` (`352`): `u32 firmware_started` (4-byte `bool`, host initializes to `0`, polls for non-zero)
   - `0x164` (`356`): `u32 marker_val` (host initializes to `1`, trace sync marker)
   - `0x168` (`360`): `u32 firmware_started_timestamp`

### 4.2 Ordered C Startup Sequence

Execute these steps in order upon entering C `fw_main()`:

1. **Validate `sysinit` and `osinit` pointers**:
   - Read `sysinit` at `0xC0FF0000` and `osinit` at `0xC0FE0000`.
   - Resolve `sysdata = (struct rogue_fwif_sysdata *)sysinit->fw_sys_data_fw_addr` and `osdata = (struct rogue_fwif_osdata *)osinit->fw_os_data_fw_addr`.
   - If `sysinit->align_checks != 0`, halt (mainline `pvr_fw.c` sets `align_checks = 0` to skip alignment checks).
   - Store `(u32)(sysinit->fault_phys_addr >> 12)` into `0xBFC01810` for the TLB fault handler.

2. **Enable Wrapper Host IRQ and Core 0 Broadcast**:
   - Write `1` to `ROGUE_CR_XPU_BROADCAST` (`0xCF800890`) and read back.
   - Write `1` (`ROGUE_CR_MIPS_WRAPPER_IRQ_ENABLE_EVENT_EN`) to `ROGUE_CR_MIPS_WRAPPER_IRQ_ENABLE` (`0xCF8008A0`).

3. **Multicore Discovery and Secure Bus Init**:
   - Read `num_cores = ROGUE_CR_MULTICORE_SYSTEM` (`0xCF80F308`) (clamped to `>= 1`; `1` on BXM-4-64 MC1).
   - If `num_cores >= 2`:
     - Write `((1U << num_cores) - 1U) & ~1U` to `ROGUE_CR_XPU_BROADCAST` (`0x0890`).
     - Write `0` to `ROGUE_CR_SYS_BUS_SECURE` (`0xCFA0A100`) via broadcast bank, read back core 1 (`0xCF88A100`).
     - Write `(1U << num_cores) - 1U` to `ROGUE_CR_XPU_BROADCAST` (`0x0890`).
   - For each `core` in `0 .. num_cores - 1`: write `core` to per-core ID registers `0xF318` and `0xF338` at `0xCF800000 + core * 0x80000`.

4. **Global GPU Base Registers and SLC Bypass Init (Broadcast Bank `0xCFA00000`)**:
   - **No cold-boot soft-reset**: Do not write `ROGUE_CR_SOFT_RESET` (`0x0100`) or `ROGUE_CR_SOFT_RESET2` (`0x0108`) during cold boot. The host (`pvr_fw_start()`) already executed the full GPU soft-reset and release sequence before releasing MIPS from reset.
   - **Fault read PA**: write `sysinit->fault_phys_addr` (`sysinit + 0x000`, 64-bit: low 32 bits to `0xCFA013E0`, high 32 bits to `0xCFA013E4`) to `ROGUE_CR_BIF_FAULT_READ`.
   - **PDS and USC execution base addresses**: write raw unshifted 64-bit GPU virtual base addresses via broadcast bank `0xCFA00000` (low 32 bits first, then high 32 bits):
     - `sysinit->pds_exec_base` (`sysinit + 0x008`) -> `0xCFA00610` / `0xCFA00614` (PDS execution base).
     - `sysinit->usc_exec_base` (`sysinit + 0x010`) -> `0xCFA04008` / `0xCFA0400C` (USC vertex/geometry code base).
     - `sysinit->usc_exec_base` (`sysinit + 0x010`) -> `0xCFA04010` / `0xCFA04014` (USC pixel/fragment code base).
     - `sysinit->usc_exec_base` (`sysinit + 0x010`) -> `0xCFA04028` / `0xCFA0402C` (USC compute/CDM code base).
   - **Dynamic SLC bypass**: read SLC size status `slc_kb = *(u32 *)0xCF803970`. Read-modify-write `ROGUE_CR_SLC_CTRL_BYPASS` as two 32-bit words (read from `0xCF803828`/`0xCF80382C`, write to `0xCFA03828`/`0xCFA0382C`):
     - If `slc_kb == 0 || slc_kb <= 32`: set bit `24` (`0x01000000`, `REQ_TPU_EN`) in `0x3828` and bit `13` (`0x00002000`, `REQ_TCU_EN`) in `0x382C`.
     - Else if `slc_kb < 128`: set bit `24` in `0x3828` and clear bit `13` in `0x382C`.
     - Else (`slc_kb >= 128`): clear bit `24` in `0x3828` and clear bit `13` in `0x382C`.
   - **Optional force clocks on**: if `sysdata->config_flags & 0x100`, write `0x5555550015155555ULL` to `ROGUE_CR_CLK_CTRL` (`0xCFA00000`) and `0x0511` to `ROGUE_CR_CLK_CTRL2` (`0xCFA0D200`).
   - **Global Pipeline Hardware Init (`fw_gpu_hw_init()`, Broadcast Bank `0xCFA00000`)**:
     Program the BVNC `36.56.104.183` pipeline registers required for VDM, PDS, USC, PPP, TE, PM, BIFPM, ISP, PBE, and TPU execution (also re-run after any HWR soft-reset):
     - **Dust cluster enable**: write `1U` (`(1U << num_dusts) - 1U`, `num_dusts = 1` on BXM-4-64 MC1) to `0xCFA00050` (32-bit).
     - **Initial SLC, BIF, and BIFPM invalidation**:
       - Write `0x10U` to `0xCFA03818`, then poll `0xCF803820` bit `2` (`0x4`) until `0`.
       - Write `0x0CU` to `0xCFA012A0`, then poll `0xCF8012A0` mask `0x0CU` until `0`.
       - Write `0x01U` to `0xCFA01348`, then poll `0xCF801348` bit `0` (`0x1`) until `0`.
     - Top-level init pulse: write `1` then `0` to `0xCFA06000` (32-bit).
     - TPU/MCU base config: write `0x007FC000U` to `0xCFA018C0`, `0xCFA018C8`, `0xCFA018D0`, `0xCFA018E0` (32-bit each).
     - PDS global control and queue config:
       - `0xCFA00600` (64-bit) = `0x0080000094939300ULL` (`lo = 0x94939300`, `hi = 0x00800000`).
       - `0xCFA04050` (32-bit) = `0x00002000U`.
       - `0xCFA006D8` = `0U`, `0xCFA00720` = `21U`, `0xCFA00640` = `7U`, `0xCFA00698` = `9U`, `0xCFA00630` = `1U`, `0xCFA00658` = `27U`, `0xCFA006C0` = `29U`, `0xCFA00648` = `1U`, `0xCFA00608` = `1U` (all 32-bit).
     - USC state init pulse: write `1U` to `0xCFA04068`, then poll `0xCF804068` bit `0` until `0` (bounded timeout).
     - PDS / PPP init pulses:
       - Write `1U` to `0xCFA00660` and `1U` to `0xCFA00670` (32-bit).
       - Write `1U` to `0xCFA00CD8`, then poll `0xCF800CD8` bit `0` until `0` (bounded timeout).
     - TPU, PM, and BIFPM global config:
       - Write `7U` to `0xCFA018E8`, `0xCFA018F0`, `0xCFA018F8`, `0xCFA01900` (32-bit each).
       - Write `1U` to `0xCFA01498`, `1U` to `0xCFA00700`, `5U` to `0xCFA00358`, `1U` to `0xCFA020F8`, `0U` to `0xCFA02010`, `0U` to `0xCFA02100`, `7U` to `0xCFA013F8` (32-bit each).
       - Write `0x0000000AU` (`8U | 2U`) to `0xCFA017B8`, `0xCFA01850`, and `0xCFA01858` (32-bit each).
       - Write `4U` to `0xCFA017C8` and `0xCFA017D0`, `32U` to `0xCFA01800` and `0xCFA01810`, `33U` to `0xCFA01780` (32-bit each).
     - PPP, ISP, PBE, VDM, and PM thresholds:
       - `0xCFA00C90` (64-bit) = `0x3089705F3089705FULL`.
       - `0xCFA01500` (32-bit) = `128U`.
       - `0xCFA01710` (64-bit) = `0x0000000090000000ULL`.
       - Write `0ULL` (64-bit) to `0xCFA015A0` through `0xCFA015D8` (8 registers, 8-byte stride).
       - `0xCFA00C78` (32-bit) = `136U`, `0xCFA00708` (32-bit) = `1U`, `0xCFA00FA0` (32-bit) = `136U`, `0xCFA006B0` (32-bit) = `0U`, `0xCFA00470` (32-bit) = `0U`.
       - `0xCFA00240` (64-bit) = `0x0000008000000000ULL` (`lo = 0`, `hi = 128`).
       - `0xCFA01788`, `0xCFA01870`, `0xCFA01878` (64-bit each) = `0x0000002000000020ULL`.

5. **Configure Events and MTS Interrupt Routing**:
   - Write `0x3000` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
   - Write `0x41FC` to `ROGUE_CR_EVENT_CLEAR` (`0xCFA00138`).
   - Write `0x00089200` to `ROGUE_CR_MTS_DM0_INTERRUPT_ENABLE` (`0xCF800B58`).
   - Write `0x000000A0` to `ROGUE_CR_MTS_DM2_INTERRUPT_ENABLE` (`0xCF800B68`).
   - Write `0x00000008` to `ROGUE_CR_MTS_DM3_INTERRUPT_ENABLE` (`0xCF800B70`).
   - Write `0x00000004` to `ROGUE_CR_MTS_DM4_INTERRUPT_ENABLE` (`0xCF800B78`).
   - Write `0` to `0xCF800128`.
   - Write `0x0000FFFF` to `ROGUE_CR_MTS_INTCTX_THREAD0_DM_ASSOC` (`0xCF800B40`).
   - Write `0x00000001` to `ROGUE_CR_MTS_BGCTX_THREAD0_DM_ASSOC` (`0xCF800B30`).

6. **Signal Firmware Ready to Host**:
   - Set `sysdata->hwr_state_flags = ROGUE_FWIF_HWR_HARDWARE_OK` (`BIT(0)`).
   - Set `sysdata->pow_state = ROGUE_FWIF_POW_IDLE` (`3`).
   - Read `ROGUE_CR_TIMER` (`0xCF800160`, lower 32 bits) and store in `sysinit->firmware_started_timestamp`.
   - Preserve `sysinit->marker_val` (host-initialized to `1`).
   - Flush D-cache (if `sysinit` is cached) and execute the MIPS-to-SoC memory barrier (Section 3.4).
   - Write `sysinit->firmware_started = 1` (`true`).
   - Execute the MIPS-to-SoC memory barrier so the host poll in `pvr_wait_for_fw_boot()` observes `firmware_started == 1`.

7. **Enable Global Interrupts and Enter Idle Loop**:
   - Set `CP0 Status.IE = 1` (`ei`).
   - Execute an infinite `wait` loop. All subsequent work runs in HW0, HW1 (BGCTX), and HW2 (INTCTX) handlers.
