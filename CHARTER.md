# LibreGPU Clean-Room Charter

LibreGPU implements a vendor-neutral GPU control-plane ABI, open-source GPU microcontroller firmware, and a unified Linux DRM driver.

## Two-Wall Clean-Room Mandate
1. **Wall A (Specification)** writes functional hardware register specs from public documentation and clean interoperability analysis.
2. **Audit Gate** verifies zero proprietary code, disassembly, or vendor headers exist in specifications.
3. **Wall B (Implementation)** writes original C and assembly solely from audited specifications and `include/libregpu/lgpu_abi.h`.
4. **Verification Gate** audits source code and runs host unit tests and live-silicon tests.

## Licensing
- Repository license: GNU General Public License v3.0 or later (`GPL-3.0-or-later`).
- Shared ABI headers (`include/libregpu/*.h`) and firmware sources may carry `SPDX-License-Identifier: GPL-2.0-only OR MIT` for Linux kernel and Mesa compatibility.
