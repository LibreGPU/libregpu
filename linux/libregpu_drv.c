// SPDX-License-Identifier: GPL-2.0-only
/*
 * LibreGPU Vendor-Neutral Linux DRM Driver Core
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-fence.h>
#include <linux/dma-fence-chain.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/reset.h>
#include <linux/slab.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_syncobj.h>
#include <drm/drm_vma_manager.h>

#include <libregpu/lgpu_abi.h>
#include <libregpu/lgpu_uapi.h>
#include "lgpu_drv.h"

static const char *lgpu_fence_get_driver_name(struct dma_fence *fence)
{
	(void)fence;
	return "libregpu";
}

static const char *lgpu_fence_get_timeline_name(struct dma_fence *fence)
{
	(void)fence;
	return "libregpu-timeline";
}

static bool lgpu_fence_signaled(struct dma_fence *fence)
{
	struct lgpu_fence *lf = container_of(fence, struct lgpu_fence, base);
	struct lgpu_device *ldev = lf->ldev;

	if (!ldev->fences || lf->fence_id >= LGPU_MAX_FENCES)
		return false;

	return READ_ONCE(ldev->fences[lf->fence_id]) >= fence->seqno;
}

static const struct dma_fence_ops lgpu_fence_ops = {
	.get_driver_name   = lgpu_fence_get_driver_name,
	.get_timeline_name = lgpu_fence_get_timeline_name,
	.signaled          = lgpu_fence_signaled,
};

static void lgpu_signal_fences(struct lgpu_device *ldev)
{
	struct lgpu_fence *lf, *tmp;
	unsigned long flags;

	if (!ldev->fences || list_empty(&ldev->pending_fences))
		return;

	spin_lock_irqsave(&ldev->ring_lock, flags);
	list_for_each_entry_safe(lf, tmp, &ldev->pending_fences, link) {
		if (lf->fence_id < LGPU_MAX_FENCES &&
		    READ_ONCE(ldev->fences[lf->fence_id]) >= lf->base.seqno) {
			list_del_init(&lf->link);
			dma_fence_signal_locked(&lf->base);
			dma_fence_put(&lf->base);
		}
	}
	spin_unlock_irqrestore(&ldev->ring_lock, flags);
}

static void lgpu_drain_events(struct lgpu_device *ldev)
{
	u32 head, tail;

	if (unlikely(!ldev->cb))
		return;

	head = READ_ONCE(ldev->cb->evt_head);
	tail = READ_ONCE(ldev->cb->evt_tail);
	if (head == tail)
		return;

	dma_rmb();

	do {
		const struct lgpu_evt *e = &ldev->evt_ring[head & LGPU_EVT_RING_MASK];

		if (e->op == LGPU_EVT_PONG) {
			WRITE_ONCE(ldev->last_pong_cookie, e->arg0);
			smp_store_release(&ldev->last_pong_seq, e->seq);
		} else if (unlikely(e->op == LGPU_EVT_FAULT)) {
			dev_err(ldev->dev, "GPU fault vm=%u engine=%u iova=0x%llx status=0x%llx\n",
				e->vm_id, e->engine, e->arg0, e->arg1);
		} else if (unlikely(e->op == LGPU_EVT_FENCE_SIGNAL && e->status != LGPU_OK)) {
			dev_err(ldev->dev, "GPU cmd error engine=%u fence=%u:%llu status=%u\n",
				e->engine, e->fence_id, e->fence_val, e->status);
			if (ldev->fences && e->fence_id < LGPU_MAX_FENCES &&
			    e->fence_val > READ_ONCE(ldev->fences[e->fence_id]))
				WRITE_ONCE(ldev->fences[e->fence_id], e->fence_val);
		}
		head++;
	} while (head != tail);

	WRITE_ONCE(ldev->cb->evt_head, head);
	lgpu_signal_fences(ldev);
	wake_up_all(&ldev->evt_wq);
}

irqreturn_t lgpu_core_irq_handler(int irq, void *data)
{
	struct lgpu_device *ldev = data;

	(void)irq;
	if (ldev->transport && ldev->transport->ack_irq) {
		if (!ldev->transport->ack_irq(ldev))
			return IRQ_NONE;
	}
	lgpu_drain_events(ldev);
	return IRQ_HANDLED;
}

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

int lgpu_get_devfreq_status(struct lgpu_device *ldev, u64 *busy_time, u64 *total_time)
{
	u64 busy_3d, busy_2d, busy_compute, busy, total;

	if (!ldev || !ldev->cb || READ_ONCE(ldev->cb->magic) != LGPU_ABI_MAGIC)
		return -ENODEV;

	busy_3d      = ((u64)READ_ONCE(ldev->cb->reserved3[1]) << 32) |
		       READ_ONCE(ldev->cb->reserved3[0]);
	busy_2d      = ((u64)READ_ONCE(ldev->cb->reserved3[3]) << 32) |
		       READ_ONCE(ldev->cb->reserved3[2]);
	busy_compute = ((u64)READ_ONCE(ldev->cb->reserved3[5]) << 32) |
		       READ_ONCE(ldev->cb->reserved3[4]);
	total        = ((u64)READ_ONCE(ldev->cb->reserved3[7]) << 32) |
		       READ_ONCE(ldev->cb->reserved3[6]);

	busy = busy_3d + busy_2d + busy_compute;
	if (!total) {
		busy  = READ_ONCE(ldev->cb->jobs_completed);
		total = READ_ONCE(ldev->cb->heartbeat);
		if (total < busy)
			total = busy;
	}

	if (busy_time)
		*busy_time = busy;
	if (total_time)
		*total_time = total;
	return 0;
}

static int lgpu_ioctl_get_info(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_get_info *info = data;

	(void)file;
	if (!ldev->cb || READ_ONCE(ldev->cb->magic) != LGPU_ABI_MAGIC)
		return -ENODEV;

	info->abi_major           = READ_ONCE(ldev->cb->abi_major);
	info->abi_minor           = READ_ONCE(ldev->cb->abi_minor);
	info->vendor_id           = READ_ONCE(ldev->cb->vendor_id);
	info->arch_id             = READ_ONCE(ldev->cb->arch_id);
	info->device_id           = READ_ONCE(ldev->cb->device_id);
	info->caps_engines        = READ_ONCE(ldev->cb->caps_engines);
	info->caps_features       = READ_ONCE(ldev->cb->caps_features);
	info->fw_version          = READ_ONCE(ldev->cb->fw_version);
	info->fw_state            = READ_ONCE(ldev->cb->fw_state);
	info->num_cores           = READ_ONCE(ldev->cb->num_cores);
	info->va_bits             = READ_ONCE(ldev->cb->va_bits);
	info->pa_bits             = READ_ONCE(ldev->cb->pa_bits);
	info->heartbeat           = READ_ONCE(ldev->cb->heartbeat);
	info->jobs_completed      = READ_ONCE(ldev->cb->jobs_completed);
	info->faults_count        = READ_ONCE(ldev->cb->faults_count);
	info->limits              = ldev->cb->limits;
	info->busy_cycles_3d      = ((u64)READ_ONCE(ldev->cb->reserved3[1]) << 32) |
				    READ_ONCE(ldev->cb->reserved3[0]);
	info->busy_cycles_2d      = ((u64)READ_ONCE(ldev->cb->reserved3[3]) << 32) |
				    READ_ONCE(ldev->cb->reserved3[2]);
	info->busy_cycles_compute = ((u64)READ_ONCE(ldev->cb->reserved3[5]) << 32) |
				    READ_ONCE(ldev->cb->reserved3[4]);
	info->total_cycles        = ((u64)READ_ONCE(ldev->cb->reserved3[7]) << 32) |
				    READ_ONCE(ldev->cb->reserved3[6]);
	if (!info->total_cycles)
		info->total_cycles = info->heartbeat;
	return 0;
}

static int lgpu_ioctl_bo_create(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_lgpu_bo_create *req = data;
	struct drm_gem_dma_object *dma_obj;
	size_t size;
	int ret;

	if (!req->size || req->flags)
		return -EINVAL;

	size = PAGE_ALIGN(req->size);
	if (!size)
		return -EINVAL;

	dma_obj = drm_gem_dma_create(drm, size);
	if (IS_ERR(dma_obj))
		return PTR_ERR(dma_obj);

	ret = drm_gem_handle_create(file, &dma_obj->base, &req->handle);
	drm_gem_object_put(&dma_obj->base);
	if (ret)
		return ret;

	req->size = size;
	return 0;
}

static int lgpu_ioctl_bo_mmap_offset(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_lgpu_bo_mmap_offset *req = data;
	struct drm_gem_object *obj;
	int ret;

	(void)drm;
	if (req->pad)
		return -EINVAL;

	obj = drm_gem_object_lookup(file, req->handle);
	if (!obj)
		return -ENOENT;

	ret = drm_gem_create_mmap_offset(obj);
	if (!ret)
		req->offset = drm_vma_node_offset_addr(&obj->vma_node);

	drm_gem_object_put(obj);
	return ret;
}

static int lgpu_ioctl_vm_map(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_vm_map *req = data;
	struct drm_gem_object *obj;
	struct drm_gem_dma_object *dma_obj;
	struct lgpu_cmd cmd = {
		.op    = LGPU_OP_TLB_FLUSH,
		.vm_id = 0U,
		.arg0  = req->iova,
		.arg1  = req->size,
	};
	int ret;

	if (unlikely(!ldev->cb))
		return -ENODEV;
	if (!ldev->transport || !ldev->transport->vm_map)
		return -EOPNOTSUPP;
	if (!req->size || !PAGE_ALIGNED(req->iova) || !PAGE_ALIGNED(req->size) ||
	    !PAGE_ALIGNED(req->bo_offset))
		return -EINVAL;

	obj = drm_gem_object_lookup(file, req->handle);
	if (!obj)
		return -ENOENT;

	if (req->bo_offset > obj->size || req->size > obj->size - req->bo_offset) {
		drm_gem_object_put(obj);
		return -EINVAL;
	}

	dma_obj = to_drm_gem_dma_obj(obj);
	ret = ldev->transport->vm_map(ldev, req->iova, dma_obj->dma_addr + req->bo_offset,
				      req->size, req->flags);
	drm_gem_object_put(obj);
	if (ret)
		return ret;

	return lgpu_submit_cmd(ldev, &cmd);
}

static int lgpu_ioctl_vm_unmap(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_vm_unmap *req = data;
	struct lgpu_cmd cmd = {
		.op    = LGPU_OP_TLB_FLUSH,
		.vm_id = 0U,
		.arg0  = req->iova,
		.arg1  = req->size,
	};
	int ret;

	(void)file;
	if (unlikely(!ldev->cb))
		return -ENODEV;
	if (!ldev->transport || !ldev->transport->vm_unmap)
		return -EOPNOTSUPP;
	if (!req->size || !PAGE_ALIGNED(req->iova) || !PAGE_ALIGNED(req->size))
		return -EINVAL;

	ret = ldev->transport->vm_unmap(ldev, req->iova, req->size);
	if (ret)
		return ret;

	return lgpu_submit_cmd(ldev, &cmd);
}

static int lgpu_ioctl_bo_madvise(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_lgpu_bo_madvise *req = data;
	struct drm_gem_object *obj;

	(void)drm;
	if (req->pad)
		return -EINVAL;
	if (req->madv != LGPU_MADV_WILLNEED && req->madv != LGPU_MADV_DONTNEED)
		return -EINVAL;

	obj = drm_gem_object_lookup(file, req->handle);
	if (!obj)
		return -ENOENT;

	req->retained = 1U;
	drm_gem_object_put(obj);
	return 0;
}

static int lgpu_ioctl_submit(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_submit *req = data;
	struct drm_syncobj *out_syncobj = NULL;
	struct dma_fence_chain *chain = NULL;
	struct lgpu_fence *lf = NULL;
	struct lgpu_cmd cmd = { 0 };
	unsigned long irqflags;
	u64 caps, fence_val, arg0, arg1, arg2;
	u32 fence_id, tail;
	int ret;

	if (unlikely(!ldev->cb))
		return -ENODEV;

	if (req->priority & ~LGPU_CMD_PRIO_MASK)
		return -EINVAL;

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

	arg0 = req->arg0;
	arg1 = req->arg1;
	arg2 = req->arg2;
	if (ldev->transport && ldev->transport->vm_translate) {
		dma_addr_t pa = 0;

		if (req->engine == LGPU_ENGINE_2D) {
			if (arg0 != 0ULL) {
				ret = ldev->transport->vm_translate(ldev, arg0, &pa);
				if (ret)
					return ret;
				arg0 = (u64)pa;
			}
		} else if (req->engine == LGPU_ENGINE_3D) {
			if (arg0 != 0ULL) {
				ret = ldev->transport->vm_translate(ldev, arg0, &pa);
				if (ret)
					return ret;
				arg0 = (u64)pa;
			}
			if (arg1 != 0ULL) {
				ret = ldev->transport->vm_translate(ldev, arg1, &pa);
				if (ret)
					return ret;
				arg1 = (u64)pa;
			}
			if (arg2 != 0ULL) {
				ret = ldev->transport->vm_translate(ldev, arg2, &pa);
				if (ret)
					return ret;
				arg2 = (u64)pa;
			}
		}
	}

	if (req->in_syncobj) {
		struct dma_fence *in_fence = NULL;
		long wait_ret;

		ret = drm_syncobj_find_fence(file, req->in_syncobj, req->in_point, 0, &in_fence);
		if (ret)
			return ret;

		wait_ret = dma_fence_wait(in_fence, true);
		dma_fence_put(in_fence);
		if (wait_ret < 0)
			return (int)wait_ret;
	}

	fence_id = 0U;
	if (req->out_syncobj) {
		out_syncobj = drm_syncobj_find(file, req->out_syncobj);
		if (!out_syncobj)
			return -ENOENT;
		if (req->out_point) {
			chain = dma_fence_chain_alloc();
			if (!chain) {
				drm_syncobj_put(out_syncobj);
				return -ENOMEM;
			}
		}
		lf = kzalloc(sizeof(*lf), GFP_KERNEL);
		if (!lf) {
			dma_fence_chain_free(chain);
			drm_syncobj_put(out_syncobj);
			return -ENOMEM;
		}
		lf->ldev     = ldev;
		lf->fence_id = fence_id;
	}

	cmd.flags    = (u16)((req->flags & ~LGPU_CMD_PRIO_MASK) |
			     (req->priority & LGPU_CMD_PRIO_MASK));
	cmd.vm_id    = 0U;
	cmd.fence_id = (u16)fence_id;
	cmd.arg0     = arg0;
	cmd.arg1     = arg1;
	cmd.arg2     = arg2;
	cmd.arg3     = req->arg3;

	spin_lock_irqsave(&ldev->ring_lock, irqflags);
	tail = READ_ONCE(ldev->cb->cmd_tail);
	if (unlikely((tail - READ_ONCE(ldev->cb->cmd_head)) >= LGPU_CMD_RING_ENTRIES)) {
		spin_unlock_irqrestore(&ldev->ring_lock, irqflags);
		kfree(lf);
		dma_fence_chain_free(chain);
		if (out_syncobj)
			drm_syncobj_put(out_syncobj);
		return -EBUSY;
	}

	fence_val     = ++ldev->next_fence_val;
	cmd.fence_val = fence_val;
	cmd.seq       = ++ldev->cmd_seq;

	if (lf) {
		dma_fence_init(&lf->base, &lgpu_fence_ops, &ldev->ring_lock,
			       ldev->fence_context, fence_val,
			       BIT(DMA_FENCE_FLAG_SEQNO64_BIT));
		dma_fence_get(&lf->base);
		list_add_tail(&lf->link, &ldev->pending_fences);
	}

	ldev->cmd_ring[tail & LGPU_CMD_RING_MASK] = cmd;
	dma_wmb();
	WRITE_ONCE(ldev->cb->cmd_tail, tail + 1U);
	spin_unlock_irqrestore(&ldev->ring_lock, irqflags);

	if (ldev->transport && ldev->transport->ring_doorbell)
		ldev->transport->ring_doorbell(ldev);

	if (out_syncobj) {
		if (chain)
			drm_syncobj_add_point(out_syncobj, chain, &lf->base, req->out_point);
		else
			drm_syncobj_replace_fence(out_syncobj, &lf->base);
		drm_syncobj_put(out_syncobj);
		dma_fence_put(&lf->base);
	}

	req->fence_id  = fence_id;
	req->fence_val = fence_val;
	return 0;
}

static int lgpu_ioctl_wait_fence(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct lgpu_device *ldev = container_of(drm, struct lgpu_device, drm);
	struct drm_lgpu_wait_fence *req = data;
	long ret;

	(void)file;
	if (unlikely(!ldev->fences || req->fence_id >= LGPU_MAX_FENCES))
		return -EINVAL;

	if (READ_ONCE(ldev->fences[req->fence_id]) >= req->fence_val)
		return 0;

	if (!req->timeout_ns)
		return -ETIMEDOUT;

	ret = wait_event_interruptible_timeout(
		ldev->evt_wq,
		READ_ONCE(ldev->fences[req->fence_id]) >= req->fence_val,
		nsecs_to_jiffies(req->timeout_ns));
	if (ret == 0) {
		lgpu_drain_events(ldev);
		if (READ_ONCE(ldev->fences[req->fence_id]) >= req->fence_val)
			return 0;
		return -ETIMEDOUT;
	}
	if (ret < 0)
		return (int)ret;
	lgpu_signal_fences(ldev);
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
	u32 prev_seq;
	long ret;
	int rc;

	(void)file;
	if (unlikely(!ldev->cb))
		return -ENODEV;

	prev_seq = READ_ONCE(ldev->last_pong_seq);
	rc = lgpu_submit_cmd(ldev, &cmd);
	if (rc)
		return rc;

	if (smp_load_acquire(&ldev->last_pong_seq) == prev_seq) {
		ret = wait_event_interruptible_timeout(
			ldev->evt_wq,
			smp_load_acquire(&ldev->last_pong_seq) != prev_seq,
			msecs_to_jiffies(500));
		if (ret <= 0) {
			lgpu_drain_events(ldev);
			if (smp_load_acquire(&ldev->last_pong_seq) == prev_seq)
				return ret == 0 ? -ETIMEDOUT : (int)ret;
		}
	}

	req->cookie_out = READ_ONCE(ldev->last_pong_cookie);
	req->status     = LGPU_OK;
	req->heartbeat  = READ_ONCE(ldev->cb->heartbeat);
	return 0;
}

static const struct drm_ioctl_desc lgpu_ioctls[] = {
	DRM_IOCTL_DEF_DRV(LGPU_GET_INFO,       lgpu_ioctl_get_info,       DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_BO_CREATE,      lgpu_ioctl_bo_create,      DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_BO_MMAP_OFFSET, lgpu_ioctl_bo_mmap_offset, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_VM_MAP,         lgpu_ioctl_vm_map,         DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_VM_UNMAP,       lgpu_ioctl_vm_unmap,       DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_SUBMIT,         lgpu_ioctl_submit,         DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_WAIT_FENCE,     lgpu_ioctl_wait_fence,     DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_PING,           lgpu_ioctl_ping,           DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(LGPU_BO_MADVISE,     lgpu_ioctl_bo_madvise,     DRM_RENDER_ALLOW),
};

DEFINE_DRM_GEM_DMA_FOPS(lgpu_fops);

static const struct drm_driver lgpu_drm_driver = {
	.driver_features = DRIVER_GEM | DRIVER_RENDER | DRIVER_SYNCOBJ |
			   DRIVER_SYNCOBJ_TIMELINE,
	.ioctls          = lgpu_ioctls,
	.num_ioctls      = ARRAY_SIZE(lgpu_ioctls),
	.fops            = &lgpu_fops,
	DRM_GEM_DMA_DRIVER_OPS,
	.name            = "libregpu",
	.desc            = "LibreGPU Vendor-Neutral DRM Driver",
	.major           = 1,
	.minor           = 0,
};

int lgpu_core_probe(struct platform_device *pdev, const struct lgpu_transport_ops *ops)
{
	struct device *dev = &pdev->dev;
	struct lgpu_device *ldev;
	struct resource *res;
	struct clk_bulk_data *clks;
	struct reset_control *rst;
	int nclks, irq, ret, i;

	ldev = devm_drm_dev_alloc(dev, &lgpu_drm_driver, struct lgpu_device, drm);
	if (IS_ERR(ldev))
		return PTR_ERR(ldev);

	ldev->dev = dev;
	ldev->transport = ops;
	spin_lock_init(&ldev->ring_lock);
	init_waitqueue_head(&ldev->evt_wq);
	INIT_LIST_HEAD(&ldev->pending_fences);
	ldev->fence_context = dma_fence_context_alloc(1);
	platform_set_drvdata(pdev, ldev);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(40));
	if (ret)
		return ret;

	ldev->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(ldev->regs))
		return PTR_ERR(ldev->regs);
	ldev->regs_phys = res->start;

	nclks = devm_clk_bulk_get_all_enabled(dev, &clks);
	if (nclks < 0)
		return nclks;

	rst = devm_reset_control_get_optional_shared(dev, NULL);
	if (IS_ERR(rst))
		return PTR_ERR(rst);
	reset_control_deassert(rst);

	pm_runtime_enable(dev);
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		goto err_pm;

	ldev->shm_cpu = dma_alloc_coherent(dev, LGPU_SHM_TOTAL_SIZE, &ldev->shm_dma, GFP_KERNEL);
	if (!ldev->shm_cpu) {
		ret = -ENOMEM;
		goto err_pm_put;
	}
	memset(ldev->shm_cpu, 0, LGPU_SHM_TOTAL_SIZE);
	ldev->cb       = ldev->shm_cpu + LGPU_SHM_CTRL_OFFSET;
	ldev->cmd_ring = ldev->shm_cpu + LGPU_SHM_CMD_OFFSET;
	ldev->evt_ring = ldev->shm_cpu + LGPU_SHM_EVT_OFFSET;
	ldev->fences   = ldev->shm_cpu + LGPU_SHM_FENCE_OFFSET;

	irq = platform_get_irq(pdev, 0);
	if (irq < 0) {
		ret = irq;
		goto err_shm;
	}
	ret = devm_request_irq(dev, irq, lgpu_core_irq_handler, IRQF_SHARED, "libregpu", ldev);
	if (ret)
		goto err_shm;

	ret = ops->boot_mcu(ldev);
	if (ret)
		goto err_shm;

	/* Wait up to 500 ms for MCU to publish ABI magic + READY state. */
	for (i = 0; i < 500; i++) {
		dma_rmb();
		if (READ_ONCE(ldev->cb->magic) == LGPU_ABI_MAGIC &&
		    READ_ONCE(ldev->cb->fw_state) == LGPU_STATE_READY)
			break;
		msleep(1);
	}
	if (READ_ONCE(ldev->cb->magic) != LGPU_ABI_MAGIC ||
	    READ_ONCE(ldev->cb->fw_state) != LGPU_STATE_READY) {
		dev_err(dev, "MCU boot timeout (magic=0x%08x state=%u)\n",
			READ_ONCE(ldev->cb->magic), READ_ONCE(ldev->cb->fw_state));
		ret = -ETIMEDOUT;
		goto err_mcu;
	}

	lgpu_drain_events(ldev);

	if (ops->vm_init) {
		dma_addr_t pgd_dma = 0;
		struct lgpu_cmd vm_cmd = {
			.op    = LGPU_OP_VM_BIND,
			.vm_id = 0U,
		};

		ret = ops->vm_init(ldev, &pgd_dma);
		if (ret)
			goto err_mcu;

		vm_cmd.arg0 = (u64)pgd_dma;
		if (ops->vm_get_pm_cats) {
			dma_addr_t vce = 0, te = 0, alist = 0;

			ops->vm_get_pm_cats(ldev, &vce, &te, &alist);
			vm_cmd.arg1 = (u64)vce;
			vm_cmd.arg2 = (u64)te;
			vm_cmd.arg3 = (u64)alist;
		}
		ret = lgpu_submit_cmd(ldev, &vm_cmd);
		if (ret)
			goto err_mcu;
	}

	dev_info(dev, "LibreGPU v%u.%u READY: vendor=%u dev=0x%016llx engines=0x%llx features=0x%llx\n",
		 ldev->cb->abi_major, ldev->cb->abi_minor, ldev->cb->vendor_id,
		 ldev->cb->device_id, ldev->cb->caps_engines, ldev->cb->caps_features);

	pm_runtime_set_autosuspend_delay(dev, 250);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_mark_last_busy(dev);

	ret = drm_dev_register(&ldev->drm, 0);
	if (ret)
		goto err_autosuspend;

	return 0;

