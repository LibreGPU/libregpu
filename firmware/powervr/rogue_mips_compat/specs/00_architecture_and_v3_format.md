# Milestone M0: Target Architecture, Memory Map, and v3 Firmware Format

**Status**: DRAFT (Pending Auditor Review)
**Target Hardware**: PowerVR Rogue BXM-4-64 MC1, BVNC `36.56.104.183`
**Target Host ABI**: Mainline Linux `drivers/gpu/drm/imagination/` (`PVR_FW_INFO_VERSION = 3`)

---

## 1. Target Hardware Identity

The target GPU is an Imagination PowerVR RogueXE core with BVNC `36.56.104.183` (BXM-4-64 MC1).

| Property | Value |
|---|---|
| BVNC | `36.56.104.183` (`B=36, V=56, N=104, C=183`) |
| Packed BVNC (`u64`) | `0x00240038006800B7` |
| Firmware processor | MIPS32r2 microAptiv (little-endian, microMIPS ISA) |
| Physical bus width | 36 bits |
| Virtual address space | 40 bits (GPU MMU), 32 bits (MIPS core) |
| MIPS page size | 4096 bytes (`4 KB`) |
| MIPS TLB entries | 16 (`ROGUE_MIPSFW_NUMBER_OF_TLB_ENTRIES`) |
| Wrapper remap range entries | 32 (`ROGUE_MIPSFW_NUMBER_OF_REMAP_ENTRIES`) |
| MIPS cache line size | 16 bytes (`ROGUE_MIPSFW_MICROAPTIVEAP_CACHELINE_SIZE`) |
| Firmware image path | `powervr/rogue_36.56.104.183_v1.fw` |

Packed BVNC formula:

```
bvnc = ((u64)B << 48) | ((u64)V << 32) | ((u64)N << 16) | (u64)C
```

---

## 2. v3 Firmware Container Format

The host driver requests `powervr/rogue_36.56.104.183_v1.fw`.
All multi-byte integer fields use little-endian byte order.

### 2.1 File Layout and Alignment

Total file size `FILE_SIZE` must satisfy:
- `FILE_SIZE >= 4096`
- `FILE_SIZE % 4096 == 0` (`FW_BLOCK_SIZE = 4096`)

| File Offset | Size (bytes) | Contents |
|---|---|---|
| `0` | `elf_size` | ELF32 little-endian executable image |
| `elf_size` | `pad_size` | Zero padding so `device_info` ends at `FILE_SIZE - 4096` |
| `FILE_SIZE - 4096 - device_info_size` | `device_info_size` | Device info binary blob |
| `FILE_SIZE - 4096` | `48` | `struct pvr_fw_info_header` |
| `FILE_SIZE - 4096 + 48` | `6 * 24 = 144` | `struct pvr_fw_layout_entry[6]` |
| `FILE_SIZE - 4096 + 192` | `3904` | Zero padding to `FILE_SIZE` |

Minimum container size formula:

```
min_prefix = elf_size + device_info_size
FILE_SIZE  = align_up(min_prefix, 4096) + 4096
pad_size   = (FILE_SIZE - 4096 - device_info_size) - elf_size
```

### 2.2 ELF32 Image Requirements

The ELF32 binary starts at file offset `0`.
Mainline `pvr_fw_process_elf_command_stream()` parses `Elf32_Ehdr` and iterates `Elf32_Phdr` entries where `p_type == PT_LOAD`.

Required ELF32 header fields:
- `e_ident[0..3]`: `0x7F, 'E', 'L', 'F'`
- `e_ident[EI_CLASS]`: `ELFCLASS32` (`1`)
- `e_ident[EI_DATA]`: `ELFDATA2LSB` (`1`)
- `e_type`: `ET_EXEC` (`2`)
- `e_machine`: `EM_MIPS` (`8`)
- `e_flags`: includes `EF_MIPS_ARCH_32R2` (`0x70000000`) and `EF_MIPS_MICROMIPS` (`0x02000000`)

