/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * C entry point for open-rgx-fw (PowerVR Rogue BVNC 36.56.104.183).
 */

#include "fw_abi.h"
#include "mmio.h"

/* Pinned runtime state marker in MIPS_PRIVATE_DATA (0xC0038000..0xC0039FFF). */
__attribute__((section(".data.pinned")))
static volatile uint32_t fw_runtime_ready_marker = 0x36560183U;

/* Zero-initialized runtime scratch in .bss (verifies .bss zeroing at boot). */
static volatile uint32_t fw_boot_bss_canary[16];

__attribute__((section(".text.startup")))
void fw_main(void)
{
	fw_boot_bss_canary[0] = fw_runtime_ready_marker;

	if (fw_init() != 0) {
		for (;;)
			fw_wait();
	}

	/* Step 7: Enable global interrupts and enter idle wait loop. */
	fw_ei();
	for (;;)
		fw_wait();
}
