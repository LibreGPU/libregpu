/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side C unit tests for Milestone M2 (T01-T07).
 * Implements specs/unit_tests/02_kccb_and_irq_tests.md.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/fw_abi.h"
#include "../src/mmio.h"

#define KCCB_SLOTS     128U
#define KCCB_WRAP_MASK (KCCB_SLOTS - 1U)
#define LOG_CAP        512U

/* Simulated firmware virtual addresses for test fixtures. */
#define ADDR_KCCB_CTL   0xC0080000U
#define ADDR_KCCB_RING  0xC0081000U
#define ADDR_RTN_SLOTS  0xC0085000U
#define ADDR_OSDATA     0xC0086000U
#define ADDR_SYSDATA    0xC0087000U
#define ADDR_POWER_SYNC 0xC0088000U
#define ADDR_TRACEBUF   0xC0089000U
#define ADDR_MMU_SYNC   0xC008A000U

enum log_kind {
	EV_CR_READ = 1,
	EV_CR_WRITE,
	EV_SCRATCH_READ,
	EV_SCRATCH_WRITE,
};

struct log_entry {
	enum log_kind kind;
	uint32_t bank;
	uint32_t reg;
	uint64_t val;
	uint32_t snap_rtn0;
	uint32_t snap_read_off;
	uint32_t snap_cmds_exec;
};

static struct {
	struct fw_osinit osinit;
	struct fw_sysinit sysinit;
	struct fw_osdata osdata;
	struct fw_sysdata sysdata;
	struct fw_ccb_ctl kccb_ctrl;
	struct fw_kccb_cmd kccb[KCCB_SLOTS];
	uint32_t rtn_slots[KCCB_SLOTS];
	uint32_t power_sync;
	struct fw_tracebuf_ctl tracebuf_ctl;
	uint32_t mmu_sync_word;
	uint32_t scratch[1024];

	/* Programmable CR status register. */
	uint32_t reg_event_status;

	/* Ordered MMIO/scratch log. */
	struct log_entry log[LOG_CAP];
	uint32_t log_len;

	/* Mock hook state and recordings. */
	int mmu_hook_ret;
	uint32_t mmu_hook_calls;
	struct fw_mmucachedata last_mmu_data;

	int cleanup_hook_ret;
	uint32_t cleanup_calls;
	uint32_t cleanup_types[8];
	uint32_t cleanup_addrs[8];

	uint32_t dm_kick_calls;
	struct fw_kccb_cmd_kick_data dm_kicks[8];

	uint32_t mmu_fault_calls;
	uint32_t last_mmu_fault_status;

	int irq_dm_hook_ret;
	uint32_t irq_dm_calls;
	uint32_t irq_dm_ids[8];
	uint32_t irq_dm_statuses[8];
} g_ctx;

static void reset_ctx(void)
{
	memset(&g_ctx, 0, sizeof(g_ctx));

	g_ctx.osinit.kernel_ccbctl_fw_addr = ADDR_KCCB_CTL;
	g_ctx.osinit.kernel_ccb_fw_addr = ADDR_KCCB_RING;
	g_ctx.osinit.kernel_ccb_rtn_slots_fw_addr = ADDR_RTN_SLOTS;
	g_ctx.osinit.fw_os_data_fw_addr = ADDR_OSDATA;

	g_ctx.sysinit.fw_sys_data_fw_addr = ADDR_SYSDATA;
	g_ctx.sysinit.trace_buf_ctl_fw_addr = ADDR_TRACEBUF;

	g_ctx.osdata.power_sync_fw_addr = ADDR_POWER_SYNC;
	g_ctx.sysdata.pow_state = ROGUE_FWIF_POW_IDLE;

	g_ctx.kccb_ctrl.write_offset = 0U;
	g_ctx.kccb_ctrl.read_offset = 0U;
	g_ctx.kccb_ctrl.wrap_mask = KCCB_WRAP_MASK;
	g_ctx.kccb_ctrl.cmd_size = (uint32_t)sizeof(struct fw_kccb_cmd);
}

