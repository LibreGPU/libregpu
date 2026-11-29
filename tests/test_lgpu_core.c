/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host unit tests for LibreGPU Vendor-Neutral Control-Plane ABI v1.0
 * and PowerVR Rogue MIPS (BXM-4-64 MC1) backend.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#include <libregpu/lgpu_abi.h>
#include "lgpu_core.h"
#include "pvr_backend.h"
#include "pvr_regs.h"

/* Mock PowerVR MMIO register file for deterministic host testing. */
static uint32_t mock_regs[0x4000 / 4];
static uint32_t mock_irq_count;
static uint32_t mock_slc_flushes;
static uint32_t mock_tlb_invals;
static uint32_t mock_cdm_kicks;
static uint32_t mock_vdm_kicks;
static uint32_t mock_isp_kicks;

static void mock_reset(void)
{
	memset(mock_regs, 0, sizeof(mock_regs));
	mock_irq_count   = 0;
	mock_slc_flushes = 0;
	mock_tlb_invals  = 0;
	mock_cdm_kicks   = 0;
	mock_vdm_kicks   = 0;
	mock_isp_kicks   = 0;
}

void pvr_mock_write32(uint32_t off, uint32_t val)
{
	assert(off < sizeof(mock_regs));
	mock_regs[off / 4] = val;

	if (off == PVR_CR_BIF_CTRL_INVAL || off == PVR_CR_BIFPM_CTRL_INVAL) {
		if (off == PVR_CR_BIF_CTRL_INVAL)
			mock_tlb_invals++;
		mock_regs[off / 4] = 0U;
	} else if (off == PVR_CR_SLC_CTRL_FLUSH_INVAL) {
		mock_slc_flushes++;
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
	} else if (off == PVR_CR_MIPS_WRAPPER_IRQ_ST && val == 1U) {
		mock_irq_count++;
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

static void test_t01_abi_layout(void)
{
	assert(sizeof(struct lgpu_control_block) == 4096U);
	assert(sizeof(struct lgpu_cmd) == 64U);
	assert(sizeof(struct lgpu_evt) == 64U);
	assert(sizeof(struct lgpu_limits) == 64U);
	printf("[PASS] T01: ABI struct sizes and 16 KB shared-memory layout\n");
}

static void test_t02_boot_and_feature_discovery(void)
{
	struct lgpu_fw_ctx ctx;
	mock_reset();
	memset(shm, 0, sizeof(shm));

	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);
	assert(ctx.cb->magic == LGPU_ABI_MAGIC);
	assert(ctx.cb->abi_major == 1U && ctx.cb->abi_minor == 0U);
	assert(ctx.cb->fw_state == LGPU_STATE_READY);
	assert(ctx.cb->vendor_id == LGPU_VENDOR_POWERVR);
	assert(ctx.cb->device_id == ((36ULL << 48) | (56ULL << 32) | (104ULL << 16) | 183ULL));

	/* Verify advertised hardware capabilities & unadvertised SW-fallback features. */
	assert((ctx.cb->caps_engines & (LGPU_CAP_2D | LGPU_CAP_3D | LGPU_CAP_COMPUTE | LGPU_CAP_VULKAN_1_1)) ==
	       (LGPU_CAP_2D | LGPU_CAP_3D | LGPU_CAP_COMPUTE | LGPU_CAP_VULKAN_1_1));
	assert((ctx.cb->caps_features & LGPU_FEAT_DEPTH_BUFFER) != 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_MSAA_4X) != 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_HW_BLIT_2D) != 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_FP64) == 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_RAY_TRACING) == 0ULL);
	assert((ctx.cb->caps_features & LGPU_FEAT_MSAA_8X) == 0ULL);

	assert(ctx.cb->limits.max_render_targets == 8U);
	assert(ctx.cb->limits.max_msaa_samples == 4U);
	assert(ctx.cb->limits.slc_size_kb == 64U);

	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_READY && e.status == LGPU_OK);
	assert(e.arg0 == ctx.cb->caps_engines);
	assert(e.arg1 == ctx.cb->caps_features);
	assert(mock_irq_count == 1U);
	printf("[PASS] T02: Boot handshake and granular feature/limits discovery\n");
}

