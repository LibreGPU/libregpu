/* SPDX-License-Identifier: MIT */
/*
 * LibreGPU winsys backend for Mesa Imagination (PowerVR) Vulkan driver.
 *
 * Maps Mesa pvr_winsys_ops to LibreGPU vendor-neutral DRM_IOCTL_LGPU_* UAPI.
 */

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <xf86drm.h>

#include "pvr_device_info.h"
#include "pvr_lgpu_winsys.h"
#include "pvr_macros.h"
#include "pvr_types.h"
#include "pvr_winsys.h"
#include "pvr_winsys_helper.h"
#include "util/bitscan.h"
#include "util/log.h"
#include "util/macros.h"
#include "util/os_misc.h"
#include "util/rwlock.h"
#include "util/sparse_array.h"
#include "util/u_atomic.h"
#include "util/u_math.h"
#include "vk_alloc.h"
#include "vk_drm_syncobj.h"
#include "vk_log.h"
#include "vk_sync.h"
#include "vk_sync_timeline.h"

/*
 * Default virtual address space layout for LibreGPU PowerVR targets.
 * All regions fit within a 36-bit or 40-bit GPU VA space and stay non-zero.
 */
#define LGPU_HEAP_CARVEOUT_SIZE       UINT64_C(0x000010000) /* 64 KiB */
#define LGPU_HEAP_GENERAL_BASE        UINT64_C(0x010000000)
#define LGPU_HEAP_GENERAL_SIZE        UINT64_C(0x400000000) /* 16 GiB */
#define LGPU_HEAP_PDS_BASE            UINT64_C(0x500000000)
#define LGPU_HEAP_PDS_SIZE            UINT64_C(0x100000000) /* 4 GiB */
#define LGPU_HEAP_USC_BASE            UINT64_C(0x600000000)
#define LGPU_HEAP_USC_SIZE            UINT64_C(0x100000000) /* 4 GiB */
#define LGPU_HEAP_VIS_TEST_BASE       UINT64_C(0x700000000)
#define LGPU_HEAP_VIS_TEST_SIZE       UINT64_C(0x020000000) /* 512 MiB */
#define LGPU_HEAP_TRANSFER_FRAG_BASE  UINT64_C(0x740000000)
#define LGPU_HEAP_TRANSFER_FRAG_SIZE  UINT64_C(0x020000000) /* 512 MiB */
#define LGPU_HEAP_RGN_HDR_BASE        UINT64_C(0x800000000)
#define LGPU_HEAP_RGN_HDR_SIZE        UINT64_C(0x040000000) /* 1 GiB */

/* Staging ring for firmware command streams passed to DRM_IOCTL_LGPU_SUBMIT. */
#define LGPU_STAGE_RING_SIZE          UINT64_C(0x10000) /* 64 KiB */
#define LGPU_STAGE_SLOT_ALIGN         64U

/* Default Rogue free-list and common-store runtime fallback values. */
#define LGPU_DEFAULT_FL_MIN_PAGES     64U
#define LGPU_DEFAULT_FL_MAX_PAGES     262144U
#define LGPU_DEFAULT_SHARED_BYTES     16384U
#define LGPU_DEFAULT_MAX_COEFFS       16384U
#define LGPU_DEFAULT_CDM_LOCAL_REGS   4096U

struct pvr_lgpu_winsys_heap {
   struct pvr_winsys_heap base;
};

struct pvr_lgpu_winsys_bo {
   struct pvr_winsys_bo base;
   uint64_t mmap_offset;
   uint32_t handle;
   uint32_t flags;
   int ref_count;
};

struct pvr_lgpu_winsys_vma {
   struct pvr_winsys_vma base;
};

struct pvr_lgpu_winsys_free_list {
   struct pvr_winsys_free_list base;
   struct pvr_winsys_vma *vma;
   uint32_t initial_num_pages;
   uint32_t max_num_pages;
};

struct pvr_lgpu_winsys_rt_dataset {
   struct pvr_winsys_rt_dataset base;
   uint32_t width;
   uint32_t height;
   uint32_t samples;
   uint16_t layers;
   pvr_dev_addr_t tpc_dev_addr;
   pvr_dev_addr_t rgn_header_dev_addr[ROGUE_NUM_RTDATAS];
};

struct pvr_lgpu_winsys_render_ctx {
   struct pvr_winsys_render_ctx base;
   uint32_t priority;
   pvr_dev_addr_t vdm_callstack_addr;
};

struct pvr_lgpu_winsys_compute_ctx {
   struct pvr_winsys_compute_ctx base;
   uint32_t priority;
};

struct pvr_lgpu_winsys_transfer_ctx {
   struct pvr_winsys_transfer_ctx base;
   uint32_t priority;
};

struct pvr_lgpu_winsys {
   struct pvr_winsys base;

   struct lgpu_winsys_info info;

   struct u_rwlock dmabuf_bo_lock;
   struct util_sparse_array bo_map;

   struct pvr_lgpu_winsys_heap general_heap;
   struct pvr_lgpu_winsys_heap pds_heap;
   struct pvr_lgpu_winsys_heap usc_heap;
   struct pvr_lgpu_winsys_heap vis_test_heap;
   struct pvr_lgpu_winsys_heap transfer_frag_heap;
   struct pvr_lgpu_winsys_heap rgn_hdr_heap;

   struct pvr_winsys_vma *general_vma;
   struct pvr_winsys_vma *pds_vma;
   struct pvr_winsys_vma *usc_vma;

   /* Mapped staging ring for submitting fw_stream descriptors by GPU IOVA. */
   pthread_mutex_t stage_lock;
   struct pvr_winsys_bo *stage_bo;
   struct pvr_winsys_vma *stage_vma;
   uint64_t stage_offset;

   /* Most recent kernel fence slot and value for optional fence waits. */
   uint32_t last_fence_id;
   uint64_t last_fence_val;
};

#define to_pvr_lgpu_winsys(ws) \
   container_of((ws), struct pvr_lgpu_winsys, base)
#define to_pvr_lgpu_winsys_bo(bo) \
   container_of((bo), struct pvr_lgpu_winsys_bo, base)
#define to_pvr_lgpu_winsys_vma(vma) \
   container_of((vma), struct pvr_lgpu_winsys_vma, base)
#define to_pvr_lgpu_winsys_free_list(fl) \
   container_of((fl), struct pvr_lgpu_winsys_free_list, base)
#define to_pvr_lgpu_winsys_rt_dataset(rt) \
   container_of((rt), struct pvr_lgpu_winsys_rt_dataset, base)
#define to_pvr_lgpu_winsys_render_ctx(ctx) \
   container_of((ctx), struct pvr_lgpu_winsys_render_ctx, base)
#define to_pvr_lgpu_winsys_compute_ctx(ctx) \
   container_of((ctx), struct pvr_lgpu_winsys_compute_ctx, base)
#define to_pvr_lgpu_winsys_transfer_ctx(ctx) \
   container_of((ctx), struct pvr_lgpu_winsys_transfer_ctx, base)

static uint32_t
pvr_lgpu_priority_from_winsys(enum pvr_winsys_ctx_priority priority)
{
   switch (priority) {
   case PVR_WINSYS_CTX_PRIORITY_LOW:
      return LGPU_CMD_PRIO_LOW;
   case PVR_WINSYS_CTX_PRIORITY_HIGH:
      return LGPU_CMD_PRIO_HIGH;
   case PVR_WINSYS_CTX_PRIORITY_MEDIUM:
   default:
      return LGPU_CMD_PRIO_NORMAL;
   }
}