static void log_push(enum log_kind kind, uint32_t bank, uint32_t reg, uint64_t val)
{
	if (g_ctx.log_len < LOG_CAP) {
		struct log_entry *e = &g_ctx.log[g_ctx.log_len++];
		e->kind = kind;
		e->bank = bank;
		e->reg = reg;
		e->val = val;
		e->snap_rtn0 = g_ctx.rtn_slots[0];
		e->snap_read_off = g_ctx.kccb_ctrl.read_offset;
		e->snap_cmds_exec = g_ctx.osdata.kccb_cmds_executed;
	}
}

static int find_ev(uint32_t start, enum log_kind kind, uint32_t bank, uint32_t reg,
		   bool check_val, uint64_t val)
{
	uint32_t i;

	for (i = start; i < g_ctx.log_len; i++) {
		const struct log_entry *e = &g_ctx.log[i];
		if (e->kind == kind && e->bank == bank && e->reg == reg &&
		    (!check_val || e->val == val)) {
			return (int)i;
		}
	}
	return -1;
}

/* =========================================================================
 * Mock MMIO & Shared Memory HAL (mmio.h)
 * ========================================================================= */

uint32_t fw_cr_read32(uint32_t reg_off)
{
	uint32_t val = 0U;
	if (reg_off == CR_EVENT_STATUS)
		val = g_ctx.reg_event_status;
	log_push(EV_CR_READ, 0U, reg_off, val);
	return val;
}

void fw_cr_write32(uint32_t reg_off, uint32_t val)
{
	log_push(EV_CR_WRITE, 0U, reg_off, val);
}

uint64_t fw_cr_read64(uint32_t reg_off)
{
	log_push(EV_CR_READ, 0U, reg_off, 0ULL);
	return 0ULL;
}

void fw_cr_write64(uint32_t reg_off, uint64_t val)
{
	log_push(EV_CR_WRITE, 0U, reg_off, val);
}

uint32_t fw_cr_bcast_read32(uint32_t reg_off)
{
	log_push(EV_CR_READ, 0x200000U, reg_off, 0U);
	return 0U;
}

void fw_cr_bcast_write32(uint32_t reg_off, uint32_t val)
{
	log_push(EV_CR_WRITE, 0x200000U, reg_off, val);
}

uint64_t fw_cr_bcast_read64(uint32_t reg_off)
{
	log_push(EV_CR_READ, 0x200000U, reg_off, 0ULL);
	return 0ULL;
}

void fw_cr_bcast_write64(uint32_t reg_off, uint64_t val)
{
	log_push(EV_CR_WRITE, 0x200000U, reg_off, val);
}

uint32_t fw_cr_core_read32(uint32_t core, uint32_t reg_off)
{
	log_push(EV_CR_READ, core * FW_CR_CORE_STRIDE, reg_off, 0U);
	return 0U;
}

void fw_cr_core_write32(uint32_t core, uint32_t reg_off, uint32_t val)
{
	log_push(EV_CR_WRITE, core * FW_CR_CORE_STRIDE, reg_off, val);
}

uint32_t fw_scratch_read32(uint32_t off)
{
	uint32_t val = g_ctx.scratch[off >> 2];
	log_push(EV_SCRATCH_READ, 0U, off, val);
	return val;
}

void fw_scratch_write32(uint32_t off, uint32_t val)
{
	g_ctx.scratch[off >> 2] = val;
	log_push(EV_SCRATCH_WRITE, 0U, off, val);
}

uint32_t fw_pt_read32(uint32_t pte_idx) { (void)pte_idx; return 0U; }
const struct fw_mips_boot_data *fw_boot_data_ptr(void) { return NULL; }
volatile struct fw_osinit *fw_osinit_ptr(void) { return &g_ctx.osinit; }
volatile struct fw_sysinit *fw_sysinit_ptr(void) { return &g_ctx.sysinit; }

volatile void *fw_resolve_fw_addr(uint32_t fw_addr)
{
	switch (fw_addr) {
	case ADDR_KCCB_CTL:   return &g_ctx.kccb_ctrl;
	case ADDR_KCCB_RING:  return g_ctx.kccb;
	case ADDR_RTN_SLOTS:  return g_ctx.rtn_slots;
	case ADDR_OSDATA:     return &g_ctx.osdata;
	case ADDR_SYSDATA:    return &g_ctx.sysdata;
	case ADDR_POWER_SYNC: return &g_ctx.power_sync;
	case ADDR_TRACEBUF:   return &g_ctx.tracebuf_ctl;
	case ADDR_MMU_SYNC:   return &g_ctx.mmu_sync_word;
	default:
		assert(0 && "Unexpected fw_addr in M2 test resolver");
		return NULL;
	}
}

