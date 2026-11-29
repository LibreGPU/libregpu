// SPDX-License-Identifier: GPL-2.0-only
/*
 * PowerVR Rogue 3-Level 40-Bit MMU Page-Table Manager
 *
 * Manages PC ([39:30], 1024x4B), PD ([29:21], 512x8B), and PT ([20:12], 512x8B)
 * page tables for 4 KB pages.
 */

#include <linux/bits.h>
#include <linux/dma-mapping.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/sizes.h>
#include <linux/slab.h>

#include "../lgpu_drv.h"

#define PVR_MMU_PAGE_SIZE   SZ_4K
#define PVR_MMU_VA_BITS     40U
#define PVR_MMU_VA_SIZE     (1ULL << PVR_MMU_VA_BITS)

#define PVR_MMU_PC_ENTRIES  1024U
#define PVR_MMU_PD_ENTRIES  512U
#define PVR_MMU_PT_ENTRIES  512U

#define PVR_MMU_PC_SHIFT    30U
#define PVR_MMU_PD_SHIFT    21U
#define PVR_MMU_PT_SHIFT    12U

#define PVR_MMU_PC_MASK     (PVR_MMU_PC_ENTRIES - 1U)
#define PVR_MMU_PD_MASK     (PVR_MMU_PD_ENTRIES - 1U)
#define PVR_MMU_PT_MASK     (PVR_MMU_PT_ENTRIES - 1U)

#define PVR_MMU_PA_MASK     0x000000FFFFFFF000ULL
#define PVR_MMU_PC_VALID    BIT(0)
#define PVR_MMU_PD_VALID    BIT_ULL(0)
#define PVR_MMU_PT_VALID    BIT_ULL(0)

#define PVR_PM_LFL_VA       0xF000000000ULL
#define PVR_PM_GFL_VA       0xF000001000ULL
#define PVR_PM_FL_PAGES     512U
#define PVR_PM_POOL_PAGES   (PVR_PM_FL_PAGES * 2U)
#define PVR_PM_POOL_SIZE    ((size_t)PVR_PM_POOL_PAGES * PVR_MMU_PAGE_SIZE)

struct pvr_mmu_pt {
	u64        *cpu;
	dma_addr_t  dma;
};

struct pvr_mmu_pd {
	u64               *cpu;
	dma_addr_t         dma;
	struct pvr_mmu_pt *pts[PVR_MMU_PD_ENTRIES];
};

struct pvr_mmu_ctx {
	struct mutex       lock;
	u32               *pc_cpu;
	dma_addr_t         pc_dma;
	struct pvr_mmu_pd *pds[PVR_MMU_PC_ENTRIES];
	void              *vce_cat_cpu;
	dma_addr_t         vce_cat_dma;
	void              *te_cat_cpu;
	dma_addr_t         te_cat_dma;
	void              *alist_cat_cpu;
	dma_addr_t         alist_cat_dma;
	void              *pm_pool_cpu;
	dma_addr_t         pm_pool_dma;
	u32               *lfl_cpu;
	dma_addr_t         lfl_dma;
	u32               *gfl_cpu;
	dma_addr_t         gfl_dma;
};

static inline u32 pvr_mmu_pc_entry(dma_addr_t pd_dma)
{
	return ((u32)((pd_dma & PVR_MMU_PA_MASK) >> 12) << 4) | PVR_MMU_PC_VALID;
}

static inline u64 pvr_mmu_pd_entry(dma_addr_t pt_dma)
{
	return ((u64)pt_dma & PVR_MMU_PA_MASK) | PVR_MMU_PD_VALID;
}

static inline u64 pvr_mmu_pt_entry(u64 pa)
{
	return (pa & PVR_MMU_PA_MASK) | PVR_MMU_PT_VALID;
}

