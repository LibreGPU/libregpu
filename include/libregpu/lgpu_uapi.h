/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * LibreGPU Vendor-Neutral Linux DRM UAPI v1.0
 */

#ifndef LIBREGPU_LGPU_UAPI_H
#define LIBREGPU_LGPU_UAPI_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <drm/drm.h>
#else
#include <stdint.h>
#include <drm/drm.h>
#endif

#include "lgpu_abi.h"

#define DRM_LGPU_GET_INFO       0x00
#define DRM_LGPU_BO_CREATE      0x01
#define DRM_LGPU_BO_MMAP_OFFSET 0x02
#define DRM_LGPU_VM_MAP         0x03
#define DRM_LGPU_VM_UNMAP       0x04
#define DRM_LGPU_SUBMIT         0x05
#define DRM_LGPU_WAIT_FENCE     0x06
#define DRM_LGPU_PING           0x07

struct drm_lgpu_get_info {
	__u32 abi_major;
	__u32 abi_minor;
	__u32 vendor_id;
	__u32 arch_id;
	__u64 device_id;
	__u64 caps_engines;    /* LGPU_CAP_* */
	__u64 caps_features;   /* LGPU_FEAT_* */
	__u32 fw_version;
	__u32 fw_state;
	__u32 num_cores;
	__u32 va_bits;
	__u32 pa_bits;
	__u32 heartbeat;
	__u64 jobs_completed;
	__u64 faults_count;
	struct lgpu_limits limits;
};

struct drm_lgpu_bo_create {
	__u64 size;
	__u32 flags;
	__u32 handle;
};

struct drm_lgpu_bo_mmap_offset {
	__u32 handle;
	__u32 pad;
	__u64 offset;
};

struct drm_lgpu_vm_map {
	__u32 handle;
	__u32 flags;
	__u64 iova;
	__u64 size;
};

struct drm_lgpu_vm_unmap {
	__u64 iova;
	__u64 size;
};

struct drm_lgpu_submit {
	__u32 engine;          /* enum lgpu_engine (COMPUTE, 2D, 3D) */
	__u32 flags;
	__u64 arg0;            /* job descriptor IOVA */
	__u64 arg1;            /* size or frag descriptor IOVA */
	__u64 arg2;            /* rt descriptor IOVA (3D) */
	__u64 arg3;            /* reserved */
	__u32 fence_id;        /* out: timeline fence slot */
	__u32 pad;
	__u64 fence_val;       /* out: signaled target value */
};

struct drm_lgpu_wait_fence {
	__u32 fence_id;
	__u32 pad;
	__u64 fence_val;
	__u64 timeout_ns;
};

struct drm_lgpu_ping {
	__u64 cookie_in;
	__u64 cookie_out;
	__u32 status;
	__u32 heartbeat;
};

#define DRM_IOCTL_LGPU_GET_INFO \
	DRM_IOR(DRM_COMMAND_BASE + DRM_LGPU_GET_INFO, struct drm_lgpu_get_info)
#define DRM_IOCTL_LGPU_BO_CREATE \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_LGPU_BO_CREATE, struct drm_lgpu_bo_create)
#define DRM_IOCTL_LGPU_BO_MMAP_OFFSET \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_LGPU_BO_MMAP_OFFSET, struct drm_lgpu_bo_mmap_offset)
#define DRM_IOCTL_LGPU_VM_MAP \
	DRM_IOW(DRM_COMMAND_BASE + DRM_LGPU_VM_MAP, struct drm_lgpu_vm_map)
#define DRM_IOCTL_LGPU_VM_UNMAP \
	DRM_IOW(DRM_COMMAND_BASE + DRM_LGPU_VM_UNMAP, struct drm_lgpu_vm_unmap)
#define DRM_IOCTL_LGPU_SUBMIT \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_LGPU_SUBMIT, struct drm_lgpu_submit)
#define DRM_IOCTL_LGPU_WAIT_FENCE \
	DRM_IOW(DRM_COMMAND_BASE + DRM_LGPU_WAIT_FENCE, struct drm_lgpu_wait_fence)
#define DRM_IOCTL_LGPU_PING \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_LGPU_PING, struct drm_lgpu_ping)

#endif /* LIBREGPU_LGPU_UAPI_H */