Required `PT_LOAD` segment rules:
1. Every `PT_LOAD` segment must have `p_memsz > 0` and `p_filesz <= p_memsz`.
2. Every `PT_LOAD` segment must satisfy `p_offset + p_filesz <= elf_size`.
3. Every `PT_LOAD` range `[p_vaddr, p_vaddr + p_memsz)` must fit inside one `pvr_fw_layout_entry` range `[base_addr, base_addr + alloc_size)`.
4. The host copies `p_filesz` bytes from `elf + p_offset` to `backing_obj + alloc_offset + (p_vaddr - base_addr)`.
5. The host zeroes `p_memsz - p_filesz` trailing bytes in the backing object.
6. Do not emit `PT_LOAD` segments for `MIPS_BOOT_DATA` or `MIPS_STACK`. The host zero-initializes both regions.

### 2.3 `struct pvr_fw_info_header` (48 Bytes)

Located at `FILE_SIZE - 4096`. Defined in mainline `pvr_fw_info.h`.

| Offset | Type | Field | Required Value for `36.56.104.183` |
|---:|---|---|---|
| `0` | `u32` | `info_version` | `3` (`PVR_FW_INFO_VERSION`) |
| `4` | `u32` | `header_len` | `48` (`sizeof(struct pvr_fw_info_header)`) |
| `8` | `u32` | `layout_entry_num` | `6` (`<= PVR_FW_INFO_MAX_NUM_ENTRIES` = `8`) |
| `12` | `u32` | `layout_entry_size` | `24` (`sizeof(struct pvr_fw_layout_entry)`) |
| `16` | `u64` | `bvnc` | `0x00240038006800B7` |
| `24` | `u32` | `fw_page_size` | `4096` |
| `28` | `u32` | `flags` | `0x00000001` (`PVR_FW_FLAGS_OPEN_SOURCE = BIT(0)`) |
| `32` | `u16` | `fw_version_major` | `1` (`> 0` and `<= 1`) |
| `34` | `u16` | `fw_version_minor` | `1` (FW v1.1; required by Mesa Vulkan for GS RTA support) |
| `36` | `u32` | `fw_version_build` | Build integer (for example `1`) |
| `40` | `u32` | `device_info_size` | `288` |
| `44` | `u32` | `padding` | `0` |

### 2.4 `struct pvr_fw_layout_entry` Table (6 Entries, 24 Bytes Each)

Located at `FILE_SIZE - 4096 + 48`. Defined in mainline `pvr_fw_info.h`.

Each entry has six `u32` fields:
`id`, `type`, `base_addr`, `max_size`, `alloc_size`, `alloc_offset`.

Backing object allocation rules in mainline `pvr_fw.c`:
- `code_obj`: size equals the sum of `alloc_size` of all `FW_CODE` entries. Mapped at FW heap offset `0` (`0xC0000000`).
- `data_obj`: size equals the sum of `alloc_size` of all `FW_DATA` entries. Mapped at FW heap offset `MIPS_PRIVATE_DATA.base_addr & 0x00FFFFFF` (`0x00038000`).
- Total `code_obj` size must not exceed `0x00038000` so `code_obj` does not overlap `data_obj`.
- Every `alloc_size` must be `> 0`, a multiple of `4096`, `<= max_size`, and satisfy `base_addr + alloc_size > base_addr`.
- Every `alloc_offset` must be a multiple of `4096` and contiguous within its backing object.

| Index | `id` (enum value) | `type` (enum value) | `base_addr` | `max_size` | `alloc_size` | `alloc_offset` |
|---:|---|---|---:|---:|---:|---:|
| 0 | `MIPS_CODE` (`4`) | `FW_CODE` (`1`) | `0xC0000000` | `0x00036000` | `code_sz` (4 KB aligned, `<= 0x36000`) | `0x00000000` |
| 1 | `MIPS_EXCEPTIONS_CODE` (`5`) | `FW_CODE` (`1`) | `0x9FC02000` | `0x00001000` | `0x00001000` | `code_sz` |
| 2 | `MIPS_BOOT_CODE` (`6`) | `FW_CODE` (`1`) | `0xBFC00000` | `0x00001000` | `0x00001000` | `code_sz + 0x1000` |
| 3 | `MIPS_PRIVATE_DATA` (`7`) | `FW_DATA` (`2`) | `0xC0038000` | `0x00028000` | `data_sz` (4 KB aligned, `>= 0x2000`) | `0x00000000` |
| 4 | `MIPS_BOOT_DATA` (`8`) | `FW_DATA` (`2`) | `0xBFC01000` | `0x00001000` | `0x00001000` | `data_sz` |
| 5 | `MIPS_STACK` (`9`) | `FW_DATA` (`2`) | `0xCF600000` | `0x00001000` | `0x00001000` | `data_sz + 0x1000` |

