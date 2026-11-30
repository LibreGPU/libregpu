#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""
Clean-room v3 firmware packager and validator for open-rgx-fw.
Targets PowerVR Rogue BXM-4-64 MC1 (BVNC 36.56.104.183) and mainline Linux
drivers/gpu/drm/imagination/ (PVR_FW_INFO_VERSION = 3).
"""

import argparse
import errno
import struct
import sys
from dataclasses import dataclass
from typing import Dict, List, Optional, Tuple

# Container and header constants (from pvr_fw_info.h and spec Section 2).
FW_BLOCK_SIZE = 4096
PVR_FW_INFO_VERSION = 3
PVR_FW_INFO_HEADER_SIZE = 48
PVR_FW_LAYOUT_ENTRY_SIZE = 24
PVR_FW_INFO_MAX_NUM_ENTRIES = 8
PVR_FW_FLAGS_OPEN_SOURCE = 1 << 0
PVR_FW_VERSION_MAJOR = 1

BVNC_36_56_104_183 = (36 << 48) | (56 << 32) | (104 << 16) | 183

# enum pvr_fw_section_id
MIPS_CODE = 4
MIPS_EXCEPTIONS_CODE = 5
MIPS_BOOT_CODE = 6
MIPS_PRIVATE_DATA = 7
MIPS_BOOT_DATA = 8
MIPS_STACK = 9

# enum pvr_fw_section_type
FW_NONE = 0
FW_CODE = 1
FW_DATA = 2

# ELF32 constants
ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFDATA2LSB = 1
ET_EXEC = 2
EM_MIPS = 8
PT_LOAD = 1
EF_MIPS_ARCH_MASK = 0xF0000000
EF_MIPS_ARCH_32R2 = 0x70000000
EF_MIPS_MICROMIPS = 0x02000000

# Limits from pvr_rogue_fwif_dev_info.h
PVR_FW_HAS_BRN_MAX = 12
PVR_FW_HAS_ERN_MAX = 8
PVR_FW_HAS_FEATURE_MAX = 71

# Feature enum indices used in validation and parameter extraction.
FEAT_CDM_CONTROL_STREAM_FORMAT = 1
FEAT_COMMON_STORE_SIZE_IN_DWORDS = 3
FEAT_FBCDC = 10
FEAT_FBCDC_ALGORITHM = 11
FEAT_FBCDC_ARCHITECTURE = 12
FEAT_FBC_MAX_DEFAULT_DESCRIPTORS = 13
FEAT_FBC_MAX_LARGE_DESCRIPTORS = 14
FEAT_ISP_MAX_TILES_IN_FLIGHT = 20
FEAT_ISP_SAMPLES_PER_PIXEL = 21
FEAT_LAYOUT_MARS = 23
FEAT_MAX_PARTITIONS = 24
FEAT_META = 25
FEAT_META_COREMEM_SIZE = 26
FEAT_MIPS = 27
FEAT_NUM_CLUSTERS = 28
FEAT_NUM_ISP_IPP_PIPES = 29
FEAT_NUM_OSIDS = 30
FEAT_NUM_RASTER_PIPES = 31
FEAT_PHYS_BUS_WIDTH = 36
FEAT_RISCV_FW_PROCESSOR = 37
FEAT_SIMPLE_PARAMETER_FORMAT_VERSION = 42
FEAT_SLC_BANKS = 43
FEAT_SLC_CACHE_LINE_SIZE_BITS = 44
FEAT_SLC_SIZE_IN_KILOBYTES = 46
FEAT_TILE_SIZE_X = 51
FEAT_TILE_SIZE_Y = 52
FEAT_USC_MIN_OUTPUT_REGISTERS_PER_PIX = 57
FEAT_VIRTUAL_ADDRESS_SPACE_BITS = 60
FEAT_XE_ARCHITECTURE = 63
FEAT_XPU_MAX_REGBANKS_ADDR_WIDTH = 66
FEAT_XPU_MAX_SLAVES = 67
FEAT_XPU_REGISTER_BROADCAST = 68

# Set of all valued (non-boolean) feature enum indices in pvr_rogue_fwif_dev_info.h.
VALUED_FEATURE_BITS = frozenset({
    FEAT_CDM_CONTROL_STREAM_FORMAT,
    FEAT_COMMON_STORE_SIZE_IN_DWORDS,
    FEAT_FBCDC,
    FEAT_FBCDC_ALGORITHM,
    FEAT_FBCDC_ARCHITECTURE,
    FEAT_FBC_MAX_DEFAULT_DESCRIPTORS,
    FEAT_FBC_MAX_LARGE_DESCRIPTORS,
    FEAT_ISP_MAX_TILES_IN_FLIGHT,
    FEAT_ISP_SAMPLES_PER_PIXEL,
    FEAT_LAYOUT_MARS,
    FEAT_MAX_PARTITIONS,
    FEAT_META_COREMEM_SIZE,
    FEAT_NUM_CLUSTERS,
    FEAT_NUM_ISP_IPP_PIPES,
    FEAT_NUM_OSIDS,
    FEAT_NUM_RASTER_PIPES,
    FEAT_PHYS_BUS_WIDTH,
    FEAT_SIMPLE_PARAMETER_FORMAT_VERSION,
    FEAT_SLC_BANKS,
    FEAT_SLC_CACHE_LINE_SIZE_BITS,
    FEAT_SLC_SIZE_IN_KILOBYTES,
    FEAT_TILE_SIZE_X,
    FEAT_TILE_SIZE_Y,
    FEAT_USC_MIN_OUTPUT_REGISTERS_PER_PIX,
    FEAT_VIRTUAL_ADDRESS_SPACE_BITS,
    FEAT_XE_ARCHITECTURE,
    FEAT_XPU_MAX_REGBANKS_ADDR_WIDTH,
    FEAT_XPU_MAX_SLAVES,
    FEAT_XPU_REGISTER_BROADCAST,
})

# Target 36.56.104.183 device_info constants (spec Section 2.5).
DEVINFO_BRN_MASK = (0x0000000000000201,)
DEVINFO_ERN_MASK = (0x00000000000000F5,)
DEVINFO_FEATURE_MASK = (0x92D9FF57F9BF7CDB, 0x000000000000001D)
DEVINFO_FEATURE_PARAMS = (
    (FEAT_CDM_CONTROL_STREAM_FORMAT, 1),
    (FEAT_COMMON_STORE_SIZE_IN_DWORDS, 19456),
    (FEAT_FBCDC, 50),
    (FEAT_FBCDC_ALGORITHM, 50),
    (FEAT_FBCDC_ARCHITECTURE, 7),
    (FEAT_FBC_MAX_DEFAULT_DESCRIPTORS, 0),
    (FEAT_FBC_MAX_LARGE_DESCRIPTORS, 0),
    (FEAT_ISP_MAX_TILES_IN_FLIGHT, 6),
    (FEAT_ISP_SAMPLES_PER_PIXEL, 1),
    (FEAT_LAYOUT_MARS, 1),
    (FEAT_MAX_PARTITIONS, 12),
    (FEAT_NUM_CLUSTERS, 1),
    (FEAT_NUM_ISP_IPP_PIPES, 6),
    (FEAT_NUM_OSIDS, 8),
    (FEAT_NUM_RASTER_PIPES, 1),
    (FEAT_PHYS_BUS_WIDTH, 36),
    (FEAT_SIMPLE_PARAMETER_FORMAT_VERSION, 2),
    (FEAT_SLC_BANKS, 1),
    (FEAT_SLC_CACHE_LINE_SIZE_BITS, 512),
    (FEAT_SLC_SIZE_IN_KILOBYTES, 16),
    (FEAT_TILE_SIZE_X, 16),
    (FEAT_TILE_SIZE_Y, 16),
    (FEAT_USC_MIN_OUTPUT_REGISTERS_PER_PIX, 2),
    (FEAT_VIRTUAL_ADDRESS_SPACE_BITS, 40),
    (FEAT_XE_ARCHITECTURE, 1),
    (FEAT_XPU_MAX_REGBANKS_ADDR_WIDTH, 19),
    (FEAT_XPU_MAX_SLAVES, 3),
    (FEAT_XPU_REGISTER_BROADCAST, 1),
)
DEVINFO_SIZE = 288

# Struct formats (little-endian).
ELF32_EHDR_FMT = "<16sHHIIIIIHHHHHH"
ELF32_PHDR_FMT = "<IIIIIIII"
FW_INFO_HDR_FMT = "<IIIIQIIHHIII"
FW_LAYOUT_ENTRY_FMT = "<IIIIII"
FW_DEVINFO_HDR_FMT = "<QQQQ"

# Layout table fixed specifications for BVNC 36.56.104.183.
MIPS_LAYOUT_SPEC = {
    MIPS_CODE: (FW_CODE, 0xC0000000, 0x00036000),
    MIPS_EXCEPTIONS_CODE: (FW_CODE, 0x9FC02000, 0x00001000),
    MIPS_BOOT_CODE: (FW_CODE, 0xBFC00000, 0x00001000),
    MIPS_PRIVATE_DATA: (FW_DATA, 0xC0038000, 0x00028000),
    MIPS_BOOT_DATA: (FW_DATA, 0xBFC01000, 0x00001000),
    MIPS_STACK: (FW_DATA, 0xCF600000, 0x00001000),
}
MIPS_DATA_HEAP_OFFSET = 0x00038000
MIPS_PRIVATE_DATA_MIN_ALLOC = 0x00002000


class FirmwareValidationError(ValueError):
    """Raised when a v3 firmware image fails validation."""

    def __init__(self, message: str, err: int = -errno.EINVAL) -> None:
        super().__init__(message)
        self.errno = err


@dataclass
class ElfSegment:
    p_type: int
    p_offset: int
    p_vaddr: int
    p_paddr: int
    p_filesz: int
    p_memsz: int
    p_flags: int
    p_align: int


@dataclass
class LayoutEntry:
    section_id: int
    section_type: int
    base_addr: int
    max_size: int
    alloc_size: int
    alloc_offset: int


@dataclass
class ParsedDeviceInfo:
    brn_mask: Tuple[int, ...]
    ern_mask: Tuple[int, ...]
    feature_mask: Tuple[int, ...]
    feature_params: Dict[int, int]
    feature_bits: frozenset


@dataclass
class ValidationResult:
    header: Dict[str, int]
    layout: List[LayoutEntry]
    segments: List[ElfSegment]
    device_info: ParsedDeviceInfo
    code_buf: bytearray
    data_buf: bytearray


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def parse_elf32(elf_bytes: bytes, max_elf_size: Optional[int] = None) -> Tuple[Dict[str, int], List[ElfSegment]]:
    """Parse and validate an ELF32 little-endian MIPS32r2/microMIPS executable."""
    limit = len(elf_bytes) if max_elf_size is None else max_elf_size
    if limit < struct.calcsize(ELF32_EHDR_FMT):
        raise FirmwareValidationError("ELF32 header truncated")

    (
        e_ident,
        e_type,
        e_machine,
        e_version,
        e_entry,
        e_phoff,
        e_shoff,
        e_flags,
        e_ehsize,
        e_phentsize,
        e_phnum,
        e_shentsize,
        e_shnum,
        e_shstrndx,
    ) = struct.unpack_from(ELF32_EHDR_FMT, elf_bytes, 0)

    if e_ident[0:4] != ELF_MAGIC:
        raise FirmwareValidationError("Invalid ELF magic")
    if e_ident[4] != ELFCLASS32:
        raise FirmwareValidationError(f"Expected ELFCLASS32 (1), got {e_ident[4]}")
    if e_ident[5] != ELFDATA2LSB:
        raise FirmwareValidationError(f"Expected ELFDATA2LSB (1), got {e_ident[5]}")
    if e_type != ET_EXEC:
        raise FirmwareValidationError(f"Expected ET_EXEC (2), got {e_type}")
    if e_machine != EM_MIPS:
        raise FirmwareValidationError(f"Expected EM_MIPS (8), got {e_machine}")
    if (e_flags & EF_MIPS_ARCH_MASK) != EF_MIPS_ARCH_32R2:
        raise FirmwareValidationError(f"Expected EF_MIPS_ARCH_32R2, got e_flags={e_flags:#x}")
    if (e_flags & EF_MIPS_MICROMIPS) == 0:
        raise FirmwareValidationError(f"Expected EF_MIPS_MICROMIPS, got e_flags={e_flags:#x}")
    if e_phentsize != struct.calcsize(ELF32_PHDR_FMT):
        raise FirmwareValidationError(f"Unexpected e_phentsize={e_phentsize}")
    if e_phoff + e_phnum * e_phentsize > limit:
        raise FirmwareValidationError("ELF program header table exceeds ELF bounds")

    segments: List[ElfSegment] = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        seg = ElfSegment(*struct.unpack_from(ELF32_PHDR_FMT, elf_bytes, off))
        if seg.p_type != PT_LOAD:
            continue
        if seg.p_memsz == 0:
            raise FirmwareValidationError(f"PT_LOAD[{i}] has p_memsz == 0")
        if seg.p_filesz > seg.p_memsz:
            raise FirmwareValidationError(f"PT_LOAD[{i}] has p_filesz > p_memsz")
        if seg.p_offset + seg.p_filesz > limit:
            raise FirmwareValidationError(f"PT_LOAD[{i}] exceeds ELF file bounds")
        segments.append(seg)

    if not segments:
        raise FirmwareValidationError("ELF contains no PT_LOAD segments")

    hdr = {
        "e_type": e_type,
        "e_machine": e_machine,
        "e_version": e_version,
        "e_entry": e_entry,
        "e_phoff": e_phoff,
        "e_flags": e_flags,
        "e_phnum": e_phnum,
    }
    return hdr, segments


def build_device_info_blob() -> bytes:
    """Build the 288-byte device_info binary blob for BVNC 36.56.104.183."""
    hdr = struct.pack(
        FW_DEVINFO_HDR_FMT,
        len(DEVINFO_BRN_MASK),
        len(DEVINFO_ERN_MASK),
        len(DEVINFO_FEATURE_MASK),
        len(DEVINFO_FEATURE_PARAMS),
    )
    brn = struct.pack(f"<{len(DEVINFO_BRN_MASK)}Q", *DEVINFO_BRN_MASK)
    ern = struct.pack(f"<{len(DEVINFO_ERN_MASK)}Q", *DEVINFO_ERN_MASK)
    feat = struct.pack(f"<{len(DEVINFO_FEATURE_MASK)}Q", *DEVINFO_FEATURE_MASK)
    params = struct.pack(
        f"<{len(DEVINFO_FEATURE_PARAMS)}Q",
        *(val for _, val in DEVINFO_FEATURE_PARAMS),
    )
    blob = hdr + brn + ern + feat + params
    assert len(blob) == DEVINFO_SIZE
    return blob


def compute_layout_entries(segments: List[ElfSegment]) -> List[LayoutEntry]:
    """Compute the 6 MIPS layout entries sized to fit the input ELF PT_LOAD segments."""
    code_end = 0
    data_end = 0

    for seg in segments:
        seg_start = seg.p_vaddr
        seg_end = seg.p_vaddr + seg.p_memsz
        if seg_end <= seg_start or seg_end > 0x100000000:
            raise FirmwareValidationError(f"Segment VA overflow: {seg_start:#x}+{seg.p_memsz:#x}")

        if 0xBFC00000 <= seg_start and seg_end <= 0xBFC01000:
            continue  # MIPS_BOOT_CODE
        elif 0x9FC02000 <= seg_start and seg_end <= 0x9FC03000:
            continue  # MIPS_EXCEPTIONS_CODE
        elif 0xC0000000 <= seg_start and seg_end <= 0xC0036000:
            code_end = max(code_end, seg_end - 0xC0000000)
        elif 0xC0038000 <= seg_start and seg_end <= 0xC0060000:
            data_end = max(data_end, seg_end - 0xC0038000)
        elif 0xBFC01000 <= seg_start < 0xBFC02000 or 0xCF600000 <= seg_start < 0xCF601000:
            raise FirmwareValidationError(
                f"PT_LOAD must not target MIPS_BOOT_DATA or MIPS_STACK: {seg_start:#x}"
            )
        else:
            raise FirmwareValidationError(
                f"PT_LOAD segment [{seg_start:#x}, {seg_end:#x}) outside valid MIPS layout regions"
            )

    code_sz = max(FW_BLOCK_SIZE, align_up(code_end, FW_BLOCK_SIZE))
    if code_sz > 0x00036000:
        raise FirmwareValidationError(f"MIPS_CODE alloc_size {code_sz:#x} exceeds 0x36000")

    data_sz = max(MIPS_PRIVATE_DATA_MIN_ALLOC, align_up(data_end, FW_BLOCK_SIZE))
    if data_sz > 0x00028000:
        raise FirmwareValidationError(f"MIPS_PRIVATE_DATA alloc_size {data_sz:#x} exceeds 0x28000")

    return [
        LayoutEntry(MIPS_CODE, FW_CODE, 0xC0000000, 0x00036000, code_sz, 0x00000000),
        LayoutEntry(MIPS_EXCEPTIONS_CODE, FW_CODE, 0x9FC02000, 0x00001000, 0x00001000, code_sz),
        LayoutEntry(MIPS_BOOT_CODE, FW_CODE, 0xBFC00000, 0x00001000, 0x00001000, code_sz + 0x1000),
        LayoutEntry(MIPS_PRIVATE_DATA, FW_DATA, 0xC0038000, 0x00028000, data_sz, 0x00000000),
        LayoutEntry(MIPS_BOOT_DATA, FW_DATA, 0xBFC01000, 0x00001000, 0x00001000, data_sz),
        LayoutEntry(MIPS_STACK, FW_DATA, 0xCF600000, 0x00001000, 0x00001000, data_sz + 0x1000),
    ]


def pack_v3_firmware(
    elf_bytes: bytes,
    fw_version_minor: int = 1,
    fw_version_build: int = 1,
) -> bytes:
    """Package a validated ELF32 microMIPS binary into a v3 PowerVR firmware image."""
    _, segments = parse_elf32(elf_bytes)
    layout = compute_layout_entries(segments)
    device_info = build_device_info_blob()

    min_prefix = len(elf_bytes) + len(device_info)
    file_size = align_up(min_prefix, FW_BLOCK_SIZE) + FW_BLOCK_SIZE
    pad_size = (file_size - FW_BLOCK_SIZE - len(device_info)) - len(elf_bytes)

    header = struct.pack(
        FW_INFO_HDR_FMT,
        PVR_FW_INFO_VERSION,
        PVR_FW_INFO_HEADER_SIZE,
        len(layout),
        PVR_FW_LAYOUT_ENTRY_SIZE,
        BVNC_36_56_104_183,
        FW_BLOCK_SIZE,
        PVR_FW_FLAGS_OPEN_SOURCE,
        PVR_FW_VERSION_MAJOR,
        fw_version_minor,
        fw_version_build,
        len(device_info),
        0,
    )
    assert len(header) == PVR_FW_INFO_HEADER_SIZE

    layout_bytes = b"".join(
        struct.pack(
            FW_LAYOUT_ENTRY_FMT,
            e.section_id,
            e.section_type,
            e.base_addr,
            e.max_size,
            e.alloc_size,
            e.alloc_offset,
        )
        for e in layout
    )
    trailer_pad = b"\x00" * (FW_BLOCK_SIZE - len(header) - len(layout_bytes))

    fw_image = elf_bytes + (b"\x00" * pad_size) + device_info + header + layout_bytes + trailer_pad
    assert len(fw_image) == file_size
    return fw_image


def parse_and_validate_device_info(blob: bytes) -> ParsedDeviceInfo:
    """Parse and validate a v3 device_info blob per mainline pvr_device_info.c."""
    if len(blob) < 32:
        raise FirmwareValidationError("device_info blob smaller than 32-byte header")

    brn_sz, ern_sz, feat_sz, param_sz = struct.unpack_from(FW_DEVINFO_HDR_FMT, blob, 0)
    expected_len = 32 + (brn_sz + ern_sz + feat_sz + param_sz) * 8
    if expected_len != len(blob):
        raise FirmwareValidationError(
            f"device_info size mismatch: header implies {expected_len}, actual {len(blob)}"
        )

    offset = 32
    brn_mask = struct.unpack_from(f"<{brn_sz}Q", blob, offset)
    offset += brn_sz * 8
    ern_mask = struct.unpack_from(f"<{ern_sz}Q", blob, offset)
    offset += ern_sz * 8
    feature_mask = struct.unpack_from(f"<{feat_sz}Q", blob, offset)
    offset += feat_sz * 8
    raw_params = struct.unpack_from(f"<{param_sz}Q", blob, offset)

    # Check no unsupported bits are set in BRN, ERN, or feature masks.
    for word_idx, word in enumerate(brn_mask):
        for bit in range(64):
            if (word & (1 << bit)) and (word_idx * 64 + bit >= PVR_FW_HAS_BRN_MAX):
                raise FirmwareValidationError(f"Unsupported BRN bit {word_idx * 64 + bit}")

    for word_idx, word in enumerate(ern_mask):
        for bit in range(64):
            if (word & (1 << bit)) and (word_idx * 64 + bit >= PVR_FW_HAS_ERN_MAX):
                raise FirmwareValidationError(f"Unsupported ERN bit {word_idx * 64 + bit}")

    set_features = set()
    for word_idx, word in enumerate(feature_mask):
        for bit in range(64):
            if word & (1 << bit):
                feat_id = word_idx * 64 + bit
                if feat_id >= PVR_FW_HAS_FEATURE_MAX:
                    raise FirmwareValidationError(f"Unsupported feature bit {feat_id}")
                set_features.add(feat_id)

    # Walk feature bits 0..70 in ascending order and map valued features to params.
    valued_set = sorted(f for f in set_features if f in VALUED_FEATURE_BITS)
    if len(valued_set) != param_sz:
        raise FirmwareValidationError(
            f"Valued feature count ({len(valued_set)}) != feature_param_size ({param_sz})"
        )

    feature_params = dict(zip(valued_set, raw_params))

    # Validate processor identity and physical bus width (mainline pvr_mips_wrapper_init).
    if FEAT_MIPS not in set_features:
        raise FirmwareValidationError("PVR_FW_HAS_FEATURE_MIPS not set")
    if FEAT_META in set_features or FEAT_RISCV_FW_PROCESSOR in set_features:
        raise FirmwareValidationError("Conflicting processor feature flags set")
    phys_bus_width = feature_params.get(FEAT_PHYS_BUS_WIDTH, 0)
    if phys_bus_width <= 32:
        raise FirmwareValidationError(f"phys_bus_width={phys_bus_width} must be > 32 for MIPS")

    return ParsedDeviceInfo(
        brn_mask=brn_mask,
        ern_mask=ern_mask,
        feature_mask=feature_mask,
        feature_params=feature_params,
        feature_bits=frozenset(set_features),
    )


def validate_v3_firmware(
    fw_bytes: bytes,
    expected_bvnc: int = BVNC_36_56_104_183,
    elf_size: Optional[int] = None,
) -> ValidationResult:
    """Validate a complete v3 firmware image against mainline drm/imagination rules."""
    file_size = len(fw_bytes)
    if file_size < FW_BLOCK_SIZE or (file_size % FW_BLOCK_SIZE) != 0:
        raise FirmwareValidationError(
            f"Invalid file_size={file_size}: must be >= 4096 and 4 KB aligned"
        )

    hdr_offset = file_size - FW_BLOCK_SIZE
    (
        info_version,
        header_len,
        layout_entry_num,
        layout_entry_size,
        bvnc,
        fw_page_size,
        flags,
        fw_version_major,
        fw_version_minor,
        fw_version_build,
        device_info_size,
        padding,
    ) = struct.unpack_from(FW_INFO_HDR_FMT, fw_bytes, hdr_offset)

    if info_version != PVR_FW_INFO_VERSION:
        raise FirmwareValidationError(f"Invalid info_version={info_version}, expected 3")
    if header_len != PVR_FW_INFO_HEADER_SIZE:
        raise FirmwareValidationError(f"Invalid header_len={header_len}, expected 48")
    if layout_entry_num == 0 or layout_entry_num > PVR_FW_INFO_MAX_NUM_ENTRIES:
        raise FirmwareValidationError(f"Invalid layout_entry_num={layout_entry_num}")
    if layout_entry_size != PVR_FW_LAYOUT_ENTRY_SIZE:
        raise FirmwareValidationError(f"Invalid layout_entry_size={layout_entry_size}, expected 24")
    if bvnc != expected_bvnc:
        raise FirmwareValidationError(f"BVNC mismatch: got {bvnc:#018x}, expected {expected_bvnc:#018x}")
    if fw_page_size != FW_BLOCK_SIZE:
        raise FirmwareValidationError(f"Invalid fw_page_size={fw_page_size}, expected 4096")
    if (flags & PVR_FW_FLAGS_OPEN_SOURCE) == 0:
        raise FirmwareValidationError("PVR_FW_FLAGS_OPEN_SOURCE flag not set")
    if fw_version_major != PVR_FW_VERSION_MAJOR:
        raise FirmwareValidationError(f"Invalid fw_version_major={fw_version_major}, expected 1")
    if padding != 0:
        raise FirmwareValidationError(f"Header padding must be 0, got {padding:#x}")
    if device_info_size == 0 or device_info_size > hdr_offset:
        raise FirmwareValidationError(f"Invalid device_info_size={device_info_size}")

    # Verify trailing bytes in the final 4 KB block are zero.
    table_end = hdr_offset + header_len + layout_entry_num * layout_entry_size
    if table_end > file_size:
        raise FirmwareValidationError("Layout table overflows 4 KB info block")
    if any(b != 0 for b in fw_bytes[table_end:file_size]):
        raise FirmwareValidationError("Non-zero trailing padding after layout table")

    # Verify padding between ELF and device_info if elf_size was supplied.
    devinfo_offset = hdr_offset - device_info_size
    if elf_size is not None:
        if elf_size > devinfo_offset:
            raise FirmwareValidationError("ELF overlaps device_info blob")
        if any(b != 0 for b in fw_bytes[elf_size:devinfo_offset]):
            raise FirmwareValidationError("Non-zero padding between ELF and device_info")

    # Parse and validate layout table entries.
    layout: List[LayoutEntry] = []
    seen_ids = set()
    for i in range(layout_entry_num):
        off = hdr_offset + header_len + i * layout_entry_size
        entry = LayoutEntry(*struct.unpack_from(FW_LAYOUT_ENTRY_FMT, fw_bytes, off))
        if entry.section_id in seen_ids:
            raise FirmwareValidationError(f"Duplicate layout section id {entry.section_id}")
        seen_ids.add(entry.section_id)
        if entry.section_id not in MIPS_LAYOUT_SPEC:
            raise FirmwareValidationError(f"Unexpected layout section id {entry.section_id}")

        exp_type, exp_base, exp_max = MIPS_LAYOUT_SPEC[entry.section_id]
        if entry.section_type != exp_type:
            raise FirmwareValidationError(f"Section {entry.section_id} wrong type {entry.section_type}")
        if entry.base_addr != exp_base:
            raise FirmwareValidationError(
                f"Section {entry.section_id} wrong base_addr {entry.base_addr:#x}"
            )
        if entry.max_size != exp_max:
            raise FirmwareValidationError(
                f"Section {entry.section_id} wrong max_size {entry.max_size:#x}"
            )
        if entry.alloc_size == 0 or entry.alloc_size > entry.max_size:
            raise FirmwareValidationError(
                f"Section {entry.section_id} invalid alloc_size {entry.alloc_size:#x}"
            )
        if (entry.alloc_size % FW_BLOCK_SIZE) != 0:
            raise FirmwareValidationError(
                f"Section {entry.section_id} alloc_size not 4 KB aligned: {entry.alloc_size:#x}"
            )
        if (entry.alloc_offset % FW_BLOCK_SIZE) != 0:
            raise FirmwareValidationError(
                f"Section {entry.section_id} alloc_offset not 4 KB aligned: {entry.alloc_offset:#x}"
            )
        if entry.base_addr + entry.alloc_size > 0xFFFFFFFF or (
            (entry.base_addr + entry.alloc_size) & 0xFFFFFFFF
        ) <= entry.base_addr:
            raise FirmwareValidationError(f"Section {entry.section_id} u32 address overflow")
        layout.append(entry)

    if seen_ids != set(MIPS_LAYOUT_SPEC.keys()):
        raise FirmwareValidationError("Missing required MIPS layout entries")

    # Verify contiguous tiling for FW_CODE and FW_DATA backing objects.
    code_entries = sorted((e for e in layout if e.section_type == FW_CODE), key=lambda e: e.alloc_offset)
    data_entries = sorted((e for e in layout if e.section_type == FW_DATA), key=lambda e: e.alloc_offset)

    code_cursor = 0
    for e in code_entries:
        if e.alloc_offset != code_cursor:
            raise FirmwareValidationError(
                f"FW_CODE gap/overlap at section {e.section_id}: offset {e.alloc_offset:#x} != {code_cursor:#x}"
            )
        code_cursor += e.alloc_size
    if code_cursor > MIPS_DATA_HEAP_OFFSET:
        raise FirmwareValidationError(
            f"Total FW_CODE alloc_size {code_cursor:#x} overlaps FW_DATA at {MIPS_DATA_HEAP_OFFSET:#x}"
        )

    data_cursor = 0
    for e in data_entries:
        if e.alloc_offset != data_cursor:
            raise FirmwareValidationError(
                f"FW_DATA gap/overlap at section {e.section_id}: offset {e.alloc_offset:#x} != {data_cursor:#x}"
            )
        data_cursor += e.alloc_size

    priv_data = next(e for e in layout if e.section_id == MIPS_PRIVATE_DATA)
    if priv_data.alloc_size < MIPS_PRIVATE_DATA_MIN_ALLOC:
        raise FirmwareValidationError(
            f"MIPS_PRIVATE_DATA alloc_size {priv_data.alloc_size:#x} < {MIPS_PRIVATE_DATA_MIN_ALLOC:#x}"
        )

    # Validate device_info blob.
    devinfo = parse_and_validate_device_info(fw_bytes[devinfo_offset:hdr_offset])

    # Parse ELF32 and simulate mainline pvr_fw_process_elf_command_stream().
    _, segments = parse_elf32(fw_bytes, max_elf_size=devinfo_offset)
    code_buf = bytearray(code_cursor)
    data_buf = bytearray(data_cursor)

    for seg in segments:
        matches = [
            e
            for e in layout
            if seg.p_vaddr >= e.base_addr and (seg.p_vaddr + seg.p_memsz) <= (e.base_addr + e.alloc_size)
        ]
        if len(matches) != 1:
            raise FirmwareValidationError(
                f"PT_LOAD [{seg.p_vaddr:#x}, {seg.p_vaddr + seg.p_memsz:#x}) "
                f"matched {len(matches)} layout entries"
            )
        entry = matches[0]
        if entry.section_id in (MIPS_BOOT_DATA, MIPS_STACK):
            raise FirmwareValidationError(
                f"PT_LOAD must not target section {entry.section_id}"
            )
        dst_buf = code_buf if entry.section_type == FW_CODE else data_buf
        dst_off = entry.alloc_offset + (seg.p_vaddr - entry.base_addr)
        dst_buf[dst_off : dst_off + seg.p_filesz] = fw_bytes[seg.p_offset : seg.p_offset + seg.p_filesz]
        if seg.p_memsz > seg.p_filesz:
            dst_buf[dst_off + seg.p_filesz : dst_off + seg.p_memsz] = bytes(seg.p_memsz - seg.p_filesz)

    header_dict = {
        "info_version": info_version,
        "header_len": header_len,
        "layout_entry_num": layout_entry_num,
        "layout_entry_size": layout_entry_size,
        "bvnc": bvnc,
        "fw_page_size": fw_page_size,
        "flags": flags,
        "fw_version_major": fw_version_major,
        "fw_version_minor": fw_version_minor,
        "fw_version_build": fw_version_build,
        "device_info_size": device_info_size,
        "padding": padding,
    }
    return ValidationResult(
        header=header_dict,
        layout=layout,
        segments=segments,
        device_info=devinfo,
        code_buf=code_buf,
        data_buf=data_buf,
    )


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Pack and validate open-rgx-fw v3 firmware images.")
    parser.add_argument("input_elf", help="Input ELF32 microMIPS binary")
    parser.add_argument("output_fw", help="Output v3 firmware file")
    parser.add_argument("--minor", type=int, default=1, help="Firmware minor version")
    parser.add_argument("--build", type=int, default=1, help="Firmware build number")
    args = parser.parse_args(argv)

    with open(args.input_elf, "rb") as f:
        elf_bytes = f.read()

    fw_bytes = pack_v3_firmware(elf_bytes, fw_version_minor=args.minor, fw_version_build=args.build)
    validate_v3_firmware(fw_bytes, elf_size=len(elf_bytes))

    with open(args.output_fw, "wb") as f:
        f.write(fw_bytes)

    return 0


if __name__ == "__main__":
    sys.exit(main())
