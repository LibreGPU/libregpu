// SPDX-License-Identifier: GPL-2.0-only
/*
 * LibreGPU Vendor-Neutral Linux DRM Driver Core
 *
 * Implements DRM device registration, feature discovery, command/event rings,
 * timeline fences, and UAPI ioctls independently of GPU vendor hardware.
 * Hardware-specific MCU boot and doorbell shims implement lgpu_transport_ops.
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/wait.h>
#include <linux/jiffies.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_gem_dma_helper.h>

#include <libregpu/lgpu_abi.h>
#include <libregpu/lgpu_uapi.h>

struct lgpu_device;

struct lgpu_transport_ops {
	int  (*boot_mcu)(struct lgpu_device *ldev);
	void (*ring_doorbell)(struct lgpu_device *ldev);
	void (*ack_irq)(struct lgpu_device *ldev);
};

struct lgpu_device {
	struct drm_device              drm;
	struct device                 *dev;
	void                          *shm_cpu;
	dma_addr_t                     shm_dma;
	struct lgpu_control_block     *cb;
	struct lgpu_cmd               *cmd_ring;
	struct lgpu_evt               *evt_ring;
	u64                           *fences;
	const struct lgpu_transport_ops *transport;
	spinlock_t                     ring_lock;
	wait_queue_head_t              evt_wq;
	u32                            cmd_seq;
	u64                            next_fence_val;
};

static int lgpu_submit_cmd(struct lgpu_device *ldev, const struct lgpu_cmd *cmd)
{
	unsigned long flags;
	u32 tail;

	spin_lock_irqsave(&ldev->ring_lock, flags);
	tail = READ_ONCE(ldev->cb->cmd_tail);
	if ((tail - READ_ONCE(ldev->cb->cmd_head)) >= LGPU_CMD_RING_ENTRIES) {
		spin_unlock_irqrestore(&ldev->ring_lock, flags);
		return -EBUSY;
	}
	ldev->cmd_ring[tail & LGPU_CMD_RING_MASK] = *cmd;
	ldev->cmd_ring[tail & LGPU_CMD_RING_MASK].seq = ++ldev->cmd_seq;
	dma_wmb();
	WRITE_ONCE(ldev->cb->cmd_tail, tail + 1U);
	spin_unlock_irqrestore(&ldev->ring_lock, flags);

	if (ldev->transport && ldev->transport->ring_doorbell)
		ldev->transport->ring_doorbell(ldev);

	return 0;
}

static int lgpu_ioctl_get_info(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_get_info *info = data;

	(void)file;
	if (!ldev->cb || READ_ONCE(ldev->cb->magic) != LGPU_ABI_MAGIC)
		return -ENODEV;

	info->abi_major      = READ_ONCE(ldev->cb->abi_major);
	info->abi_minor      = READ_ONCE(ldev->cb->abi_minor);
	info->vendor_id      = READ_ONCE(ldev->cb->vendor_id);
	info->arch_id        = READ_ONCE(ldev->cb->arch_id);
	info->device_id      = READ_ONCE(ldev->cb->device_id);
	info->caps_engines   = READ_ONCE(ldev->cb->caps_engines);
	info->caps_features  = READ_ONCE(ldev->cb->caps_features);
	info->fw_version     = READ_ONCE(ldev->cb->fw_version);
	info->fw_state       = READ_ONCE(ldev->cb->fw_state);
	info->num_cores      = READ_ONCE(ldev->cb->num_cores);
	info->va_bits        = READ_ONCE(ldev->cb->va_bits);
	info->pa_bits        = READ_ONCE(ldev->cb->pa_bits);
	info->heartbeat      = READ_ONCE(ldev->cb->heartbeat);
	info->jobs_completed = READ_ONCE(ldev->cb->jobs_completed);
	info->faults_count   = READ_ONCE(ldev->cb->faults_count);
	info->limits         = ldev->cb->limits;
	return 0;
}

static int lgpu_ioctl_submit(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_submit *req = data;
	struct lgpu_cmd cmd = { 0 };
	u64 caps;

	(void)file;
	if (!ldev->cb)
		return -ENODEV;

	caps = READ_ONCE(ldev->cb->caps_engines);
	switch (req->engine) {
	case LGPU_ENGINE_COMPUTE:
		if (!(caps & LGPU_CAP_COMPUTE))
			return -EOPNOTSUPP;
		cmd.op = LGPU_OP_SUBMIT_COMPUTE;
		break;
	case LGPU_ENGINE_2D:
		if (!(caps & LGPU_CAP_2D))
			return -EOPNOTSUPP;
		cmd.op = LGPU_OP_SUBMIT_2D;
		break;
	case LGPU_ENGINE_3D:
		if (!(caps & LGPU_CAP_3D))
			return -EOPNOTSUPP;
		cmd.op = LGPU_OP_SUBMIT_3D;
		break;
	default:
		return -EINVAL;
	}

	req->fence_id  = 0U;
	req->fence_val = ++ldev->next_fence_val;
	cmd.flags      = (u16)req->flags;
	cmd.vm_id      = 0U;
	cmd.fence_id   = (u16)req->fence_id;
	cmd.fence_val  = req->fence_val;
	cmd.arg0       = req->arg0;
	cmd.arg1       = req->arg1;
	cmd.arg2       = req->arg2;
	cmd.arg3       = req->arg3;

	return lgpu_submit_cmd(ldev, &cmd);
}

static int lgpu_ioctl_wait_fence(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_wait_fence *req = data;
	long ret;

	(void)file;
	if (!ldev->fences || req->fence_id >= LGPU_MAX_FENCES)
		return -EINVAL;

	ret = wait_event_interruptible_timeout(
		ldev->evt_wq,
		READ_ONCE(ldev->fences[req->fence_id]) >= req->fence_val,
		nsecs_to_jiffies(req->timeout_ns));
	if (ret == 0)
		return -ETIMEDOUT;
	if (ret < 0)
		return (int)ret;
	return 0;
}

static int lgpu_ioctl_ping(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_ping *req = data;
	struct lgpu_cmd cmd = {
		.op   = LGPU_OP_PING,
		.arg0 = req->cookie_in,
	};
	int rc;

	(void)file;
	rc = lgpu_submit_cmd(ldev, &cmd);
	if (rc)
		return rc;

	req->cookie_out = req->cookie_in;
	req->status     = LGPU_OK;
	req->heartbeat  = READ_ONCE(ldev->cb->heartbeat);
	return 0;
}

static const struct drm_ioctl_desc lgpu_ioctls[] = {
	DRM_IOCTL_DEF_DRV(LGPU_GET_INFO,   lgpu_ioctl_get_info,   DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_SUBMIT,     lgpu_ioctl_submit,     DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_WAIT_FENCE, lgpu_ioctl_wait_fence, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_PING,       lgpu_ioctl_ping,       DRM_RENDER_ALLOW),
};

DEFINE_DRM_GEM_DMA_FOPS(lgpu_fops);

static const struct drm_driver lgpu_drm_driver = {
	.driver_features = DRIVER_GEM | DRIVER_RENDER,
	.ioctls          = lgpu_ioctls,
	.num_ioctls      = ARRAY_SIZE(lgpu_ioctls),
	.fops            = &lgpu_fops,
	.name            = "libregpu",
	.desc            = "LibreGPU Vendor-Neutral DRM Driver",
	.major           = 1,
	.minor           = 0,
};

MODULE_AUTHOR("LibreGPU Contributors");
MODULE_DESCRIPTION("LibreGPU Vendor-Neutral GPU Control-Plane DRM Driver");
MODULE_LICENSE("GPL");