### 2.5 Device Info Binary Blob (`288` Bytes)

Located at `FILE_SIZE - 4096 - 288`. Parsed by mainline `pvr_fw_get_device_info()` and `pvr_device_info.c`.

Header (`struct pvr_fw_device_info_header`, 32 bytes):

| Offset | Type | Field | Value |
|---:|---|---|---:|
| `0` | `u64` | `brn_mask_size` | `1` |
| `8` | `u64` | `ern_mask_size` | `1` |
| `16` | `u64` | `feature_mask_size` | `2` |
| `24` | `u64` | `feature_param_size` | `28` |

Four packed `u64` arrays follow immediately at offset `32`:

1. **BRN quirks bitmask** (`u64 brn_mask[1]`, offset `32`):
   - Value: `0x0000000000000201`
   - Set bits (from `pvr_rogue_fwif_dev_info.h`):
     - Bit `0`: `PVR_FW_HAS_BRN_44079`
     - Bit `9`: `PVR_FW_HAS_BRN_63553` (enables `REMAP5` for 36-bit physical bus)
   - Bits `>= 12` (`PVR_FW_HAS_BRN_MAX`) must be `0`.

2. **ERN enhancements bitmask** (`u64 ern_mask[1]`, offset `40`):
   - Value: `0x00000000000000F5`
   - Set bits (from `pvr_rogue_fwif_dev_info.h`):
     - Bit `0`: `PVR_FW_HAS_ERN_35421`
     - Bit `2`: `PVR_FW_HAS_ERN_38748`
     - Bit `4`: `PVR_FW_HAS_ERN_42290`
     - Bit `5`: `PVR_FW_HAS_ERN_42606`
     - Bit `6`: `PVR_FW_HAS_ERN_47025`
     - Bit `7`: `PVR_FW_HAS_ERN_57596`
   - Bits `>= 8` (`PVR_FW_HAS_ERN_MAX`) must be `0`.

3. **Features bitmask** (`u64 feature_mask[2]`, offset `48`):
   - `feature_mask[0] = 0x92D9FF57F9BF7CDB`
   - `feature_mask[1] = 0x000000000000001D`
   - Bits `>= 71` (`PVR_FW_HAS_FEATURE_MAX`) must be `0`.
   - `PVR_FW_HAS_FEATURE_MIPS` (bit `27`) is set. `META` (bit `25`) and `RISCV_FW_PROCESSOR` (bit `37`) are clear.

   Boolean features set in `feature_mask` (21 bits, no parameter entry):
   `AXI_ACELITE` (`0`), `COMPUTE` (`4`), `COMPUTE_OVERLAP` (`6`), `COREID_PER_OS` (`7`),
   `GPU_MULTICORE_SUPPORT` (`16`), `GPU_VIRTUALISATION` (`17`), `GS_RTA_SUPPORT` (`18`),
   `IRQ_PER_OS` (`19`), `MIPS` (`27`), `PBE2_IN_XE` (`32`), `PBVNC_COREID_REG` (`33`),
   `PERFBUS` (`34`), `ROGUEXE` (`38`), `SIMPLE_INTERNAL_PARAMETER_FORMAT` (`40`),
   `SIMPLE_INTERNAL_PARAMETER_FORMAT_V2` (`41`), `SLC_SIZE_CONFIGURABLE` (`45`),
   `SOC_TIMER` (`47`), `SYS_BUS_SECURE_RESET` (`48`),
   `TPU_CEM_DATAMASTER_GLOBAL_REGISTERS` (`54`), `TPU_DM_GLOBAL_REGISTERS` (`55`),
   `XE_MEMORY_HIERARCHY` (`64`).

4. **Feature parameter array** (`u64 feature_params[28]`, offset `64`):
   Values must appear in strictly ascending feature bit index order:

