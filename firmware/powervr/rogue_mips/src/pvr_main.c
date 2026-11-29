/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Entry loop for LibreGPU PowerVR Rogue MIPS firmware.
 */

#include "lgpu_core.h"
#include "pvr_backend.h"
#include "pvr_regs.h"

static struct lgpu_fw_ctx g_fw_ctx;

void lgpu_pvr_main(void)
{
	if (lgpu_fw_init(&g_fw_ctx, (void *)PVR_SHM_VA_BASE, &lgpu_pvr_hw_ops) != 0) {
		for (;;)
			__asm__ __volatile__("wait");
	}

	for (;;) {
		if (lgpu_fw_poll_commands(&g_fw_ctx) == 0U)
			__asm__ __volatile__("wait");
	}
}
