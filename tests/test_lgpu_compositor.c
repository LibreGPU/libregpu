/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host unit tests for LibreGPU desktop-composition firmware features:
 * 4-level priority preemption, 2D descriptor feature validation,
 * software-fallback LGPU_ERR_UNSUP handling, and PowerVR BXM-4-64 MC1 caps.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <assert.h>

#include <libregpu/lgpu_abi.h>
#include "lgpu_core.h"
#include "pvr_backend.h"
#include "pvr_regs.h"

static uint32_t mock_regs[0x4000 / 4];
static uint32_t mock_cdm_kicks;
static uint32_t mock_vdm_kicks;
static uint32_t mock_isp_kicks;

static void mock_reset(void)
{
	memset(mock_regs, 0, sizeof(mock_regs));
	mock_cdm_kicks = 0U;
	mock_vdm_kicks = 0U;
	mock_isp_kicks = 0U;
}

void pvr_mock_write32(uint32_t off, uint32_t val)
{
	assert(off < sizeof(mock_regs));
	mock_regs[off / 4] = val;

	if (off == PVR_CR_BIF_CTRL_INVAL || off == PVR_CR_BIFPM_CTRL_INVAL) {
		mock_regs[off / 4] = 0U;
	} else if (off == PVR_CR_SLC_CTRL_FLUSH_INVAL) {
		mock_regs[off / 4] = 0U;
	} else if (off == PVR_CR_CDM_START && val == 1U) {
		mock_cdm_kicks++;
		mock_regs[PVR_CR_EVENT_STATUS / 4] |= PVR_EVT_CDM_FINISHED;
	} else if (off == PVR_CR_VDM_START && val == 1U) {
		mock_vdm_kicks++;
		mock_regs[PVR_CR_EVENT_STATUS / 4] |= PVR_EVT_TA_FINISHED;
	} else if (off == PVR_CR_ISP_START_RENDER && val == 1U) {
		mock_isp_kicks++;
		mock_regs[PVR_CR_EVENT_STATUS / 4] |= PVR_EVT_PIXELBE_END;
	} else if (off == PVR_CR_EVENT_CLEAR) {
		mock_regs[PVR_CR_EVENT_STATUS / 4] &= ~val;
	}
}

void pvr_mock_write64(uint32_t off, uint64_t val)
{
	pvr_mock_write32(off, (uint32_t)(val & 0xFFFFFFFFULL));
	pvr_mock_write32(off + 4U, (uint32_t)(val >> 32));
}

uint32_t pvr_mock_read32(uint32_t off)
{
	assert(off < sizeof(mock_regs));
	return mock_regs[off / 4];
}

void pvr_mock_barrier(void) {}

static uint8_t shm[LGPU_SHM_TOTAL_SIZE];

static void push_cmd(struct lgpu_fw_ctx *ctx, const struct lgpu_cmd *cmd)
{
	uint32_t tail = ctx->cb->cmd_tail;
	ctx->cmd_ring[tail & LGPU_CMD_RING_MASK] = *cmd;
	ctx->cb->cmd_tail = tail + 1U;
}

static struct lgpu_evt pop_evt(struct lgpu_fw_ctx *ctx)
{
	uint32_t head = ctx->cb->evt_head;
	assert(head != ctx->cb->evt_tail);
	struct lgpu_evt e = ctx->evt_ring[head & LGPU_EVT_RING_MASK];
	ctx->cb->evt_head = head + 1U;
	return e;
}

static void init_and_bind_vm0(struct lgpu_fw_ctx *ctx)
{
	mock_reset();
	memset(shm, 0, sizeof(shm));
	assert(lgpu_fw_init(ctx, shm, &lgpu_pvr_hw_ops) == 0);
	assert(pop_evt(ctx).op == LGPU_EVT_READY);

	struct lgpu_cmd bind = {
		.op        = LGPU_OP_VM_BIND,
		.flags     = LGPU_CMD_PRIO_REALTIME,
		.vm_id     = 0U,
		.fence_id  = 0U,
		.fence_val = 1ULL,
		.arg0      = 0x80000000ULL,
	};
	push_cmd(ctx, &bind);
	assert(lgpu_fw_poll_commands(ctx) == 1U);
	struct lgpu_evt e = pop_evt(ctx);
	assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_OK);
}