static VkResult
pvr_lgpu_query_device_info(int render_fd, struct lgpu_winsys_info *info_out)
{
   struct drm_lgpu_get_info raw = { 0 };
   VkResult result;

   result = pvr_ioctlf(render_fd,
                       DRM_IOCTL_LGPU_GET_INFO,
                       &raw,
                       VK_ERROR_INITIALIZATION_FAILED,
                       "Failed to query LibreGPU device info");
   if (result != VK_SUCCESS)
      return result;

   if (raw.abi_major != LGPU_ABI_MAJOR) {
      return vk_errorf(NULL,
                       VK_ERROR_INCOMPATIBLE_DRIVER,
                       "Incompatible LibreGPU ABI version %u.%u (expected %u.x)",
                       raw.abi_major,
                       raw.abi_minor,
                       LGPU_ABI_MAJOR);
   }

   info_out->abi_major = raw.abi_major;
   info_out->abi_minor = raw.abi_minor;
   info_out->vendor_id = raw.vendor_id;
   info_out->arch_id = raw.arch_id;
   info_out->device_id = raw.device_id;
   info_out->caps_engines = raw.caps_engines;
   info_out->caps_features = raw.caps_features;
   info_out->fw_version = raw.fw_version;
   info_out->fw_state = raw.fw_state;
   info_out->num_cores = raw.num_cores;
   info_out->va_bits = raw.va_bits;
   info_out->pa_bits = raw.pa_bits;
   info_out->limits = raw.limits;

   return VK_SUCCESS;
}

static uint64_t
pvr_lgpu_stage_upload(struct pvr_lgpu_winsys *lgpu_ws,
                      const void *data,
                      uint32_t len)
{
   uint64_t aligned_len;
   uint64_t offset;

   if (!data || len == 0 || !lgpu_ws->stage_bo || !lgpu_ws->stage_bo->map)
      return 0;

   aligned_len = ALIGN_POT((uint64_t)len, LGPU_STAGE_SLOT_ALIGN);
   if (aligned_len > LGPU_STAGE_RING_SIZE)
      return 0;

   pthread_mutex_lock(&lgpu_ws->stage_lock);

   if (lgpu_ws->stage_offset + aligned_len > LGPU_STAGE_RING_SIZE)
      lgpu_ws->stage_offset = 0;

   offset = lgpu_ws->stage_offset;
   lgpu_ws->stage_offset += aligned_len;

   pthread_mutex_unlock(&lgpu_ws->stage_lock);

   memcpy((uint8_t *)lgpu_ws->stage_bo->map + offset, data, len);
   return lgpu_ws->stage_vma->dev_addr.addr + offset;
}

static inline struct pvr_lgpu_winsys_bo *
pvr_lgpu_lookup_bo(struct pvr_lgpu_winsys *lgpu_ws, uint32_t handle)
{
   return (struct pvr_lgpu_winsys_bo *)util_sparse_array_get(&lgpu_ws->bo_map,
                                                             handle);
}

static void pvr_lgpu_bo_acquire(struct pvr_lgpu_winsys_bo *lgpu_bo)
{
   p_atomic_inc(&lgpu_bo->ref_count);
}

static void pvr_lgpu_bo_release(struct pvr_lgpu_winsys_bo *lgpu_bo)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(lgpu_bo->base.ws);
   int ref;

   /* Lock-free fast path when this is not the final reference. */
   ref = p_atomic_read(&lgpu_bo->ref_count);
   while (ref > 1) {
      if (p_atomic_cmpxchg(&lgpu_bo->ref_count, ref, ref - 1) == ref)
         return;
      ref = p_atomic_read(&lgpu_bo->ref_count);
   }

   u_rwlock_rdlock(&lgpu_ws->dmabuf_bo_lock);

   if (p_atomic_dec_return(&lgpu_bo->ref_count) == 0) {
      struct drm_gem_close args = {
         .handle = lgpu_bo->handle,
      };

      memset(lgpu_bo, 0, sizeof(*lgpu_bo));

      pvr_ioctlf(lgpu_ws->base.render_fd,
                 DRM_IOCTL_GEM_CLOSE,
                 &args,
                 VK_ERROR_UNKNOWN,
                 "Failed to close LibreGPU GEM BO");
   }

   u_rwlock_rdunlock(&lgpu_ws->dmabuf_bo_lock);
}

static VkResult
pvr_lgpu_winsys_buffer_create_from_fd(struct pvr_winsys *ws,
                                      int fd,
                                      struct pvr_winsys_bo **const bo_out)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ws);
   struct drm_prime_handle prime = {
      .fd = fd,
   };
   struct pvr_lgpu_winsys_bo *lgpu_bo;
   VkResult result;
   off_t size;

   size = lseek(fd, 0, SEEK_END);
   if (size == (off_t)-1)
      return vk_error(NULL, VK_ERROR_INVALID_EXTERNAL_HANDLE);

   u_rwlock_wrlock(&lgpu_ws->dmabuf_bo_lock);

   result = pvr_ioctlf(ws->render_fd,
                       DRM_IOCTL_PRIME_FD_TO_HANDLE,
                       &prime,
                       VK_ERROR_INVALID_EXTERNAL_HANDLE,
                       "Failed to import PRIME dma-buf fd");
   if (result != VK_SUCCESS) {
      u_rwlock_wrunlock(&lgpu_ws->dmabuf_bo_lock);
      return result;
   }

   lgpu_bo = pvr_lgpu_lookup_bo(lgpu_ws, prime.handle);
   if (p_atomic_read(&lgpu_bo->ref_count) == 0) {
      lgpu_bo->base.ws = ws;
      lgpu_bo->base.size = (uint64_t)size;
      lgpu_bo->base.is_imported = true;
      lgpu_bo->handle = prime.handle;
      p_atomic_set(&lgpu_bo->ref_count, 1);
   } else {
      pvr_lgpu_bo_acquire(lgpu_bo);
   }

   u_rwlock_wrunlock(&lgpu_ws->dmabuf_bo_lock);

   *bo_out = &lgpu_bo->base;
   return VK_SUCCESS;
}

static VkResult
pvr_lgpu_display_buffer_create(struct pvr_lgpu_winsys *lgpu_ws,
                               uint64_t size,
                               struct pvr_winsys_bo **const bo_out)
{
   struct drm_prime_handle prime = {
      .flags = DRM_CLOEXEC | DRM_RDWR,
   };
   uint32_t handle = 0;
   VkResult result;

   result = pvr_winsys_helper_display_buffer_create(&lgpu_ws->base, size, &handle);
   if (result != VK_SUCCESS)
      return result;

   prime.handle = handle;
   result = pvr_ioctlf(lgpu_ws->base.display_fd,
                       DRM_IOCTL_PRIME_HANDLE_TO_FD,
                       &prime,
                       VK_ERROR_OUT_OF_HOST_MEMORY,
                       "Failed to export display dumb buffer");
   pvr_winsys_helper_display_buffer_destroy(&lgpu_ws->base, handle);
   if (result != VK_SUCCESS)
      return result;

   result = pvr_lgpu_winsys_buffer_create_from_fd(&lgpu_ws->base,
                                                  prime.fd,
                                                  bo_out);
   close(prime.fd);
   return result;
}

