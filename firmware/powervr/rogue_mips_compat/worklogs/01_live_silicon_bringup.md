# Live Silicon Bring-Up Worklog — `open-rgx-fw` on Allwinner A733 (Orange Pi 4 Pro)

- **Date**: 2026-11-27
- **Target Hardware**: Orange Pi 4 Pro (Allwinner A733 `sun60iw2`, IMG PowerVR BXM-4-64 MC1, BVNC `36.56.104.183`)
- **Host Kernel**: Mainline Linux `7.4.0-rc4-next-20261125+` (`drivers/gpu/drm/imagination/powervr.ko`, 3 lines added for BVNC `36.56.104.183`)
- **Firmware**: `open-rgx-fw` (`GPL-2.0-only OR MIT`, 100% clean-room audited, `rogue_36.56.104.183_v1.fw`, 176 KB)

## Live Verification Summary

1. **Cold Boot & Mainline Driver Probe**:
   - `powervr 1800000.gpu: [drm] loaded firmware powervr/rogue_36.56.104.183_v1.fw`
   - `powervr 1800000.gpu: [drm] FW version v1.0 (build 1 OS)`
   - `[drm] Initialized powervr 1.1.0 for 1800000.gpu on minor 0`
   - Created `/dev/dri/card0` and `/dev/dri/renderD128` with native 36-bit DMA and zero Allwinner wrapper/SMC quirks.
2. **Runtime PM Suspend & Resume**:
   - Auto-suspended cleanly (`suspended` via KCCB `POW_FORCED_IDLE` + `POW_OFF` + `pvr_fw_stop()`) and resumed cleanly (`active` via `pvr_fw_start()` + `open-rgx-fw` reboot).
3. **End-to-End DRM UAPI + CDM Compute Stress Test (`10/10` PASS)**:
   - Each run opened `/dev/dri/renderD128`, queried `GPU_INFO`/`RUNTIME_INFO`/`HEAP_INFO`, created a VM context, mapped a CDM control stream BO (`STREAM_TERMINATE`) + PDS BO (`PDS_HALT`), created a compute context, submitted a CDM job via `DRM_IOCTL_PVR_SUBMIT_JOBS`, waited on `DRM_IOCTL_SYNCOBJ_WAIT`, and destroyed all contexts/BOs.
   - Result: **10/10 consecutive runs PASSED** in **0.13–0.55 ms** (0.13–0.17 ms warm), zero MMU faults, zero kernel warnings, 124 GIC SPI 63 GPU interrupts.

## Bugs Found & Fixed via Clean-Room Workflow During Live Bring-Up

All four fixes went through the full Wall A (`gpu-explainer`) -> `gpu-auditor` -> Wall B (`gpu-implementer`) -> `gpu-auditor` pipeline and are logged in `cleanroom-gpu/audit/provenance_ledger.md`:

1. **Cold-boot `CR_SOFT_RESET` hang** (`specs/01_boot_and_init.md`, `src/init.c`): Cold boot on MC1 skips `CR_SOFT_RESET`/`CR_SOFT_RESET2` (host `pvr_fw_start()` already pulses soft-reset).
2. **Static compute context PDS registers** (`specs/05_cdm_compute.md`, `src/fw_abi.h`, `src/cdm.c`): Loaded `CR_CDM_CONTEXT_PDS0/1`, `CR_CDM_TERMINATE_PDS/1`, and `CR_CDM_CONTEXT_LOAD_PDS0` from `struct fw_computecontext` (`+152`).
3. **Global PDS/USC execution base registers** (`specs/01_boot_and_init.md`, `specs/04_power_and_hwr.md`, `src/init.c`, `src/power_hwr.c`): Programmed `CR_PDS_EXEC_BASE` (`0xCFA00610`) and `CR_USC_CODE_BASE_{VERTEX,PIXEL,CDM}` (`0xCFA04008/4010/4028`) from `sysinit` during boot and after HWR reset.
4. **CDM start vs. resume register swap** (`specs/05_cdm_compute.md`, `src/fw_abi.h`, `src/cdm.c`): Fixed fresh CDM kick to pulse `CR_CDM_START` (`0xCFA00478 = 1`) instead of `CR_CDM_RESUME` (`0x0490`), and mapped `CR_CDM_CONTEXT_STATE_BASE` (`0x0498`) and `CR_TPU_TAG_CDM_CTRL` (`0x1858`).
5. **MIPS dynamic TLB/D-cache flush & BIF `CAT_BASE` reuse** (`specs/03_mmu_and_bif.md`, `src/tlb.c`, `src/mmu_bif.c`): Added `.exc.text` `fw_mips_tlb_flush_dynamic(true)` on `KCCB_CMD_MMUCACHE` and SLC+BIF MMU invalidation on every new `CAT_BASE` slot assignment.

## Build, Tests & Staged Artifacts

- **Host & ELF Verification**: `make -C cleanroom-gpu/build test` — **56/56 tests PASS**, zero warnings (`-Wall -Wextra -Werror`), zero `libgcc` dependencies.
- **Section Sizes**: `.boot.text` `0x568` B, `.exc.text` `0x73C` B, `.text` `0x198C` B, `.data+.bss` `0x34C` B.
- **Staged Files**: `/srv/tftp/orangepi4pro/pvr/{Image,sun60i-a733-orangepi-4-pro.dtb,rogue_36.56.104.183_v1.fw,powervr.ko,drm_exec.ko,drm_gpuvm.ko,drm_shmem_helper.ko,gpu-sched.ko}`.
- **Armbian Kernel Patches**: `patch/kernel/archive/sun60iw2-7.3/0052..0056*.patch` synced with live-verified `sun55i-pck600.c` and A733 DTS fixes.