static void test_c01_desc_layout(void)
{
	assert(sizeof(struct lgpu_2d_comp_desc) == 64U);
	assert(offsetof(struct lgpu_2d_comp_desc, src_iova) == 0U);
	assert(offsetof(struct lgpu_2d_comp_desc, src_uv_iova) == 8U);
	assert(offsetof(struct lgpu_2d_comp_desc, dst_iova) == 16U);
	assert(offsetof(struct lgpu_2d_comp_desc, flags) == 24U);
	assert(offsetof(struct lgpu_2d_comp_desc, global_alpha) == 56U);
	assert(offsetof(struct lgpu_2d_comp_desc, subpixel_order) == 60U);
	printf("[PASS] C01: struct lgpu_2d_comp_desc is 64 bytes with expected layout\n");
}

static void test_c02_pvr_desktop_caps(void)
{
	struct lgpu_fw_ctx ctx;
	const uint64_t expected_desktop =
		LGPU_FEAT_YUV_NV12 |
		LGPU_FEAT_SRGB |
		LGPU_FEAT_ALPHA_BLEND_2D |
		LGPU_FEAT_DAMAGE_CLIP_2D |
		LGPU_FEAT_DMABUF_IMPORT |
		LGPU_FEAT_PRIORITY_QUEUES |
		LGPU_FEAT_MOD_LINEAR |
		LGPU_FEAT_MOD_TILED |
		LGPU_FEAT_DUAL_SRC_BLEND |
		LGPU_FEAT_HDR_10BIT |
		LGPU_FEAT_SOLID_FILL_2D |
		LGPU_FEAT_KAWASE_BLUR;
	const uint64_t expected_full =
		LGPU_FEAT_DEPTH_BUFFER |
		LGPU_FEAT_STENCIL_BUFFER |
		LGPU_FEAT_MRT |
		LGPU_FEAT_MSAA_2X |
		LGPU_FEAT_MSAA_4X |
		LGPU_FEAT_SHARED_MEM |
		LGPU_FEAT_HW_BLIT_2D |
		LGPU_FEAT_HW_SCALE_2D |
		LGPU_FEAT_TIMELINE_FENCES |
		LGPU_FEAT_POWER_GATING |
		LGPU_FEAT_MMU_40BIT |
		expected_desktop;

	mock_reset();
	memset(shm, 0, sizeof(shm));
	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);

	assert((ctx.cb->caps_features & expected_desktop) == expected_desktop);
	assert(ctx.cb->caps_features == expected_full);
	assert((ctx.cb->caps_features & LGPU_FEAT_HW_ROTATE_2D) == 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_YUV_P010) == 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_YUV_YUYV) == 0ULL);
	printf("[PASS] C02: PowerVR BXM-4-64 MC1 advertises exact desktop-composition feature mask\n");
}