| Param Index | Feature Bit | `pvr_rogue_fwif_dev_info.h` Enum | Value (`u64`) |
|---:|---:|---|---:|
| 0 | 1 | `PVR_FW_HAS_FEATURE_CDM_CONTROL_STREAM_FORMAT` | `1` |
| 1 | 3 | `PVR_FW_HAS_FEATURE_COMMON_STORE_SIZE_IN_DWORDS` | `19456` |
| 2 | 10 | `PVR_FW_HAS_FEATURE_FBCDC` | `50` |
| 3 | 11 | `PVR_FW_HAS_FEATURE_FBCDC_ALGORITHM` | `50` |
| 4 | 12 | `PVR_FW_HAS_FEATURE_FBCDC_ARCHITECTURE` | `7` |
| 5 | 13 | `PVR_FW_HAS_FEATURE_FBC_MAX_DEFAULT_DESCRIPTORS` | `0` |
| 6 | 14 | `PVR_FW_HAS_FEATURE_FBC_MAX_LARGE_DESCRIPTORS` | `0` |
| 7 | 20 | `PVR_FW_HAS_FEATURE_ISP_MAX_TILES_IN_FLIGHT` | `6` |
| 8 | 21 | `PVR_FW_HAS_FEATURE_ISP_SAMPLES_PER_PIXEL` | `1` |
| 9 | 23 | `PVR_FW_HAS_FEATURE_LAYOUT_MARS` | `1` |
| 10 | 24 | `PVR_FW_HAS_FEATURE_MAX_PARTITIONS` | `12` |
| 11 | 28 | `PVR_FW_HAS_FEATURE_NUM_CLUSTERS` | `1` |
| 12 | 29 | `PVR_FW_HAS_FEATURE_NUM_ISP_IPP_PIPES` | `6` |
| 13 | 30 | `PVR_FW_HAS_FEATURE_NUM_OSIDS` | `8` |
| 14 | 31 | `PVR_FW_HAS_FEATURE_NUM_RASTER_PIPES` | `1` |
| 15 | 36 | `PVR_FW_HAS_FEATURE_PHYS_BUS_WIDTH` | `36` |
| 16 | 42 | `PVR_FW_HAS_FEATURE_SIMPLE_PARAMETER_FORMAT_VERSION` | `2` |
| 17 | 43 | `PVR_FW_HAS_FEATURE_SLC_BANKS` | `1` |
| 18 | 44 | `PVR_FW_HAS_FEATURE_SLC_CACHE_LINE_SIZE_BITS` | `512` |
| 19 | 46 | `PVR_FW_HAS_FEATURE_SLC_SIZE_IN_KILOBYTES` | `16` |
| 20 | 51 | `PVR_FW_HAS_FEATURE_TILE_SIZE_X` | `16` |
| 21 | 52 | `PVR_FW_HAS_FEATURE_TILE_SIZE_Y` | `16` |
| 22 | 57 | `PVR_FW_HAS_FEATURE_USC_MIN_OUTPUT_REGISTERS_PER_PIX` | `2` |
| 23 | 60 | `PVR_FW_HAS_FEATURE_VIRTUAL_ADDRESS_SPACE_BITS` | `40` |
| 24 | 63 | `PVR_FW_HAS_FEATURE_XE_ARCHITECTURE` | `1` |
| 25 | 66 | `PVR_FW_HAS_FEATURE_XPU_MAX_REGBANKS_ADDR_WIDTH` | `19` |
| 26 | 67 | `PVR_FW_HAS_FEATURE_XPU_MAX_SLAVES` | `3` |
| 27 | 68 | `PVR_FW_HAS_FEATURE_XPU_REGISTER_BROADCAST` | `1` |

Total blob size: `32 + (1 + 1 + 2 + 28) * 8 = 288` bytes.

---

## 3. MIPS Virtual and Physical Memory Map

### 3.1 Address Space Layout