static VkResult
pvr_lgpu_winsys_buffer_create(struct pvr_winsys *ws,
                              uint64_t size,
                              uint64_t alignment,
                              enum pvr_winsys_bo_type type,
                              uint32_t flags,
                              struct pvr_winsys_bo **const bo_out)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ws);
   struct drm_lgpu_bo_create args = { 0 };
   struct pvr_lgpu_winsys_bo *lgpu_bo;
   VkResult result;

   assert(util_is_power_of_two_nonzero64(alignment));
   size = ALIGN_POT(size, alignment);
   size = ALIGN_POT(size, ws->page_size);

   if (type == PVR_WINSYS_BO_TYPE_DISPLAY)
      return pvr_lgpu_display_buffer_create(lgpu_ws, size, bo_out);

   args.size = size;
   args.flags = flags;

   result = pvr_ioctlf(ws->render_fd,
                       DRM_IOCTL_LGPU_BO_CREATE,
                       &args,
                       VK_ERROR_OUT_OF_DEVICE_MEMORY,
                       "Failed to create LibreGPU BO");
   if (result != VK_SUCCESS)
      return result;

   lgpu_bo = pvr_lgpu_lookup_bo(lgpu_ws, args.handle);
   assert(lgpu_bo && lgpu_bo->handle == 0);

   lgpu_bo->base.ws = ws;
   lgpu_bo->base.size = size;
   lgpu_bo->base.map = NULL;
   lgpu_bo->base.is_imported = false;
   lgpu_bo->mmap_offset = 0;
   lgpu_bo->handle = args.handle;
   lgpu_bo->flags = flags;
   p_atomic_set(&lgpu_bo->ref_count, 1);

   *bo_out = &lgpu_bo->base;
   return VK_SUCCESS;
}

static void pvr_lgpu_winsys_buffer_destroy(struct pvr_winsys_bo *bo)
{
   pvr_lgpu_bo_release(to_pvr_lgpu_winsys_bo(bo));
}

static VkResult
pvr_lgpu_winsys_buffer_get_fd(struct pvr_winsys_bo *bo, int *const fd_out)
{
   struct pvr_lgpu_winsys_bo *lgpu_bo = to_pvr_lgpu_winsys_bo(bo);
   struct drm_prime_handle prime = {
      .handle = lgpu_bo->handle,
      .flags = DRM_CLOEXEC | DRM_RDWR,
   };
   VkResult result;

   result = pvr_ioctlf(bo->ws->render_fd,
                       DRM_IOCTL_PRIME_HANDLE_TO_FD,
                       &prime,
                       VK_ERROR_OUT_OF_HOST_MEMORY,
                       "Failed to export LibreGPU BO to PRIME fd");
   if (result != VK_SUCCESS)
      return result;

   *fd_out = prime.fd;
   return VK_SUCCESS;
}

static VkResult pvr_lgpu_winsys_buffer_map(struct pvr_winsys_bo *bo, void *addr)
{
   struct pvr_lgpu_winsys_bo *lgpu_bo = to_pvr_lgpu_winsys_bo(bo);
   void *map = NULL;
   VkResult result;

   assert(!bo->map);

   if (!lgpu_bo->mmap_offset) {
      struct drm_lgpu_bo_mmap_offset args = {
         .handle = lgpu_bo->handle,
      };

      result = pvr_ioctlf(bo->ws->render_fd,
                          DRM_IOCTL_LGPU_BO_MMAP_OFFSET,
                          &args,
                          VK_ERROR_MEMORY_MAP_FAILED,
                          "Failed to get LibreGPU BO mmap offset");
      if (result != VK_SUCCESS)
         return result;

      lgpu_bo->mmap_offset = args.offset;
   }

   result = pvr_mmap(addr,
                     bo->size,
                     PROT_READ | PROT_WRITE,
                     MAP_SHARED,
                     bo->ws->render_fd,
                     (off_t)lgpu_bo->mmap_offset,
                     &map);
   if (result != VK_SUCCESS)
      return result;

   pvr_lgpu_bo_acquire(lgpu_bo);
   bo->map = map;

   return VK_SUCCESS;
}

static VkResult
pvr_lgpu_winsys_buffer_unmap(struct pvr_winsys_bo *bo, bool reserve)
{
   struct pvr_lgpu_winsys_bo *lgpu_bo = to_pvr_lgpu_winsys_bo(bo);
   VkResult result;

   assert(bo->map);

   result = pvr_munmap(bo->map, bo->size, reserve);
   bo->map = NULL;
   pvr_lgpu_bo_release(lgpu_bo);

   return result;
}

static VkResult
pvr_lgpu_heap_alloc_carveout(struct pvr_winsys_heap *const heap,
                             const pvr_dev_addr_t carveout_dev_addr,
                             uint64_t size,
                             uint64_t alignment,
                             struct pvr_winsys_vma **const vma_out)
{
   struct pvr_lgpu_winsys_vma *lgpu_vma;

   assert(util_is_power_of_two_nonzero64(alignment));

   lgpu_vma = vk_zalloc(heap->ws->alloc,
                        sizeof(*lgpu_vma),
                        8,
                        VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!lgpu_vma)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   alignment = MAX2(alignment, heap->page_size);
   size = ALIGN_POT(size, alignment);

   lgpu_vma->base.dev_addr = carveout_dev_addr;
   lgpu_vma->base.heap = heap;
   lgpu_vma->base.size = size;

   p_atomic_inc(&heap->ref_count);

   *vma_out = &lgpu_vma->base;
   return VK_SUCCESS;
}

static VkResult
pvr_lgpu_winsys_heap_alloc(struct pvr_winsys_heap *heap,
                           uint64_t size,
                           uint64_t alignment,
                           struct pvr_winsys_vma **const vma_out)
{
   struct pvr_lgpu_winsys_vma *lgpu_vma;
   VkResult result;

   lgpu_vma = vk_zalloc(heap->ws->alloc,
                        sizeof(*lgpu_vma),
                        8,
                        VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!lgpu_vma)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   result = pvr_winsys_helper_heap_alloc(heap, size, alignment, &lgpu_vma->base);
   if (result != VK_SUCCESS) {
      vk_free(heap->ws->alloc, lgpu_vma);
      return result;
   }

   *vma_out = &lgpu_vma->base;
   return VK_SUCCESS;
}

static void pvr_lgpu_winsys_heap_free(struct pvr_winsys_vma *vma)
{
   struct pvr_lgpu_winsys_vma *lgpu_vma = to_pvr_lgpu_winsys_vma(vma);
   const uint64_t carveout_addr = vma->heap->static_data_carveout_addr.addr;

   assert(!vma->bo);

   if (vma->dev_addr.addr >= carveout_addr &&
       vma->dev_addr.addr <
          (carveout_addr + vma->heap->static_data_carveout_size)) {
      p_atomic_dec(&vma->heap->ref_count);
   } else {
      pvr_winsys_helper_heap_free(vma);
   }

   vk_free(vma->heap->ws->alloc, lgpu_vma);
}

static VkResult pvr_lgpu_winsys_vma_map(struct pvr_winsys_vma *vma,
                                        struct pvr_winsys_bo *bo,
                                        uint64_t offset,
                                        uint64_t size,
                                        pvr_dev_addr_t *const dev_addr_out)
{
   struct pvr_lgpu_winsys_bo *lgpu_bo = to_pvr_lgpu_winsys_bo(bo);
   const uint32_t virt_offset = offset & (vma->heap->page_size - 1U);
   const uint64_t aligned_size =
      ALIGN_POT(virt_offset + size, vma->heap->page_size);
   struct drm_lgpu_vm_map args = {
      .handle = lgpu_bo->handle,
      .flags = lgpu_bo->flags,
      .iova = vma->dev_addr.addr,
      .size = aligned_size,
   };
   VkResult result;

   assert(!vma->bo);

   if (ALIGN_POT(offset + size, vma->heap->page_size) > bo->size ||
       aligned_size > vma->size) {
      return vk_error(NULL, VK_ERROR_MEMORY_MAP_FAILED);
   }

   result = pvr_ioctlf(bo->ws->render_fd,
                       DRM_IOCTL_LGPU_VM_MAP,
                       &args,
                       VK_ERROR_MEMORY_MAP_FAILED,
                       "Failed to map LibreGPU VMA");
   if (result != VK_SUCCESS)
      return result;

   pvr_lgpu_bo_acquire(lgpu_bo);

   vma->bo = bo;
   vma->bo_offset = offset;
   vma->mapped_size = aligned_size;

   if (dev_addr_out)
      *dev_addr_out = PVR_DEV_ADDR_OFFSET(vma->dev_addr, virt_offset);

   return VK_SUCCESS;
}

