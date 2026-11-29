/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BVNC 36.56.104.183) Hardware Register Definitions
 */

#ifndef LIBREGPU_PVR_REGS_H
#define LIBREGPU_PVR_REGS_H

#include <stdint.h>

#define PVR_CR_BASE          0xCFA00000UL
#define PVR_SHM_VA_BASE      0xCF000000UL

/* Core power, clock, event, and IRQ registers. */
#define PVR_CR_DUST_ENABLE          0x0050U
#define PVR_CR_MTS_INTCTX           0x0080U
#define PVR_CR_MTS_BGCTX            0x0088U
#define PVR_CR_MTS_INTCTX_THREAD0   0x0090U
#define PVR_CR_MTS_BGCTX_THREAD0    0x0098U
#define PVR_CR_EVENT_STATUS         0x0130U
#define PVR_CR_EVENT_CLEAR          0x0138U
#define PVR_CR_MIPS_WRAPPER_IRQ     0x0148U

/* BIF / MMU / SLC cache control registers. */
#define PVR_CR_BIF_CAT_BASE0        0x1200U
#define PVR_CR_BIF_CTRL_INVAL       0x1240U
#define PVR_CR_BIF_CTRL_INVAL_DONE  0x1248U
#define PVR_CR_BIFPM_CTRL_INVAL     0x1348U
#define PVR_CR_SLC_CTRL_FLUSH_INVAL 0x3818U
#define PVR_CR_SLC_STATUS1          0x3820U

/* Engine kickoff & control registers. */
#define PVR_CR_VDM_START            0x0400U
#define PVR_CR_CDM_START            0x0478U
#define PVR_CR_ISP_START_RENDER     0x0F00U
#define PVR_CR_PM_3D_CTRL3          0x0388U

/* Event status/clear bits. */
#define PVR_EVT_PIXELBE_END         (1U << 3)
#define PVR_EVT_TA_FINISHED         (1U << 4)
#define PVR_EVT_CDM_FINISHED        (1U << 5)
#define PVR_EVT_PM_3D_MEM_FREE      (1U << 8)

/* SLC flush+inval bits (USC/PDS/TPU/MCU/SLC). */
#define PVR_SLC_FLUSH_ALL           0x0000000FU

#ifdef LGPU_HOST_TEST
void     pvr_mock_write32(uint32_t off, uint32_t val);
void     pvr_mock_write64(uint32_t off, uint64_t val);
uint32_t pvr_mock_read32(uint32_t off);
void     pvr_mock_barrier(void);

static inline void pvr_cr_write32(uint32_t off, uint32_t val) { pvr_mock_write32(off, val); }
static inline void pvr_cr_write64(uint32_t off, uint64_t val) { pvr_mock_write64(off, val); }
static inline uint32_t pvr_cr_read32(uint32_t off) { return pvr_mock_read32(off); }
static inline void pvr_mem_barrier(void) { pvr_mock_barrier(); }
#else
static inline void pvr_cr_write32(uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(PVR_CR_BASE + off) = val;
}

static inline void pvr_cr_write64(uint32_t off, uint64_t val)
{
	*(volatile uint32_t *)(PVR_CR_BASE + off) = (uint32_t)(val & 0xFFFFFFFFULL);
	*(volatile uint32_t *)(PVR_CR_BASE + off + 4U) = (uint32_t)(val >> 32);
}

static inline uint32_t pvr_cr_read32(uint32_t off)
{
	return *(volatile uint32_t *)(PVR_CR_BASE + off);
}

static inline void pvr_mem_barrier(void)
{
	__asm__ __volatile__("sync" ::: "memory");
}
#endif

#endif /* LIBREGPU_PVR_REGS_H */