| MIPS Virtual Range | MIPS Bus Address | Size | Mapping Mechanism | Contents |
|---|---|---|---|---|
| `0x9FC0_1000..0x9FC0_1FFF` | `0x1FC0_1000` | 4 KB | kseg0 cached + `REMAP2` | Cached alias of `MIPS_BOOT_DATA` |
| `0x9FC0_2000..0x9FC0_2FFF` | `0x1FC0_2000` | 4 KB | kseg0 cached + `REMAP3` | `MIPS_EXCEPTIONS_CODE` (`EBase`) |
| `0xBFC0_0000..0xBFC0_0FFF` | `0x1FC0_0000` | 4 KB | kseg1 uncached + `REMAP1` | `MIPS_BOOT_CODE` (reset and NMI vector) |
| `0xBFC0_1000..0xBFC0_1FFF` | `0x1FC0_1000` | 4 KB | kseg1 uncached + `REMAP2` | `MIPS_BOOT_DATA` (`rogue_mipsfw_boot_data`) |
| `0xC000_0000..0xC003_7FFF` | Dynamic TLB + Remap | 224 KB | 4 KB PTEs in MIPS PT | `code_obj` (`MIPS_CODE` at offset `0`) |
| `0xC003_8000..0xC005_FFFF` | Wired + Dynamic TLB | 160 KB | 4 KB PTEs in MIPS PT | `data_obj` (`MIPS_PRIVATE_DATA`; `0xC003_8000..0xC003_9FFF` pinned) |
| `0xC006_0000..0xC0EC_FFFF` | Dynamic TLB + Remap | ~14.4 MB | 4 KB PTEs in MIPS PT | FW main heap (CCBs, contexts, UFOs, shared structs) |
| `0xC0ED_0000..0xC0FC_FFFF` | Reserved | 1 MB | `ROGUE_FW_HEAP_MIPS_RESERVED_SIZE` | Reserved |
| `0xC0FD_0000..0xC0FD_FFFF` | Dynamic TLB + Remap | 64 KB | Config heap + `0x00000` | `struct rogue_fwif_connection_ctl` |
| `0xC0FE_0000..0xC0FE_FFFF` | Dynamic TLB + Remap | 64 KB | Config heap + `0x10000` | `struct rogue_fwif_osinit` |
| `0xC0FF_0000..0xC0FF_FFFF` | Dynamic TLB + Remap | 64 KB | Config heap + `0x20000` | `struct rogue_fwif_sysinit` |
| `0xCF00_0000..0xCF00_3FFF` | Wired TLB + Remap | 16 KB | Wired TLB entries (4 × 4 KB) | MIPS page table (`4096` × `u32` PTEs) |
| `0xCF60_0000..0xCF60_0FFF` | Wired TLB + Remap | 4 KB | Wired TLB entry | `MIPS_STACK` (initial `sp = 0xCF600FF8`) |
| `0xCF80_0000..0xCFBF_FFFF` | `0xCF80_0000` (SOCIF) | 4 MB | Wired TLB entry 0 (even) | GPU CR MMIO banks |
| `0xCFC0_0000..0xCFFF_FFFF` | Dynamic / NMI | 4 MB | Wired TLB entry 0 (odd) | NMI state dump window |

### 3.2 GPU Control Register MMIO Banks (`0xCF80_0000..0xCFBF_FFFF`)

A single 4 MB wired TLB page (`PageMask = 0x7FF800`, uncached, `XI | D | V | G`) maps all GPU register banks:

| Virtual Base | Offset from `0xCF80_0000` | Purpose |
|---|---|---|
| `0xCF80_0000` | `0x000000` | Core 0 direct register bank (`ROGUE_MIPSFW_REGISTERS_VIRTUAL_BASE`) |
| `0xCF80_0000 + core * 0x80000` | `core * 0x80000` | Per-core register bank (512 KB stride per core) |
| `0xCFA0_0000` | `0x200000` | Broadcast register bank (writes target cores in `ROGUE_CR_XPU_BROADCAST` `0x0890`) |

### 3.3 Boot Data Page Layout (`0xBFC0_1000`, `MIPS_BOOT_DATA`)

| Offset | Size | Field / Region | Owner |
|---:|---:|---|---|
| `0x000` | `64` | `struct rogue_mipsfw_boot_data` | Host writes before boot; FW reads |
| `0x100` | `0x2B0` | NMI shared dump region (`struct rogue_mips_state`) | FW writes on NMI/exception |
| `0x400` | `4` | `boot_stage` (`ROGUE_MIPSFW_BOOT_STAGE_OFFSET`) | FW progress marker |
| `0x800` | `0x800` | Firmware private scratch, barrier word, temp boot stack | FW private |

`struct rogue_mipsfw_boot_data` (defined in `pvr_rogue_mips.h`):
- `0x00`: `u64 stack_phys_addr` (DMA address of `MIPS_STACK`)
- `0x08`: `u64 reg_base` (SoC physical base of GPU MMIO registers)
- `0x10`: `u64 pt_phys_addr[4]` (DMA addresses of the four 4 KB MIPS page table pages)
- `0x30`: `u32 pt_log2_page_size` (`12`)
- `0x34`: `u32 pt_num_pages` (`4`)
- `0x38`: `u32 reserved1`, `u32 reserved2` (`0`, `0`)