static void pvr_lgpu_winsys_vma_unmap(struct pvr_winsys_vma *vma)
{
   struct pvr_lgpu_winsys_bo *lgpu_bo = to_pvr_lgpu_winsys_bo(vma->bo);
   struct drm_lgpu_vm_unmap args = {
      .iova = vma->dev_addr.addr,
      .size = vma->mapped_size,
   };

   assert(vma->bo);

   pvr_ioctlf(vma->bo->ws->render_fd,
              DRM_IOCTL_LGPU_VM_UNMAP,
              &args,
              VK_ERROR_UNKNOWN,
              "Failed to unmap LibreGPU VMA");

   pvr_lgpu_bo_release(lgpu_bo);
   vma->bo = NULL;
}

static VkResult
pvr_lgpu_winsys_free_list_create(struct pvr_winsys *ws,
                                 struct pvr_winsys_vma *free_list_vma,
                                 uint32_t initial_num_pages,
                                 uint32_t max_num_pages,
                                 UNUSED uint32_t grow_num_pages,
                                 UNUSED uint32_t grow_threshold,
                                 UNUSED struct pvr_winsys_free_list *parent_free_list,
                                 struct pvr_winsys_free_list **const free_list_out)
{
   struct pvr_lgpu_winsys_free_list *fl;

   fl = vk_zalloc(ws->alloc,
                  sizeof(*fl),
                  8,
                  VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!fl)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   fl->base.ws = ws;
   fl->vma = free_list_vma;
   fl->initial_num_pages = initial_num_pages;
   fl->max_num_pages = max_num_pages;

   *free_list_out = &fl->base;
   return VK_SUCCESS;
}

static void
pvr_lgpu_winsys_free_list_destroy(struct pvr_winsys_free_list *free_list)
{
   struct pvr_lgpu_winsys_free_list *fl =
      to_pvr_lgpu_winsys_free_list(free_list);

   vk_free(free_list->ws->alloc, fl);
}

static VkResult
pvr_lgpu_winsys_rt_dataset_create(
   struct pvr_winsys *ws,
   const struct pvr_winsys_rt_dataset_create_info *create_info,
   UNUSED const struct pvr_device_info *dev_info,
   struct pvr_winsys_rt_dataset **const rt_dataset_out)
{
   struct pvr_lgpu_winsys_rt_dataset *rt;

   rt = vk_zalloc(ws->alloc,
                  sizeof(*rt),
                  8,
                  VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!rt)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   rt->base.ws = ws;
   rt->width = create_info->width;
   rt->height = create_info->height;
   rt->samples = create_info->samples;
   rt->layers = create_info->layers;
   rt->tpc_dev_addr = create_info->tpc_dev_addr;

   for (uint32_t i = 0; i < ROGUE_NUM_RTDATAS; i++)
      rt->rgn_header_dev_addr[i] = create_info->rt_datas[i].rgn_header_dev_addr;

   *rt_dataset_out = &rt->base;
   return VK_SUCCESS;
}

static void
pvr_lgpu_winsys_rt_dataset_destroy(struct pvr_winsys_rt_dataset *rt_dataset)
{
   struct pvr_lgpu_winsys_rt_dataset *rt =
      to_pvr_lgpu_winsys_rt_dataset(rt_dataset);

   vk_free(rt_dataset->ws->alloc, rt);
}

static VkResult
pvr_lgpu_winsys_render_ctx_create(
   struct pvr_winsys *ws,
   struct pvr_winsys_render_ctx_create_info *create_info,
   UNUSED const struct pvr_device_info *dev_info,
   struct pvr_winsys_render_ctx **const ctx_out)
{
   struct pvr_lgpu_winsys_render_ctx *ctx;

   ctx = vk_zalloc(ws->alloc,
                   sizeof(*ctx),
                   8,
                   VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!ctx)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   ctx->base.ws = ws;
   ctx->priority = pvr_lgpu_priority_from_winsys(create_info->priority);
   ctx->vdm_callstack_addr = create_info->vdm_callstack_addr;

   *ctx_out = &ctx->base;
   return VK_SUCCESS;
}

static void
pvr_lgpu_winsys_render_ctx_destroy(struct pvr_winsys_render_ctx *ctx)
{
   vk_free(ctx->ws->alloc, to_pvr_lgpu_winsys_render_ctx(ctx));
}

static VkResult
pvr_lgpu_winsys_render_submit(
   const struct pvr_winsys_render_ctx *ctx,
   const struct pvr_winsys_render_submit_info *submit_info,
   UNUSED const struct pvr_device_info *dev_info,
   struct vk_sync *signal_sync_geom,
   struct vk_sync *signal_sync_frag)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ctx->ws);
   const struct pvr_lgpu_winsys_render_ctx *lgpu_ctx =
      to_pvr_lgpu_winsys_render_ctx(ctx);
   const struct pvr_lgpu_winsys_rt_dataset *rt =
      to_pvr_lgpu_winsys_rt_dataset(submit_info->rt_dataset);
   struct drm_lgpu_submit req = { 0 };
   struct vk_sync *in_sync = NULL;
   struct vk_sync *out_sync = NULL;
   VkResult result;

   req.engine = LGPU_ENGINE_3D;
   req.priority = lgpu_ctx->priority;
   req.flags = lgpu_ctx->priority & LGPU_CMD_PRIO_MASK;
   req.arg0 = pvr_lgpu_stage_upload(lgpu_ws,
                                    submit_info->geometry.fw_stream,
                                    submit_info->geometry.fw_stream_len);
   if (submit_info->has_fragment_job) {
      req.arg1 = pvr_lgpu_stage_upload(lgpu_ws,
                                       submit_info->fragment.fw_stream,
                                       submit_info->fragment.fw_stream_len);
   }

   if (rt && submit_info->rt_data_idx < ROGUE_NUM_RTDATAS)
      req.arg2 = rt->rgn_header_dev_addr[submit_info->rt_data_idx].addr;

   in_sync = submit_info->geometry.wait ? submit_info->geometry.wait :
                                          submit_info->fragment.wait;
   if (in_sync) {
      assert(!(in_sync->flags & VK_SYNC_IS_TIMELINE));
      req.in_syncobj = vk_sync_as_drm_syncobj(in_sync)->syncobj;
   }

   out_sync = signal_sync_frag ? signal_sync_frag : signal_sync_geom;
   if (out_sync) {
      assert(!(out_sync->flags & VK_SYNC_IS_TIMELINE));
      req.out_syncobj = vk_sync_as_drm_syncobj(out_sync)->syncobj;
   }

   result = pvr_ioctlf(lgpu_ws->base.render_fd,
                       DRM_IOCTL_LGPU_SUBMIT,
                       &req,
                       VK_ERROR_OUT_OF_DEVICE_MEMORY,
                       "Failed to submit LibreGPU 3D job");
   if (result != VK_SUCCESS)
      return result;

   p_atomic_set(&lgpu_ws->last_fence_id, req.fence_id);
   p_atomic_set(&lgpu_ws->last_fence_val, req.fence_val);

   /* Propagate completion to geometry syncobj when both syncs are provided. */
   if (signal_sync_geom && signal_sync_frag) {
      struct drm_syncobj_transfer xfer = {
         .src_handle = vk_sync_as_drm_syncobj(signal_sync_frag)->syncobj,
         .dst_handle = vk_sync_as_drm_syncobj(signal_sync_geom)->syncobj,
      };
      pvr_ioctlf(lgpu_ws->base.render_fd,
                 DRM_IOCTL_SYNCOBJ_TRANSFER,
                 &xfer,
                 VK_ERROR_OUT_OF_DEVICE_MEMORY,
                 "Failed to mirror 3D geometry syncobj");
   }

   return VK_SUCCESS;
}