static void test_c03_priority_preemption_fifo(void)
{
	struct lgpu_fw_ctx ctx;
	init_and_bind_vm0(&ctx);

	/* Queue mixed priorities in one batch; REALTIME > HIGH > NORMAL > LOW, FIFO within each. */
	const struct lgpu_cmd cmds[8] = {
		{ .op = LGPU_OP_SUBMIT_COMPUTE, .flags = LGPU_CMD_PRIO_LOW,      .vm_id = 0U, .fence_id = 1U, .fence_val = 101ULL, .arg0 = 0x10000ULL },
		{ .op = LGPU_OP_SUBMIT_3D,      .flags = LGPU_CMD_PRIO_NORMAL,   .vm_id = 0U, .fence_id = 2U, .fence_val = 201ULL, .arg0 = 0x20000ULL, .arg1 = 0x21000ULL },
		{ .op = LGPU_OP_SUBMIT_2D,      .flags = LGPU_CMD_PRIO_HIGH,     .vm_id = 0U, .fence_id = 3U, .fence_val = 301ULL, .arg0 = 0x30000ULL },
		{ .op = LGPU_OP_SUBMIT_2D,      .flags = LGPU_CMD_PRIO_REALTIME, .vm_id = 0U, .fence_id = 4U, .fence_val = 401ULL, .arg0 = 0x40000ULL },
		{ .op = LGPU_OP_SUBMIT_3D,      .flags = LGPU_CMD_PRIO_LOW,      .vm_id = 0U, .fence_id = 1U, .fence_val = 102ULL, .arg0 = 0x11000ULL, .arg1 = 0x12000ULL },
		{ .op = LGPU_OP_SUBMIT_2D,      .flags = LGPU_CMD_PRIO_REALTIME, .vm_id = 0U, .fence_id = 4U, .fence_val = 402ULL, .arg0 = 0x41000ULL },
		{ .op = LGPU_OP_SUBMIT_2D,      .flags = LGPU_CMD_PRIO_HIGH,     .vm_id = 0U, .fence_id = 3U, .fence_val = 302ULL, .arg0 = 0x31000ULL },
		{ .op = LGPU_OP_SUBMIT_COMPUTE, .flags = LGPU_CMD_PRIO_NORMAL,   .vm_id = 0U, .fence_id = 2U, .fence_val = 202ULL, .arg0 = 0x22000ULL },
	};
	const uint64_t expected_vals[8] = {
		401ULL, 402ULL, 301ULL, 302ULL, 201ULL, 202ULL, 101ULL, 102ULL
	};
	const uint32_t expected_engines[8] = {
		LGPU_ENGINE_2D, LGPU_ENGINE_2D,
		LGPU_ENGINE_2D, LGPU_ENGINE_2D,
		LGPU_ENGINE_3D, LGPU_ENGINE_COMPUTE,
		LGPU_ENGINE_COMPUTE, LGPU_ENGINE_3D
	};

	for (uint32_t i = 0U; i < 8U; i++)
		push_cmd(&ctx, &cmds[i]);

	assert(lgpu_fw_poll_commands(&ctx) == 8U);

	for (uint32_t i = 0U; i < 8U; i++) {
		struct lgpu_evt e = pop_evt(&ctx);
		assert(e.op == LGPU_EVT_FENCE_SIGNAL);
		assert(e.status == LGPU_OK);
		assert(e.fence_val == expected_vals[i]);
		assert(e.engine == expected_engines[i]);
	}

	assert(ctx.fences[4] == 402ULL);
	assert(ctx.fences[3] == 302ULL);
	assert(ctx.fences[2] == 202ULL);
	assert(ctx.fences[1] == 102ULL);
	assert(mock_cdm_kicks == 2U);
	assert(mock_vdm_kicks == 2U);
	assert(mock_isp_kicks == 6U); /* 4x 2D + 2x 3D frag */
	printf("[PASS] C03: 4-level priority preemption (REALTIME > HIGH > NORMAL > LOW) and FIFO\n");
}

