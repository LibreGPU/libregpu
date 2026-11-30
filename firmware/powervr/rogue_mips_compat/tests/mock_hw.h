/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Deterministic host-side hardware simulator for open-rgx-fw unit tests.
 * Simulates GPU CR MMIO banks, 32-entry MIPS wrapper remap table, 16-entry
 * MIPS TLB + CP0 register file, and shared host/FW memory regions.
 */

#ifndef OPEN_RGX_MOCK_HW_H
#define OPEN_RGX_MOCK_HW_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "../src/fw_abi.h"
#include "../src/mmio.h"

#define MOCK_LOG_MAX 512

enum mock_event_kind {
	MOCK_EV_CR_READ = 1,
	MOCK_EV_CR_WRITE,
	MOCK_EV_SCRATCH_READ,
	MOCK_EV_SCRATCH_WRITE,
	MOCK_EV_TLBWI,
};

struct mock_log_entry {
	enum mock_event_kind kind;
	uint32_t bank_offset; /* 0x000000 core0, 0x080000 core1, 0x200000 bcast */
	uint32_t reg_offset;
	uint32_t width;       /* 32 or 64 */
	uint64_t value;
	uint32_t snap_pow_state;
	uint32_t snap_fw_started;
};

struct mock_tlb_slot {
	uint32_t pagemask;
	uint32_t entryhi;
	uint32_t entrylo0;
	uint32_t entrylo1;
};

struct mock_remap_entry {
	uint64_t raw;
	uint64_t addr_out;    /* [63:36] (28-bit 4 KB PFN) */
	uint32_t os_id;       /* [34:32] */
	uint32_t base_addr_in;/* [31:12] */
	uint32_t region_size; /* [10:7] */
	uint32_t entry_idx;   /* [5:1] */
	uint32_t enable;      /* [0] */
};

struct mock_hw_state {
	/* Programmable CR read values. */
	uint32_t reg_multicore_system;
	uint32_t reg_slc_size_kb;
	uint32_t reg_timer;
	uint64_t reg_soft_reset;
	uint64_t reg_slc_ctrl_bypass;

	/* CP0 register file and 16-entry TLB. */
	uint32_t cp0_status;
	uint32_t cp0_wired;
	uint32_t cp0_random;
	uint32_t cp0_index;
	uint32_t cp0_pagemask;
	uint32_t cp0_entryhi;
	uint32_t cp0_entrylo0;
	uint32_t cp0_entrylo1;
	struct mock_tlb_slot tlb[FW_TLB_ENTRIES];
	uint32_t dcache_flush_all_calls;

	/* 32-entry MIPS wrapper remap table & fence tracking. */
	struct mock_remap_entry remap[FW_REMAP_ENTRIES];
	bool remap_dirty;
	bool tlbwi_fence_violated;

	/* Shared memory regions. */
	struct fw_mips_boot_data boot_data;
	uint32_t pt[4096];
	struct fw_osinit osinit;
	struct fw_sysinit sysinit;
	struct fw_osdata osdata;
	struct fw_sysdata sysdata;
	uint32_t scratch[1024];

	/* Fixed FW addresses assigned to osdata and sysdata in tests. */
	uint32_t osdata_fw_addr;
	uint32_t sysdata_fw_addr;

	/* Ordered MMIO/scratch/TLB event log. */
	struct mock_log_entry log[MOCK_LOG_MAX];
	uint32_t log_len;
};

extern struct mock_hw_state g_hw;

static inline void mock_hw_reset(void)
{
	memset(&g_hw, 0, sizeof(g_hw));
	g_hw.reg_multicore_system = 1U;
	g_hw.reg_slc_size_kb = 16U;
	g_hw.reg_timer = 0x12345678U;
	g_hw.osdata_fw_addr = 0xC0060000U;
	g_hw.sysdata_fw_addr = 0xC0070000U;
	g_hw.osinit.fw_os_data_fw_addr = g_hw.osdata_fw_addr;
	g_hw.sysinit.fw_sys_data_fw_addr = g_hw.sysdata_fw_addr;
	g_hw.sysinit.marker_val = 1U;
}

#endif /* OPEN_RGX_MOCK_HW_H */