---

## 4. MIPS Wrapper Remap and TLB Architecture

### 4.1 Host Wrapper Setup (`ROGUE_CR_MIPS_WRAPPER_CONFIG`)

Before releasing MIPS from reset, the host configures:
1. `ROGUE_CR_MIPS_WRAPPER_CONFIG` (`0x0810`, 32-bit):
   - Bits `[15:0]` (`REGBANK_BASE_ADDR`): `0xCF80` (`0xCF800000 >> 16`). Routes MIPS bus addresses `0xCF80_xxxx..0xCFBF_xxxx` to GPU SOCIF registers.
   - Bit `[16]` (`BOOT_ISA_MODE`): `1` (`MICROMIPS`). Core starts execution in microMIPS ISA mode at `0xBFC00000`.
   - Written value: `0x0001CF80`.
2. Fixed boot remaps (`4 KB`, `REGION_SIZE_POW2 = 12`):
   - `REMAP1` (`0x0818`/`0x0820`): `0x1FC00000` -> `boot_code_dma_addr`
   - `REMAP2` (`0x0828`/`0x0830`): `0x1FC01000` -> `boot_data_dma_addr`
   - `REMAP3` (`0x0838`/`0x0840`): `0x1FC02000` -> `exception_code_dma_addr`
   - `REMAP5` (`0x0858`/`0x0860`): `0x00000000` -> `boot_code_dma_addr` (enabled by `PVR_FW_HAS_BRN_63553` on 36-bit bus)
3. `ROGUE_CR_MTS_GARTEN_WRAPPER_CONFIG` (`0x0B50`): `0` (`IDLE_CTRL_META`).
4. `ROGUE_CR_MIPS_DEBUG_CONFIG` (`0x08C8`): `0`.

### 4.2 Identity VPN-as-PFN TLB and 32-Entry Remap Range Table

The MIPS32 core emits 32-bit physical addresses, while the SoC physical bus is 36 bits wide.
The firmware solves this using an identity VPN-as-PFN TLB scheme paired with the wrapper's 32-entry remap table:

1. Each of the 16 TLB entries `i` (`0..15`) maps an even/odd page pair (`EntryLo0`, `EntryLo1`).
2. `EntryLo0` and `EntryLo1` store the virtual page number itself as the PFN (`PFN = vaddr >> 12`), preserving the cache policy and `D/V/G/XI/RI` flags from the MIPS page table entry (PTE).
3. The MIPS core therefore emits the 32-bit virtual address on the internal MIPS bus.
4. The wrapper translates that 32-bit bus address to a 36-bit SoC physical address using `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0x0878`, 64-bit write-only register):
   - TLB entry `i` even page uses remap entry `i` (`0..15`).
   - TLB entry `i` odd page uses remap entry `i + 16` (`16..31`).

`ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0x0878`) bitfields:

| Bits | Field | Encoding |
|---|---|---|
| `[63:36]` | `ADDR_OUT` | `(phys_addr >> 12) << 36` (28-bit 4 KB PFN, supports up to 40-bit PA) |
| `[35:32]` | `OS_ID` | `0` for OSID 0 |
| `[31:12]` | `BASE_ADDR_IN` | `vaddr & 0xFFFFF000` (32-bit MIPS bus input base) |
| `[11]` | `TRUSTED` | `0` |
| `[10:7]` | `REGION_SIZE` | `0`=`4 KB`, `1`=`16 KB`, `2`=`64 KB`, `3`=`256 KB`, `4`=`1 MB`, `5`=`4 MB` |
| `[5:1]` | `ENTRY` | Remap table index `0..31` |
| `[0]` | `MODE_ENABLE` | `1` to enable, `0` to disable |

Read-back ordering constraint: after writing `ROGUE_CR_MIPS_ADDR_REMAP_RANGE_CONFIG` (`0x0878`), read `0x087C` (or the register bank) before executing `tlbwi` so the remap entry commits before memory access.

### 4.3 MIPS Page Table Entry (PTE) Format

The host populates 4096 32-bit PTEs at `0xCF00_0000..0xCF00_3FFF` for FW heap `0xC000_0000..0xC0FF_FFFF`.
PTE index for VA `addr`:

```
pte_index = (addr & 0x00FFFFFF) >> 12
```

32-bit PTE layout (for `phys_bus_width == 36`):