static void test_c04_2d_supported_flags(void)
{
	struct lgpu_fw_ctx ctx;
	init_and_bind_vm0(&ctx);

	const uint32_t valid_flags[] = {
		0U,
		LGPU_2D_FLAG_ALPHA_OVER,
		LGPU_2D_FLAG_DAMAGE_CLIP,
		LGPU_2D_FLAG_SCALE_LINEAR,
		LGPU_2D_FLAG_SRGB_SRC,
		LGPU_2D_FLAG_SRGB_DST,
		LGPU_2D_FLAG_YUV_NV12,
		LGPU_2D_FLAG_TILED_SRC,
		LGPU_2D_FLAG_TILED_DST,
		LGPU_2D_FLAG_ALPHA_OVER | LGPU_2D_FLAG_DAMAGE_CLIP |
		LGPU_2D_FLAG_SCALE_LINEAR | LGPU_2D_FLAG_SRGB_SRC |
		LGPU_2D_FLAG_SRGB_DST | LGPU_2D_FLAG_YUV_NV12 |
		LGPU_2D_FLAG_TILED_SRC | LGPU_2D_FLAG_TILED_DST,
	};
	const size_t n = sizeof(valid_flags) / sizeof(valid_flags[0]);

	for (size_t i = 0; i < n; i++) {
		struct lgpu_2d_comp_desc desc;
		memset(&desc, 0, sizeof(desc));
		desc.src_iova     = 0x100000ULL;
		desc.src_uv_iova  = 0x200000ULL;
		desc.dst_iova     = 0x300000ULL;
		desc.flags        = valid_flags[i];
		desc.global_alpha = 255U;

		assert(lgpu_fw_validate_2d_flags(ctx.cb->caps_features, desc.flags) == LGPU_OK);

		uint32_t before_isp = mock_isp_kicks;
		struct lgpu_cmd cmd = {
			.op        = LGPU_OP_SUBMIT_2D,
			.flags     = LGPU_CMD_PRIO_REALTIME,
			.vm_id     = 0U,
			.fence_id  = 5U,
			.fence_val = (uint64_t)(i + 1U),
			.arg0      = 0x50000ULL,
			.arg1      = sizeof(desc),
			.arg2      = (uint64_t)desc.flags,
		};
		push_cmd(&ctx, &cmd);
		assert(lgpu_fw_poll_commands(&ctx) == 1U);

		struct lgpu_evt e = pop_evt(&ctx);
		assert(e.op == LGPU_EVT_FENCE_SIGNAL);
		assert(e.status == LGPU_OK);
		assert(e.fence_val == (uint64_t)(i + 1U));
		assert(ctx.fences[5] == (uint64_t)(i + 1U));
		assert(mock_isp_kicks == before_isp + 1U);
	}
	printf("[PASS] C04: Supported 2D composition flags validate and execute cleanly\n");
}

static void test_c05_2d_sw_fallback_unsup(void)
{
	struct lgpu_fw_ctx ctx;
	init_and_bind_vm0(&ctx);

	const uint32_t unsup_flags[] = {
		LGPU_2D_FLAG_ROT_90,
		LGPU_2D_FLAG_ROT_180,
		LGPU_2D_FLAG_ROT_270,
		LGPU_2D_FLAG_YUV_P010,
		LGPU_2D_FLAG_YUV_YUYV,
		LGPU_2D_FLAG_ALPHA_OVER | LGPU_2D_FLAG_ROT_90,
		LGPU_2D_FLAG_YUV_NV12 | LGPU_2D_FLAG_YUV_P010,
		LGPU_2D_FLAG_DAMAGE_CLIP | LGPU_2D_FLAG_YUV_YUYV,
		(1U << 31),
	};
	const size_t n = sizeof(unsup_flags) / sizeof(unsup_flags[0]);

	for (size_t i = 0; i < n; i++) {
		assert(lgpu_fw_validate_2d_flags(ctx.cb->caps_features, unsup_flags[i]) ==
		       LGPU_ERR_UNSUP);

		uint32_t before_isp = mock_isp_kicks;
		struct lgpu_cmd cmd = {
			.op        = LGPU_OP_SUBMIT_2D,
			.flags     = LGPU_CMD_PRIO_REALTIME,
			.vm_id     = 0U,
			.fence_id  = 6U,
			.fence_val = (uint64_t)(100U + i),
			.arg0      = 0x60000ULL,
			.arg1      = sizeof(struct lgpu_2d_comp_desc),
			.arg2      = (uint64_t)unsup_flags[i],
		};
		push_cmd(&ctx, &cmd);
		assert(lgpu_fw_poll_commands(&ctx) == 1U);

		struct lgpu_evt e = pop_evt(&ctx);
		assert(e.op == LGPU_EVT_FENCE_SIGNAL);
		assert(e.status == LGPU_ERR_UNSUP);
		assert(e.fence_val == (uint64_t)(100U + i));
		assert(ctx.fences[6] == 0ULL);
		assert(mock_isp_kicks == before_isp);
	}

	/* Upper 32-bit unknown flag bits in arg2 also return LGPU_ERR_UNSUP. */
	struct lgpu_cmd bad_hi = {
		.op        = LGPU_OP_SUBMIT_2D,
		.flags     = LGPU_CMD_PRIO_HIGH,
		.vm_id     = 0U,
		.fence_id  = 6U,
		.fence_val = 999ULL,
		.arg0      = 0x60000ULL,
		.arg1      = sizeof(struct lgpu_2d_comp_desc),
		.arg2      = (1ULL << 32),
	};
	push_cmd(&ctx, &bad_hi);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_ERR_UNSUP);
	assert(ctx.fences[6] == 0ULL);
	assert(mock_isp_kicks == 0U);
	printf("[PASS] C05: Unadvertised 2D flags (ROT_90/270, P010, YUYV) reject with LGPU_ERR_UNSUP\n");
}

