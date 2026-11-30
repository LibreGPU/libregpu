/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Hardware MMIO, CP0, and shared-memory abstraction for open-rgx-fw.
 * Compiles natively for freestanding microMIPS and for host C unit tests
 * when FW_HOST_TEST is defined.
 */

#ifndef OPEN_RGX_FW_MMIO_H
#define OPEN_RGX_FW_MMIO_H

#include <stdint.h>
#include "fw_abi.h"

#ifdef FW_HOST_TEST

#define FW_BOOT_SECTION
#define FW_EXC_SECTION

uint32_t fw_cr_read32(uint32_t reg_off);
void     fw_cr_write32(uint32_t reg_off, uint32_t val);
uint64_t fw_cr_read64(uint32_t reg_off);
void     fw_cr_write64(uint32_t reg_off, uint64_t val);

uint32_t fw_cr_bcast_read32(uint32_t reg_off);
void     fw_cr_bcast_write32(uint32_t reg_off, uint32_t val);
uint64_t fw_cr_bcast_read64(uint32_t reg_off);
void     fw_cr_bcast_write64(uint32_t reg_off, uint64_t val);

uint32_t fw_cr_core_read32(uint32_t core, uint32_t reg_off);
void     fw_cr_core_write32(uint32_t core, uint32_t reg_off, uint32_t val);

uint32_t fw_scratch_read32(uint32_t off);
void     fw_scratch_write32(uint32_t off, uint32_t val);

uint32_t fw_pt_read32(uint32_t pte_idx);

const struct fw_mips_boot_data *fw_boot_data_ptr(void);
volatile struct fw_osinit      *fw_osinit_ptr(void);
volatile struct fw_sysinit     *fw_sysinit_ptr(void);
volatile void                  *fw_resolve_fw_addr(uint32_t fw_addr);

uint32_t fw_cp0_read_status(void);
void     fw_cp0_write_status(uint32_t val);
uint32_t fw_cp0_read_wired(void);
void     fw_cp0_write_wired(uint32_t val);
uint32_t fw_cp0_read_random(void);
void     fw_cp0_write_index(uint32_t val);
void     fw_cp0_write_pagemask(uint32_t val);
uint32_t fw_cp0_read_entryhi(void);
void     fw_cp0_write_entryhi(uint32_t val);
void     fw_cp0_write_entrylo0(uint32_t val);
void     fw_cp0_write_entrylo1(uint32_t val);

void     fw_tlbwi(void);
void     fw_ehb(void);
void     fw_sync(void);
void     fw_ei(void);
void     fw_wait(void);
void     fw_dcache_flush_range(uint32_t addr, uint32_t size);
void     fw_dcache_flush_all(void);

static inline uint32_t fw_irq_save(void)
{
	return 0U;
}

static inline void fw_irq_restore(uint32_t saved_status)
{
	(void)saved_status;
}

#else /* Freestanding MIPS32r2 / microMIPS target */

#define FW_BOOT_SECTION __attribute__((section(".boot.text")))
#define FW_EXC_SECTION  __attribute__((section(".exc.text.tlb_flush")))

static inline uint32_t fw_cr_read32(uint32_t reg_off)
{
	return *(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + reg_off);
}

static inline void fw_cr_write32(uint32_t reg_off, uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + reg_off) = val;
}

static inline uint64_t fw_cr_read64(uint32_t reg_off)
{
	uint32_t lo = *(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + reg_off);
	uint32_t hi = *(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + reg_off + 4U);
	return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static inline void fw_cr_write64(uint32_t reg_off, uint64_t val)
{
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + reg_off) = (uint32_t)(val & 0xFFFFFFFFU);
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + reg_off + 4U) = (uint32_t)(val >> 32);
}

static inline uint32_t fw_cr_bcast_read32(uint32_t reg_off)
{
	return *(volatile uint32_t *)(uintptr_t)(FW_CR_BCAST_BASE + reg_off);
}

static inline void fw_cr_bcast_write32(uint32_t reg_off, uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BCAST_BASE + reg_off) = val;
}

static inline uint64_t fw_cr_bcast_read64(uint32_t reg_off)
{
	uint32_t lo = *(volatile uint32_t *)(uintptr_t)(FW_CR_BCAST_BASE + reg_off);
	uint32_t hi = *(volatile uint32_t *)(uintptr_t)(FW_CR_BCAST_BASE + reg_off + 4U);
	return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static inline void fw_cr_bcast_write64(uint32_t reg_off, uint64_t val)
{
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BCAST_BASE + reg_off) = (uint32_t)(val & 0xFFFFFFFFU);
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BCAST_BASE + reg_off + 4U) = (uint32_t)(val >> 32);
}