err_autosuspend:
	pm_runtime_dont_use_autosuspend(dev);
err_mcu:
	if (ops->stop_mcu)
		ops->stop_mcu(ldev);
	if (ops->vm_fini)
		ops->vm_fini(ldev);
err_shm:
	dma_free_coherent(dev, LGPU_SHM_TOTAL_SIZE, ldev->shm_cpu, ldev->shm_dma);
err_pm_put:
	pm_runtime_put_sync(dev);
err_pm:
	pm_runtime_disable(dev);
	return ret;
}

void lgpu_core_remove(struct platform_device *pdev)
{
	struct lgpu_device *ldev = platform_get_drvdata(pdev);
	struct lgpu_fence *lf, *tmp;
	unsigned long flags;

	drm_dev_unregister(&ldev->drm);
	if (ldev->transport && ldev->transport->stop_mcu)
		ldev->transport->stop_mcu(ldev);
	if (ldev->transport && ldev->transport->vm_fini)
		ldev->transport->vm_fini(ldev);

	spin_lock_irqsave(&ldev->ring_lock, flags);
	list_for_each_entry_safe(lf, tmp, &ldev->pending_fences, link) {
		list_del_init(&lf->link);
		dma_fence_set_error(&lf->base, -ENODEV);
		dma_fence_signal_locked(&lf->base);
		dma_fence_put(&lf->base);
	}
	spin_unlock_irqrestore(&ldev->ring_lock, flags);

	if (ldev->shm_cpu) {
		ldev->cb       = NULL;
		ldev->cmd_ring = NULL;
		ldev->evt_ring = NULL;
		ldev->fences   = NULL;
		dma_free_coherent(ldev->dev, LGPU_SHM_TOTAL_SIZE, ldev->shm_cpu, ldev->shm_dma);
		ldev->shm_cpu  = NULL;
	}
	pm_runtime_dont_use_autosuspend(ldev->dev);
	pm_runtime_put_sync(ldev->dev);
	pm_runtime_disable(ldev->dev);
}

