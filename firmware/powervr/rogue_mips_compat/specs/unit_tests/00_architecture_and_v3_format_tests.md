# Milestone M0 Unit Test Specification: v3 Firmware Packager and Validator

**Status**: DRAFT (Pending Auditor Review)
**Parent Spec**: `specs/00_architecture_and_v3_format.md`
**Test Scope**: Host-side unit tests for the v3 firmware packager and binary validator.

---

## 1. Test Objectives

Verify that the host-side packager produces a valid `powervr/rogue_36.56.104.183_v1.fw` image that passes every validation check in mainline Linux `pvr_fw.c`, `pvr_fw_mips.c`, `pvr_fw_util.c`, and `pvr_device_info.c`.

Verify that the validator rejects malformed images with non-zero error codes.

---

## 2. Test Fixtures

Construct a synthetic minimal ELF32 little-endian MIPS32r2/microMIPS input binary containing four valid `PT_LOAD` segments:
- `BOOT`: `p_vaddr = 0xBFC00000`, `p_filesz = 64`, `p_memsz = 64`
- `EXC`: `p_vaddr = 0x9FC02000`, `p_filesz = 1600`, `p_memsz = 1600`
- `TEXT`: `p_vaddr = 0xC0000000`, `p_filesz = 8192`, `p_memsz = 8192`
- `DATA`: `p_vaddr = 0xC0038000`, `p_filesz = 512`, `p_memsz = 4096` (tests `p_memsz > p_filesz` BSS zeroing)

Run the packager on this fixture to generate a complete v3 firmware binary in memory or a temporary file.

---

## 3. Positive Test Cases (Valid v3 Image)

### T01: Container Size and Block Alignment
- **Check**: `file_size >= 4096` and `(file_size % 4096) == 0`.
- **Check**: Trailing bytes from `file_size - 4096 + 48 + 6 * 24` to `file_size` are all `0x00`.
- **Check**: Padding bytes between `elf_size` and `file_size - 4096 - device_info_size` are all `0x00`.

### T02: ELF32 microMIPS Header Validation
- **Check**: `e_ident[0..3] == {0x7F, 'E', 'L', 'F'}`.
- **Check**: `e_ident[EI_CLASS] == ELFCLASS32 (1)` and `e_ident[EI_DATA] == ELFDATA2LSB (1)`.
- **Check**: `e_type == ET_EXEC (2)` and `e_machine == EM_MIPS (8)`.
- **Check**: `(e_flags & 0x70000000) == 0x70000000` (`EF_MIPS_ARCH_32R2`) and `(e_flags & 0x02000000) != 0` (`EF_MIPS_MICROMIPS`).
- **Check**: Every `PT_LOAD` segment satisfies `p_memsz > 0`, `p_filesz <= p_memsz`, and `p_offset + p_filesz <= elf_size`.

### T03: `pvr_fw_info_header` Exact Field Validation
Read 48 bytes at `file_size - 4096`:
- **Check**: `info_version == 3`.
- **Check**: `header_len == 48`.
- **Check**: `layout_entry_num == 6` (`<= 8`).
- **Check**: `layout_entry_size == 24`.
- **Check**: `bvnc == 0x00240038006800B7ULL` (`36.56.104.183`).
- **Check**: `fw_page_size == 4096`.
- **Check**: `(flags & 0x1) == 0x1` (`PVR_FW_FLAGS_OPEN_SOURCE`).
- **Check**: `fw_version_major == 1`.
- **Check**: `device_info_size == 288`.
- **Check**: `padding == 0`.

### T04: Six MIPS `pvr_fw_layout_entry` Records
Read 6 × 24-byte entries at `file_size - 4096 + 48`:
- **Check**: All 6 required section IDs exist exactly once: `MIPS_CODE (4)`, `MIPS_EXCEPTIONS_CODE (5)`, `MIPS_BOOT_CODE (6)`, `MIPS_PRIVATE_DATA (7)`, `MIPS_BOOT_DATA (8)`, `MIPS_STACK (9)`.
- **Check**: `MIPS_CODE`, `MIPS_EXCEPTIONS_CODE`, `MIPS_BOOT_CODE` have `type == FW_CODE (1)`.
- **Check**: `MIPS_PRIVATE_DATA`, `MIPS_BOOT_DATA`, `MIPS_STACK` have `type == FW_DATA (2)`.
- **Check**: Exact `base_addr` values: `0xC0000000`, `0x9FC02000`, `0xBFC00000`, `0xC0038000`, `0xBFC01000`, `0xCF600000`.
- **Check**: For every entry: `alloc_size > 0`, `alloc_size <= max_size`, `(alloc_size % 4096) == 0`, `(alloc_offset % 4096) == 0`, and `base_addr + alloc_size > base_addr` (no `u32` overflow).
- **Check**: `FW_CODE` entries tile `code_obj` contiguously from offset `0`, and total `code_alloc_size <= 0x00038000` (no overlap with `data_obj` at `0xC0038000`).
- **Check**: `FW_DATA` entries tile `data_obj` contiguously from offset `0`, and `MIPS_PRIVATE_DATA.alloc_size >= 0x2000`.