static VkResult
pvr_lgpu_winsys_compute_ctx_create(
   struct pvr_winsys *ws,
   const struct pvr_winsys_compute_ctx_create_info *create_info,
   UNUSED const struct pvr_device_info *dev_info,
   struct pvr_winsys_compute_ctx **const ctx_out)
{
   struct pvr_lgpu_winsys_compute_ctx *ctx;

   ctx = vk_zalloc(ws->alloc,
                   sizeof(*ctx),
                   8,
                   VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!ctx)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   ctx->base.ws = ws;
   ctx->priority = pvr_lgpu_priority_from_winsys(create_info->priority);

   *ctx_out = &ctx->base;
   return VK_SUCCESS;
}

static void
pvr_lgpu_winsys_compute_ctx_destroy(struct pvr_winsys_compute_ctx *ctx)
{
   vk_free(ctx->ws->alloc, to_pvr_lgpu_winsys_compute_ctx(ctx));
}

static VkResult
pvr_lgpu_winsys_compute_submit(
   const struct pvr_winsys_compute_ctx *ctx,
   const struct pvr_winsys_compute_submit_info *submit_info,
   UNUSED const struct pvr_device_info *dev_info,
   struct vk_sync *signal_sync)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ctx->ws);
   const struct pvr_lgpu_winsys_compute_ctx *lgpu_ctx =
      to_pvr_lgpu_winsys_compute_ctx(ctx);
   struct drm_lgpu_submit req = { 0 };
   VkResult result;

   req.engine = LGPU_ENGINE_COMPUTE;
   req.priority = lgpu_ctx->priority;
   req.flags = lgpu_ctx->priority & LGPU_CMD_PRIO_MASK;
   req.arg0 = pvr_lgpu_stage_upload(lgpu_ws,
                                    submit_info->fw_stream,
                                    submit_info->fw_stream_len);
   req.arg1 = submit_info->fw_stream_len;

   if (submit_info->wait) {
      assert(!(submit_info->wait->flags & VK_SYNC_IS_TIMELINE));
      req.in_syncobj = vk_sync_as_drm_syncobj(submit_info->wait)->syncobj;
   }

   if (signal_sync) {
      assert(!(signal_sync->flags & VK_SYNC_IS_TIMELINE));
      req.out_syncobj = vk_sync_as_drm_syncobj(signal_sync)->syncobj;
   }

   result = pvr_ioctlf(lgpu_ws->base.render_fd,
                       DRM_IOCTL_LGPU_SUBMIT,
                       &req,
                       VK_ERROR_OUT_OF_DEVICE_MEMORY,
                       "Failed to submit LibreGPU compute job");
   if (result != VK_SUCCESS)
      return result;

   p_atomic_set(&lgpu_ws->last_fence_id, req.fence_id);
   p_atomic_set(&lgpu_ws->last_fence_val, req.fence_val);

   return VK_SUCCESS;
}

static VkResult
pvr_lgpu_winsys_transfer_ctx_create(
   struct pvr_winsys *ws,
   const struct pvr_winsys_transfer_ctx_create_info *create_info,
   struct pvr_winsys_transfer_ctx **const ctx_out)
{
   struct pvr_lgpu_winsys_transfer_ctx *ctx;

   ctx = vk_zalloc(ws->alloc,
                   sizeof(*ctx),
                   8,
                   VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!ctx)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   ctx->base.ws = ws;
   ctx->priority = pvr_lgpu_priority_from_winsys(create_info->priority);

   *ctx_out = &ctx->base;
   return VK_SUCCESS;
}

static void
pvr_lgpu_winsys_transfer_ctx_destroy(struct pvr_winsys_transfer_ctx *ctx)
{
   vk_free(ctx->ws->alloc, to_pvr_lgpu_winsys_transfer_ctx(ctx));
}

static VkResult
pvr_lgpu_winsys_transfer_submit(
   const struct pvr_winsys_transfer_ctx *ctx,
   const struct pvr_winsys_transfer_submit_info *submit_info,
   UNUSED const struct pvr_device_info *dev_info,
   struct vk_sync *signal_sync)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ctx->ws);
   const struct pvr_lgpu_winsys_transfer_ctx *lgpu_ctx =
      to_pvr_lgpu_winsys_transfer_ctx(ctx);
   const uint32_t count = submit_info->cmd_count ? submit_info->cmd_count : 1U;
   VkResult result = VK_SUCCESS;

   for (uint32_t i = 0; i < count; i++) {
      struct drm_lgpu_submit req = { 0 };

      req.engine = LGPU_ENGINE_2D;
      req.priority = lgpu_ctx->priority;
      req.flags = lgpu_ctx->priority & LGPU_CMD_PRIO_MASK;

      if (i < submit_info->cmd_count) {
         const struct pvr_winsys_transfer_cmd *cmd = &submit_info->cmds[i];
         req.arg0 = pvr_lgpu_stage_upload(lgpu_ws,
                                          cmd->fw_stream,
                                          cmd->fw_stream_len);
         req.arg1 = cmd->fw_stream_len;
      }

      if (i == 0 && submit_info->wait) {
         assert(!(submit_info->wait->flags & VK_SYNC_IS_TIMELINE));
         req.in_syncobj = vk_sync_as_drm_syncobj(submit_info->wait)->syncobj;
      }

      if (i + 1U == count && signal_sync) {
         assert(!(signal_sync->flags & VK_SYNC_IS_TIMELINE));
         req.out_syncobj = vk_sync_as_drm_syncobj(signal_sync)->syncobj;
      }

      result = pvr_ioctlf(lgpu_ws->base.render_fd,
                          DRM_IOCTL_LGPU_SUBMIT,
                          &req,
                          VK_ERROR_OUT_OF_DEVICE_MEMORY,
                          "Failed to submit LibreGPU 2D transfer job");
      if (result != VK_SUCCESS)
         return result;

      p_atomic_set(&lgpu_ws->last_fence_id, req.fence_id);
      p_atomic_set(&lgpu_ws->last_fence_val, req.fence_val);
   }

   return VK_SUCCESS;
}

static VkResult
pvr_lgpu_winsys_null_job_submit(struct pvr_winsys *ws,
                                struct vk_sync_wait *waits,
                                uint32_t wait_count,
                                struct vk_sync_signal *signal_sync)
{
   struct drm_syncobj_create create_args = { 0 };
   struct drm_syncobj_destroy destroy_args = { 0 };
   VkResult result;

   if (wait_count == 0) {
      uint32_t handle = vk_sync_as_drm_syncobj(signal_sync->sync)->syncobj;

      if (signal_sync->signal_value == 0) {
         struct drm_syncobj_array args = {
            .handles = (uintptr_t)&handle,
            .count_handles = 1U,
         };

         return pvr_ioctlf(ws->render_fd,
                           DRM_IOCTL_SYNCOBJ_SIGNAL,
                           &args,
                           VK_ERROR_OUT_OF_DEVICE_MEMORY,
                           "Failed to signal null job syncobj");
      } else {
         uint64_t point = signal_sync->signal_value;
         struct drm_syncobj_timeline_array args = {
            .handles = (uintptr_t)&handle,
            .points = (uintptr_t)&point,
            .count_handles = 1U,
         };

         return pvr_ioctlf(ws->render_fd,
                           DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL,
                           &args,
                           VK_ERROR_OUT_OF_DEVICE_MEMORY,
                           "Failed to signal timeline null job syncobj");
      }
   }

