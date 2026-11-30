# LibreGPU Clean-Room Provenance Ledger

This ledger records clean-room authorship, allowed reference sources, and verification milestones for the LibreGPU repository.

For the full per-milestone two-wall audit log of the drop-in PowerVR Rogue MIPS firmware (`firmware/powervr/rogue_mips_compat/`), see [`firmware/powervr/rogue_mips_compat/audit/provenance_ledger.md`](../firmware/powervr/rogue_mips_compat/audit/provenance_ledger.md).

## Allowed Reference Sources

All code in this repository derives solely from:
1. Original clean-room design (`spec/01_libregpu_abi.md`, `spec/02_desktop_composition.md`).
2. Public upstream open-source Linux kernel headers and drivers (`drivers/gpu/drm/imagination/`, dual-licensed `GPL-2.0-only OR MIT`).
3. Public upstream open-source Mesa 3D (`src/imagination/`, `MIT`).
4. Public MIPS32r2 / microMIPS32r2 ISA documentation.

No proprietary vendor firmware binary was disassembled, decompiled, or inspected.

## Vendor-Neutral Stack Provenance Log

| Date | Milestone / Commit | Artifacts | Sources Used | Verification |
| :--- | :--- | :--- | :--- | :--- |
| 2026-11-29 | ABI v1.0 (`7afa1d8`) | `include/libregpu/{lgpu_abi.h, lgpu_uapi.h}`, `spec/{01_libregpu_abi.md, 02_desktop_composition.md}`, `firmware/common/lgpu_core.{c,h}` | Original design | 14/14 core + compositor host unit tests |
| 2026-11-29 | PowerVR Backend (`7afa1d8`) | `firmware/powervr/rogue_mips/src/{pvr_boot.S, pvr_main.c, pvr_backend.c, pvr_hw_init.c, pvr_engines.c, pvr_hwr_irq.c}` | Upstream Linux `drivers/gpu/drm/imagination/` register definitions + MIPS32r2 ISA | 11/11 PVR engine + HWR/IRQ/TLB/telemetry host tests |
| 2026-11-29 | Linux DRM Driver (`7afa1d8`) | `linux/{libregpu_drv.c, lgpu_drv.h, transport/lgpu_pvr_mips.c}` | Upstream Linux DRM/GEM/PRIME/syncobj APIs + `pvr_fw_mips.c` boot registers | `W=1` arm64 build (0 warnings), live GICv3 IRQ `PING/PONG` (`0.057 ms`) |
| 2026-11-30 | End-to-End Mesa + MMU (`d412ca3`, `d39c612`) | `linux/transport/lgpu_pvr_mmu.c`, `mesa/imagination/winsys/libregpu/pvr_lgpu_winsys.{c,h}`, `pvr_backend.c`, `pvr_engines.c` | Upstream Linux `pvr_mmu.c` / `pvr_free_list.c` + Mesa `src/imagination/vulkan/winsys/` | 25/25 host tests, 7/7 live Vulkan engine tests (`T01`–`T07`) pixel-exact, 7/7 live benchmarks (`B01`–`B07`), 0 `dmesg` errors |
| 2026-11-30 | Unified Repo & Repro Builds (`65576f6`, `b891be4`) | `firmware/powervr/rogue_mips_compat/`, `VERSION`, `Dockerfile.repro`, `scripts/{verify_repro.sh, make_dist.sh}` | Merged audited `rogue_mips_compat` tree + deterministic build tooling | 82/82 host tests, `make verify-repro` bit-for-bit identical SHA-256 |
