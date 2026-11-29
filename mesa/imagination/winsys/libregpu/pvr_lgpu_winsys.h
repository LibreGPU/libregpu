/* SPDX-License-Identifier: MIT */
/*
 * LibreGPU winsys backend for Mesa Imagination (PowerVR) Vulkan driver.
 */

#ifndef PVR_LGPU_WINSYS_H
#define PVR_LGPU_WINSYS_H

#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "libregpu/lgpu_uapi.h"
#include "pvr_winsys.h"

#define PVR_LGPU_DRIVER_NAME "libregpu"

struct lgpu_winsys_info {
   uint32_t abi_major;
   uint32_t abi_minor;
   uint32_t vendor_id;
   uint32_t arch_id;
   uint64_t device_id;
   uint64_t caps_engines;
   uint64_t caps_features;
   uint32_t fw_version;
   uint32_t fw_state;
   uint32_t num_cores;
   uint32_t va_bits;
   uint32_t pa_bits;
   struct lgpu_limits limits;
};

struct pvr_winsys *
pvr_lgpu_winsys_create(int master_fd,
                       int render_fd,
                       const VkAllocationCallbacks *alloc);

VkResult pvr_lgpu_winsys_get_info(const struct pvr_winsys *ws,
                                  struct lgpu_winsys_info *info_out);

VkResult pvr_lgpu_winsys_wait_fence(struct pvr_winsys *ws,
                                    uint32_t fence_id,
                                    uint64_t fence_val,
                                    uint64_t timeout_ns);

#endif /* PVR_LGPU_WINSYS_H */