static void test_c06_mixed_priority_with_fallback(void)
{
	struct lgpu_fw_ctx ctx;
	init_and_bind_vm0(&ctx);

	struct lgpu_cmd low_comp = {
		.op = LGPU_OP_SUBMIT_COMPUTE, .flags = LGPU_CMD_PRIO_LOW,
		.vm_id = 0U, .fence_id = 10U, .fence_val = 10ULL, .arg0 = 0x10000ULL,
	};
	struct lgpu_cmd high_rot = {
		.op = LGPU_OP_SUBMIT_2D, .flags = LGPU_CMD_PRIO_HIGH,
		.vm_id = 0U, .fence_id = 11U, .fence_val = 20ULL, .arg0 = 0x20000ULL,
		.arg1 = sizeof(struct lgpu_2d_comp_desc),
		.arg2 = LGPU_2D_FLAG_ROT_270,
	};
	struct lgpu_cmd rt_comp = {
		.op = LGPU_OP_SUBMIT_2D, .flags = LGPU_CMD_PRIO_REALTIME,
		.vm_id = 0U, .fence_id = 12U, .fence_val = 30ULL, .arg0 = 0x30000ULL,
		.arg1 = sizeof(struct lgpu_2d_comp_desc),
		.arg2 = LGPU_2D_FLAG_ALPHA_OVER | LGPU_2D_FLAG_DAMAGE_CLIP,
	};

	push_cmd(&ctx, &low_comp);
	push_cmd(&ctx, &high_rot);
	push_cmd(&ctx, &rt_comp);
	assert(lgpu_fw_poll_commands(&ctx) == 3U);

	struct lgpu_evt e0 = pop_evt(&ctx);
	struct lgpu_evt e1 = pop_evt(&ctx);
	struct lgpu_evt e2 = pop_evt(&ctx);

	assert(e0.fence_val == 30ULL && e0.status == LGPU_OK);
	assert(e1.fence_val == 20ULL && e1.status == LGPU_ERR_UNSUP);
	assert(e2.fence_val == 10ULL && e2.status == LGPU_OK);
	assert(ctx.fences[12] == 30ULL);
	assert(ctx.fences[11] == 0ULL);
	assert(ctx.fences[10] == 10ULL);
	assert(mock_isp_kicks == 1U);
	assert(mock_cdm_kicks == 1U);
	printf("[PASS] C06: Mixed priority batch isolates LGPU_ERR_UNSUP without stalling other jobs\n");
}