   if (wait_count == 1) {
      struct drm_syncobj_transfer xfer = {
         .src_handle = vk_sync_as_drm_syncobj(waits[0].sync)->syncobj,
         .dst_handle = vk_sync_as_drm_syncobj(signal_sync->sync)->syncobj,
         .src_point = waits[0].wait_value,
         .dst_point = signal_sync->signal_value,
      };

      return pvr_ioctlf(ws->render_fd,
                        DRM_IOCTL_SYNCOBJ_TRANSFER,
                        &xfer,
                        VK_ERROR_OUT_OF_DEVICE_MEMORY,
                        "Failed to transfer syncobj");
   }

   result = pvr_ioctlf(ws->render_fd,
                       DRM_IOCTL_SYNCOBJ_CREATE,
                       &create_args,
                       VK_ERROR_OUT_OF_DEVICE_MEMORY,
                       "Failed to create temporary syncobj");
   if (result != VK_SUCCESS)
      return result;

   for (uint32_t i = 0; i < wait_count; i++) {
      struct drm_syncobj_transfer xfer;

      if (!waits[i].sync)
         continue;

      xfer = (struct drm_syncobj_transfer){
         .src_handle = vk_sync_as_drm_syncobj(waits[i].sync)->syncobj,
         .dst_handle = create_args.handle,
         .src_point = waits[i].wait_value,
         .dst_point = i + 1U,
      };
      result = pvr_ioctlf(ws->render_fd,
                          DRM_IOCTL_SYNCOBJ_TRANSFER,
                          &xfer,
                          VK_ERROR_OUT_OF_DEVICE_MEMORY,
                          "Failed to chain syncobj wait");
      if (result != VK_SUCCESS)
         goto out_destroy;
   }

   {
      struct drm_syncobj_transfer xfer = {
         .src_handle = create_args.handle,
         .dst_handle = vk_sync_as_drm_syncobj(signal_sync->sync)->syncobj,
         .src_point = wait_count,
         .dst_point = signal_sync->signal_value,
      };

      result = pvr_ioctlf(ws->render_fd,
                          DRM_IOCTL_SYNCOBJ_TRANSFER,
                          &xfer,
                          VK_ERROR_OUT_OF_DEVICE_MEMORY,
                          "Failed to signal null job syncobj");
   }

out_destroy:
   destroy_args.handle = create_args.handle;
   drmIoctl(ws->render_fd, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy_args);
   return result;
}

static VkResult
pvr_lgpu_winsys_device_info_init(struct pvr_winsys *ws,
                                 struct pvr_device_info *dev_info,
                                 struct pvr_device_runtime_info *runtime_info)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ws);
   const struct lgpu_winsys_info *info = &lgpu_ws->info;
   const uint64_t caps_eng = info->caps_engines;
   const uint64_t caps_feat = info->caps_features;
   const struct lgpu_limits *lim = &info->limits;
   uint32_t fw_major;
   uint32_t fw_minor;
   int ret;

   ret = pvr_device_info_init(dev_info, info->device_id);
   if (ret) {
      return vk_errorf(NULL,
                       VK_ERROR_INCOMPATIBLE_DRIVER,
                       "Unsupported LibreGPU BVNC: %u.%u.%u.%u",
                       PVR_BVNC_UNPACK_B(info->device_id),
                       PVR_BVNC_UNPACK_V(info->device_id),
                       PVR_BVNC_UNPACK_N(info->device_id),
                       PVR_BVNC_UNPACK_C(info->device_id));
   }

   /* Map LibreGPU engine and feature capabilities to Mesa device features. */
   dev_info->features.has_compute = (caps_eng & LGPU_CAP_COMPUTE) != 0;

   if (!(caps_feat & LGPU_FEAT_FBCDC)) {
      dev_info->features.has_fbcdc_algorithm = false;
      dev_info->features.has_fb_cdc_v4 = false;
   }

   if (lim->max_msaa_samples > 0) {
      dev_info->features.has_max_multisample = true;
      dev_info->features.max_multisample = lim->max_msaa_samples;
   } else if (caps_feat & LGPU_FEAT_MSAA_8X) {
      dev_info->features.has_max_multisample = true;
      dev_info->features.max_multisample = 8U;
   } else if (caps_feat & LGPU_FEAT_MSAA_4X) {
      dev_info->features.has_max_multisample = true;
      dev_info->features.max_multisample = 4U;
   } else if (caps_feat & LGPU_FEAT_MSAA_2X) {
      dev_info->features.has_max_multisample = true;
      dev_info->features.max_multisample = 2U;
   }

   if (lim->tile_size_x > 0 && lim->tile_size_y > 0) {
      dev_info->features.has_tile_size_x = true;
      dev_info->features.tile_size_x = lim->tile_size_x;
      dev_info->features.has_tile_size_y = true;
      dev_info->features.tile_size_y = lim->tile_size_y;
      dev_info->features.has_tile_size_16x16 =
         (lim->tile_size_x == 16U && lim->tile_size_y == 16U);
   }

   if (lim->max_texture_dim_2d >= 8192U)
      dev_info->features.has_screen_size8K = true;

   if (lim->max_render_targets >= 8U)
      dev_info->features.has_eight_output_registers = true;

   if (caps_feat & (LGPU_FEAT_YUV_NV12 | LGPU_FEAT_YUV_YUYV | LGPU_FEAT_YUV_P010))
      dev_info->features.has_pbe_yuv = true;

   if (caps_feat & LGPU_FEAT_FP16)
      dev_info->features.has_pbe_filterable_f16 = true;

   dev_info->features.has_gpu_multicore_support = info->num_cores > 1U;

   /* Populate Mesa runtime info from LibreGPU firmware version and limits. */
   fw_major = (info->fw_version >> 16) & 0xFFU;
   fw_minor = (info->fw_version >> 8) & 0xFFU;
   runtime_info->fw_info.fw_version = PVR_FW_VERSION_PACK(fw_major, fw_minor);
   runtime_info->core_count = info->num_cores ? info->num_cores : 1U;
   runtime_info->num_phantoms = 1U;
   runtime_info->min_free_list_size =
      (uint64_t)LGPU_DEFAULT_FL_MIN_PAGES << ROGUE_BIF_PM_PHYSICAL_PAGE_SHIFT;
   runtime_info->max_free_list_size =
      (uint64_t)LGPU_DEFAULT_FL_MAX_PAGES << ROGUE_BIF_PM_PHYSICAL_PAGE_SHIFT;
   runtime_info->reserved_shared_size =
      lim->max_compute_shared_bytes ? lim->max_compute_shared_bytes :
                                      LGPU_DEFAULT_SHARED_BYTES;
   runtime_info->total_reserved_partition_size =
      runtime_info->reserved_shared_size;
   runtime_info->max_coeffs = LGPU_DEFAULT_MAX_COEFFS;
   runtime_info->cdm_max_local_mem_size_regs =
      lim->max_compute_shared_bytes ? (lim->max_compute_shared_bytes / 4U) :
                                      LGPU_DEFAULT_CDM_LOCAL_REGS;

   return VK_SUCCESS;
}

static void pvr_lgpu_winsys_get_heaps_info(struct pvr_winsys *ws,
                                           struct pvr_winsys_heaps *heaps)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ws);

   heaps->general_heap = &lgpu_ws->general_heap.base;
   heaps->pds_heap = &lgpu_ws->pds_heap.base;
   heaps->rgn_hdr_heap = &lgpu_ws->rgn_hdr_heap.base;
   heaps->transfer_frag_heap = &lgpu_ws->transfer_frag_heap.base;
   heaps->usc_heap = &lgpu_ws->usc_heap.base;
   heaps->vis_test_heap = &lgpu_ws->vis_test_heap.base;
}

