/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBREGPU_LINUX_DRV_H
#define LIBREGPU_LINUX_DRV_H

#include <linux/dma-fence.h>
#include <linux/interrupt.h>
#include <linux/list.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <drm/drm_device.h>
#include <libregpu/lgpu_abi.h>

struct lgpu_device;

struct lgpu_fence {
	struct dma_fence    base;
	struct lgpu_device *ldev;
	struct list_head    link;
	u32                 fence_id;
};

struct lgpu_transport_ops {
	const char *name;
	int  (*boot_mcu)(struct lgpu_device *ldev);
	void (*stop_mcu)(struct lgpu_device *ldev);
	void (*ring_doorbell)(struct lgpu_device *ldev);
	bool (*ack_irq)(struct lgpu_device *ldev);
	int  (*vm_init)(struct lgpu_device *ldev, dma_addr_t *pgd_dma);
	void (*vm_fini)(struct lgpu_device *ldev);
	int  (*vm_map)(struct lgpu_device *ldev, u64 iova, dma_addr_t pa, u64 size, u32 flags);
	int  (*vm_unmap)(struct lgpu_device *ldev, u64 iova, u64 size);
	int  (*vm_translate)(struct lgpu_device *ldev, u64 iova, dma_addr_t *pa_out);
	void (*vm_get_pm_cats)(struct lgpu_device *ldev, dma_addr_t *vce,
			       dma_addr_t *te, dma_addr_t *alist);
};

struct lgpu_device {
	struct drm_device                drm;
	struct device                   *dev;
	void __iomem                    *regs;
	phys_addr_t                      regs_phys;
	void                            *code_cpu;
	dma_addr_t                       code_dma;
	void                            *shm_cpu;
	dma_addr_t                       shm_dma;
	struct lgpu_control_block       *cb;
	struct lgpu_cmd                 *cmd_ring;
	struct lgpu_evt                 *evt_ring;
	u64                             *fences;
	const struct lgpu_transport_ops *transport;
	void                            *vm_priv;
	spinlock_t                       ring_lock;
	wait_queue_head_t                evt_wq;
	struct list_head                 pending_fences;
	u64                              fence_context;
	u32                              cmd_seq;
	u64                              next_fence_val;
	u64                              last_pong_cookie;
	u32                              last_pong_seq;
};

int  lgpu_core_probe(struct platform_device *pdev, const struct lgpu_transport_ops *ops);
void lgpu_core_remove(struct platform_device *pdev);
irqreturn_t lgpu_core_irq_handler(int irq, void *data);
int  lgpu_get_devfreq_status(struct lgpu_device *ldev, u64 *busy_time, u64 *total_time);

int  lgpu_pvr_mmu_init(struct lgpu_device *ldev, dma_addr_t *pgd_dma);
void lgpu_pvr_mmu_fini(struct lgpu_device *ldev);
int  lgpu_pvr_mmu_map(struct lgpu_device *ldev, u64 iova, dma_addr_t pa, u64 size, u32 flags);
int  lgpu_pvr_mmu_unmap(struct lgpu_device *ldev, u64 iova, u64 size);
int  lgpu_pvr_mmu_translate(struct lgpu_device *ldev, u64 iova, dma_addr_t *pa_out);
void lgpu_pvr_mmu_get_pm_cats(struct lgpu_device *ldev, dma_addr_t *vce,
			      dma_addr_t *te, dma_addr_t *alist);

extern const struct lgpu_transport_ops lgpu_pvr_mips_transport;

#endif /* LIBREGPU_LINUX_DRV_H */