### T05: Simulated Mainline ELF Loader (`pvr_fw_process_elf_command_stream`)
Simulate mainline `pvr_fw_find_mmu_segment()` and `pvr_fw_process_elf_command_stream()` on the generated image:
- **Check**: Allocate zeroed `code_buf[code_alloc_size]` and `data_buf[data_alloc_size]`.
- **Check**: Every `PT_LOAD` segment resolves to a single layout entry with status `0`.
- **Check**: Copied bytes in `code_buf` and `data_buf` match the fixture payload at `alloc_offset + (p_vaddr - base_addr)`.
- **Check**: Trailing `p_memsz - p_filesz` bytes in `DATA` are `0x00`.

### T06: `device_info` Blob Header, Bitmasks, and Feature Parameters
Read 288 bytes at `file_size - 4096 - 288`:
- **Check**: `brn_mask_size == 1`, `ern_mask_size == 1`, `feature_mask_size == 2`, `feature_param_size == 28`.
- **Check**: `32 + (brn_mask_size + ern_mask_size + feature_mask_size + feature_param_size) * 8 == device_info_size`.
- **Check**: `brn_mask[0] == 0x0000000000000201ULL` and `(brn_mask[0] & (~0ULL << 12)) == 0`.
- **Check**: `ern_mask[0] == 0x00000000000000F5ULL` and `(ern_mask[0] & (~0ULL << 8)) == 0`.
- **Check**: `feature_mask[0] == 0x92D9FF57F9BF7CDBULL`.
- **Check**: `feature_mask[1] == 0x000000000000001DULL` and `(feature_mask[1] & (~0ULL << (71 - 64))) == 0`.
- **Check**: Simulate mainline `pvr_device_info_set_features()` bit-walk from `0` to `70`:
  - Count of valued set bits equals `28` (`feature_param_size`).
  - `has_mips == true`, `has_meta == false`, `has_riscv_fw_processor == false`.
  - `phys_bus_width == 36`, `virtual_address_space_bits == 40`, `slc_cache_line_size_bits == 512`, `slc_size_in_kilobytes == 16`, `num_clusters == 1`, `num_isp_ipp_pipes == 6`, `num_raster_pipes == 1`, `common_store_size_in_dwords == 19456`, `isp_max_tiles_in_flight == 6`, `isp_samples_per_pixel == 1`, `max_partitions == 12`, `usc_min_output_registers_per_pix == 2`, `tile_size_x == 16`, `tile_size_y == 16`, `layout_mars == 1`.

---

## 4. Negative Test Cases (Validator Must Reject)

Mutate a valid generated v3 image one field at a time and verify the validator returns failure:

| Test ID | Mutation | Expected Result |
|---|---|---|
| **T07** | Truncate file by 1 byte (`file_size % 4096 != 0`) | Reject (`-EINVAL`) |
| **T08** | Set `info_version = 2` | Reject (`-EINVAL`) |
| **T09** | Clear `PVR_FW_FLAGS_OPEN_SOURCE` (`flags = 0`) | Reject (`-EINVAL`) |
| **T10** | Set `fw_version_major = 0` or `fw_version_major = 2` | Reject (`-EINVAL`) |
| **T11** | Set `bvnc = 0x00240034006800B6ULL` (`36.52.104.182`) | Reject (`-EINVAL`) |
| **T12** | Set `layout_entry_num = 9` (`> 8`) | Reject (`-EINVAL`) |
| **T13** | Set `MIPS_BOOT_CODE.alloc_offset = 0x1004` (not 4 KB aligned) | Reject (`-EINVAL`) |
| **T14** | Set `MIPS_CODE.alloc_size = 0x00038000` (causes `code_obj` to overlap `0xC0038000`) | Reject (`-EINVAL`) |
| **T15** | Set `PT_LOAD` segment `p_vaddr = 0xC0037000, p_memsz = 0x2000` (straddles `MIPS_CODE` boundary) | Reject (`-EINVAL`) |
| **T16** | Set `feature_param_size = 27` (one fewer than valued feature bit count) | Reject (`-EINVAL`) |
| **T17** | Set unsupported feature bit `71` in `feature_mask[1]` | Reject (`-EINVAL`) |
| **T18** | Set `phys_bus_width` param to `32` (`<= 32` rejected by `pvr_mips_wrapper_init()`) | Reject (`-EINVAL`) |