static inline uint32_t fw_cr_core_read32(uint32_t core, uint32_t reg_off)
{
	return *(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + core * FW_CR_CORE_STRIDE + reg_off);
}

static inline void fw_cr_core_write32(uint32_t core, uint32_t reg_off, uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)(FW_CR_BASE + core * FW_CR_CORE_STRIDE + reg_off) = val;
}

static inline uint32_t fw_scratch_read32(uint32_t off)
{
	return *(volatile uint32_t *)(uintptr_t)(FW_BOOT_DATA_BASE + off);
}

static inline void fw_scratch_write32(uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)(FW_BOOT_DATA_BASE + off) = val;
}

static inline uint32_t fw_pt_read32(uint32_t pte_idx)
{
	return *(volatile uint32_t *)(uintptr_t)(FW_PT_BASE + (pte_idx << 2));
}

static inline const struct fw_mips_boot_data *fw_boot_data_ptr(void)
{
	return (const struct fw_mips_boot_data *)(uintptr_t)FW_BOOT_DATA_BASE;
}

static inline volatile struct fw_osinit *fw_osinit_ptr(void)
{
	return (volatile struct fw_osinit *)(uintptr_t)FW_OSINIT_BASE;
}

static inline volatile struct fw_sysinit *fw_sysinit_ptr(void)
{
	return (volatile struct fw_sysinit *)(uintptr_t)FW_SYSINIT_BASE;
}

static inline volatile void *fw_resolve_fw_addr(uint32_t fw_addr)
{
	return (volatile void *)(uintptr_t)fw_addr;
}

static inline uint32_t fw_cp0_read_status(void)
{
	uint32_t val;
	__asm__ volatile("mfc0 %0, $12, 0" : "=r"(val));
	return val;
}

static inline void fw_cp0_write_status(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $12, 0" : : "r"(val) : "memory");
}

static inline uint32_t fw_cp0_read_wired(void)
{
	uint32_t val;
	__asm__ volatile("mfc0 %0, $6, 0" : "=r"(val));
	return val;
}

static inline void fw_cp0_write_wired(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $6, 0" : : "r"(val));
}

static inline uint32_t fw_cp0_read_random(void)
{
	uint32_t val;
	__asm__ volatile("mfc0 %0, $1, 0" : "=r"(val));
	return val;
}

static inline void fw_cp0_write_index(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $0, 0" : : "r"(val));
}

static inline void fw_cp0_write_pagemask(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $5, 0" : : "r"(val));
}

static inline uint32_t fw_cp0_read_entryhi(void)
{
	uint32_t val;
	__asm__ volatile("mfc0 %0, $10, 0" : "=r"(val));
	return val;
}

static inline void fw_cp0_write_entryhi(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $10, 0" : : "r"(val));
}

static inline void fw_cp0_write_entrylo0(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $2, 0" : : "r"(val));
}

static inline void fw_cp0_write_entrylo1(uint32_t val)
{
	__asm__ volatile("mtc0 %0, $3, 0" : : "r"(val));
}

static inline void fw_tlbwi(void)
{
	__asm__ volatile("tlbwi" : : : "memory");
}

static inline void fw_ehb(void)
{
	__asm__ volatile("ehb" : : : "memory");
}

static inline void fw_sync(void)
{
	__asm__ volatile("sync" : : : "memory");
}

static inline void fw_ei(void)
{
	__asm__ volatile("ei; ehb" : : : "memory");
}

static inline uint32_t fw_irq_save(void)
{
	uint32_t status;

	__asm__ volatile("di %0; ehb" : "=r"(status) : : "memory");
	return status;
}

static inline void fw_irq_restore(uint32_t saved_status)
{
	__asm__ volatile("mtc0 %0, $12, 0; ehb" : : "r"(saved_status) : "memory");
}

static inline void fw_wait(void)
{
	__asm__ volatile("wait" : : : "memory");
}

static inline void fw_dcache_flush_range(uint32_t addr, uint32_t size)
{
	uint32_t cur = addr & ~0xFU;
	uint32_t end = addr + size;

	while (cur < end) {
		__asm__ volatile("cache 0x19, 0(%0)" : : "r"(cur) : "memory");
		cur += 16U;
	}
	fw_sync();
}

static inline void fw_dcache_flush_all(void)
{
	uint32_t cur = 0x80000000U;
	uint32_t end = 0x80000800U;

	while (cur < end) {
		__asm__ volatile("cache 0x01, 0(%0)" : : "r"(cur) : "memory");
		cur += 16U;
	}
	fw_sync();
	fw_ehb();
}

#endif /* FW_HOST_TEST */

#endif /* OPEN_RGX_FW_MMIO_H */
