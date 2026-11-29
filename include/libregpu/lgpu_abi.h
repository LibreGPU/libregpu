/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * LibreGPU Vendor-Neutral Control-Plane ABI v1.0
 *
 * Shared between GPU microcontroller firmware, Linux DRM kernel driver,
 * and userspace drivers (Mesa / Vulkan / 2D).
 */

#ifndef LIBREGPU_LGPU_ABI_H
#define LIBREGPU_LGPU_ABI_H

#ifdef __KERNEL__
#include <linux/types.h>
typedef u8  lgpu_u8;
typedef u16 lgpu_u16;
typedef u32 lgpu_u32;
typedef u64 lgpu_u64;
#else
#include <stdint.h>
typedef uint8_t  lgpu_u8;
typedef uint16_t lgpu_u16;
typedef uint32_t lgpu_u32;
typedef uint64_t lgpu_u64;
#endif

#define LGPU_ABI_MAGIC          0x5550474CU /* "LGPU" little-endian */
#define LGPU_ABI_MAJOR          1U
#define LGPU_ABI_MINOR          0U

#define LGPU_CMD_RING_ENTRIES   64U
#define LGPU_CMD_RING_MASK      (LGPU_CMD_RING_ENTRIES - 1U)
#define LGPU_EVT_RING_ENTRIES   64U
#define LGPU_EVT_RING_MASK      (LGPU_EVT_RING_ENTRIES - 1U)
#define LGPU_MAX_FENCES         256U
#define LGPU_MAX_VMS            64U
#define LGPU_VM_ID_ALL          0xFFFFU

/* Engine & API capability bitmask (lgpu_control_block.caps_engines). */
#define LGPU_CAP_2D             (1ULL << 0)
#define LGPU_CAP_3D             (1ULL << 1)
#define LGPU_CAP_COMPUTE        (1ULL << 2)
#define LGPU_CAP_VULKAN_1_0     (1ULL << 3)
#define LGPU_CAP_VULKAN_1_1     (1ULL << 4)
#define LGPU_CAP_VULKAN_1_2     (1ULL << 5)
#define LGPU_CAP_VULKAN_1_3     (1ULL << 6)

/*
 * Granular hardware/firmware feature bitmask (lgpu_control_block.caps_features).
 * Driver checks these bits to enable hardware paths, activate software
 * fallbacks, or report features unavailable to callers.
 */
#define LGPU_FEAT_DEPTH_BUFFER     (1ULL << 0)
#define LGPU_FEAT_STENCIL_BUFFER   (1ULL << 1)
#define LGPU_FEAT_MRT              (1ULL << 2)
#define LGPU_FEAT_MSAA_2X          (1ULL << 3)
#define LGPU_FEAT_MSAA_4X          (1ULL << 4)
#define LGPU_FEAT_MSAA_8X          (1ULL << 5)
#define LGPU_FEAT_ANISO_FILTER     (1ULL << 6)
#define LGPU_FEAT_TESSELLATION     (1ULL << 7)
#define LGPU_FEAT_GEOMETRY_SHADER  (1ULL << 8)
#define LGPU_FEAT_MESH_SHADER      (1ULL << 9)
#define LGPU_FEAT_RAY_TRACING      (1ULL << 10)
#define LGPU_FEAT_FP16             (1ULL << 11)
#define LGPU_FEAT_FP64             (1ULL << 12)
#define LGPU_FEAT_INT64            (1ULL << 13)
#define LGPU_FEAT_SUBGROUPS        (1ULL << 14)
#define LGPU_FEAT_SHARED_MEM       (1ULL << 15)
#define LGPU_FEAT_HW_BLIT_2D       (1ULL << 16)
#define LGPU_FEAT_HW_SCALE_2D      (1ULL << 17)
#define LGPU_FEAT_HW_ROTATE_2D     (1ULL << 18)
#define LGPU_FEAT_FBCDC            (1ULL << 19)
#define LGPU_FEAT_OCCLUSION_QUERY  (1ULL << 20)
#define LGPU_FEAT_TIMESTAMP_QUERY  (1ULL << 21)
#define LGPU_FEAT_TIMELINE_FENCES  (1ULL << 22)
#define LGPU_FEAT_PREEMPT          (1ULL << 23)
#define LGPU_FEAT_POWER_GATING     (1ULL << 24)
#define LGPU_FEAT_MMU_40BIT        (1ULL << 25)
#define LGPU_FEAT_MMU_48BIT        (1ULL << 26)
#define LGPU_FEAT_YUV_NV12         (1ULL << 27)
#define LGPU_FEAT_YUV_YUYV         (1ULL << 28)
#define LGPU_FEAT_YUV_P010         (1ULL << 29)
#define LGPU_FEAT_SRGB             (1ULL << 30)
#define LGPU_FEAT_ALPHA_BLEND_2D   (1ULL << 31)
#define LGPU_FEAT_DAMAGE_CLIP_2D   (1ULL << 32)
#define LGPU_FEAT_DMABUF_IMPORT    (1ULL << 33)
#define LGPU_FEAT_PRIORITY_QUEUES  (1ULL << 34)
#define LGPU_FEAT_MOD_LINEAR       (1ULL << 35)
#define LGPU_FEAT_MOD_TILED        (1ULL << 36)
#define LGPU_FEAT_DUAL_SRC_BLEND   (1ULL << 37) /* 1-pass LCD subpixel font rendering */
#define LGPU_FEAT_HDR_10BIT        (1ULL << 38) /* A2B10G10R10 / RGBA16F / 3D LUT */
#define LGPU_FEAT_SOLID_FILL_2D    (1ULL << 39) /* Fast 2D solid fill / scroll */
#define LGPU_FEAT_KAWASE_BLUR      (1ULL << 40) /* Bilinear backdrop blur */
#define LGPU_FEAT_SHRINKER         (1ULL << 41) /* Purgeable / madvise eviction */
#define LGPU_FEAT_DEVFREQ          (1ULL << 42) /* Dynamic frequency scaling */