static VkResult
pvr_lgpu_heap_init(struct pvr_lgpu_winsys *lgpu_ws,
                   struct pvr_winsys_heap *heap,
                   uint64_t base_addr,
                   uint64_t size,
                   uint64_t carveout_size,
                   const struct pvr_winsys_static_data_offsets *offsets)
{
   const uint32_t page_size = (uint32_t)lgpu_ws->base.page_size;

   heap->ws = &lgpu_ws->base;
   heap->base_addr = PVR_DEV_ADDR(base_addr);
   heap->static_data_carveout_addr = PVR_DEV_ADDR(base_addr);
   heap->size = size;
   heap->static_data_carveout_size = carveout_size;
   heap->page_size = page_size;
   heap->log2_page_size = lgpu_ws->base.log2_page_size;
   if (offsets)
      heap->static_data_offsets = *offsets;

   util_vma_heap_init(&heap->vma_heap,
                      base_addr + carveout_size,
                      size - carveout_size);
   heap->vma_heap.alloc_high = false;
   p_atomic_set(&heap->ref_count, 0);

   if (pthread_mutex_init(&heap->lock, NULL) != 0) {
      util_vma_heap_finish(&heap->vma_heap);
      return vk_error(NULL, VK_ERROR_INITIALIZATION_FAILED);
   }

   return VK_SUCCESS;
}

static void pvr_lgpu_finish_heaps(struct pvr_lgpu_winsys *lgpu_ws)
{
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->rgn_hdr_heap.base);
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->transfer_frag_heap.base);
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->vis_test_heap.base);
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->usc_heap.base);
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->pds_heap.base);
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->general_heap.base);
}

static VkResult pvr_lgpu_setup_heaps(struct pvr_lgpu_winsys *lgpu_ws)
{
   const uint64_t carveout =
      ALIGN_POT(LGPU_HEAP_CARVEOUT_SIZE, lgpu_ws->base.page_size);
   const struct pvr_winsys_static_data_offsets general_offsets = {
      .yuv_csc = 0U,
   };
   const struct pvr_winsys_static_data_offsets pds_offsets = {
      .eot = 0x000U,
      .vdm_sync = 0x100U,
      .fence = 0x200U,
   };
   const struct pvr_winsys_static_data_offsets usc_offsets = {
      .vdm_sync = 0x000U,
   };
   VkResult result;

   result = pvr_lgpu_heap_init(lgpu_ws,
                               &lgpu_ws->general_heap.base,
                               LGPU_HEAP_GENERAL_BASE,
                               LGPU_HEAP_GENERAL_SIZE,
                               carveout,
                               &general_offsets);
   if (result != VK_SUCCESS)
      return result;

   result = pvr_lgpu_heap_init(lgpu_ws,
                               &lgpu_ws->pds_heap.base,
                               LGPU_HEAP_PDS_BASE,
                               LGPU_HEAP_PDS_SIZE,
                               carveout,
                               &pds_offsets);
   if (result != VK_SUCCESS)
      goto err_general;

   result = pvr_lgpu_heap_init(lgpu_ws,
                               &lgpu_ws->usc_heap.base,
                               LGPU_HEAP_USC_BASE,
                               LGPU_HEAP_USC_SIZE,
                               carveout,
                               &usc_offsets);
   if (result != VK_SUCCESS)
      goto err_pds;

   result = pvr_lgpu_heap_init(lgpu_ws,
                               &lgpu_ws->vis_test_heap.base,
                               LGPU_HEAP_VIS_TEST_BASE,
                               LGPU_HEAP_VIS_TEST_SIZE,
                               0U,
                               NULL);
   if (result != VK_SUCCESS)
      goto err_usc;

   result = pvr_lgpu_heap_init(lgpu_ws,
                               &lgpu_ws->transfer_frag_heap.base,
                               LGPU_HEAP_TRANSFER_FRAG_BASE,
                               LGPU_HEAP_TRANSFER_FRAG_SIZE,
                               0U,
                               NULL);
   if (result != VK_SUCCESS)
      goto err_vis;

   result = pvr_lgpu_heap_init(lgpu_ws,
                               &lgpu_ws->rgn_hdr_heap.base,
                               LGPU_HEAP_RGN_HDR_BASE,
                               LGPU_HEAP_RGN_HDR_SIZE,
                               0U,
                               NULL);
   if (result != VK_SUCCESS)
      goto err_transfer;

   return VK_SUCCESS;

err_transfer:
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->transfer_frag_heap.base);
err_vis:
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->vis_test_heap.base);
err_usc:
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->usc_heap.base);
err_pds:
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->pds_heap.base);
err_general:
   pvr_winsys_helper_winsys_heap_finish(&lgpu_ws->general_heap.base);
   return result;
}

static VkResult pvr_lgpu_stage_init(struct pvr_lgpu_winsys *lgpu_ws)
{
   VkResult result;

   if (pthread_mutex_init(&lgpu_ws->stage_lock, NULL) != 0)
      return vk_error(NULL, VK_ERROR_INITIALIZATION_FAILED);

   result = pvr_lgpu_winsys_buffer_create(&lgpu_ws->base,
                                          LGPU_STAGE_RING_SIZE,
                                          lgpu_ws->base.page_size,
                                          PVR_WINSYS_BO_TYPE_GPU,
                                          PVR_WINSYS_BO_FLAG_CPU_ACCESS,
                                          &lgpu_ws->stage_bo);
   if (result != VK_SUCCESS)
      goto err_mutex;

   result = pvr_lgpu_winsys_heap_alloc(&lgpu_ws->general_heap.base,
                                       LGPU_STAGE_RING_SIZE,
                                       lgpu_ws->base.page_size,
                                       &lgpu_ws->stage_vma);
   if (result != VK_SUCCESS)
      goto err_bo;

   result = pvr_lgpu_winsys_vma_map(lgpu_ws->stage_vma,
                                    lgpu_ws->stage_bo,
                                    0U,
                                    LGPU_STAGE_RING_SIZE,
                                    NULL);
   if (result != VK_SUCCESS)
      goto err_vma;

   result = pvr_lgpu_winsys_buffer_map(lgpu_ws->stage_bo, NULL);
   if (result != VK_SUCCESS)
      goto err_unmap_vma;

   lgpu_ws->stage_offset = 0U;
   return VK_SUCCESS;

err_unmap_vma:
   pvr_lgpu_winsys_vma_unmap(lgpu_ws->stage_vma);
err_vma:
   pvr_lgpu_winsys_heap_free(lgpu_ws->stage_vma);
   lgpu_ws->stage_vma = NULL;
err_bo:
   pvr_lgpu_winsys_buffer_destroy(lgpu_ws->stage_bo);
   lgpu_ws->stage_bo = NULL;
err_mutex:
   pthread_mutex_destroy(&lgpu_ws->stage_lock);
   return result;
}

static void pvr_lgpu_stage_finish(struct pvr_lgpu_winsys *lgpu_ws)
{
   if (lgpu_ws->stage_bo && lgpu_ws->stage_bo->map)
      pvr_lgpu_winsys_buffer_unmap(lgpu_ws->stage_bo, false);

   if (lgpu_ws->stage_vma) {
      if (lgpu_ws->stage_vma->bo)
         pvr_lgpu_winsys_vma_unmap(lgpu_ws->stage_vma);
      pvr_lgpu_winsys_heap_free(lgpu_ws->stage_vma);
      lgpu_ws->stage_vma = NULL;
   }

   if (lgpu_ws->stage_bo) {
      pvr_lgpu_winsys_buffer_destroy(lgpu_ws->stage_bo);
      lgpu_ws->stage_bo = NULL;
   }

   pthread_mutex_destroy(&lgpu_ws->stage_lock);
}