static void pvr_mmu_clear_range_locked(struct pvr_mmu_ctx *ctx, u64 iova, u64 size)
{
	u64 off;

	for (off = 0; off < size; off += PVR_MMU_PAGE_SIZE) {
		u64 va = iova + off;
		u32 pc_idx = (u32)((va >> PVR_MMU_PC_SHIFT) & PVR_MMU_PC_MASK);
		u32 pd_idx = (u32)((va >> PVR_MMU_PD_SHIFT) & PVR_MMU_PD_MASK);
		u32 pt_idx = (u32)((va >> PVR_MMU_PT_SHIFT) & PVR_MMU_PT_MASK);
		struct pvr_mmu_pd *pd = ctx->pds[pc_idx];
		struct pvr_mmu_pt *pt;

		if (!pd)
			continue;
		pt = pd->pts[pd_idx];
		if (!pt)
			continue;

		WRITE_ONCE(pt->cpu[pt_idx], 0ULL);
	}
}

int lgpu_pvr_mmu_init(struct lgpu_device *ldev, dma_addr_t *pgd_dma)
{
	struct pvr_mmu_ctx *ctx;
	u32 i;
	int ret;

	ctx = kvzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	mutex_init(&ctx->lock);
	ldev->vm_priv = ctx;

	ctx->pc_cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
					 &ctx->pc_dma, GFP_KERNEL);
	if (!ctx->pc_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}
	memset(ctx->pc_cpu, 0, PVR_MMU_PAGE_SIZE);

	ctx->vce_cat_cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
					      &ctx->vce_cat_dma, GFP_KERNEL);
	if (!ctx->vce_cat_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}
	memset(ctx->vce_cat_cpu, 0, PVR_MMU_PAGE_SIZE);

	ctx->te_cat_cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
					     &ctx->te_cat_dma, GFP_KERNEL);
	if (!ctx->te_cat_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}
	memset(ctx->te_cat_cpu, 0, PVR_MMU_PAGE_SIZE);

	ctx->alist_cat_cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
						&ctx->alist_cat_dma, GFP_KERNEL);
	if (!ctx->alist_cat_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}
	memset(ctx->alist_cat_cpu, 0, PVR_MMU_PAGE_SIZE);

	ctx->pm_pool_cpu = dma_alloc_coherent(ldev->dev, PVR_PM_POOL_SIZE,
					      &ctx->pm_pool_dma, GFP_KERNEL);
	if (!ctx->pm_pool_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}

	ctx->lfl_cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
					  &ctx->lfl_dma, GFP_KERNEL);
	if (!ctx->lfl_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}
	memset(ctx->lfl_cpu, 0, PVR_MMU_PAGE_SIZE);

	ctx->gfl_cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
					  &ctx->gfl_dma, GFP_KERNEL);
	if (!ctx->gfl_cpu) {
		ret = -ENOMEM;
		goto err_fini;
	}
	memset(ctx->gfl_cpu, 0, PVR_MMU_PAGE_SIZE);

	for (i = 0U; i < PVR_PM_FL_PAGES; i++) {
		ctx->lfl_cpu[i] = (u32)((ctx->pm_pool_dma >> 12) + i);
		ctx->gfl_cpu[i] = (u32)((ctx->pm_pool_dma >> 12) + PVR_PM_FL_PAGES + i);
	}
	dma_wmb();

	ret = lgpu_pvr_mmu_map(ldev, PVR_PM_LFL_VA, ctx->lfl_dma,
			       PVR_MMU_PAGE_SIZE, 0U);
	if (ret)
		goto err_fini;

	ret = lgpu_pvr_mmu_map(ldev, PVR_PM_GFL_VA, ctx->gfl_dma,
			       PVR_MMU_PAGE_SIZE, 0U);
	if (ret)
		goto err_fini;

	if (pgd_dma)
		*pgd_dma = ctx->pc_dma;
	return 0;

err_fini:
	lgpu_pvr_mmu_fini(ldev);
	return ret;
}