uint32_t fw_cp0_read_wired(void) { return 0U; }
void fw_cp0_write_wired(uint32_t val) { (void)val; }
uint32_t fw_cp0_read_random(void) { return 0U; }
void fw_cp0_write_index(uint32_t val) { (void)val; }
void fw_cp0_write_pagemask(uint32_t val) { (void)val; }
uint32_t fw_cp0_read_entryhi(void) { return 0U; }
void fw_cp0_write_entryhi(uint32_t val) { (void)val; }
void fw_cp0_write_entrylo0(uint32_t val) { (void)val; }
void fw_cp0_write_entrylo1(uint32_t val) { (void)val; }
void fw_tlbwi(void) {}
void fw_ehb(void) {}
void fw_sync(void) {}
void fw_ei(void) {}
void fw_wait(void) {}
void fw_dcache_flush_range(uint32_t addr, uint32_t size) { (void)addr; (void)size; }

/* =========================================================================
 * Strong Overrides for Extension Hooks
 * ========================================================================= */

int fw_mmu_cache_op(const struct fw_mmucachedata *data)
{
	g_ctx.mmu_hook_calls++;
	g_ctx.last_mmu_data = *data;
	if (g_ctx.mmu_hook_ret == 0 && data->mmu_cache_sync_fw_addr != 0U) {
		volatile uint32_t *w =
			(volatile uint32_t *)fw_resolve_fw_addr(data->mmu_cache_sync_fw_addr);
		*w = data->mmu_cache_sync_update_value;
	}
	return g_ctx.mmu_hook_ret;
}

int fw_cleanup_resource(uint32_t cleanup_type, uint32_t resource_fw_addr)
{
	if (g_ctx.cleanup_calls < 8U) {
		g_ctx.cleanup_types[g_ctx.cleanup_calls] = cleanup_type;
		g_ctx.cleanup_addrs[g_ctx.cleanup_calls] = resource_fw_addr;
	}
	g_ctx.cleanup_calls++;
	return g_ctx.cleanup_hook_ret;
}

void fw_dm_kick(const struct fw_kccb_cmd_kick_data *kick)
{
	if (g_ctx.dm_kick_calls < 8U)
		g_ctx.dm_kicks[g_ctx.dm_kick_calls] = *kick;
	g_ctx.dm_kick_calls++;
}

void fw_irq_mmu_fault_hook(uint32_t status)
{
	g_ctx.mmu_fault_calls++;
	g_ctx.last_mmu_fault_status = status;
}

int fw_irq_dm_hook(uint32_t dm, uint32_t dm_status)
{
	if (g_ctx.irq_dm_calls < 8U) {
		g_ctx.irq_dm_ids[g_ctx.irq_dm_calls] = dm;
		g_ctx.irq_dm_statuses[g_ctx.irq_dm_calls] = dm_status;
	}
	g_ctx.irq_dm_calls++;
	return g_ctx.irq_dm_hook_ret;
}

/* Helper to enqueue a command at current write_offset. */
static uint32_t enqueue_cmd(const struct fw_kccb_cmd *cmd)
{
	uint32_t slot = g_ctx.kccb_ctrl.write_offset;
	g_ctx.kccb[slot] = *cmd;
	g_ctx.rtn_slots[slot] = ROGUE_FWIF_KCCB_RTN_SLOT_NO_RESPONSE;
	g_ctx.kccb_ctrl.write_offset = (slot + 1U) & g_ctx.kccb_ctrl.wrap_mask;
	return slot;
}

/* =========================================================================
 * T01: KCCB Ring Consumption Across Wrap-Around Boundary
 * ========================================================================= */
