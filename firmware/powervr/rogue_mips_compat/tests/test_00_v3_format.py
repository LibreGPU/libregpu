# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""
Host unit tests for Milestone M0 (T01-T18).
Implements specs/unit_tests/00_architecture_and_v3_format_tests.md.
"""

import errno
import pathlib
import struct
import sys

import pytest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]
BUILD_DIR = REPO_ROOT / "build"
sys.path.insert(0, str(BUILD_DIR))

import pack_v3_fw as pvr  # noqa: E402


def build_synthetic_elf() -> tuple[bytes, dict[str, bytes]]:
    """Build the synthetic minimal ELF32 MIPS32r2/microMIPS test fixture."""
    payloads = {
        "BOOT": bytes((i * 3 + 1) & 0xFF for i in range(64)),
        "EXC": bytes((i * 5 + 7) & 0xFF for i in range(1600)),
        "TEXT": bytes((i * 11 + 13) & 0xFF for i in range(8192)),
        "DATA": bytes((i * 17 + 19) & 0xFF for i in range(512)),
    }

    ehdr_size = struct.calcsize(pvr.ELF32_EHDR_FMT)
    phdr_size = struct.calcsize(pvr.ELF32_PHDR_FMT)
    phnum = 4
    phoff = ehdr_size

    off_boot = phoff + phnum * phdr_size
    off_exc = off_boot + len(payloads["BOOT"])
    off_text = off_exc + len(payloads["EXC"])
    off_data = off_text + len(payloads["TEXT"])

    e_ident = (
        pvr.ELF_MAGIC
        + bytes([pvr.ELFCLASS32, pvr.ELFDATA2LSB, 1])
        + bytes(9)
    )
    e_flags = pvr.EF_MIPS_ARCH_32R2 | pvr.EF_MIPS_MICROMIPS | 0x00001001
    ehdr = struct.pack(
        pvr.ELF32_EHDR_FMT,
        e_ident,
        pvr.ET_EXEC,
        pvr.EM_MIPS,
        1,
        0xBFC00001,
        phoff,
        0,
        e_flags,
        ehdr_size,
        phdr_size,
        phnum,
        0,
        0,
        0,
    )

    phdrs = b"".join([
        struct.pack(pvr.ELF32_PHDR_FMT, pvr.PT_LOAD, off_boot, 0xBFC00000, 0xBFC00000, 64, 64, 5, 4),
        struct.pack(pvr.ELF32_PHDR_FMT, pvr.PT_LOAD, off_exc, 0x9FC02000, 0x9FC02000, 1600, 1600, 5, 4),
        struct.pack(pvr.ELF32_PHDR_FMT, pvr.PT_LOAD, off_text, 0xC0000000, 0xC0000000, 8192, 8192, 5, 4),
        struct.pack(pvr.ELF32_PHDR_FMT, pvr.PT_LOAD, off_data, 0xC0038000, 0xC0038000, 512, 4096, 6, 4),
    ])

    elf_bytes = ehdr + phdrs + payloads["BOOT"] + payloads["EXC"] + payloads["TEXT"] + payloads["DATA"]
    return elf_bytes, payloads


@pytest.fixture()
def fixture_image():
    elf_bytes, payloads = build_synthetic_elf()
    fw_bytes = pvr.pack_v3_firmware(elf_bytes, fw_version_minor=1, fw_version_build=1)
    return elf_bytes, payloads, fw_bytes


# ---------------------------------------------------------------------------
# Positive Test Cases (T01 - T06)
# ---------------------------------------------------------------------------


def test_t01_container_size_and_block_alignment(fixture_image):
    elf_bytes, _, fw_bytes = fixture_image
    file_size = len(fw_bytes)

    assert file_size >= 4096
    assert (file_size % 4096) == 0

    hdr_offset = file_size - 4096
    table_end = hdr_offset + 48 + 6 * 24
    assert all(b == 0x00 for b in fw_bytes[table_end:file_size])

    devinfo_offset = hdr_offset - pvr.DEVINFO_SIZE
    assert all(b == 0x00 for b in fw_bytes[len(elf_bytes):devinfo_offset])


def test_t02_elf32_micromips_header_validation(fixture_image):
    elf_bytes, _, fw_bytes = fixture_image
    (
        e_ident,
        e_type,
        e_machine,
        _e_version,
        _e_entry,
        e_phoff,
        _e_shoff,
        e_flags,
        _e_ehsize,
        e_phentsize,
        e_phnum,
        _e_shentsize,
        _e_shnum,
        _e_shstrndx,
    ) = struct.unpack_from(pvr.ELF32_EHDR_FMT, fw_bytes, 0)

    assert e_ident[0:4] == b"\x7fELF"
    assert e_ident[4] == pvr.ELFCLASS32
    assert e_ident[5] == pvr.ELFDATA2LSB
    assert e_type == pvr.ET_EXEC
    assert e_machine == pvr.EM_MIPS
    # Use 0xF0000000 mask for EF_MIPS_ARCH per provenance_ledger.md.
    assert (e_flags & 0xF0000000) == 0x70000000
    assert (e_flags & 0x02000000) != 0

    pt_load_count = 0
    for i in range(e_phnum):
        seg = pvr.ElfSegment(*struct.unpack_from(pvr.ELF32_PHDR_FMT, fw_bytes, e_phoff + i * e_phentsize))
        if seg.p_type == pvr.PT_LOAD:
            pt_load_count += 1
            assert seg.p_memsz > 0
            assert seg.p_filesz <= seg.p_memsz
            assert seg.p_offset + seg.p_filesz <= len(elf_bytes)
    assert pt_load_count == 4


def test_t03_pvr_fw_info_header_exact_fields(fixture_image):
    _, _, fw_bytes = fixture_image
    hdr_offset = len(fw_bytes) - 4096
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
        _fw_version_build,
        device_info_size,
        padding,
    ) = struct.unpack_from(pvr.FW_INFO_HDR_FMT, fw_bytes, hdr_offset)

    assert info_version == 3
    assert header_len == 48
    assert layout_entry_num == 6
    assert layout_entry_num <= 8
    assert layout_entry_size == 24
    assert bvnc == 0x00240038006800B7
    assert fw_page_size == 4096
    assert (flags & 0x1) == 0x1
    assert fw_version_major == 1
    assert fw_version_minor == 1
    assert device_info_size == 288
    assert padding == 0


def test_t04_six_mips_layout_entries(fixture_image):
    _, _, fw_bytes = fixture_image
    table_off = len(fw_bytes) - 4096 + 48
    entries = [
        pvr.LayoutEntry(*struct.unpack_from(pvr.FW_LAYOUT_ENTRY_FMT, fw_bytes, table_off + i * 24))
        for i in range(6)
    ]

    by_id = {e.section_id: e for e in entries}
    assert set(by_id.keys()) == {
        pvr.MIPS_CODE,
        pvr.MIPS_EXCEPTIONS_CODE,
        pvr.MIPS_BOOT_CODE,
        pvr.MIPS_PRIVATE_DATA,
        pvr.MIPS_BOOT_DATA,
        pvr.MIPS_STACK,
    }

    for sid in (pvr.MIPS_CODE, pvr.MIPS_EXCEPTIONS_CODE, pvr.MIPS_BOOT_CODE):
        assert by_id[sid].section_type == pvr.FW_CODE
    for sid in (pvr.MIPS_PRIVATE_DATA, pvr.MIPS_BOOT_DATA, pvr.MIPS_STACK):
        assert by_id[sid].section_type == pvr.FW_DATA

    assert by_id[pvr.MIPS_CODE].base_addr == 0xC0000000
    assert by_id[pvr.MIPS_EXCEPTIONS_CODE].base_addr == 0x9FC02000
    assert by_id[pvr.MIPS_BOOT_CODE].base_addr == 0xBFC00000
    assert by_id[pvr.MIPS_PRIVATE_DATA].base_addr == 0xC0038000
    assert by_id[pvr.MIPS_BOOT_DATA].base_addr == 0xBFC01000
    assert by_id[pvr.MIPS_STACK].base_addr == 0xCF600000

    for e in entries:
        assert e.alloc_size > 0
        assert e.alloc_size <= e.max_size
        assert (e.alloc_size % 4096) == 0
        assert (e.alloc_offset % 4096) == 0
        assert ((e.base_addr + e.alloc_size) & 0xFFFFFFFF) > e.base_addr

    code_entries = sorted((e for e in entries if e.section_type == pvr.FW_CODE), key=lambda x: x.alloc_offset)
    code_cursor = 0
    for e in code_entries:
        assert e.alloc_offset == code_cursor
        code_cursor += e.alloc_size
    assert code_cursor <= 0x00038000

    data_entries = sorted((e for e in entries if e.section_type == pvr.FW_DATA), key=lambda x: x.alloc_offset)
    data_cursor = 0
    for e in data_entries:
        assert e.alloc_offset == data_cursor
        data_cursor += e.alloc_size
    assert by_id[pvr.MIPS_PRIVATE_DATA].alloc_size >= 0x2000


def test_t05_simulated_mainline_elf_loader(fixture_image):
    elf_bytes, payloads, fw_bytes = fixture_image
    res = pvr.validate_v3_firmware(fw_bytes, elf_size=len(elf_bytes))
    by_id = {e.section_id: e for e in res.layout}

    boot_off = by_id[pvr.MIPS_BOOT_CODE].alloc_offset
    exc_off = by_id[pvr.MIPS_EXCEPTIONS_CODE].alloc_offset
    text_off = by_id[pvr.MIPS_CODE].alloc_offset
    data_off = by_id[pvr.MIPS_PRIVATE_DATA].alloc_offset

    assert res.code_buf[boot_off : boot_off + 64] == payloads["BOOT"]
    assert res.code_buf[exc_off : exc_off + 1600] == payloads["EXC"]
    assert res.code_buf[text_off : text_off + 8192] == payloads["TEXT"]
    assert res.data_buf[data_off : data_off + 512] == payloads["DATA"]
    # Trailing p_memsz - p_filesz (4096 - 512) bytes in DATA must be 0x00.
    assert res.data_buf[data_off + 512 : data_off + 4096] == bytes(4096 - 512)


def test_t06_device_info_blob_and_feature_params(fixture_image):
    elf_bytes, _, fw_bytes = fixture_image
    devinfo_off = len(fw_bytes) - 4096 - 288
    blob = fw_bytes[devinfo_off : devinfo_off + 288]

    brn_sz, ern_sz, feat_sz, param_sz = struct.unpack_from(pvr.FW_DEVINFO_HDR_FMT, blob, 0)
    assert brn_sz == 1
    assert ern_sz == 1
    assert feat_sz == 2
    assert param_sz == 28
    assert 32 + (brn_sz + ern_sz + feat_sz + param_sz) * 8 == 288

    res = pvr.validate_v3_firmware(fw_bytes, elf_size=len(elf_bytes))
    di = res.device_info

    assert di.brn_mask[0] == 0x0000000000000201
    assert (di.brn_mask[0] & (~0 << 12 & 0xFFFFFFFFFFFFFFFF)) == 0
    assert di.ern_mask[0] == 0x00000000000000F5
    assert (di.ern_mask[0] & (~0 << 8 & 0xFFFFFFFFFFFFFFFF)) == 0
    assert di.feature_mask[0] == 0x92D9FF57F9BF7CDB
    assert di.feature_mask[1] == 0x000000000000001D
    assert (di.feature_mask[1] & (~0 << (71 - 64) & 0xFFFFFFFFFFFFFFFF)) == 0

    assert len(di.feature_params) == 28
    assert pvr.FEAT_MIPS in di.feature_bits
    assert pvr.FEAT_META not in di.feature_bits
    assert pvr.FEAT_RISCV_FW_PROCESSOR not in di.feature_bits

    p = di.feature_params
    assert p[pvr.FEAT_PHYS_BUS_WIDTH] == 36
    assert p[pvr.FEAT_VIRTUAL_ADDRESS_SPACE_BITS] == 40
    assert p[pvr.FEAT_SLC_CACHE_LINE_SIZE_BITS] == 512
    assert p[pvr.FEAT_SLC_SIZE_IN_KILOBYTES] == 16
    assert p[pvr.FEAT_NUM_CLUSTERS] == 1
    assert p[pvr.FEAT_NUM_ISP_IPP_PIPES] == 6
    assert p[pvr.FEAT_NUM_RASTER_PIPES] == 1
    assert p[pvr.FEAT_COMMON_STORE_SIZE_IN_DWORDS] == 19456
    assert p[pvr.FEAT_ISP_MAX_TILES_IN_FLIGHT] == 6
    assert p[pvr.FEAT_ISP_SAMPLES_PER_PIXEL] == 1
    assert p[pvr.FEAT_MAX_PARTITIONS] == 12
    assert p[pvr.FEAT_USC_MIN_OUTPUT_REGISTERS_PER_PIX] == 2
    assert p[pvr.FEAT_TILE_SIZE_X] == 16
    assert p[pvr.FEAT_TILE_SIZE_Y] == 16
    assert p[pvr.FEAT_LAYOUT_MARS] == 1


# ---------------------------------------------------------------------------
# Negative Test Cases (T07 - T18)
# ---------------------------------------------------------------------------


def _assert_rejected(mutated: bytes) -> None:
    with pytest.raises(pvr.FirmwareValidationError) as exc_info:
        pvr.validate_v3_firmware(mutated)
    assert exc_info.value.errno == -errno.EINVAL


def test_t07_reject_truncated_file(fixture_image):
    _, _, fw_bytes = fixture_image
    _assert_rejected(fw_bytes[:-1])


def test_t08_reject_wrong_info_version(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    hdr_off = len(buf) - 4096
    struct.pack_into("<I", buf, hdr_off + 0, 2)
    _assert_rejected(bytes(buf))


def test_t09_reject_missing_open_source_flag(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    hdr_off = len(buf) - 4096
    struct.pack_into("<I", buf, hdr_off + 28, 0)
    _assert_rejected(bytes(buf))


def test_t10_reject_invalid_fw_version_major(fixture_image):
    _, _, fw_bytes = fixture_image
    hdr_off = len(fw_bytes) - 4096
    for bad_major in (0, 2):
        buf = bytearray(fw_bytes)
        struct.pack_into("<H", buf, hdr_off + 32, bad_major)
        _assert_rejected(bytes(buf))


def test_t11_reject_wrong_bvnc(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    hdr_off = len(buf) - 4096
    struct.pack_into("<Q", buf, hdr_off + 16, 0x00240034006800B6)
    _assert_rejected(bytes(buf))


def test_t12_reject_too_many_layout_entries(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    hdr_off = len(buf) - 4096
    struct.pack_into("<I", buf, hdr_off + 8, 9)
    _assert_rejected(bytes(buf))


def test_t13_reject_unaligned_alloc_offset(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    # MIPS_BOOT_CODE is entry index 2; alloc_offset is at offset 20 within the 24-byte entry.
    entry_off = len(buf) - 4096 + 48 + 2 * 24
    struct.pack_into("<I", buf, entry_off + 20, 0x1004)
    _assert_rejected(bytes(buf))


def test_t14_reject_code_obj_overlap(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    # MIPS_CODE is entry index 0; alloc_size is at offset 16.
    entry_off = len(buf) - 4096 + 48
    struct.pack_into("<I", buf, entry_off + 16, 0x00038000)
    _assert_rejected(bytes(buf))


def test_t15_reject_pt_load_straddling_boundary(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    # TEXT is PT_LOAD index 2; p_vaddr is at offset 8, p_memsz is at offset 20.
    phdr_off = struct.calcsize(pvr.ELF32_EHDR_FMT) + 2 * struct.calcsize(pvr.ELF32_PHDR_FMT)
    struct.pack_into("<I", buf, phdr_off + 8, 0xC0037000)
    struct.pack_into("<I", buf, phdr_off + 16, 0x2000)
    struct.pack_into("<I", buf, phdr_off + 20, 0x2000)
    _assert_rejected(bytes(buf))


def test_t16_reject_feature_param_count_mismatch(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    devinfo_off = len(buf) - 4096 - 288
    # feature_param_size is u64 at offset 24 inside device_info header.
    struct.pack_into("<Q", buf, devinfo_off + 24, 27)
    _assert_rejected(bytes(buf))


def test_t17_reject_unsupported_feature_bit_71(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    devinfo_off = len(buf) - 4096 - 288
    # feature_mask[1] is u64 at offset 56 inside device_info blob.
    old_val = struct.unpack_from("<Q", buf, devinfo_off + 56)[0]
    struct.pack_into("<Q", buf, devinfo_off + 56, old_val | (1 << (71 - 64)))
    _assert_rejected(bytes(buf))


def test_t18_reject_phys_bus_width_32(fixture_image):
    _, _, fw_bytes = fixture_image
    buf = bytearray(fw_bytes)
    devinfo_off = len(buf) - 4096 - 288
    # phys_bus_width is param index 15 (offset 64 + 15 * 8 = 184 inside device_info blob).
    struct.pack_into("<Q", buf, devinfo_off + 64 + 15 * 8, 32)
    _assert_rejected(bytes(buf))


# ---------------------------------------------------------------------------
# End-to-End Check on Built M0 Firmware Artifact
# ---------------------------------------------------------------------------


def test_built_m0_firmware_artifact():
    fw_path = BUILD_DIR / "rogue_36.56.104.183_v1.fw"
    elf_path = BUILD_DIR / "open_rgx_fw.elf"
    assert fw_path.is_file(), f"Missing built firmware: {fw_path}"
    assert elf_path.is_file(), f"Missing built ELF: {elf_path}"

    fw_bytes = fw_path.read_bytes()
    elf_bytes = elf_path.read_bytes()
    res = pvr.validate_v3_firmware(fw_bytes, elf_size=len(elf_bytes))
    assert res.header["bvnc"] == pvr.BVNC_36_56_104_183
    assert res.header["fw_version_minor"] == 1
    assert len(res.segments) == 4