| Bits | Mask | Meaning |
|---|---|---|
| `[31]` | `0x80000000` | Read Inhibit (`RI`) |
| `[30]` | `0x40000000` | Execute Inhibit (`XI`) |
| `[29:6]` | `0x3FFFFFC0` | 24-bit physical PFN (`(dma_addr >> 12) << 6`, covers 36-bit PA) |
| `[5:3]` | `0x00000038` | Cache policy (`2` = uncached, `1` = write-through no-write-allocate) |
| `[2]` | `0x00000004` | Dirty (`D`) |
| `[1]` | `0x00000002` | Valid (`V`) |
| `[0]` | `0x00000001` | Global (`G`) |

Conversion from PTE to `ADDR_OUT` (bits `[63:36]` of `0x0878`):

```
phys_pfn_24 = (pte & 0x3FFFFFC0) >> 6
addr_out    = (u64)phys_pfn_24 << 36
```

Avoid mapping any MIPS bus address inside the sensitive fixed-remap range `0x1FC0_0000..0x1FC0_3FFF` (`ROGUE_MIPSFW_SENSITIVE_ADDR`). Because FW heap virtual addresses start at `0xC000_0000`, identity VPN-as-PFN addresses never collide with `0x1FC0_0000..0x1FC0_3FFF`.

---

## 5. Toolchain, Compiler Flags, and Linker Script Requirements

### 5.1 Compiler and Assembler Flags

Target compiler: `mipsel-linux-gnu-gcc` (freestanding C11, zero standard library, zero dynamic allocation).

Mandatory flags:
- `-march=mips32r2`
- `-mmicromips` (matches `BOOT_ISA_MODE_MICROMIPS`)
- `-EL` (little-endian)
- `-mabi=32` (O32 ABI)
- `-msoft-float` (no FPU on microAptiv firmware core)
- `-ffreestanding -nostdlib -fno-builtin`
- `-fno-pic -mno-abicalls` (static non-PIC code at fixed virtual addresses)
- `-G 0` (disable small-data `gp`-relative relocations unless explicitly configured)
- `-Os -Wall -Wextra -Werror`
- `-ffunction-sections -fdata-sections`

### 5.2 Linker Script Requirements

Target linker: `mipsel-linux-gnu-ld` with `-EL -nostdlib --gc-sections`.
Output format: `elf32-tradlittlemips`.
Entry point: `_start` at `0xBFC00000` (with bit 0 set in symbol value for microMIPS entry).

Required `MEMORY` regions and `PHDRS` (`PT_LOAD` segments):

| Region / Segment | Origin VA | Max Length | Input Sections | Backing Layout Entry |
|---|---:|---:|---|---|
| `BOOT` (`PT_LOAD`, `RX`) | `0xBFC00000` | `0x00001000` | `.boot.text` | `MIPS_BOOT_CODE` |
| `EXC` (`PT_LOAD`, `RX`) | `0x9FC02000` | `0x00001000` | `.exc.text` | `MIPS_EXCEPTIONS_CODE` |
| `TEXT` (`PT_LOAD`, `RX`) | `0xC0000000` | `0x00036000` | `.text.startup`, `.text*` | `MIPS_CODE` |
| `DATA` (`PT_LOAD`, `RW`) | `0xC0038000` | `0x00028000` | `.data*`, `.rodata*`, `.bss*` | `MIPS_PRIVATE_DATA` |

Linker script constraints:
1. Place `.boot.text` at `0xBFC00000` with size `<= 4096` bytes.
2. Place `.exc.text` at `0x9FC02000` with size `<= 4096` bytes. Vector offsets inside `.exc.text` must remain exact (`+0x000` TLB refill, `+0x180` general exception, `+0x400` HW0, `+0x500` HW1, `+0x600` HW2).
3. Place `.text` at `0xC0000000` with total size `<= 0x00036000` bytes.
4. Place `.data`, `.rodata`, and `.bss` starting at `0xC0038000`. Pin critical runtime state in the first 8 KB (`0xC0038000..0xC0039FFF`).
5. Discard `.MIPS.abiflags`, `.reginfo`, `.comment`, `.note*`, and `.eh_frame` so they do not generate extra `PT_LOAD` segments or confuse `pvr_fw_process_elf_command_stream()`.
6. Assert via `ASSERT()` in the linker script that no region overflows its `max_size`.