static void test_t01_kccb_wrap_around(void)
{
	struct fw_kccb_cmd cmd;
	uint32_t i;
	int cursor = 0;

	reset_ctx();
	g_ctx.kccb_ctrl.read_offset = 126U;
	g_ctx.kccb_ctrl.write_offset = 126U;

	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_HEALTH_CHECK;

	assert(enqueue_cmd(&cmd) == 126U);
	assert(enqueue_cmd(&cmd) == 127U);
	assert(enqueue_cmd(&cmd) == 0U);
	assert(enqueue_cmd(&cmd) == 1U);
	assert(g_ctx.kccb_ctrl.write_offset == 2U);

	fw_bg_dispatch();

	assert(g_ctx.kccb_ctrl.read_offset == 2U);
	assert(g_ctx.rtn_slots[126] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.rtn_slots[127] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.rtn_slots[0] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.rtn_slots[1] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.osdata.kccb_cmds_executed == 4U);

	for (i = 0U; i < 4U; i++) {
		int bar = find_ev((uint32_t)cursor, EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
		assert(bar >= cursor);
		int irq = find_ev((uint32_t)(bar + 1), EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL);
		assert(irq > bar);
		cursor = irq + 1;
	}

	printf("[PASS] T01: KCCB Ring Consumption Across Wrap-Around Boundary\n");
}

/* =========================================================================
 * T02: HEALTH_CHECK Watchdog Ping and Strict Ordering
 * ========================================================================= */
static void test_t02_health_check_ordering(void)
{
	struct fw_kccb_cmd cmd;
	int bar, irq;

	reset_ctx();
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_HEALTH_CHECK;
	enqueue_cmd(&cmd);

	fw_bg_dispatch();

	assert(g_ctx.rtn_slots[0] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.kccb_ctrl.read_offset == 1U);
	assert(g_ctx.osdata.kccb_cmds_executed == 1U);

	/* Snapshot at barrier read 0x0020 must show rtn_slots[0], read_offset, kccb_cmds_executed updated. */
	bar = find_ev(0U, EV_CR_READ, 0U, CR_CORE_ID__PBVNC, false, 0ULL);
	assert(bar >= 0);
	assert(g_ctx.log[bar].snap_rtn0 == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.log[bar].snap_read_off == 1U);
	assert(g_ctx.log[bar].snap_cmds_exec == 1U);

	irq = find_ev((uint32_t)(bar + 1), EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL);
	assert(irq > bar);

	printf("[PASS] T02: HEALTH_CHECK Watchdog Ping\n");
}

/* =========================================================================
 * T03: POW State Machine (IDLE -> FORCED_IDLE -> CANCEL -> IDLE -> FORCED_IDLE -> OFF)
 * ========================================================================= */
static void test_t03_pow_state_machine(void)
{
	struct fw_kccb_cmd cmd;
	uint32_t slot;

	reset_ctx();
	assert(g_ctx.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);

	/* Step 1: FORCE_IDLE */
	g_ctx.power_sync = 0U;
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_POW;
	cmd.cmd_data.pow_data.pow_type = ROGUE_FWIF_POW_FORCED_IDLE_REQ;
	cmd.cmd_data.pow_data.power_req_data.pow_request_type = ROGUE_FWIF_POWER_FORCE_IDLE;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.sysdata.pow_state == ROGUE_FWIF_POW_FORCED_IDLE);
	assert(g_ctx.power_sync == 1U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* Step 2: CANCEL_FORCED_IDLE */
	g_ctx.power_sync = 0U;
	cmd.cmd_data.pow_data.power_req_data.pow_request_type = ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.sysdata.pow_state == ROGUE_FWIF_POW_IDLE);
	assert(g_ctx.power_sync == 1U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* Step 3a: FORCE_IDLE again */
	g_ctx.power_sync = 0U;
	cmd.cmd_data.pow_data.power_req_data.pow_request_type = ROGUE_FWIF_POWER_FORCE_IDLE;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.sysdata.pow_state == ROGUE_FWIF_POW_FORCED_IDLE);
	assert(g_ctx.power_sync == 1U);

	/* Step 3b: POW_OFF_REQ */
	g_ctx.log_len = 0U;
	g_ctx.power_sync = 0U;
	cmd.cmd_data.pow_data.pow_type = ROGUE_FWIF_POW_OFF_REQ;
	cmd.cmd_data.pow_data.power_req_data.forced = 1U;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.sysdata.pow_state == ROGUE_FWIF_POW_OFF);
	assert(g_ctx.power_sync == 1U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.kccb_ctrl.read_offset == ((slot + 1U) & KCCB_WRAP_MASK));
	assert(find_ev(0U, EV_CR_WRITE, 0U, CR_MIPS_WRAPPER_IRQ_STATUS, true, 1ULL) >= 0);

	printf("[PASS] T03: POW State Machine\n");
}