static int __maybe_unused lgpu_runtime_suspend(struct device *dev)
{
	struct lgpu_device *ldev = dev_get_drvdata(dev);
	struct lgpu_cmd cmd = {
		.op    = LGPU_OP_POWER_CTRL,
		.flags = LGPU_PWR_SUSPEND,
	};

	if (!ldev || !ldev->cb || READ_ONCE(ldev->cb->magic) != LGPU_ABI_MAGIC)
		return 0;

	return lgpu_submit_cmd(ldev, &cmd);
}

static int __maybe_unused lgpu_runtime_resume(struct device *dev)
{
	struct lgpu_device *ldev = dev_get_drvdata(dev);
	struct lgpu_cmd cmd = {
		.op    = LGPU_OP_POWER_CTRL,
		.flags = LGPU_PWR_RESUME,
	};

	if (!ldev || !ldev->cb || READ_ONCE(ldev->cb->magic) != LGPU_ABI_MAGIC)
		return 0;

	return lgpu_submit_cmd(ldev, &cmd);
}

static const struct dev_pm_ops lgpu_pm_ops = {
	SET_RUNTIME_PM_OPS(lgpu_runtime_suspend, lgpu_runtime_resume, NULL)
};

static int lgpu_platform_probe(struct platform_device *pdev)
{
	return lgpu_core_probe(pdev, &lgpu_pvr_mips_transport);
}

static struct platform_driver lgpu_platform_driver = {
	.probe  = lgpu_platform_probe,
	.remove = lgpu_core_remove,
	.driver = {
		.name = "libregpu",
		.pm   = &lgpu_pm_ops,
	},
};

module_platform_driver(lgpu_platform_driver);

MODULE_AUTHOR("LibreGPU Contributors");
MODULE_DESCRIPTION("LibreGPU Vendor-Neutral GPU Control-Plane DRM Driver");
MODULE_LICENSE("GPL");