void lgpu_pvr_mmu_fini(struct lgpu_device *ldev)
{
	struct pvr_mmu_ctx *ctx = ldev->vm_priv;
	u32 pc_idx, pd_idx;

	if (!ctx)
		return;

	ldev->vm_priv = NULL;

	for (pc_idx = 0; pc_idx < PVR_MMU_PC_ENTRIES; pc_idx++) {
		struct pvr_mmu_pd *pd = ctx->pds[pc_idx];

		if (!pd)
			continue;

		for (pd_idx = 0; pd_idx < PVR_MMU_PD_ENTRIES; pd_idx++) {
			struct pvr_mmu_pt *pt = pd->pts[pd_idx];

			if (!pt)
				continue;

			dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
					  pt->cpu, pt->dma);
			kfree(pt);
		}

		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  pd->cpu, pd->dma);
		kvfree(pd);
	}

	if (ctx->gfl_cpu)
		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  ctx->gfl_cpu, ctx->gfl_dma);
	if (ctx->lfl_cpu)
		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  ctx->lfl_cpu, ctx->lfl_dma);
	if (ctx->pm_pool_cpu)
		dma_free_coherent(ldev->dev, PVR_PM_POOL_SIZE,
				  ctx->pm_pool_cpu, ctx->pm_pool_dma);
	if (ctx->alist_cat_cpu)
		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  ctx->alist_cat_cpu, ctx->alist_cat_dma);
	if (ctx->te_cat_cpu)
		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  ctx->te_cat_cpu, ctx->te_cat_dma);
	if (ctx->vce_cat_cpu)
		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  ctx->vce_cat_cpu, ctx->vce_cat_dma);
	if (ctx->pc_cpu)
		dma_free_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
				  ctx->pc_cpu, ctx->pc_dma);

	mutex_destroy(&ctx->lock);
	kvfree(ctx);
}

void lgpu_pvr_mmu_get_pm_cats(struct lgpu_device *ldev, dma_addr_t *vce,
			      dma_addr_t *te, dma_addr_t *alist)
{
	struct pvr_mmu_ctx *ctx = ldev->vm_priv;

	if (!ctx) {
		if (vce)
			*vce = 0;
		if (te)
			*te = 0;
		if (alist)
			*alist = 0;
		return;
	}

	if (vce)
		*vce = ctx->vce_cat_dma;
	if (te)
		*te = ctx->te_cat_dma;
	if (alist)
		*alist = ctx->alist_cat_dma;
}

int lgpu_pvr_mmu_map(struct lgpu_device *ldev, u64 iova, dma_addr_t pa, u64 size, u32 flags)
{
	struct pvr_mmu_ctx *ctx = ldev->vm_priv;
	u64 off;
	int ret = 0;

	(void)flags;
	if (!ctx)
		return -ENODEV;
	if (!size || (iova & (PVR_MMU_PAGE_SIZE - 1U)) ||
	    ((u64)pa & (PVR_MMU_PAGE_SIZE - 1U)) ||
	    (size & (PVR_MMU_PAGE_SIZE - 1U)))
		return -EINVAL;
	if (iova >= PVR_MMU_VA_SIZE || size > PVR_MMU_VA_SIZE - iova)
		return -EINVAL;
	if ((u64)pa >= PVR_MMU_VA_SIZE || size > PVR_MMU_VA_SIZE - (u64)pa)
		return -EINVAL;

	mutex_lock(&ctx->lock);

	for (off = 0; off < size; off += PVR_MMU_PAGE_SIZE) {
		u64 va = iova + off;
		u64 paddr = (u64)pa + off;
		u32 pc_idx = (u32)((va >> PVR_MMU_PC_SHIFT) & PVR_MMU_PC_MASK);
		u32 pd_idx = (u32)((va >> PVR_MMU_PD_SHIFT) & PVR_MMU_PD_MASK);
		u32 pt_idx = (u32)((va >> PVR_MMU_PT_SHIFT) & PVR_MMU_PT_MASK);
		struct pvr_mmu_pd *pd = ctx->pds[pc_idx];
		struct pvr_mmu_pt *pt;

		if (!pd) {
			pd = kvzalloc(sizeof(*pd), GFP_KERNEL);
			if (!pd) {
				ret = -ENOMEM;
				break;
			}
			pd->cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
						     &pd->dma, GFP_KERNEL);
			if (!pd->cpu) {
				kvfree(pd);
				ret = -ENOMEM;
				break;
			}
			memset(pd->cpu, 0, PVR_MMU_PAGE_SIZE);
			dma_wmb();
			ctx->pds[pc_idx] = pd;
			WRITE_ONCE(ctx->pc_cpu[pc_idx], pvr_mmu_pc_entry(pd->dma));
		}

		pt = pd->pts[pd_idx];
		if (!pt) {
			pt = kzalloc(sizeof(*pt), GFP_KERNEL);
			if (!pt) {
				ret = -ENOMEM;
				break;
			}
			pt->cpu = dma_alloc_coherent(ldev->dev, PVR_MMU_PAGE_SIZE,
						     &pt->dma, GFP_KERNEL);
			if (!pt->cpu) {
				kfree(pt);
				ret = -ENOMEM;
				break;
			}
			memset(pt->cpu, 0, PVR_MMU_PAGE_SIZE);
			dma_wmb();
			pd->pts[pd_idx] = pt;
			WRITE_ONCE(pd->cpu[pd_idx], pvr_mmu_pd_entry(pt->dma));
		}

		WRITE_ONCE(pt->cpu[pt_idx], pvr_mmu_pt_entry(paddr));
	}

	if (ret)
		pvr_mmu_clear_range_locked(ctx, iova, off);

	dma_wmb();
	mutex_unlock(&ctx->lock);
	return ret;
}