/* =========================================================================
 * T04: MMUCACHE Command and Sync Word Update
 * ========================================================================= */
static void test_t04_mmucache_cmd(void)
{
	struct fw_kccb_cmd cmd;
	uint32_t slot;

	reset_ctx();
	g_ctx.mmu_hook_ret = 0;
	g_ctx.mmu_sync_word = 0U;

	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_MMUCACHE;
	cmd.cmd_data.mmu_cache_data.cache_flags = 0x04000001U;
	cmd.cmd_data.mmu_cache_data.mmu_cache_sync_fw_addr = ADDR_MMU_SYNC;
	cmd.cmd_data.mmu_cache_data.mmu_cache_sync_update_value = 0x42U;
	slot = enqueue_cmd(&cmd);

	fw_bg_dispatch();

	assert(g_ctx.mmu_hook_calls == 1U);
	assert(g_ctx.last_mmu_data.cache_flags == 0x04000001U);
	assert(g_ctx.last_mmu_data.mmu_cache_sync_fw_addr == ADDR_MMU_SYNC);
	assert(g_ctx.last_mmu_data.mmu_cache_sync_update_value == 0x42U);
	assert(g_ctx.mmu_sync_word == 0x42U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* Error path: poll failure returns CMD_EXECUTED | POLL_FAILURE (0x5). */
	g_ctx.mmu_hook_ret = -1;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.rtn_slots[slot] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE));

	printf("[PASS] T04: MMUCACHE Command and Sync Word Update\n");
}

/* =========================================================================
 * T05: CLEANUP Command (Executed and Busy Paths)
 * ========================================================================= */
static void test_t05_cleanup_cmd(void)
{
	struct fw_kccb_cmd cmd;
	uint32_t s0, s1, s2, s3;

	reset_ctx();
	g_ctx.cleanup_hook_ret = 0;

	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_CLEANUP;

	cmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT;
	cmd.cmd_data.cleanup_data.resource_fw_addr = 0xC0200000U;
	s0 = enqueue_cmd(&cmd);

	cmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_HWRTDATA;
	cmd.cmd_data.cleanup_data.resource_fw_addr = 0xC0210000U;
	s1 = enqueue_cmd(&cmd);

	cmd.cmd_data.cleanup_data.cleanup_type = ROGUE_FWIF_CLEANUP_FREELIST;
	cmd.cmd_data.cleanup_data.resource_fw_addr = 0xC0220000U;
	s2 = enqueue_cmd(&cmd);

	fw_bg_dispatch();

	assert(g_ctx.cleanup_calls == 3U);
	assert(g_ctx.cleanup_types[0] == 0U && g_ctx.cleanup_addrs[0] == 0xC0200000U);
	assert(g_ctx.cleanup_types[1] == 1U && g_ctx.cleanup_addrs[1] == 0xC0210000U);
	assert(g_ctx.cleanup_types[2] == 2U && g_ctx.cleanup_addrs[2] == 0xC0220000U);
	assert(g_ctx.rtn_slots[s0] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.rtn_slots[s1] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.rtn_slots[s2] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* Busy path: returns CMD_EXECUTED | CLEANUP_BUSY (0x3). */
	g_ctx.cleanup_hook_ret = -1;
	s3 = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.rtn_slots[s3] ==
	       (ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED | ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY));

	printf("[PASS] T05: CLEANUP Command (Executed and Busy Paths)\n");
}

/* =========================================================================
 * T06: LOGTYPE_UPDATE, KICK, COMBINED_GEOM_FRAG_KICK, and Unknown Command
 * ========================================================================= */