/* LCD subpixel panel layouts for subpixel font rendering. */
enum lgpu_subpixel_order {
	LGPU_SUBPIXEL_NONE = 0U, /* Grayscale anti-aliasing */
	LGPU_SUBPIXEL_RGB  = 1U, /* Horizontal RGB */
	LGPU_SUBPIXEL_BGR  = 2U, /* Horizontal BGR */
	LGPU_SUBPIXEL_VRGB = 3U, /* Vertical RGB (90 deg rotated) */
	LGPU_SUBPIXEL_VBGR = 4U, /* Vertical BGR (270 deg rotated) */
};

/* Command priority levels (bits [1:0] of struct lgpu_cmd.flags). */
#define LGPU_CMD_PRIO_MASK         0x0003U
#define LGPU_CMD_PRIO_LOW          0x0000U
#define LGPU_CMD_PRIO_NORMAL       0x0001U
#define LGPU_CMD_PRIO_HIGH         0x0002U
#define LGPU_CMD_PRIO_REALTIME     0x0003U /* Wayland compositor vblank-critical */

/* 2D composition descriptor flags (struct lgpu_2d_comp_desc.flags). */
#define LGPU_2D_FLAG_ALPHA_OVER    (1U << 0) /* Porter-Duff SRC_OVER */
#define LGPU_2D_FLAG_SCALE_LINEAR  (1U << 1) /* Bilinear scaling */
#define LGPU_2D_FLAG_ROT_90        (1U << 2)
#define LGPU_2D_FLAG_ROT_180       (1U << 3)
#define LGPU_2D_FLAG_ROT_270       (1U << 4)
#define LGPU_2D_FLAG_SRGB_SRC      (1U << 5)
#define LGPU_2D_FLAG_SRGB_DST      (1U << 6)
#define LGPU_2D_FLAG_YUV_NV12      (1U << 7)
#define LGPU_2D_FLAG_YUV_YUYV      (1U << 8)
#define LGPU_2D_FLAG_YUV_P010      (1U << 9)
#define LGPU_2D_FLAG_DAMAGE_CLIP   (1U << 10)
#define LGPU_2D_FLAG_TILED_SRC     (1U << 11)
#define LGPU_2D_FLAG_TILED_DST     (1U << 12)
#define LGPU_2D_FLAG_SUBPIXEL_MASK (1U << 13) /* Dual-source subpixel glyph blend */
#define LGPU_2D_FLAG_SOLID_FILL    (1U << 14) /* Fast solid-color rectangle fill */

/* Vendor IDs for userspace shader/descriptor backend selection. */
enum lgpu_vendor_id {
	LGPU_VENDOR_UNKNOWN  = 0U,
	LGPU_VENDOR_POWERVR  = 1U,
	LGPU_VENDOR_MALI     = 2U,
	LGPU_VENDOR_ADRENO   = 3U,
	LGPU_VENDOR_VIVANTE  = 4U,
};