static void test_c07_subpixel_and_solid_fill(void)
{
	struct lgpu_fw_ctx ctx;
	init_and_bind_vm0(&ctx);

	/* All 5 LCD subpixel orders validate cleanly. */
	const uint8_t valid_orders[] = {
		LGPU_SUBPIXEL_NONE,
		LGPU_SUBPIXEL_RGB,
		LGPU_SUBPIXEL_BGR,
		LGPU_SUBPIXEL_VRGB,
		LGPU_SUBPIXEL_VBGR,
	};
	for (size_t i = 0; i < sizeof(valid_orders) / sizeof(valid_orders[0]); i++) {
		struct lgpu_2d_comp_desc desc;
		memset(&desc, 0, sizeof(desc));
		desc.subpixel_order = valid_orders[i];
		assert(lgpu_fw_validate_subpixel_order(desc.subpixel_order) == LGPU_OK);
	}

	/* Out-of-range subpixel orders reject with LGPU_ERR_INVAL. */
	assert(lgpu_fw_validate_subpixel_order(5U) == LGPU_ERR_INVAL);
	assert(lgpu_fw_validate_subpixel_order(6U) == LGPU_ERR_INVAL);
	assert(lgpu_fw_validate_subpixel_order(0xFFU) == LGPU_ERR_INVAL);

	/* LGPU_2D_FLAG_SUBPIXEL_MASK and LGPU_2D_FLAG_SOLID_FILL validate and execute. */
	const uint32_t new_flags[] = {
		LGPU_2D_FLAG_SUBPIXEL_MASK,
		LGPU_2D_FLAG_SOLID_FILL,
		LGPU_2D_FLAG_ALPHA_OVER | LGPU_2D_FLAG_SUBPIXEL_MASK,
		LGPU_2D_FLAG_DAMAGE_CLIP | LGPU_2D_FLAG_SOLID_FILL,
	};
	for (size_t i = 0; i < sizeof(new_flags) / sizeof(new_flags[0]); i++) {
		uint32_t before_isp = mock_isp_kicks;
		assert(lgpu_fw_validate_2d_flags(ctx.cb->caps_features, new_flags[i]) == LGPU_OK);

		struct lgpu_cmd cmd = {
			.op        = LGPU_OP_SUBMIT_2D,
			.flags     = LGPU_CMD_PRIO_REALTIME,
			.vm_id     = 0U,
			.fence_id  = 15U,
			.fence_val = (uint64_t)(i + 1U),
			.arg0      = 0x70000ULL,
			.arg1      = sizeof(struct lgpu_2d_comp_desc),
			.arg2      = (uint64_t)new_flags[i],
		};
		push_cmd(&ctx, &cmd);
		assert(lgpu_fw_poll_commands(&ctx) == 1U);

		struct lgpu_evt e = pop_evt(&ctx);
		assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_OK);
		assert(ctx.fences[15] == (uint64_t)(i + 1U));
		assert(mock_isp_kicks == before_isp + 1U);
	}

	/* Clearing LGPU_FEAT_DUAL_SRC_BLEND triggers LGPU_ERR_UNSUP fallback for SUBPIXEL_MASK. */
	ctx.cb->caps_features &= ~LGPU_FEAT_DUAL_SRC_BLEND;
	assert(lgpu_fw_validate_2d_flags(ctx.cb->caps_features, LGPU_2D_FLAG_SUBPIXEL_MASK) ==
	       LGPU_ERR_UNSUP);

	uint32_t before_isp = mock_isp_kicks;
	struct lgpu_cmd fallback_cmd = {
		.op        = LGPU_OP_SUBMIT_2D,
		.flags     = LGPU_CMD_PRIO_REALTIME,
		.vm_id     = 0U,
		.fence_id  = 16U,
		.fence_val = 55ULL,
		.arg0      = 0x71000ULL,
		.arg1      = sizeof(struct lgpu_2d_comp_desc),
		.arg2      = LGPU_2D_FLAG_SUBPIXEL_MASK,
	};
	push_cmd(&ctx, &fallback_cmd);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);

	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_ERR_UNSUP);
	assert(ctx.fences[16] == 0ULL);
	assert(mock_isp_kicks == before_isp);
	printf("[PASS] C07: Subpixel orders, SUBPIXEL_MASK, SOLID_FILL, and DUAL_SRC_BLEND fallback\n");
}

int main(void)
{
	test_c01_desc_layout();
	test_c02_pvr_desktop_caps();
	test_c03_priority_preemption_fifo();
	test_c04_2d_supported_flags();
	test_c05_2d_sw_fallback_unsup();
	test_c06_mixed_priority_with_fallback();
	test_c07_subpixel_and_solid_fill();
	printf("All 7 LibreGPU desktop-composition tests passed.\n");
	return 0;
}