static void test_t06_misc_and_kick_cmds(void)
{
	struct fw_kccb_cmd cmd;
	uint32_t slot;

	reset_ctx();

	/* LOGTYPE_UPDATE */
	g_ctx.tracebuf_ctl.log_type = 0x00000003U;
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_LOGTYPE_UPDATE;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(fw_get_log_type() == 0x00000003U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* KICK */
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_KICK;
	cmd.cmd_data.cmd_kick_data.context_fw_addr = 0xC0100000U;
	cmd.cmd_data.cmd_kick_data.client_woff_update = 64U;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.dm_kick_calls == 1U);
	assert(g_ctx.dm_kicks[0].context_fw_addr == 0xC0100000U);
	assert(g_ctx.dm_kicks[0].client_woff_update == 64U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* COMBINED_GEOM_FRAG_KICK */
	g_ctx.dm_kick_calls = 0U;
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK;
	cmd.cmd_data.combined_geom_frag_cmd_kick_data.geom_cmd_kick_data.context_fw_addr = 0xC0110000U;
	cmd.cmd_data.combined_geom_frag_cmd_kick_data.frag_cmd_kick_data.context_fw_addr = 0xC0120000U;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.dm_kick_calls == 2U);
	assert(g_ctx.dm_kicks[0].context_fw_addr == 0xC0110000U);
	assert(g_ctx.dm_kicks[1].context_fw_addr == 0xC0120000U);
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);

	/* Unknown command (0x2ABC00FF) */
	uint32_t prev_exec = g_ctx.osdata.kccb_cmds_executed;
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd_type = 0x2ABC00FFU;
	slot = enqueue_cmd(&cmd);
	fw_bg_dispatch();
	assert(g_ctx.rtn_slots[slot] == ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED);
	assert(g_ctx.kccb_ctrl.read_offset == ((slot + 1U) & KCCB_WRAP_MASK));
	assert(g_ctx.osdata.kccb_cmds_executed == prev_exec + 1U);

	printf("[PASS] T06: LOGTYPE_UPDATE, KICK, COMBINED_GEOM_FRAG_KICK, Unknown Cmd\n");
}

/* =========================================================================
 * T07: fw_irq_dispatch() Event Dispatch and Clear
 * ========================================================================= */
static void test_t07_irq_dispatch(void)
{
	int clr, fence, sched;

	/* Case A: Empty status */
	reset_ctx();
	g_ctx.reg_event_status = 0U;
	fw_irq_dispatch();
	assert(g_ctx.mmu_fault_calls == 0U);
	assert(g_ctx.irq_dm_calls == 0U);
	assert(find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, false, 0ULL) == -1);

	/* Case B: Multi-DM + MMU page fault (0x022C) */
	reset_ctx();
	g_ctx.reg_event_status = 0x0000022CU;
	g_ctx.irq_dm_hook_ret = 1;
	fw_irq_dispatch();

	assert(g_ctx.mmu_fault_calls == 1U);
	assert(g_ctx.last_mmu_fault_status == 0x0000022CU);

	assert(g_ctx.irq_dm_calls == 3U);
	assert(g_ctx.irq_dm_ids[0] == PVR_FWIF_DM_GEOM && g_ctx.irq_dm_statuses[0] == 0x0020U);
	assert(g_ctx.irq_dm_ids[1] == PVR_FWIF_DM_FRAG && g_ctx.irq_dm_statuses[1] == 0x0008U);
	assert(g_ctx.irq_dm_ids[2] == PVR_FWIF_DM_CDM && g_ctx.irq_dm_statuses[2] == 0x0004U);

	clr = find_ev(0U, EV_CR_WRITE, 0x200000U, CR_EVENT_CLEAR, true, 0x0000022CULL);
	assert(clr >= 0);
	fence = find_ev((uint32_t)(clr + 1), EV_CR_READ, 0U, CR_EVENT_STATUS, false, 0ULL);
	assert(fence > clr);
	sched = find_ev((uint32_t)(fence + 1), EV_CR_WRITE, 0U, CR_MTS_SCHEDULE, true, PVR_FWIF_DM_GP);
	assert(sched > fence);

	printf("[PASS] T07: fw_irq_dispatch() Event Dispatch and Clear\n");
}

int main(void)
{
	test_t01_kccb_wrap_around();
	test_t02_health_check_ordering();
	test_t03_pow_state_machine();
	test_t04_mmucache_cmd();
	test_t05_cleanup_cmd();
	test_t06_misc_and_kick_cmds();
	test_t07_irq_dispatch();
	printf("All 7 Milestone M2 tests passed.\n");
	return 0;
}