/* Logical execution engines (vendor-neutral). */
enum lgpu_engine {
	LGPU_ENGINE_NONE    = 0U,
	LGPU_ENGINE_COMPUTE = 1U,
	LGPU_ENGINE_2D      = 2U,
	LGPU_ENGINE_3D      = 3U,
	LGPU_ENGINE_MMU     = 4U,
};

/* Firmware lifecycle state (written by MCU). */
enum lgpu_fw_state {
	LGPU_STATE_OFFLINE = 0U,
	LGPU_STATE_BOOTING = 1U,
	LGPU_STATE_READY   = 2U,
	LGPU_STATE_IDLE    = 3U,
	LGPU_STATE_FAULT   = 4U,
};

/* Host -> MCU command opcodes. */
enum lgpu_cmd_op {
	LGPU_OP_NOP            = 0U,
	LGPU_OP_PING           = 1U,
	LGPU_OP_VM_BIND        = 2U,
	LGPU_OP_VM_UNBIND      = 3U,
	LGPU_OP_TLB_FLUSH      = 4U,
	LGPU_OP_SUBMIT_COMPUTE = 5U,
	LGPU_OP_SUBMIT_2D      = 6U,
	LGPU_OP_SUBMIT_3D      = 7U,
	LGPU_OP_POWER_CTRL     = 8U,
};

/* Power control sub-operations (LGPU_OP_POWER_CTRL.flags). */
enum lgpu_pwr_op {
	LGPU_PWR_SUSPEND = 1U,
	LGPU_PWR_RESUME  = 2U,
	LGPU_PWR_RESET   = 3U,
};

/* MCU -> Host event opcodes. */
enum lgpu_evt_op {
	LGPU_EVT_NONE         = 0U,
	LGPU_EVT_READY        = 1U,
	LGPU_EVT_PONG         = 2U,
	LGPU_EVT_FENCE_SIGNAL = 3U,
	LGPU_EVT_FAULT        = 4U,
	LGPU_EVT_POWER_ACK    = 5U,
};

/* Standard status codes returned in events. */
enum lgpu_status {
	LGPU_OK          = 0U,
	LGPU_ERR_INVAL   = 1U,
	LGPU_ERR_BUSY    = 2U,
	LGPU_ERR_NOMEM   = 3U,
	LGPU_ERR_TIMEOUT = 4U,
	LGPU_ERR_FAULT   = 5U,
	LGPU_ERR_UNSUP   = 6U,
};

/* Numeric hardware limits advertised by firmware at boot (64 bytes). */
struct lgpu_limits {
	lgpu_u32 max_render_targets;
	lgpu_u32 max_msaa_samples;
	lgpu_u32 max_texture_dim_2d;
	lgpu_u32 max_compute_wg_size;
	lgpu_u32 max_compute_shared_bytes;
	lgpu_u32 tile_size_x;
	lgpu_u32 tile_size_y;
	lgpu_u32 slc_size_kb;
	lgpu_u32 max_vms;
	lgpu_u32 max_fences;
	lgpu_u32 reserved[6];
};

/* Vendor-neutral 2D desktop composition job descriptor (64 bytes). */
struct lgpu_2d_comp_desc {
	lgpu_u64 src_iova;         /* Plane 0 (RGBA or Y plane) */
	lgpu_u64 src_uv_iova;      /* Plane 1 (UV plane for NV12/P010) */
	lgpu_u64 dst_iova;         /* Destination surface */
	lgpu_u32 flags;            /* LGPU_2D_FLAG_* */
	lgpu_u32 src_stride;
	lgpu_u32 dst_stride;
	lgpu_u16 src_w;
	lgpu_u16 src_h;
	lgpu_u16 dst_x;
	lgpu_u16 dst_y;
	lgpu_u16 dst_w;
	lgpu_u16 dst_h;
	lgpu_u16 clip_x;           /* Damage-rect clip X */
	lgpu_u16 clip_y;           /* Damage-rect clip Y */
	lgpu_u16 clip_w;           /* Damage-rect clip W */
	lgpu_u16 clip_h;           /* Damage-rect clip H */
	lgpu_u32 global_alpha;     /* 0..255 */
	lgpu_u8  subpixel_order;   /* enum lgpu_subpixel_order */
	lgpu_u8  reserved[3];
};

