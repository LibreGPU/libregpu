# LibreGPU — Vendor-Neutral GPU Control Plane

LibreGPU defines a thin, vendor-neutral control-plane ABI between host OS drivers and GPU microcontrollers for 2D, 3D, Compute, and Vulkan workloads.

## Architecture

- **Thin Neutral Control Plane** ([`lgpu_abi.h`](include/libregpu/lgpu_abi.h)): Standardizes host-to-MCU command rings, completion/fault event rings, 64-bit timeline fences, VM/MMU binding, TLB invalidation, power management, and 2D/3D/Compute job submission.
- **Native Shaders & State**: Mesa compiles SPIR-V / NIR into native GPU shaders and pipeline descriptors, preserving full hardware performance without duplicating compilers on the MCU.
- **Unified Linux DRM Driver** (`linux/`): Shares GEM memory management, VM/MMU tracking, `dma_fence` / `drm_syncobj`, and UAPI across all GPUs. Only a tiny per-family transport shim handles MCU boot and doorbells.

## Repository Layout

```text
spec/                 Vendor-neutral control-plane ABI specifications
include/libregpu/     Shared C ABI headers (firmware, Linux DRM, Mesa)
firmware/             Open-source GPU MCU firmware backends
  powervr/rogue_mips/ PowerVR Rogue MIPS (BXM-4-64 MC1, BVNC 36.56.104.183)
linux/                Unified Linux DRM kernel driver + transport shims
tests/                Host ABI/unit tests and live-silicon test suites
```

## Quick Start

```bash
make test
```

## Related Repositories

- [`LibreGPU/libregpu-vendor`](https://github.com/LibreGPU/libregpu-vendor): Drop-in firmware implementing existing upstream Linux DRM vendor ABIs.

## License

Licensed under the GNU General Public License v3.0 or later (`GPL-3.0-or-later`). See [`LICENSE`](LICENSE).
Shared ABI headers in `include/libregpu/` are dual-licensed `GPL-2.0-only OR MIT`.