static void test_t03_ping_pong(void)
{
	struct lgpu_fw_ctx ctx;
	mock_reset();
	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);
	(void)pop_evt(&ctx);

	struct lgpu_cmd cmd = { .op = LGPU_OP_PING, .arg0 = 0xCAFEBABE12345678ULL };
	push_cmd(&ctx, &cmd);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);

	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_PONG && e.status == LGPU_OK);
	assert(e.arg0 == 0xCAFEBABE12345678ULL);
	assert(ctx.cb->heartbeat == 1U);
	printf("[PASS] T03: PING/PONG cookie echo and heartbeat\n");
}

static void test_t04_vm_and_tlb(void)
{
	struct lgpu_fw_ctx ctx;
	mock_reset();
	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);
	(void)pop_evt(&ctx);

	struct lgpu_cmd bind = {
		.op = LGPU_OP_VM_BIND, .vm_id = 3U, .fence_id = 1U, .fence_val = 10ULL,
		.arg0 = 0x0000000123450000ULL,
	};
	push_cmd(&ctx, &bind);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_OK);
	assert(ctx.fences[1] == 10ULL);
	assert(mock_regs[PVR_CR_BIF_CAT_BASE0 / 4] == 0x23450000U);
	assert(mock_regs[(PVR_CR_BIF_CAT_BASE0 + 4U) / 4] == 0x00000001U);

	uint32_t before_inval = mock_tlb_invals;
	struct lgpu_cmd flush = {
		.op = LGPU_OP_TLB_FLUSH, .vm_id = LGPU_VM_ID_ALL, .fence_id = 1U, .fence_val = 11ULL,
	};
	push_cmd(&ctx, &flush);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	assert(pop_evt(&ctx).status == LGPU_OK);
	assert(mock_tlb_invals == before_inval + 1U);

	struct lgpu_cmd unbind = {
		.op = LGPU_OP_VM_UNBIND, .vm_id = 3U, .fence_id = 1U, .fence_val = 12ULL,
	};
	push_cmd(&ctx, &unbind);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	assert(pop_evt(&ctx).status == LGPU_OK);
	assert(mock_regs[PVR_CR_BIF_CAT_BASE0 / 4] == 0U);
	printf("[PASS] T04: VM_BIND, TLB_FLUSH, and VM_UNBIND hardware programming\n");
}

static void test_t05_submit_compute_2d_3d(void)
{
	struct lgpu_fw_ctx ctx;
	mock_reset();
	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);
	(void)pop_evt(&ctx);

	struct lgpu_cmd bind = { .op = LGPU_OP_VM_BIND, .vm_id = 0U, .fence_id = 0U, .fence_val = 1ULL, .arg0 = 0x80000000ULL };
	struct lgpu_cmd comp = { .op = LGPU_OP_SUBMIT_COMPUTE, .vm_id = 0U, .fence_id = 0U, .fence_val = 2ULL, .arg0 = 0x10000ULL };
	struct lgpu_cmd blit = { .op = LGPU_OP_SUBMIT_2D,      .vm_id = 0U, .fence_id = 0U, .fence_val = 3ULL, .arg0 = 0x20000ULL };
	struct lgpu_cmd r3d  = { .op = LGPU_OP_SUBMIT_3D,      .vm_id = 0U, .fence_id = 0U, .fence_val = 4ULL, .arg0 = 0x30000ULL, .arg1 = 0x40000ULL };

	push_cmd(&ctx, &bind);
	push_cmd(&ctx, &comp);
	push_cmd(&ctx, &blit);
	push_cmd(&ctx, &r3d);
	assert(lgpu_fw_poll_commands(&ctx) == 4U);

	for (int i = 0; i < 4; i++) {
		struct lgpu_evt e = pop_evt(&ctx);
		assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_OK);
	}
	assert(ctx.fences[0] == 4ULL);
	assert(mock_cdm_kicks == 1U);
	assert(mock_vdm_kicks == 1U);
	assert(mock_isp_kicks == 2U); /* 2D blit + 3D frag */
	assert(mock_slc_flushes >= 4U);
	printf("[PASS] T05: COMPUTE, 2D, and 3D submissions with SLC flush + timeline fences\n");
}

