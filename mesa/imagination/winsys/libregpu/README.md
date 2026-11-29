# LibreGPU Winsys for Mesa Imagination

This directory provides the `winsys/libregpu` backend for Mesa's `imagination` Vulkan driver (`libvulkan_powervr_mesa.so`).
It maps `struct pvr_winsys_ops` to the LibreGPU `DRM_IOCTL_LGPU_*` UAPI in `libregpu.ko`.

## Files

- `pvr_lgpu_winsys.h`: Public entry point `pvr_lgpu_winsys_create()` and `lgpu_winsys_info` helpers.
- `pvr_lgpu_winsys.c`: Complete `pvr_winsys_ops` implementation for `libregpu.ko`.
- `meson.build`: Meson snippet for `src/imagination/vulkan/meson.build`.

## Wire Into Mesa

1. Copy this directory into the Mesa tree:
   ```sh
   cp -r mesa/imagination/winsys/libregpu /path/to/mesa/src/imagination/vulkan/winsys/
   ```
2. Add the build option to `meson.options` in Mesa:
   ```meson
   option(
     'libregpu-include-dir',
     type : 'string',
     value : '/home/deece/src/libregpu/include',
     description : 'Path to LibreGPU UAPI headers.'
   )
   ```
3. Include `winsys/libregpu` in `src/imagination/vulkan/meson.build` after `pvr_flags`:
   ```meson
   subdir('winsys/libregpu')
   ```
4. Register `libregpu` in `src/imagination/vulkan/winsys/pvr_winsys.c`:
   ```c
   #if defined(PVR_SUPPORT_LIBREGPU_DRIVER)
   #   include "libregpu/pvr_lgpu_winsys.h"
   #endif
   ```
   Add the driver match in `pvr_winsys_create()`:
   ```c
   #if defined(PVR_SUPPORT_LIBREGPU_DRIVER)
   } else if (strcmp(version->name, PVR_LGPU_DRIVER_NAME) == 0) {
      *ws_out = pvr_lgpu_winsys_create(display_fd, render_fd, alloc);
      result = *ws_out ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
   #endif
   ```

## Build

Run Meson and Ninja to build `libvulkan_powervr_mesa.so`:

```sh
meson setup build-lgpu \
  -Dgallium-drivers= \
  -Dvulkan-drivers=imagination \
  -Dlibregpu-include-dir=/path/to/libregpu/include
ninja -C build-lgpu src/imagination/vulkan/libvulkan_powervr_mesa.so
```

## UAPI Mapping

| Mesa `pvr_winsys_ops` | LibreGPU / DRM IOCTL |
| --- | --- |
| `device_info_init` | `DRM_IOCTL_LGPU_GET_INFO` |
| `buffer_create` / `buffer_destroy` | `DRM_IOCTL_LGPU_BO_CREATE`, `DRM_IOCTL_GEM_CLOSE` |
| `buffer_map` / `buffer_unmap` | `DRM_IOCTL_LGPU_BO_MMAP_OFFSET`, `mmap()` |
| `buffer_create_from_fd` / `buffer_get_fd` | `DRM_IOCTL_PRIME_FD_TO_HANDLE`, `DRM_IOCTL_PRIME_HANDLE_TO_FD` |
| `vma_map` / `vma_unmap` | `DRM_IOCTL_LGPU_VM_MAP`, `DRM_IOCTL_LGPU_VM_UNMAP` |
| `compute_submit` / `render_submit` / `transfer_submit` | `DRM_IOCTL_LGPU_SUBMIT` |
| `null_job_submit` / fence wait | `DRM_IOCTL_SYNCOBJ_*`, `DRM_IOCTL_LGPU_WAIT_FENCE` |