## On-Screen 3D Vulkan HDMI Verification (2026-11-28)

### Test Stack
- **Board**: Orange Pi 4 Pro (Allwinner A733 / `sun60iw2`, PowerVR BXM-4-64 MC1, BVNC `36.56.104.183`).
- **Kernel**: Mainline Linux `7.4.0-rc4-next-20261125+` (`test-a733-drm-powervr`: A733 DE3.5 + DW-HDMI 2.0 `sun4i-drm` + A733 `powervr` + GMAC0).
- **Userspace**: Upstream Mesa `27.0.0-devel` (`libvulkan_powervr_mesa.so`, `VK_KHR_display` on `/dev/dri/card0` `1920x1080@60Hz` HDMI + `/dev/dri/renderD128`).
- **Workload**: 3D perspective-projected spinning RGB cube (`vk_hdmi_cube`, 12 triangles, push-constant MVP, `VK_PRESENT_MODE_FIFO_KHR`).

### Head-to-Head Results

| Firmware | Version | Cold Run (180 frames) | Warm Run | Kernel Faults / Errors |
|---|---|---|---|---|
| **Clean-room `open-rgx-fw`** (`GPL-2.0-only OR MIT`) | `v1.0 (build 1 OS)` | **180/180 in 3.17s (56.7 FPS)** | **300/300 in 5.01s (59.8 FPS)** | **0** |
| Vendor staging binary (`rogue_36.56.104.183_v1.fw`) | `v1.1 (build 6976702 OS)` | **180/180 in 5.18s (34.7 FPS)** | **180/180 in 3.00s (60.1 FPS)** | **0** |

### Clean-Room 3D Bring-Up Fixes (All Audited `PASS` in `provenance_ledger.md`)
1. **M6-rev2/rev3**: Corrected `VDM_START` (`0x0400`), PM context control (`0x03D0`), freelist enable (`0x02B0 = 3`), GEOM/FRAG MLIST bases (`0x02D8`/`0x02E0`), `FIRSTKICK` VHEAP/PM stack init pulses (`0x0248`/`0x0258`/`0x0290`/`0x0198`), `GEOM` TPC flush (`0x0C50`) + PM ctx 0 store, PPP/TE/RTA offsets (`0x0C68..0x0D20`), static VDM store/resume tasks, and `ISP_START_RENDER` (`0xCFA00F00`).
2. **M1-rev4/rev5**: Added global 3D pipeline init (`fw_gpu_hw_init()`: dust cluster enable `0xCFA00050 = 1`, initial SLC/BIF/BIFPM invalidations, PDS/USC/PPP/TE/PM/BIFPM/ISP/PBE/TPU/MCU global registers, top-level init pulse) and `BIFPM_CTRL_INVAL` in `fw_pm_load_context()`.
3. **M6-rev6**: Separated Local FL (`0x0200..0x0398`) vs Global FL (`0x2078..0x20D0`) per-context register banks.
4. **M6-rev7**: Swapped `CR_EVENT_PIXEL_PDS_DATA` (`0x0620`) and `CR_EVENT_PIXEL_PDS_INFO` (`0x0628`).
5. **M6-rev8/rev9/rev10**: Added `fw_pm_store_freelists()`, `PM_3D_MEM_FREE` (`0x100`) + `0x18` event synchronization, PM 3D deallocation enable (`0xCFA00388 = 1`), and bit 40 (`0x00000101_00010100ULL`) in `0xCFA003D0` for FRAG ALIST ctx 1 MMU page deallocation + PM ctx 1 save-back.
6. **M7-rev2**: Added MIPS `di`/`mtc0 Status` critical sections (`fw_irq_save`/`fw_irq_restore`) around `fw_sched_*` and tail `fw_sched_on_ufo_update()` in `fw_bg_dispatch()` to eliminate `BGCTX`/`INTCTX` lost wakeups.

### Uncapped 1080p GPU+FW Benchmark (`vk_bench_cube 1000 nopresent`, 1920x1080 `B8G8R8A8`)
`sun4i-drm` KMS exposes only `VK_PRESENT_MODE_FIFO_KHR` (`2`), capping on-screen presentation at `60.0 FPS`. Disabling `vkQueuePresentKHR` (`nopresent`, still waiting on `vkWaitForFences` every frame) measures raw 1080p GPU + firmware throughput:

| Firmware | On-Screen (`FIFO`, 300 frames) | Uncapped 1080p (`nopresent`, 1000 frames) | Avg Frame Time |
|---|---|---|---|
| **Clean-room `open-rgx-fw`** | **60.0 FPS** (`5.00s`) | **272.6 FPS** (`3.67s`) | **3.67 ms** |
| Vendor staging binary (`v1.1 build 6976702 OS`) | **60.0 FPS** (`5.00s`) | **146.9 FPS** (`6.81s`) | **6.81 ms** |

### Per-DM Cache Flush Fix & Visual Verification (M6-rev11, 2026-11-29)
- Visual HDMI inspection caught frame jitter on `open-rgx-fw` caused by missing GPU cache flush to DRAM before host UFO signaling (non-coherent `sun4i-drm` scanout).
- Added `fw_caches_flushinval_dm(dm)` (USC + PDS + TPU/MCU + `fw_soc_barrier()` + SLC DM flush/inval to DRAM) on `GEOM`, `FRAG`/`TQ_3D`, and `CDM` completions (audited `PASS` in `provenance_ledger.md`, 56/56 tests passing).
- **Verified visually on 1920x1080 HDMI**: smooth, jitter-free **60.0 FPS** (`300 frames in 5.00s`); uncapped 1080p (`nopresent`, 1000 frames) = **246.3 FPS** (`4.06 ms/frame`, **1.68× faster** than vendor's `146.9 FPS` / `6.81 ms/frame`).
