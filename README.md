# LibreGPU — Vendor-Neutral GPU Control Plane

LibreGPU defines a thin, vendor-neutral control-plane ABI between host OS drivers and GPU microcontrollers for 2D, 3D, Compute, and Vulkan workloads.

## Architecture

- **Thin Neutral Control Plane** ([`lgpu_abi.h`](include/libregpu/lgpu_abi.h)): Standardizes host-to-MCU command rings, completion/fault event rings, 64-bit timeline fences, VM/MMU binding, TLB invalidation, power management, and 2D/3D/Compute job submission.
- **Native Shaders & State**: Mesa compiles SPIR-V / NIR into native GPU shaders and pipeline descriptors, preserving full hardware performance without duplicating compilers on the MCU.
- **Unified Linux DRM Driver** (`linux/`): Shares GEM memory management, VM/MMU tracking, `dma_fence` / `drm_syncobj`, and UAPI across all GPUs. Only a tiny per-family transport shim handles MCU boot and doorbells.

## Repository Layout

```text
spec/                         Vendor-neutral control-plane ABI specifications
include/libregpu/             Shared C ABI headers (firmware, Linux DRM, Mesa)
firmware/
  common/                     Shared vendor-neutral MCU scheduler & ring core
  powervr/rogue_mips/         Vendor-neutral PowerVR Rogue MIPS firmware (libregpu_rogue_<bvnc>.bin)
  powervr/rogue_mips_compat/  Drop-in upstream-ABI PowerVR Rogue MIPS firmware (rogue_<bvnc>_v1.fw)
linux/                        Unified vendor-neutral Linux DRM driver (libregpu.ko)
mesa/                         Mesa winsys/libregpu backend
tests/                        Host ABI/unit tests
```

## Quick Start

```bash
make                # Build both vendor-neutral and vendor-compatible firmwares
make firmware-neutral
make firmware-compat
make test           # Run all 82 host tests (25 vendor-neutral + 57 vendor-compatible)
make verify-repro   # Verify bit-for-bit reproducible builds
make dist           # Package release binaries, SHA256SUMS, and WHENCE.snippet
```

See [`docs/VERSIONING_AND_REPRODUCIBLE_BUILDS.md`](docs/VERSIONING_AND_REPRODUCIBLE_BUILDS.md) for versioning rules, container builds, and the `linux-firmware` release checklist.

## Clean-Room Provenance

- Charter: [`CHARTER.md`](CHARTER.md)
- Top-level provenance ledger: [`audit/provenance_ledger.md`](audit/provenance_ledger.md)
- Drop-in PowerVR firmware two-wall audit ledger: [`firmware/powervr/rogue_mips_compat/audit/provenance_ledger.md`](firmware/powervr/rogue_mips_compat/audit/provenance_ledger.md)

## License

Licensed under the GNU General Public License v3.0 or later (`GPL-3.0-or-later`). See [`LICENSE`](LICENSE).
Shared ABI headers in `include/libregpu/` are dual-licensed `GPL-2.0-only OR MIT`.