int lgpu_pvr_mmu_unmap(struct lgpu_device *ldev, u64 iova, u64 size)
{
	struct pvr_mmu_ctx *ctx = ldev->vm_priv;

	if (!ctx)
		return -ENODEV;
	if (!size || (iova & (PVR_MMU_PAGE_SIZE - 1U)) ||
	    (size & (PVR_MMU_PAGE_SIZE - 1U)))
		return -EINVAL;
	if (iova >= PVR_MMU_VA_SIZE || size > PVR_MMU_VA_SIZE - iova)
		return -EINVAL;

	mutex_lock(&ctx->lock);
	pvr_mmu_clear_range_locked(ctx, iova, size);
	dma_wmb();
	mutex_unlock(&ctx->lock);
	return 0;
}

int lgpu_pvr_mmu_translate(struct lgpu_device *ldev, u64 iova, dma_addr_t *pa_out)
{
	struct pvr_mmu_ctx *ctx = ldev->vm_priv;
	u32 pc_idx, pd_idx, pt_idx;
	struct pvr_mmu_pd *pd;
	struct pvr_mmu_pt *pt;
	u64 pte;

	if (!ctx)
		return -ENODEV;
	if (!pa_out)
		return -EINVAL;
	if (iova >= PVR_MMU_VA_SIZE)
		return -EFAULT;

	pc_idx = (u32)((iova >> PVR_MMU_PC_SHIFT) & PVR_MMU_PC_MASK);
	pd_idx = (u32)((iova >> PVR_MMU_PD_SHIFT) & PVR_MMU_PD_MASK);
	pt_idx = (u32)((iova >> PVR_MMU_PT_SHIFT) & PVR_MMU_PT_MASK);

	mutex_lock(&ctx->lock);
	pd = ctx->pds[pc_idx];
	if (!pd) {
		mutex_unlock(&ctx->lock);
		return -EFAULT;
	}
	pt = pd->pts[pd_idx];
	if (!pt) {
		mutex_unlock(&ctx->lock);
		return -EFAULT;
	}
	pte = READ_ONCE(pt->cpu[pt_idx]);
	mutex_unlock(&ctx->lock);

	if (!(pte & PVR_MMU_PT_VALID))
		return -EFAULT;

	*pa_out = (dma_addr_t)((pte & PVR_MMU_PA_MASK) |
			       (iova & (PVR_MMU_PAGE_SIZE - 1U)));
	return 0;
}
