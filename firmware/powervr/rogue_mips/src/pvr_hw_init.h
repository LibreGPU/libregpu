/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BXM-4-64 MC1, BVNC 36.56.104.183) Hardware Pipeline Init
 */

#ifndef LIBREGPU_PVR_HW_INIT_H
#define LIBREGPU_PVR_HW_INIT_H

#include <stdint.h>

/* Global GPU CR offsets used during hardware pipeline initialization. */
#define PVR_CR_SLC_STATUS0             0x3820U
#define PVR_CR_BIF_FAULT_READ          0x13E0U
#define PVR_CR_PDS_EXEC_BASE           0x0610U
#define PVR_CR_USC_CODE_BASE_VERTEX    0x4008U
#define PVR_CR_USC_CODE_BASE_PIXEL     0x4010U
#define PVR_CR_USC_CODE_BASE_COMPUTE   0x4028U

#define PVR_SLC_FLUSH_INVAL_DM_MMU     0x00000010U
#define PVR_SLC_STATUS0_PENDING        0x00000004U
#define PVR_BIF_INVAL_INIT_MASK        0x0000000CU

/*
 * Program global PowerVR BXM-4-64 MC1 pipeline defaults:
 * dust cluster enable, SLC/BIF/BIFPM invalidations, USC, TPU, PBE, ISP,
 * PDS, PPP, VDM, BIF, and PM thresholds.
 */
void pvr_gpu_hw_init(void);

/* Configure global fault read page and PDS/USC execution base addresses. */
void pvr_gpu_set_exec_bases(uint64_t fault_pa, uint64_t pds_exec_base,
			    uint64_t usc_exec_base);

#endif /* LIBREGPU_PVR_HW_INIT_H */