static void test_t06_unsupported_feature_fallback(void)
{
	struct lgpu_fw_ctx ctx;
	mock_reset();
	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);
	(void)pop_evt(&ctx);

	/* Simulate a GPU without hardware 2D engine: driver should receive LGPU_ERR_UNSUP. */
	ctx.cb->caps_engines &= ~LGPU_CAP_2D;
	struct lgpu_cmd blit = { .op = LGPU_OP_SUBMIT_2D, .vm_id = 0U, .fence_id = 2U, .fence_val = 99ULL, .arg0 = 0x20000ULL };
	push_cmd(&ctx, &blit);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);

	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_FENCE_SIGNAL && e.status == LGPU_ERR_UNSUP);
	assert(ctx.fences[2] == 0ULL);

	/* Unknown future opcode also returns LGPU_ERR_UNSUP cleanly. */
	struct lgpu_cmd unk = { .op = 0xFFU, .fence_id = 2U, .fence_val = 100ULL };
	push_cmd(&ctx, &unk);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	assert(pop_evt(&ctx).status == LGPU_ERR_UNSUP);
	printf("[PASS] T06: Unsupported engine/opcode graceful LGPU_ERR_UNSUP rejection\n");
}

static void test_t07_power_and_fault_recovery(void)
{
	struct lgpu_fw_ctx ctx;
	mock_reset();
	assert(lgpu_fw_init(&ctx, shm, &lgpu_pvr_hw_ops) == 0);
	(void)pop_evt(&ctx);

	struct lgpu_cmd susp = { .op = LGPU_OP_POWER_CTRL, .flags = LGPU_PWR_SUSPEND, .arg0 = 42ULL };
	push_cmd(&ctx, &susp);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	struct lgpu_evt e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_POWER_ACK && e.status == LGPU_OK && e.arg0 == 42ULL);
	assert(ctx.cb->fw_state == LGPU_STATE_IDLE);

	lgpu_fw_report_fault(&ctx, 5U, LGPU_ENGINE_3D, 0xDEAD0000ULL, 0x1234ULL);
	assert(ctx.cb->fw_state == LGPU_STATE_FAULT && ctx.cb->faults_count == 1U);
	e = pop_evt(&ctx);
	assert(e.op == LGPU_EVT_FAULT && e.vm_id == 5U && e.arg0 == 0xDEAD0000ULL);

	struct lgpu_cmd rst = { .op = LGPU_OP_POWER_CTRL, .flags = LGPU_PWR_RESET, .arg0 = 99ULL };
	push_cmd(&ctx, &rst);
	assert(lgpu_fw_poll_commands(&ctx) == 1U);
	assert(pop_evt(&ctx).status == LGPU_OK);
	assert(ctx.cb->fw_state == LGPU_STATE_READY);
	printf("[PASS] T07: Power suspend/resume and MMU/HWR fault recovery\n");
}

int main(void)
{
	test_t01_abi_layout();
	test_t02_boot_and_feature_discovery();
	test_t03_ping_pong();
	test_t04_vm_and_tlb();
	test_t05_submit_compute_2d_3d();
	test_t06_unsupported_feature_fallback();
	test_t07_power_and_fault_recovery();
	printf("All 7 LibreGPU control-plane tests passed.\n");
	return 0;
}