static void pvr_lgpu_winsys_destroy(struct pvr_winsys *ws)
{
   struct pvr_lgpu_winsys *lgpu_ws = to_pvr_lgpu_winsys(ws);

   pvr_lgpu_stage_finish(lgpu_ws);

   pvr_winsys_helper_free_static_memory(lgpu_ws->general_vma,
                                        lgpu_ws->pds_vma,
                                        lgpu_ws->usc_vma);

   pvr_lgpu_finish_heaps(lgpu_ws);

   util_sparse_array_finish(&lgpu_ws->bo_map);
   u_rwlock_destroy(&lgpu_ws->dmabuf_bo_lock);

   vk_free(ws->alloc, lgpu_ws);
}

static const struct pvr_winsys_ops lgpu_winsys_ops = {
   .destroy = pvr_lgpu_winsys_destroy,
   .device_info_init = pvr_lgpu_winsys_device_info_init,
   .get_heaps_info = pvr_lgpu_winsys_get_heaps_info,
   .buffer_create = pvr_lgpu_winsys_buffer_create,
   .buffer_create_from_fd = pvr_lgpu_winsys_buffer_create_from_fd,
   .buffer_destroy = pvr_lgpu_winsys_buffer_destroy,
   .buffer_get_fd = pvr_lgpu_winsys_buffer_get_fd,
   .buffer_map = pvr_lgpu_winsys_buffer_map,
   .buffer_unmap = pvr_lgpu_winsys_buffer_unmap,
   .heap_alloc = pvr_lgpu_winsys_heap_alloc,
   .heap_free = pvr_lgpu_winsys_heap_free,
   .vma_map = pvr_lgpu_winsys_vma_map,
   .vma_unmap = pvr_lgpu_winsys_vma_unmap,
   .free_list_create = pvr_lgpu_winsys_free_list_create,
   .free_list_destroy = pvr_lgpu_winsys_free_list_destroy,
   .render_target_dataset_create = pvr_lgpu_winsys_rt_dataset_create,
   .render_target_dataset_destroy = pvr_lgpu_winsys_rt_dataset_destroy,
   .render_ctx_create = pvr_lgpu_winsys_render_ctx_create,
   .render_ctx_destroy = pvr_lgpu_winsys_render_ctx_destroy,
   .render_submit = pvr_lgpu_winsys_render_submit,
   .compute_ctx_create = pvr_lgpu_winsys_compute_ctx_create,
   .compute_ctx_destroy = pvr_lgpu_winsys_compute_ctx_destroy,
   .compute_submit = pvr_lgpu_winsys_compute_submit,
   .transfer_ctx_create = pvr_lgpu_winsys_transfer_ctx_create,
   .transfer_ctx_destroy = pvr_lgpu_winsys_transfer_ctx_destroy,
   .transfer_submit = pvr_lgpu_winsys_transfer_submit,
   .null_job_submit = pvr_lgpu_winsys_null_job_submit,
};

VkResult pvr_lgpu_winsys_get_info(const struct pvr_winsys *ws,
                                  struct lgpu_winsys_info *info_out)
{
   const struct pvr_lgpu_winsys *lgpu_ws;

   if (!ws || !info_out || ws->ops != &lgpu_winsys_ops)
      return vk_error(NULL, VK_ERROR_INCOMPATIBLE_DRIVER);

   lgpu_ws = to_pvr_lgpu_winsys(ws);
   *info_out = lgpu_ws->info;
   return VK_SUCCESS;
}

VkResult pvr_lgpu_winsys_wait_fence(struct pvr_winsys *ws,
                                    uint32_t fence_id,
                                    uint64_t fence_val,
                                    uint64_t timeout_ns)
{
   struct drm_lgpu_wait_fence args = {
      .fence_id = fence_id,
      .fence_val = fence_val,
      .timeout_ns = timeout_ns,
   };

   if (!ws || ws->ops != &lgpu_winsys_ops)
      return vk_error(NULL, VK_ERROR_INCOMPATIBLE_DRIVER);

   return pvr_ioctlf(ws->render_fd,
                     DRM_IOCTL_LGPU_WAIT_FENCE,
                     &args,
                     VK_TIMEOUT,
                     "LibreGPU fence wait failed");
}

struct pvr_winsys *
pvr_lgpu_winsys_create(int master_fd,
                       int render_fd,
                       const VkAllocationCallbacks *alloc)
{
   struct pvr_lgpu_winsys *lgpu_ws;
   VkResult result;
   uint32_t sync_idx = 0;

   lgpu_ws = vk_zalloc(alloc,
                       sizeof(*lgpu_ws),
                       8,
                       VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!lgpu_ws)
      return NULL;

   lgpu_ws->base.ops = &lgpu_winsys_ops;
   lgpu_ws->base.render_fd = render_fd;
   lgpu_ws->base.display_fd = master_fd;
   lgpu_ws->base.alloc = alloc;
   lgpu_ws->base.features.supports_threaded_submit = true;

   os_get_page_size(&lgpu_ws->base.page_size);
   lgpu_ws->base.log2_page_size = util_logbase2(lgpu_ws->base.page_size);

   result = pvr_lgpu_query_device_info(render_fd, &lgpu_ws->info);
   if (result != VK_SUCCESS)
      goto err_free_ws;

   lgpu_ws->base.syncobj_type = vk_drm_syncobj_get_type(render_fd);
   lgpu_ws->base.sync_types[sync_idx++] = &lgpu_ws->base.syncobj_type;

   if (lgpu_ws->info.caps_features & LGPU_FEAT_TIMELINE_FENCES) {
      lgpu_ws->base.timeline_syncobj_type =
         vk_sync_timeline_get_type(&lgpu_ws->base.syncobj_type);
      lgpu_ws->base.sync_types[sync_idx++] =
         &lgpu_ws->base.timeline_syncobj_type.sync;
   }
   lgpu_ws->base.sync_types[sync_idx] = NULL;

   if (u_rwlock_init(&lgpu_ws->dmabuf_bo_lock) != 0)
      goto err_free_ws;

   util_sparse_array_init(&lgpu_ws->bo_map,
                          sizeof(struct pvr_lgpu_winsys_bo),
                          512);

   result = pvr_lgpu_setup_heaps(lgpu_ws);
   if (result != VK_SUCCESS)
      goto err_bo_map;

   result = pvr_winsys_helper_allocate_static_memory(
      &lgpu_ws->base,
      pvr_lgpu_heap_alloc_carveout,
      &lgpu_ws->general_heap.base,
      &lgpu_ws->pds_heap.base,
      &lgpu_ws->usc_heap.base,
      &lgpu_ws->general_vma,
      &lgpu_ws->pds_vma,
      &lgpu_ws->usc_vma);
   if (result != VK_SUCCESS)
      goto err_heaps;

   result = pvr_winsys_helper_fill_static_memory(&lgpu_ws->base,
                                                 lgpu_ws->general_vma,
                                                 lgpu_ws->pds_vma,
                                                 lgpu_ws->usc_vma);
   if (result != VK_SUCCESS)
      goto err_static_mem;

   result = pvr_lgpu_stage_init(lgpu_ws);
   if (result != VK_SUCCESS)
      goto err_static_mem;

   return &lgpu_ws->base;

err_static_mem:
   pvr_winsys_helper_free_static_memory(lgpu_ws->general_vma,
                                        lgpu_ws->pds_vma,
                                        lgpu_ws->usc_vma);
err_heaps:
   pvr_lgpu_finish_heaps(lgpu_ws);
err_bo_map:
   util_sparse_array_finish(&lgpu_ws->bo_map);
   u_rwlock_destroy(&lgpu_ws->dmabuf_bo_lock);
err_free_ws:
   vk_free(alloc, lgpu_ws);
   return NULL;
}