/* Host -> MCU command packet (64 bytes fixed). */
struct lgpu_cmd {
	lgpu_u16 op;
	lgpu_u16 flags;
	lgpu_u16 vm_id;
	lgpu_u16 fence_id;
	lgpu_u64 fence_val;
	lgpu_u64 wait_fence_val;
	lgpu_u32 wait_fence_id;
	lgpu_u32 seq;
	lgpu_u64 arg0;
	lgpu_u64 arg1;
	lgpu_u64 arg2;
	lgpu_u64 arg3;
};

/* MCU -> Host event packet (64 bytes fixed). */
struct lgpu_evt {
	lgpu_u16 op;
	lgpu_u16 status;
	lgpu_u16 vm_id;
	lgpu_u16 fence_id;
	lgpu_u64 fence_val;
	lgpu_u32 engine;
	lgpu_u32 seq;
	lgpu_u64 arg0;
	lgpu_u64 arg1;
	lgpu_u64 arg2;
	lgpu_u64 arg3;
	lgpu_u64 reserved;
};

/*
 * Shared 16 KB Control Region layout:
 *   +0x0000 (4 KB):  struct lgpu_control_block
 *   +0x1000 (4 KB):  struct lgpu_cmd cmd_ring[64]
 *   +0x2000 (4 KB):  struct lgpu_evt evt_ring[64]
 *   +0x3000 (2 KB):  lgpu_u64        fence_values[256]
 */
#define LGPU_SHM_CTRL_OFFSET    0x0000U
#define LGPU_SHM_CMD_OFFSET     0x1000U
#define LGPU_SHM_EVT_OFFSET     0x2000U
#define LGPU_SHM_FENCE_OFFSET   0x3000U
#define LGPU_SHM_TOTAL_SIZE     0x4000U

struct lgpu_control_block {
	/* Cacheline 0 (0x00..0x3F): Identification & capabilities (MCU writes at boot). */
	lgpu_u32 magic;
	lgpu_u16 abi_major;
	lgpu_u16 abi_minor;
	lgpu_u32 vendor_id;
	lgpu_u32 arch_id;
	lgpu_u64 device_id;      /* e.g. PowerVR 64-bit BVNC, Mali GPU_ID, Adreno CHIP_ID */
	lgpu_u64 caps_engines;   /* LGPU_CAP_* bitmask */
	lgpu_u64 caps_features;  /* LGPU_FEAT_* bitmask */
	lgpu_u32 fw_version;     /* (major << 16) | (minor << 8) | patch */
	lgpu_u32 num_cores;
	lgpu_u32 va_bits;
	lgpu_u32 pa_bits;
	lgpu_u32 reserved0[2];

	/* Cacheline 1 (0x40..0x7F): Command ring indices (Host writes tail, MCU writes head). */
	lgpu_u32 cmd_head;       /* MCU-owned */
	lgpu_u32 cmd_tail;       /* Host-owned */
	lgpu_u32 cmd_size;       /* LGPU_CMD_RING_ENTRIES */
	lgpu_u32 reserved1[13];

	/* Cacheline 2 (0x80..0xBF): Event ring indices (MCU writes tail, Host writes head). */
	lgpu_u32 evt_head;       /* Host-owned */
	lgpu_u32 evt_tail;       /* MCU-owned */
	lgpu_u32 evt_size;       /* LGPU_EVT_RING_ENTRIES */
	lgpu_u32 reserved2[13];

	/* Cacheline 3 (0xC0..0xFF): Live firmware state & counters (MCU-owned). */
	lgpu_u32 fw_state;       /* enum lgpu_fw_state */
	lgpu_u32 heartbeat;      /* Incremented on every command/IRQ */
	lgpu_u64 jobs_completed;
	lgpu_u64 faults_count;
	lgpu_u32 irq_pending;
	lgpu_u32 reserved3[9];

	/* Cacheline 4 (0x100..0x13F): Hardware/firmware numeric limits (MCU-owned). */
	struct lgpu_limits limits;

	/* Padding to 4096 bytes. */
	lgpu_u8  reserved_pad[4096U - 320U];
};

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(struct lgpu_limits) == 64U, "lgpu_limits must be 64 bytes");
_Static_assert(sizeof(struct lgpu_2d_comp_desc) == 64U, "lgpu_2d_comp_desc must be 64 bytes");
_Static_assert(sizeof(struct lgpu_cmd) == 64U, "lgpu_cmd must be 64 bytes");
_Static_assert(sizeof(struct lgpu_evt) == 64U, "lgpu_evt must be 64 bytes");
_Static_assert(sizeof(struct lgpu_control_block) == 4096U, "lgpu_control_block must be 4096 bytes");
#endif

#endif /* LIBREGPU_LGPU_ABI_H */
