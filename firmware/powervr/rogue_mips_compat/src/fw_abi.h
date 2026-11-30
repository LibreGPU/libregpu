/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Clean-room ABI, register, and memory map definitions for open-rgx-fw
 * (PowerVR Rogue BXM-4-64 MC1, BVNC 36.56.104.183, mainline v3 ABI).
 */

#ifndef OPEN_RGX_FW_ABI_H
#define OPEN_RGX_FW_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* MIPS virtual memory map constants (specs/00_architecture_and_v3_format.md). */
#define FW_BOOT_CODE_BASE       0xBFC00000U
#define FW_BOOT_DATA_BASE       0xBFC01000U
#define FW_EXC_CODE_BASE        0x9FC02000U
#define FW_CODE_BASE            0xC0000000U
#define FW_PRIVATE_DATA_BASE    0xC0038000U
#define FW_OSINIT_BASE          0xC0FE0000U
#define FW_SYSINIT_BASE         0xC0FF0000U
#define FW_PT_BASE              0xCF000000U
#define FW_STACK_BASE           0xCF600000U
#define FW_STACK_TOP            0xCF600FF8U
#define FW_CR_BASE              0xCF800000U
#define FW_CR_CORE_STRIDE       0x00080000U
#define FW_CR_BCAST_BASE        0xCFA00000U
#define FW_NMI_WINDOW_BASE      0xCFC00000U

/* Boot data page offsets (0xBFC01000). */
#define FW_BOOT_NMI_SYNC_OFF    0x100U
#define FW_BOOT_NMI_STATE_OFF   0x104U
#define FW_BOOT_STAGE_OFF       0x400U
#define FW_BOOT_BARRIER_OFF     0x800U
#define FW_BOOT_TIMER_FLAG_OFF  0x804U
#define FW_BOOT_FAULT_PFN_OFF   0x810U
#define FW_BOOT_FAULT_REC_OFF   0x814U

/* MIPS TLB and remap constants. */
#define FW_TLB_ENTRIES          16U
#define FW_REMAP_ENTRIES        32U
#define FW_PAGEMASK_4K          0x00001800U
#define FW_PAGEMASK_4M          0x007FF800U

#define FW_ENTRYLO_DVG_UNCACHED 0x00000017U
#define FW_ENTRYLO_XI_UNCACHED  0x40000017U
#define FW_ENTRYLO_DVG_WB       0x0000001FU
#define FW_ENTRYLO_ATTR_MASK    0xC000003FU
#define FW_PTE_PFN_MASK         0x3FFFFFC0U
#define FW_PTE_VALID_BIT        0x00000002U

#define FW_REMAP_SIZE_4K        0U
#define FW_REMAP_SIZE_4M        5U

/* GPU CR register offsets (specs/01_boot_and_init.md & pvr_rogue_cr_defs.h). */
#define CR_CLK_CTRL                     0x0000U
#define CR_CORE_ID__PBVNC               0x0020U
#define CR_SOFT_RESET                   0x0100U
#define CR_SOFT_RESET2                  0x0108U
#define CR_EVENT_ENABLE                 0x0128U
#define CR_EVENT_STATUS                 0x0130U
#define CR_EVENT_CLEAR                  0x0138U
#define CR_TIMER                        0x0160U

/* CDM compute control registers (specs/05_cdm_compute.md Section 3). */
#define CR_CDM_START                    0x0478U
#define CR_CDM_CTRL_STREAM_BASE         0x0480U
#define CR_CDM_RESUME                   0x0490U
#define CR_CDM_CONTEXT_STATE_BASE       0x0498U
#define CR_CDM_CONTEXT_PDS0             0x04A8U
#define CR_CDM_CONTEXT_PDS1             0x04B0U
#define CR_CDM_TERMINATE_PDS            0x04B8U
#define CR_CDM_TERMINATE_PDS1           0x04C0U
#define CR_CDM_CONTEXT_LOAD_PDS0        0x04D8U
#define CR_CDM_CONTEXT_LOAD_PDS1        0x04E0U
#define CR_TPU_BORDER_COLOUR_TABLE_CDM  0x17A8U
#define CR_TPU_TAG_CDM_CTRL             0x1858U

/* GEOM, FRAG, TQ_3D, and PM control registers (specs/06_geom_frag_render.md Rev 3). */
#define CR_PM_MLIST_LOAD                0x0190U
#define CR_PM_MLIST_RESET               0x0198U
#define CR_PM_3D_CTRL0                  0x01C0U
#define CR_PM_3D_CTRL1                  0x01C8U
#define CR_PM_LOCAL_FL_LOAD_CTX1        0x0200U
#define CR_PM_LOCAL_FL_LOAD_CTX0        0x0208U
#define CR_PM_LOCAL_FL_BASE_CTX0        0x0210U
#define CR_PM_LOCAL_FL_BASE_CTX1        0x0218U
#define CR_PM_LOCAL_FL_STACK_TOP_CTX0   0x0220U
#define CR_PM_LOCAL_FL_STACK_TOP_CTX1   0x0230U
#define CR_PM_VHEAP_TABLE               0x0248U
#define CR_PM_VHEAP_RESUME              0x0250U
#define CR_PM_VHEAP_RESET               0x0258U
#define CR_PM_TA_NON_LAST_SYNC          0x0260U
#define CR_PM_ALIST_STACK_PTR_CTX0      0x0268U
#define CR_PM_ALIST_STACK_PTR_STORE     0x0270U
#define CR_PM_ALIST_STACK_PTR_CTX1      0x0278U
#define CR_PM_ALIST_STACK_PTR_STORE_CTX1 0x0280U
#define CR_PM_ALIST_LOAD                0x0288U
#define CR_PM_ALIST_RESET               0x0290U
#define CR_PM_3D_CTRL2                  0x0298U
#define CR_PM_FL_ENABLE                 0x02B0U
#define CR_PM_MLIST_STACK_PTR_CTX0      0x02B8U
#define CR_PM_MLIST_STACK_PTR_STORE     0x02C0U
#define CR_PM_MLIST_STACK_PTR_CTX1      0x02C8U
#define CR_PM_MLIST_STACK_PTR_STORE_CTX1 0x02D0U
#define CR_PM_MLIST_BASE_CTX0           0x02D8U
#define CR_PM_MLIST_BASE_CTX1           0x02E0U
#define CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX0  0x0348U
#define CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1  0x0350U
#define CR_PM_3D_CTRL3                  0x0388U
#define CR_PM_LOCAL_FL_ALLOC_CTX0       0x0390U
#define CR_PM_LOCAL_FL_ALLOC_CTX1       0x0398U
#define CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX0 0x03A0U
#define CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1 0x03A8U
#define CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX0   0x2000U
#define CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX1   0x2008U
#define CR_PM_GLOBAL_FL_BASE_CTX1       0x2078U
#define CR_PM_GLOBAL_FL_STACK_TOP_CTX1  0x2080U
#define CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX1  0x2088U
#define CR_PM_GLOBAL_FL_ALLOC_CTX1      0x2090U
#define CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX1 0x2098U
#define CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX1   0x20A0U
#define CR_PM_GLOBAL_FL_LOAD_CTX1       0x20A8U
#define CR_PM_GLOBAL_FL_LOAD_CTX0       0x20B0U
#define CR_PM_GLOBAL_FL_BASE_CTX0       0x20B8U
#define CR_PM_GLOBAL_FL_STACK_TOP_CTX0  0x20C0U
#define CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX0  0x20C8U
#define CR_PM_GLOBAL_FL_ALLOC_CTX0      0x20D0U
#define CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX0 0x20D8U
#define CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX0   0x20E0U
#define CR_PM_CTX_CTRL                  0x03D0U
#define CR_PM_3D_RTA_IDX                0x03D8U
#define CR_PM_3D_START                  0x03E0U
#define CR_VDM_START                    0x0400U
#define CR_VDM_CTRL_STREAM_BASE         0x0408U
#define CR_VDM_CALL_STACK_POINTER       0x0418U
#define CR_VDM_CONTEXT_STORE_TASK0      0x0438U
#define CR_VDM_CONTEXT_STORE_TASK1      0x0440U
#define CR_VDM_CONTEXT_STORE_TASK2      0x0448U
#define CR_VDM_CONTEXT_RESUME_TASK0     0x0450U
#define CR_VDM_CONTEXT_RESUME_TASK1     0x0458U
#define CR_VDM_CONTEXT_RESUME_TASK2     0x0460U
#define CR_PDS_EXEC_BASE                0x0610U
#define CR_EVENT_PIXEL_PDS_CODE         0x0618U
#define CR_EVENT_PIXEL_PDS_DATA         0x0620U
#define CR_EVENT_PIXEL_PDS_INFO         0x0628U
#define CR_PDS_CACHE_INVAL              0x0688U
#define CR_PDS_BGND0_BASE               0x06A0U
#define CR_PDS_BGND1_BASE               0x06A8U
#define CR_PDS_BGND3_SIZEINFO           0x06B8U
#define CR_PDS_PIXELMERGE_CTRL          0x06D0U
#define CR_TE_AA                        0x0C00U
#define CR_TE_MTILE1                    0x0C08U
#define CR_TE_MTILE2                    0x0C10U
#define CR_TE_SCREEN                    0x0C18U
#define CR_TE_MTILE_STRIDE              0x0C20U
#define CR_TE_PSG                       0x0C28U
#define CR_TE_PSGREGION_ADDR            0x0C38U
#define CR_TE_TPC_ADDR                  0x0C40U
#define CR_TE_TPC_STRIDE                0x0C48U
#define CR_TE_TPC_FLUSH                 0x0C50U
#define CR_TE_TPC_CLEAR                 0x0C68U
#define CR_PPP_MULTISAMPLECTL           0x0C80U
#define CR_PPP_CTRL                     0x0C88U
#define CR_PPP_SCREEN                   0x0C98U
#define CR_TA_RTC_ADDR_BASE             0x0CB0U
#define CR_TA_RTC_ENABLE                0x0CB8U
#define CR_TA_RTA_MODE                  0x0CE0U
#define CR_TA_RTA_ACTIVE                0x0D20U
#define CR_ISP_START_RENDER             0x0F00U
#define CR_ISP_RENDER                   0x0F08U
#define CR_ISP_RGN                      0x0F10U
#define CR_ISP_MTILE_SIZE               0x0F18U
#define CR_ISP_RGN_BASE                 0x0F20U
#define CR_ISP_RGN_STRIDE               0x0F28U
#define CR_ISP_AA                       0x0F30U
#define CR_ISP_CTL                      0x0F38U
#define CR_ISP_ZLSCTL                   0x0F48U
#define CR_ISP_ZLOAD_BASE               0x0F50U
#define CR_ISP_ZSTORE_BASE              0x0F58U
#define CR_ISP_STENCIL_LOAD_BASE        0x0F60U
#define CR_ISP_STENCIL_STORE_BASE       0x0F68U
#define CR_ISP_BGOBJDEPTH               0x0F80U
#define CR_ISP_BGOBJVALS                0x0F88U
#define CR_ISP_MULTISAMPLECTL           0x0FA8U
#define CR_ISP_SCISSOR_BASE             0x0FB0U
#define CR_ISP_DBIAS_BASE               0x0FB8U
#define CR_ISP_RENDER_ORIGIN            0x0FC8U
#define CR_ISP_TILES_IN_FLIGHT          0x0FD8U
#define CR_BIFPM_CAT_BASE_VCE0          0x1248U
#define CR_BIFPM_CAT_BASE_TE0           0x1250U
#define CR_BIFPM_CAT_BASE_ALIST0        0x1260U
#define CR_BIFPM_CAT_BASE_VCE1          0x1268U
#define CR_BIFPM_CAT_BASE_TE1           0x1270U
#define CR_BIFPM_CAT_BASE_ALIST1        0x1280U
#define CR_TPU_CACHE_INVAL              0x1488U
#define CR_PBE_WORD0_BASE               0x1510U
#define CR_PBE_WORD1_BASE               0x1550U
#define CR_MCU_CTRL                     0x1720U
#define CR_MCU_STATUS                   0x1728U
#define CR_MCU_FENCE                    0x1740U
#define CR_TPU_BORDER_COLOUR_TABLE_PDM  0x1790U
#define CR_TPU_BORDER_COLOUR_TABLE_VDM  0x17A0U
#define CR_PBE_SCREEN                   0x3E40U
#define CR_USC_CACHE_INVAL              0x4000U
#define CR_USC_CODE_BASE_VERTEX         0x4008U
#define CR_USC_CODE_BASE_PIXEL          0x4010U
#define CR_USC_CODE_BASE_COMPUTE        0x4028U
#define CR_USC_PIXEL_OUTPUT_CTRL        0x4070U
#define CR_USC_CLEAR_REGISTER_BASE      0x4078U
#define CR_USC_VIEW_IDX_GEOM            0x4098U
#define CR_USC_VIEW_IDX_FRAG            0x40A0U
#define CR_USC_GEOM_CTRL                0x40A8U

#define CR_EVENT_PIXEL_PDS_CODE_3D_CONST 0x00000080U
#define CR_PM_CTX_CTRL_GEOM_VAL         0x0000000100000100ULL
#define CR_PM_CTX_CTRL_FRAG_VAL         0x0000010100010100ULL
#define CR_PM_FL_ENABLE_BOTH            0x00000003U
#define CR_TE_TPC_FLUSH_BIT             0x40000000U

#define CR_MIPS_ADDR_REMAP_UNMAPPED_ST  0x0868U
#define CR_MIPS_ADDR_REMAP_UNMAPPED_CLR 0x0870U
#define CR_MIPS_ADDR_REMAP_RANGE_CONFIG 0x0878U
#define CR_MIPS_ADDR_REMAP_RANGE_FENCE  0x087CU
#define CR_MIPS_ADDR_REMAP_RANGE_READ   0x0880U
#define CR_MIPS_ADDR_REMAP_RANGE_DATA   0x0888U
#define CR_XPU_BROADCAST                0x0890U
#define CR_MIPS_WRAPPER_IRQ_ENABLE      0x08A0U
#define CR_MIPS_WRAPPER_IRQ_STATUS      0x08A8U
#define CR_MIPS_WRAPPER_IRQ_CLEAR       0x08B0U

#define CR_MTS_SCHEDULE                 0x0B00U
#define CR_MTS_CTX_ACK                  0x0B08U
#define CR_MTS_BGCTX_THREAD0_DM_ASSOC   0x0B30U
#define CR_MTS_INTCTX_THREAD0_DM_ASSOC  0x0B40U
#define CR_MTS_DM0_INTERRUPT_ENABLE     0x0B58U
#define CR_MTS_DM2_INTERRUPT_ENABLE     0x0B68U
#define CR_MTS_DM3_INTERRUPT_ENABLE     0x0B70U
#define CR_MTS_DM4_INTERRUPT_ENABLE     0x0B78U

#define CR_BIF_CAT_BASE0                0x1200U
#define CR_BIF_CAT_BASE(slot)           (CR_BIF_CAT_BASE0 + ((slot) * 8U))
#define CR_BIF_CAT_BASE_INDEX           0x1240U
#define CR_BIF_CTRL_INVAL               0x12A0U
#define CR_BIF_FAULT_BANK0_MMU_STATUS   0x12B0U
#define CR_BIF_FAULT_BANK0_REQ_STATUS   0x12B8U
#define CR_BIF_FAULT_BANK1_MMU_STATUS   0x12C0U
#define CR_BIF_FAULT_BANK1_REQ_STATUS   0x12C8U
#define CR_BIFPM_CTRL_INVAL             0x1348U
#define CR_BIF_FAULT_READ               0x13E0U
#define CR_SLC_CTRL_FLUSH_INVAL         0x3818U
#define CR_SLC_STATUS0                  0x3820U
#define CR_SLC_CTRL_BYPASS              0x3828U
#define CR_SLC_CTRL_BYPASS_HI           0x382CU
#define CR_SLC_IDLE                     0x3898U
#define CR_SLC_STATUS_SIZE_KB           0x3970U
#define CR_SYS_BUS_SECURE               0xA100U
#define CR_CLK_CTRL2                    0xD200U
#define CR_MULTICORE_SYSTEM             0xF308U
#define CR_MULTICORE_CORE_ID0           0xF318U
#define CR_MULTICORE_CORE_ID1           0xF338U

/* Bitmasks for hardware init. */
#define CR_SOFT_RESET_ASSERT_VAL        0xFFEFFFF8F3FFFC1DULL
#define CR_SOFT_RESET_STAGE1_VAL        0xFFEFFE0013FFFC1DULL
#define CR_SOFT_RESET_STAGE2_VAL        0x0000000000000000ULL

#define CR_SLC_BYPASS_REQ_TPU_EN        (1ULL << 24)
#define CR_SLC_BYPASS_REQ_TCU_EN        (1ULL << 45)
#define CR_SLC_BYPASS_REQ_TPU_LO        0x01000000U
#define CR_SLC_BYPASS_REQ_TCU_HI        0x00002000U

#define CR_CLK_CTRL_FORCE_ON            0x5555550015155555ULL
#define CR_CLK_CTRL2_FORCE_ON           0x00000511U

#define CR_EVENT_CLEAR_INIT_1           0x00003000U
#define CR_EVENT_CLEAR_INIT_2           0x000041FCU
#define CR_EVENT_STATUS_CDM_MASK        0x00000004U
#define CR_EVENT_STATUS_PIXELBE_END     0x00000008U
#define CR_EVENT_CLEAR_FRAG_RENDER_DONE 0x00000018U
#define CR_EVENT_STATUS_TA_FINISHED     0x00000020U
#define CR_EVENT_STATUS_GEOM_MASK       0x000000E0U
#define CR_EVENT_STATUS_PM_3D_MEM_FREE  0x00000100U
#define CR_EVENT_STATUS_MMU_PAGE_FAULT  0x00000200U
#define CR_EVENT_STATUS_FRAG_MASK       0x00004118U
#define CR_EVENT_STATUS_OTHER_MASK      0x00089000U

#define CR_MTS_DM0_IRQ_EN_VAL           0x00089200U
#define CR_MTS_DM2_IRQ_EN_VAL           0x000000A0U
#define CR_MTS_DM3_IRQ_EN_VAL           0x00000008U
#define CR_MTS_DM4_IRQ_EN_VAL           0x00000004U
#define CR_MTS_INTCTX_DM_ASSOC_VAL      0x0000FFFFU
#define CR_MTS_BGCTX_DM_ASSOC_VAL       0x00000001U

/* Data Master IDs (mainline pvr_rogue_fwif_common.h). */
#define PVR_FWIF_DM_GP                  0U
#define PVR_FWIF_DM_TDM                 1U
#define PVR_FWIF_DM_GEOM                2U
#define PVR_FWIF_DM_FRAG                3U
#define PVR_FWIF_DM_CDM                 4U

/* Mainline FWIF state constants. */
#define ROGUE_FWIF_HWR_HARDWARE_OK      (1U << 0)
#define ROGUE_FWIF_HWR_RESET_IN_PROGRESS (1U << 1)
#define ROGUE_FWIF_HWR_GENERAL_LOCKUP   (1U << 3)
#define ROGUE_FWIF_HWR_DM_RUNNING_OK    (1U << 4)
#define ROGUE_FWIF_HWR_DM_STALLING      (1U << 5)
#define ROGUE_FWIF_HWR_FW_FAULT         (1U << 6)
#define ROGUE_FWIF_HWR_RESTART_REQUESTED (1U << 7)
#define ROGUE_FWIF_POW_OFF              0U
#define ROGUE_FWIF_POW_ON               1U
#define ROGUE_FWIF_POW_FORCED_IDLE      2U
#define ROGUE_FWIF_POW_IDLE             3U
#define FW_CONFIG_FLAG_FORCE_CLOCKS_ON  0x00000100U

/* HWR trigger reasons (specs/04_power_and_hwr.md). */
#define FW_HWR_REASON_LOCKUP            1U
#define FW_HWR_REASON_MMU_FAULT         2U

/* BIF/SLC invalidation constants (specs/03_mmu_and_bif.md & 04_power_and_hwr.md). */
#define ROGUE_FW_BIF_INVALID_PCSET              0xFFFFFFFFU
#define CR_BIF_CAT_BASE_ADDR_MASK               0x000000FFFFFFF000ULL
#define CR_BIF_CTRL_INVAL_ALL                   0x0000000FU
#define CR_SLC_CTRL_FLUSH_INVAL_ALL_EN          0x00000001U
#define CR_SLC_CTRL_FLUSH_INVAL_DM_TA_EN        0x00000002U
#define CR_SLC_CTRL_FLUSH_INVAL_DM_PIXEL_TA_EN  0x00000006U
#define CR_SLC_CTRL_FLUSH_INVAL_DM_CDM_EN       0x00000008U
#define CR_SLC_CTRL_FLUSH_INVAL_DM_MMU_EN       0x00000010U
#define CR_SLC_STATUS0_FLUSH_INVAL_PENDING_EN   0x00000004U
#define CR_SLC_IDLE_MASKFULL                    0x000000FFU

/* KCCB command magic and IDs (specs/02_kccb_and_irq.md). */
#define ROGUE_CMD_MAGIC_DWORD_SHIFTED               0x2ABC0000U
#define ROGUE_FWIF_KCCB_CMD_KICK                    0x2ABC0065U
#define ROGUE_FWIF_KCCB_CMD_MMUCACHE                0x2ABC0066U
#define ROGUE_FWIF_KCCB_CMD_CLEANUP                 0x2ABC006AU
#define ROGUE_FWIF_KCCB_CMD_POW                     0x2ABC006BU
#define ROGUE_FWIF_KCCB_CMD_FREELIST_GROW_UPDATE    0x2ABC006EU
#define ROGUE_FWIF_KCCB_CMD_HEALTH_CHECK            0x2ABC0073U
#define ROGUE_FWIF_KCCB_CMD_COMBINED_GEOM_FRAG_KICK 0x2ABC0075U
#define ROGUE_FWIF_KCCB_CMD_LOGTYPE_UPDATE          0x2ABC00CEU

/* KCCB return slot flags. */
#define ROGUE_FWIF_KCCB_RTN_SLOT_NO_RESPONSE        0x00000000U
#define ROGUE_FWIF_KCCB_RTN_SLOT_CMD_EXECUTED       (1U << 0)
#define ROGUE_FWIF_KCCB_RTN_SLOT_CLEANUP_BUSY       (1U << 1)
#define ROGUE_FWIF_KCCB_RTN_SLOT_POLL_FAILURE       (1U << 2)

/* Power request types and sub-types. */
#define ROGUE_FWIF_POW_OFF_REQ                      1U
#define ROGUE_FWIF_POW_FORCED_IDLE_REQ              2U
#define ROGUE_FWIF_POW_NUM_UNITS_CHANGE             3U
#define ROGUE_FWIF_POW_APM_LATENCY_CHANGE           4U

#define ROGUE_FWIF_POWER_FORCE_IDLE                 1U
#define ROGUE_FWIF_POWER_CANCEL_FORCED_IDLE         2U
#define ROGUE_FWIF_POWER_HOST_TIMEOUT               3U

/* CCCB command types and return codes (specs/05_cdm_compute.md & 06_geom_frag_render.md). */
#define ROGUE_FWIF_CCB_CMD_TYPE_GEOM    0x2ABC80C9U
#define ROGUE_FWIF_CCB_CMD_TYPE_TQ_3D   0x2ABC80CAU
#define ROGUE_FWIF_CCB_CMD_TYPE_FRAG    0x2ABC80CBU
#define ROGUE_FWIF_CCB_CMD_TYPE_FRAG_PR 0x2ABC80CCU
#define ROGUE_FWIF_CCB_CMD_TYPE_CDM     0x2ABC80CDU
#define ROGUE_FWIF_CCB_CMD_TYPE_FENCE   0x2ABC00D4U
#define ROGUE_FWIF_CCB_CMD_TYPE_UPDATE  0x2ABC00D5U
#define ROGUE_FWIF_CCB_CMD_TYPE_FENCE_PR 0x2ABC00D7U
#define ROGUE_FWIF_CCB_CMD_TYPE_PADDING 0x2ABC00DDU

#define ROGUE_GEOM_FLAGS_FIRSTKICK          (1U << 0)
#define ROGUE_GEOM_FLAGS_LASTKICK           (1U << 1)
#define ROGUE_FRAG_FLAGS_DISABLE_PIXELMERGE (1U << 15)

/* enum rogue_fwif_rtdata_state (specs/06_geom_frag_render.md & 07_multi_context_scheduling.md). */
#define ROGUE_FWIF_RTDATA_STATE_NONE            0U
#define ROGUE_FWIF_RTDATA_STATE_KICK_GEOM       1U
#define ROGUE_FWIF_RTDATA_STATE_KICK_GEOM_FIRST 2U
#define ROGUE_FWIF_RTDATA_STATE_GEOM_FINISHED   3U
#define ROGUE_FWIF_RTDATA_STATE_KICK_FRAG       4U
#define ROGUE_FWIF_RTDATA_STATE_FRAG_FINISHED   5U
#define ROGUE_FWIF_RTDATA_STATE_HWR             9U

/* Multi-context scheduler constants (specs/07_multi_context_scheduling.md). */
#define FW_SCHED_QUEUE_CAPACITY                 16U

#define FW_CCCB_IDLE                    0
#define FW_CCCB_STALLED                 1
#define FW_CCCB_BUSY                    2
#define FW_CCCB_RUNNING                 3

/* MMU cache and cleanup constants. */
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_PT            0x00000001U
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_PD            0x00000002U
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_PC            0x00000004U
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_TLB           0x00000018U
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_PMTLB         0x00000010U
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_CTX_ALL       0x00000800U
#define ROGUE_FWIF_MMUCACHEDATA_FLAGS_INTERRUPT     0x04000000U
#define ROGUE_FWIF_CLEANUP_FWCOMMONCONTEXT          0U
#define ROGUE_FWIF_CLEANUP_HWRTDATA                 1U
#define ROGUE_FWIF_CLEANUP_FREELIST                 2U
#define ROGUE_FWIF_CLEANUP_ZSBUFFER                 3U

/* Boot data structure at 0xBFC01000 (64 bytes, pvr_rogue_mips.h). */
struct fw_mips_boot_data {
	uint64_t stack_phys_addr;
	uint64_t reg_base;
	uint64_t pt_phys_addr[4];
	uint32_t pt_log2_page_size;
	uint32_t pt_num_pages;
	uint32_t reserved1;
	uint32_t reserved2;
};

/* struct rogue_fwif_osdata (584 bytes, specs/01_boot_and_init.md Section 4.1). */
struct fw_osdata {
	uint8_t  reserved0[568];
	uint32_t kccb_cmds_executed;
	uint32_t power_sync_fw_addr;
	uint8_t  reserved1[8];
};

/* struct rogue_fwif_osinit at 0xC0FE0000 (104 bytes). */
struct fw_osinit {
	uint32_t kernel_ccbctl_fw_addr;
	uint32_t kernel_ccb_fw_addr;
	uint32_t kernel_ccb_rtn_slots_fw_addr;
	uint32_t firmware_ccbctl_fw_addr;
	uint32_t firmware_ccb_fw_addr;
	uint32_t reserved0[2];
	uint32_t hwr_info_buf_ctl_fw_addr;
	uint32_t reserved1;
	uint32_t fw_os_data_fw_addr;
	uint8_t  reserved2[64];
};

/* struct rogue_fwif_sysdata (3624 bytes). */
struct fw_sysdata {
	uint32_t config_flags;
	uint32_t reserved0;
	uint32_t pow_state;
	uint8_t  reserved1[3564];
	uint32_t hwr_state_flags;
	uint8_t  reserved2[44];
};

/* struct rogue_fwif_sysinit at 0xC0FF0000 (544 bytes). */
struct fw_sysinit {
	uint64_t fault_phys_addr;
	uint64_t pds_exec_base;
	uint64_t usc_exec_base;
	uint8_t  reserved0[292];
	uint32_t runtime_cfg_fw_addr;
	uint32_t trace_buf_ctl_fw_addr;
	uint32_t fw_sys_data_fw_addr;
	uint32_t gpu_util_fw_cb_ctl_fw_addr;
	uint32_t reserved1[2];
	uint32_t align_checks;
	uint32_t initial_core_clock_speed;
	uint32_t reserved2;
	uint32_t firmware_started;
	uint32_t marker_val;
	uint32_t firmware_started_timestamp;
	uint8_t  reserved3[180];
};

_Static_assert(sizeof(struct fw_mips_boot_data) == 64, "boot_data size");
_Static_assert(sizeof(struct fw_osdata) == 584, "osdata size");
_Static_assert(offsetof(struct fw_osdata, kccb_cmds_executed) == 568, "osdata kccb");
_Static_assert(offsetof(struct fw_osdata, power_sync_fw_addr) == 572, "osdata power_sync");
_Static_assert(sizeof(struct fw_osinit) == 104, "osinit size");
_Static_assert(offsetof(struct fw_osinit, fw_os_data_fw_addr) == 0x24, "osinit osdata ptr");
_Static_assert(sizeof(struct fw_sysdata) == 3624, "sysdata size");
_Static_assert(offsetof(struct fw_sysdata, pow_state) == 8, "sysdata pow_state");
_Static_assert(offsetof(struct fw_sysdata, hwr_state_flags) == 3576, "sysdata hwr_state");
_Static_assert(sizeof(struct fw_sysinit) == 544, "sysinit size");
_Static_assert(offsetof(struct fw_sysinit, runtime_cfg_fw_addr) == 0x13C, "sysinit runtime_cfg");
_Static_assert(offsetof(struct fw_sysinit, fw_sys_data_fw_addr) == 0x144, "sysinit sysdata ptr");
_Static_assert(offsetof(struct fw_sysinit, align_checks) == 0x154, "sysinit align_checks");
_Static_assert(offsetof(struct fw_sysinit, firmware_started) == 0x160, "sysinit fw_started");
_Static_assert(offsetof(struct fw_sysinit, marker_val) == 0x164, "sysinit marker_val");
_Static_assert(offsetof(struct fw_sysinit, firmware_started_timestamp) == 0x168, "sysinit ts");

/* struct rogue_fwif_ccb_ctl (144 bytes, specs/02_kccb_and_irq.md Section 1.1). */
struct fw_ccb_ctl {
	uint32_t write_offset;
	uint32_t padding[31];
	uint32_t read_offset;
	uint32_t wrap_mask;
	uint32_t cmd_size;
	uint32_t padding2;
};

/* struct rogue_fwif_power_request (8 bytes). */
struct fw_power_request {
	uint32_t pow_type;
	union {
		uint32_t num_of_dusts;
		uint32_t forced;
		uint32_t pow_request_type;
	} power_req_data;
};

/* struct rogue_fwif_mmucachedata (12 bytes). */
struct fw_mmucachedata {
	uint32_t cache_flags;
	uint32_t mmu_cache_sync_fw_addr;
	uint32_t mmu_cache_sync_update_value;
};

/* struct rogue_fwif_cleanup_request (8 bytes). */
struct fw_cleanup_request {
	uint32_t cleanup_type;
	uint32_t resource_fw_addr;
};

/* struct rogue_fwif_kccb_cmd_kick_data (32 bytes). */
struct fw_kccb_cmd_kick_data {
	uint32_t context_fw_addr;
	uint32_t client_woff_update;
	uint32_t client_wrap_mask_update;
	uint32_t num_cleanup_ctl;
	uint32_t cleanup_ctl_fw_addr[3];
	uint32_t work_est_cmd_header_offset;
};

/* Combined GEOM + FRAG kick payload (64 bytes). */
struct fw_combined_geom_frag_kick_data {
	struct fw_kccb_cmd_kick_data geom_cmd_kick_data;
	struct fw_kccb_cmd_kick_data frag_cmd_kick_data;
};

/* struct rogue_fwif_kccb_cmd (88 bytes). */
struct fw_kccb_cmd {
	uint32_t cmd_type;
	uint32_t kccb_flags;
	union {
		struct fw_power_request                pow_data;
		struct fw_mmucachedata                 mmu_cache_data;
		struct fw_cleanup_request              cleanup_data;
		struct fw_kccb_cmd_kick_data           cmd_kick_data;
		struct fw_combined_geom_frag_kick_data combined_geom_frag_cmd_kick_data;
		uint64_t                               raw_u64[10];
	} __attribute__((aligned(8))) cmd_data;
};

/* Minimal trace buffer control header (log_type at offset 0). */
struct fw_tracebuf_ctl {
	uint32_t log_type;
};

/* struct rogue_fwif_fwmemcontext (32 bytes, specs/03_mmu_and_bif.md Section 1). */
struct fw_memcontext {
	uint64_t pc_dev_paddr;
	uint32_t page_cat_base_reg_set;
	uint32_t breakpoint_addr;
	uint32_t bp_handler_addr;
	uint32_t breakpoint_ctl;
	uint32_t fw_mem_ctx_flags;
	uint32_t padding;
};

/* Decoded MMU page fault record (specs/03_mmu_and_bif.md Section 4). */
struct fw_mmu_fault_record {
	uint32_t bank;
	uint32_t mmu_status;
	uint64_t req_status;
	uint64_t fault_addr;
	uint32_t cat_base;
	uint32_t page_size;
	uint32_t data_type;
	uint32_t fault_ro;
	uint32_t rnw;
	uint32_t tag_sb;
	uint32_t tag_id;
};

/* struct rogue_fwif_ufo (8 bytes, specs/05_cdm_compute.md Section 1.3). */
struct fw_ufo {
	uint32_t addr;
	uint32_t value;
};

/* struct rogue_fwif_fwcommoncontext (152 bytes, specs/05_cdm_compute.md Section 1.1). */
struct fw_commoncontext {
	uint32_t      ccbctl_fw_addr;
	uint32_t      ccb_fw_addr;
	uint8_t       reserved0[16];
	uint32_t      context_state_addr;
	uint8_t       reserved1[32];
	uint32_t      dm;
	uint8_t       reserved2[64];
	struct fw_ufo last_failed_ufo;
	uint32_t      fw_mem_context_fw_addr;
	uint8_t       reserved3[12];
};

/* struct rogue_fwif_cccb_ctl (32 bytes, specs/05_cdm_compute.md Section 1.2). */
struct fw_cccb_ctl {
	uint32_t write_offset;
	uint32_t read_offset;
	uint32_t dep_offset;
	uint32_t wrap_mask;
	uint8_t  reserved[16];
};

/* struct rogue_fwif_ccb_cmd_header (40 bytes, specs/05_cdm_compute.md Section 1.3). */
struct fw_ccb_cmd_header {
	uint32_t cmd_type;
	uint32_t cmd_size;
	uint32_t ext_job_ref;
	uint32_t int_job_ref;
	uint8_t  work_est_kick_data[24];
};

/* struct rogue_fwif_compute_regs (72 bytes, specs/05_cdm_compute.md Section 1.4). */
struct fw_compute_regs {
	uint64_t tpu_border_colour_table;
	uint8_t  reserved0[24];
	uint64_t cdm_ctrl_stream_base;
	uint64_t cdm_context_state_base_addr;
	uint32_t reserved1;
	uint32_t cdm_resume_pds1;
	uint32_t cdm_item;
	uint32_t reserved2;
	uint32_t tpu_tag_cdm_ctrl;
	uint32_t reserved3;
};

/* struct rogue_fwif_cmd_compute (96 bytes, specs/05_cdm_compute.md Section 1.4). */
struct fw_cmd_compute {
	uint64_t               common;
	struct fw_compute_regs regs;
	uint32_t               flags;
	uint32_t               num_temp_regions;
	uint32_t               stream_start_offset;
	uint32_t               execute_count;
};

/* struct rogue_fwif_cdm_registers_cswitch (56 bytes, specs/05_cdm_compute.md Section 1.5). */
struct fw_cdm_registers_cswitch {
	uint64_t cdmreg_cdm_context_pds0;
	uint64_t cdmreg_cdm_context_pds1;
	uint64_t cdmreg_cdm_terminate_pds;
	uint64_t cdmreg_cdm_terminate_pds1;
	uint64_t cdmreg_cdm_resume_pds0;
	uint64_t cdmreg_cdm_context_pds0_b;
	uint64_t cdmreg_cdm_resume_pds0_b;
};

/* struct rogue_fwif_fwcomputecontext (232 bytes, specs/05_cdm_compute.md Section 1.5). */
struct fw_computecontext {
	struct fw_commoncontext         cdm_context;
	struct fw_cdm_registers_cswitch ctxswitch_regs;
	uint8_t                         reserved[24];
};

/* struct rogue_fwif_geom_ctx_state (160 bytes, specs/06_geom_frag_render.md Section 2.1). */
struct fw_geom_ctx_state {
	uint64_t geom_reg_vdm_call_stack_pointer;
	uint64_t geom_reg_vdm_call_stack_pointer_init;
	uint8_t  reserved[144];
};

/* struct rogue_fwif_rta_ctl (32 bytes, pvr_rogue_fwif_check.h). */
struct fw_rta_ctl {
	uint32_t render_target_index;
	uint32_t current_render_target;
	uint32_t active_render_targets;
	uint32_t cumul_active_render_targets;
	uint32_t valid_render_targets_fw_addr;
	uint32_t rta_num_partial_renders_fw_addr;
	uint32_t max_rts;
	uint32_t rta_ctl_flags;
};

/* struct rogue_fwif_freelist (64 bytes, specs/06_geom_frag_render.md Section 2.2). */
struct fw_freelist {
	uint64_t freelist_dev_addr;
	uint64_t current_dev_addr;
	uint32_t current_stack_top;
	uint32_t max_pages;
	uint32_t grow_pages;
	uint32_t current_pages;
	uint32_t allocated_page_count;
	uint32_t allocated_mmu_page_count;
	uint32_t freelist_id;
	uint32_t reserved2[5];
};

/* struct rogue_fwif_hwrtdata_common (88 bytes, specs/06_geom_frag_render.md Section 2.3). */
struct fw_hwrtdata_common {
	uint32_t geom_caches_need_zeroing;
	uint32_t screen_pixel_max;
	uint64_t multi_sample_ctl;
	uint64_t flipped_multi_sample_ctl;
	uint32_t tpc_stride;
	uint32_t tpc_size;
	uint32_t te_screen;
	uint32_t mtile_stride;
	uint32_t teaa;
	uint32_t te_mtile1;
	uint32_t te_mtile2;
	uint32_t reserved1[6];
	uint32_t rgn_header_size;
	uint32_t isp_mtile_size;
	uint32_t reserved2;
};

/* struct rogue_fwif_hwrtdata (384 bytes, specs/06_geom_frag_render.md Section 2.3). */
struct fw_hwrtdata {
	uint64_t          pm_mlist_dev_addr;
	uint64_t          vce_cat_base[4];
	uint8_t           reserved0a[32];
	uint64_t          te_cat_base[4];
	uint8_t           reserved0b[32];
	uint64_t          alist_cat_base;
	uint8_t           reserved0c[8];
	uint64_t          pm_alist_stack_pointer;
	uint32_t          pm_mlist_stack_pointer;
	uint32_t          hwrt_data_common_fw_addr;
	uint32_t          hwrt_data_flags;
	uint32_t          state;
	uint32_t          freelists_fw_addr[3];
	uint8_t           reserved1[12];
	uint64_t          vheap_table_dev_addr;
	struct fw_rta_ctl rta_ctl;
	uint64_t          tail_ptrs_dev_addr;
	uint64_t          macrotile_array_dev_addr;
	uint64_t          rgn_header_dev_addr;
	uint64_t          rtc_dev_addr;
	uint8_t           reserved3[112];
};

/* struct rogue_fwif_fwrendercontext (680 bytes, specs/06_geom_frag_render.md Section 2.1). */
struct fw_rendercontext {
	struct fw_commoncontext geom_context;
	struct fw_commoncontext frag_context;
	uint64_t                geom_reg_vdm_context_state_base_addr;
	uint64_t                cswitch_reserved0[2];
	uint64_t                geom_reg_vdm_context_store_task0;
	uint64_t                geom_reg_vdm_context_store_task1;
	uint64_t                geom_reg_vdm_context_store_task2;
	uint64_t                geom_reg_vdm_context_resume_task0;
	uint64_t                geom_reg_vdm_context_resume_task1;
	uint64_t                geom_reg_vdm_context_resume_task2;
	uint8_t                 reserved[304];
};

/* struct rogue_fwif_cmd_geom_frag_shared (16 bytes). */
struct fw_cmd_geom_frag_shared {
	uint32_t frame_num;
	uint32_t hwrt_data_fw_addr;
	uint32_t pr_buffer_fw_addr[2];
};

/* struct rogue_fwif_geom_regs (64 bytes). */
struct fw_geom_regs {
	uint64_t vdm_ctrl_stream_base;
	uint64_t tpu_border_colour_table;
	uint8_t  reserved0[12];
	uint32_t ppp_ctrl;
	uint32_t te_psg;
	uint8_t  reserved1[16];
	uint32_t view_idx;
	uint8_t  reserved2[8];
};

/* struct rogue_fwif_cmd_geom (112 bytes). */
struct fw_cmd_geom {
	struct fw_cmd_geom_frag_shared cmd_shared;
	struct fw_geom_regs            regs;
	uint32_t                       flags;
	struct fw_ufo                  partial_render_geom_frag_fence;
	uint8_t                        reserved[20];
};

/* struct rogue_fwif_frag_regs (448 bytes). */
struct fw_frag_regs {
	uint32_t usc_pixel_output_ctrl;
	uint32_t usc_clear_register[8];
	uint32_t isp_bgobjdepth;
	uint32_t isp_bgobjvals;
	uint32_t isp_aa;
	uint32_t reserved0;
	uint32_t isp_ctl;
	uint32_t reserved1;
	uint32_t event_pixel_pds_info;
	uint32_t reserved2;
	uint32_t view_idx;
	uint32_t event_pixel_pds_data;
	uint32_t reserved3;
	uint32_t isp_oclqry_stride;
	uint32_t reserved4[3];
	uint64_t isp_scissor_base;
	uint64_t isp_dbias_base;
	uint64_t isp_oclqry_base;
	uint64_t isp_zlsctl;
	uint64_t isp_zload_store_base;
	uint64_t isp_stencil_load_store_base;
	uint64_t reserved5;
	uint64_t pbe_word[8][3];
	uint64_t tpu_border_colour_table;
	uint64_t pds_bgnd[3];
	uint8_t  reserved6[72];
};

/* struct rogue_fwif_cmd_frag (480 bytes). */
struct fw_cmd_frag {
	struct fw_cmd_geom_frag_shared cmd_shared;
	struct fw_frag_regs            regs;
	uint32_t                       flags;
	uint32_t                       zls_stride;
	uint32_t                       sls_stride;
	uint32_t                       reserved;
};

/* struct rogue_fwif_transfer_regs (176 bytes). */
struct fw_transfer_regs {
	uint32_t isp_bgobjvals;
	uint32_t usc_pixel_output_ctrl;
	uint32_t usc_clear_register0;
	uint32_t usc_clear_register1;
	uint32_t usc_clear_register2;
	uint32_t usc_clear_register3;
	uint32_t isp_mtile_size;
	uint32_t isp_render_origin;
	uint32_t isp_ctl;
	uint32_t reserved0;
	uint32_t isp_aa;
	uint32_t event_pixel_pds_info;
	uint32_t event_pixel_pds_code;
	uint32_t event_pixel_pds_data;
	uint32_t isp_render;
	uint32_t isp_rgn;
	uint32_t frag_screen;
	uint32_t reserved1;
	uint64_t pds_bgnd0_base;
	uint64_t pds_bgnd1_base;
	uint64_t pds_bgnd3_sizeinfo;
	uint64_t isp_mtile_base;
	uint64_t pbe_wordx_mrty[9];
};

/* struct rogue_fwif_cmd_transfer (192 bytes, TQ_3D). */
struct fw_cmd_transfer {
	uint64_t                common;
	struct fw_transfer_regs regs;
	uint32_t                flags;
	uint32_t                reserved;
};

_Static_assert(sizeof(struct fw_ccb_ctl) == 144, "ccb_ctl size");
_Static_assert(offsetof(struct fw_ccb_ctl, write_offset) == 0, "ccb_ctl write_offset");
_Static_assert(offsetof(struct fw_ccb_ctl, read_offset) == 128, "ccb_ctl read_offset");
_Static_assert(offsetof(struct fw_ccb_ctl, wrap_mask) == 132, "ccb_ctl wrap_mask");
_Static_assert(offsetof(struct fw_ccb_ctl, cmd_size) == 136, "ccb_ctl cmd_size");
_Static_assert(sizeof(struct fw_power_request) == 8, "power_request size");
_Static_assert(sizeof(struct fw_mmucachedata) == 12, "mmucachedata size");
_Static_assert(sizeof(struct fw_cleanup_request) == 8, "cleanup_request size");
_Static_assert(sizeof(struct fw_kccb_cmd_kick_data) == 32, "cmd_kick_data size");
_Static_assert(sizeof(struct fw_combined_geom_frag_kick_data) == 64, "combined_kick size");
_Static_assert(sizeof(struct fw_kccb_cmd) == 88, "kccb_cmd size");
_Static_assert(offsetof(struct fw_kccb_cmd, cmd_data) == 8, "kccb_cmd cmd_data offset");
_Static_assert(sizeof(struct fw_memcontext) == 32, "memcontext size");
_Static_assert(offsetof(struct fw_memcontext, pc_dev_paddr) == 0, "memcontext pc_dev_paddr");
_Static_assert(offsetof(struct fw_memcontext, page_cat_base_reg_set) == 8, "memcontext reg_set");
_Static_assert(offsetof(struct fw_memcontext, fw_mem_ctx_flags) == 24, "memcontext flags");
_Static_assert(sizeof(struct fw_ufo) == 8, "ufo size");
_Static_assert(sizeof(struct fw_commoncontext) == 152, "commoncontext size");
_Static_assert(offsetof(struct fw_commoncontext, ccbctl_fw_addr) == 0, "ctx ccbctl");
_Static_assert(offsetof(struct fw_commoncontext, ccb_fw_addr) == 4, "ctx ccb");
_Static_assert(offsetof(struct fw_commoncontext, context_state_addr) == 24, "ctx state");
_Static_assert(offsetof(struct fw_commoncontext, dm) == 60, "ctx dm");
_Static_assert(offsetof(struct fw_commoncontext, last_failed_ufo) == 128, "ctx failed_ufo");
_Static_assert(offsetof(struct fw_commoncontext, fw_mem_context_fw_addr) == 136, "ctx memctx");
_Static_assert(sizeof(struct fw_cccb_ctl) == 32, "cccb_ctl size");
_Static_assert(offsetof(struct fw_cccb_ctl, wrap_mask) == 12, "cccb_ctl wrap_mask");
_Static_assert(sizeof(struct fw_ccb_cmd_header) == 40, "ccb_cmd_header size");
_Static_assert(sizeof(struct fw_compute_regs) == 72, "compute_regs size");
_Static_assert(offsetof(struct fw_compute_regs, cdm_ctrl_stream_base) == 32, "cdm_ctrl_stream_base");
_Static_assert(offsetof(struct fw_compute_regs, cdm_context_state_base_addr) == 40, "cdm_ctx_state");
_Static_assert(offsetof(struct fw_compute_regs, cdm_resume_pds1) == 52, "cdm_resume_pds1");
_Static_assert(offsetof(struct fw_compute_regs, tpu_tag_cdm_ctrl) == 64, "tpu_tag_cdm_ctrl");
_Static_assert(sizeof(struct fw_cmd_compute) == 96, "cmd_compute size");
_Static_assert(offsetof(struct fw_cmd_compute, regs) == 8, "cmd_compute regs");
_Static_assert(offsetof(struct fw_cmd_compute, flags) == 80, "cmd_compute flags");
_Static_assert(sizeof(struct fw_cdm_registers_cswitch) == 56, "cdm_cswitch size");
_Static_assert(sizeof(struct fw_computecontext) == 232, "computecontext size");
_Static_assert(offsetof(struct fw_computecontext, cdm_context) == 0, "cctx cdm_context");
_Static_assert(offsetof(struct fw_computecontext, ctxswitch_regs) == 152, "cctx cswitch");
_Static_assert(offsetof(struct fw_computecontext, ctxswitch_regs.cdmreg_cdm_context_pds0) == 152, "cctx pds0");
_Static_assert(offsetof(struct fw_computecontext, ctxswitch_regs.cdmreg_cdm_context_pds1) == 160, "cctx pds1");
_Static_assert(offsetof(struct fw_computecontext, ctxswitch_regs.cdmreg_cdm_terminate_pds) == 168, "cctx term0");
_Static_assert(offsetof(struct fw_computecontext, ctxswitch_regs.cdmreg_cdm_terminate_pds1) == 176, "cctx term1");
_Static_assert(offsetof(struct fw_computecontext, ctxswitch_regs.cdmreg_cdm_resume_pds0) == 184, "cctx resume0");
_Static_assert(sizeof(struct fw_geom_ctx_state) == 160, "geom_ctx_state size");
_Static_assert(offsetof(struct fw_geom_ctx_state, geom_reg_vdm_call_stack_pointer_init) == 8, "geom_ctx_state csp_init");
_Static_assert(sizeof(struct fw_rta_ctl) == 32, "rta_ctl size");
_Static_assert(offsetof(struct fw_rta_ctl, active_render_targets) == 8, "rta_ctl active_rts");
_Static_assert(sizeof(struct fw_freelist) == 64, "freelist size");
_Static_assert(offsetof(struct fw_freelist, current_stack_top) == 16, "fl stack_top");
_Static_assert(offsetof(struct fw_freelist, allocated_page_count) == 32, "fl alloc_pages");
_Static_assert(offsetof(struct fw_freelist, allocated_mmu_page_count) == 36, "fl alloc_mmu");
_Static_assert(offsetof(struct fw_freelist, freelist_id) == 40, "fl id");
_Static_assert(sizeof(struct fw_hwrtdata_common) == 88, "hwrtdata_common size");
_Static_assert(offsetof(struct fw_hwrtdata_common, screen_pixel_max) == 4, "hwrtc screen_pixel_max");
_Static_assert(offsetof(struct fw_hwrtdata_common, multi_sample_ctl) == 8, "hwrtc multi_sample_ctl");
_Static_assert(offsetof(struct fw_hwrtdata_common, te_screen) == 32, "hwrtc te_screen");
_Static_assert(offsetof(struct fw_hwrtdata_common, isp_mtile_size) == 80, "hwrtc isp_mtile");
_Static_assert(sizeof(struct fw_hwrtdata) == 384, "hwrtdata size");
_Static_assert(offsetof(struct fw_hwrtdata, vce_cat_base) == 8, "hwrt vce_cat");
_Static_assert(offsetof(struct fw_hwrtdata, te_cat_base) == 72, "hwrt te_cat");
_Static_assert(offsetof(struct fw_hwrtdata, alist_cat_base) == 136, "hwrt alist_cat");
_Static_assert(offsetof(struct fw_hwrtdata, pm_alist_stack_pointer) == 152, "hwrt alist_sp");
_Static_assert(offsetof(struct fw_hwrtdata, hwrt_data_common_fw_addr) == 164, "hwrt common");
_Static_assert(offsetof(struct fw_hwrtdata, state) == 172, "hwrt state");
_Static_assert(offsetof(struct fw_hwrtdata, freelists_fw_addr) == 176, "hwrt freelists");
_Static_assert(offsetof(struct fw_hwrtdata, vheap_table_dev_addr) == 200, "hwrt vheap");
_Static_assert(offsetof(struct fw_hwrtdata, rta_ctl) == 208, "hwrt rta_ctl");
_Static_assert(offsetof(struct fw_hwrtdata, tail_ptrs_dev_addr) == 240, "hwrt tail_ptrs");
_Static_assert(offsetof(struct fw_hwrtdata, macrotile_array_dev_addr) == 248, "hwrt macrotile");
_Static_assert(offsetof(struct fw_hwrtdata, rgn_header_dev_addr) == 256, "hwrt rgn_hdr");
_Static_assert(offsetof(struct fw_hwrtdata, rtc_dev_addr) == 264, "hwrt rtc");
_Static_assert(sizeof(struct fw_rendercontext) == 680, "rendercontext size");
_Static_assert(offsetof(struct fw_rendercontext, geom_context) == 0, "rctx geom");
_Static_assert(offsetof(struct fw_rendercontext, frag_context) == 152, "rctx frag");
_Static_assert(offsetof(struct fw_rendercontext, geom_reg_vdm_context_state_base_addr) == 304, "rctx vdm_state");
_Static_assert(offsetof(struct fw_rendercontext, geom_reg_vdm_context_store_task0) == 328, "rctx store0");
_Static_assert(offsetof(struct fw_rendercontext, geom_reg_vdm_context_resume_task2) == 368, "rctx resume2");
_Static_assert(sizeof(struct fw_cmd_geom_frag_shared) == 16, "geom_frag_shared size");
_Static_assert(sizeof(struct fw_geom_regs) == 64, "geom_regs size");
_Static_assert(offsetof(struct fw_geom_regs, ppp_ctrl) == 28, "geom ppp_ctrl");
_Static_assert(offsetof(struct fw_geom_regs, te_psg) == 32, "geom te_psg");
_Static_assert(offsetof(struct fw_geom_regs, view_idx) == 52, "geom view_idx");
_Static_assert(sizeof(struct fw_cmd_geom) == 112, "cmd_geom size");
_Static_assert(offsetof(struct fw_cmd_geom, regs) == 16, "cmd_geom regs");
_Static_assert(offsetof(struct fw_cmd_geom, flags) == 80, "cmd_geom flags");
_Static_assert(sizeof(struct fw_frag_regs) == 448, "frag_regs size");
_Static_assert(offsetof(struct fw_frag_regs, view_idx) == 68, "frag view_idx");
_Static_assert(offsetof(struct fw_frag_regs, pbe_word) == 152, "frag pbe_word");
_Static_assert(offsetof(struct fw_frag_regs, tpu_border_colour_table) == 344, "frag tpu_bct");
_Static_assert(offsetof(struct fw_frag_regs, pds_bgnd) == 352, "frag pds_bgnd");
_Static_assert(sizeof(struct fw_cmd_frag) == 480, "cmd_frag size");
_Static_assert(offsetof(struct fw_cmd_frag, flags) == 464, "cmd_frag flags");
_Static_assert(offsetof(struct fw_cmd_frag, zls_stride) == 468, "cmd_frag zls_stride");
_Static_assert(offsetof(struct fw_cmd_frag, sls_stride) == 472, "cmd_frag sls_stride");
_Static_assert(sizeof(struct fw_transfer_regs) == 176, "transfer_regs size");
_Static_assert(offsetof(struct fw_transfer_regs, frag_screen) == 64, "tq frag_screen");
_Static_assert(offsetof(struct fw_transfer_regs, pds_bgnd0_base) == 72, "tq pds_bgnd0");
_Static_assert(offsetof(struct fw_transfer_regs, isp_mtile_base) == 96, "tq isp_mtile_base");
_Static_assert(offsetof(struct fw_transfer_regs, pbe_wordx_mrty) == 104, "tq pbe_word");
_Static_assert(sizeof(struct fw_cmd_transfer) == 192, "cmd_transfer size");
_Static_assert(offsetof(struct fw_cmd_transfer, flags) == 184, "cmd_transfer flags");

/* Public C entry points across firmware modules. */
uint64_t fw_remap_encode(uint64_t phys_addr, uint32_t vaddr, uint32_t entry_idx,
			 uint32_t region_size_enc, uint32_t os_id, uint32_t enable);
void fw_remap_set(uint64_t phys_addr, uint32_t vaddr, uint32_t entry_idx,
		  uint32_t region_size_enc, uint32_t os_id, uint32_t enable);
#ifdef FW_HOST_TEST
#define FW_LONG_CALL
#else
#define FW_LONG_CALL __attribute__((long_call))
#endif

void fw_remap_fence(void);
void fw_tlb_init(void);
void fw_tlb_refill_c(void);
FW_LONG_CALL void fw_mips_tlb_flush_dynamic(bool flush_dcache);

void fw_soc_barrier(void);
void fw_signal_host_irq(void);
void fw_mts_bgctx_ack(void);
void fw_mts_intctx_ack(void);
void fw_bg_dispatch(void);
void fw_irq_dispatch(void);

void     fw_kccb_process(void);
uint32_t fw_get_log_type(void);
uint32_t fw_get_num_dusts(void);

/* BIF memory context and MMU fault inspection (specs/03_mmu_and_bif.md). */
void fw_bif_reset_state(void);
int  fw_bif_activate_memctx(volatile struct fw_memcontext *memctx,
			    uint32_t memctx_fw_addr, uint32_t dm);
void fw_bif_deactivate_memctx(volatile struct fw_memcontext *memctx, uint32_t dm);
int  fw_bif_release_memctx(volatile struct fw_memcontext *memctx, uint32_t memctx_fw_addr);
uint32_t fw_mmu_get_fault_count(void);
const struct fw_mmu_fault_record *fw_mmu_get_last_fault(void);
void fw_mmu_reset_fault_state(void);
void fw_caches_flushinval_dm(uint32_t dm);

/* Power management and HWR recovery (specs/04_power_and_hwr.md). */
void     fw_pow_reset_state(void);
bool     fw_pow_can_schedule(void);
void     fw_pow_dm_start(uint32_t dm);
void     fw_pow_dm_done(uint32_t dm);
uint32_t fw_pow_get_dm_active_mask(void);
uint32_t fw_pow_handle_request(const struct fw_power_request *req,
			       volatile struct fw_sysdata *sysdata,
			       volatile struct fw_osdata *osdata);
int      fw_hwr_trigger(uint32_t dm, uint32_t reason);
uint32_t fw_hwr_get_count(void);

/* Client CCB and CDM compute execution (specs/05_cdm_compute.md). */
void fw_cdm_reset_state(void);
int  fw_cccb_process(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr);
int  fw_cdm_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		 const volatile struct fw_cmd_compute *cmd, uint32_t next_off);
int  fw_cdm_irq_complete(void);

/* Geometry, Fragment, TQ_3D, and Parameter Management (specs/06_geom_frag_render.md). */
void fw_render_reset_state(void);
void fw_pm_setup_context(volatile struct fw_hwrtdata *hwrt, uint32_t dm);
int  fw_geom_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		  const volatile struct fw_cmd_geom *cmd, uint32_t next_off);
int  fw_geom_irq_complete(void);
int  fw_frag_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		  const volatile struct fw_cmd_frag *cmd, uint32_t next_off);
int  fw_tq3d_kick(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr,
		  const volatile struct fw_cmd_transfer *cmd, uint32_t next_off);
int  fw_frag_irq_complete(void);

/* Weak render integration hooks (default stubs in cdm.c/irq.c, strong in render.c). */
int  fw_cccb_handle_render_cmd(uint32_t cmd_type, volatile struct fw_commoncontext *ctx,
			       uint32_t ctx_fw_addr, const volatile uint8_t *payload,
			       uint32_t next_off);
int  fw_render_irq_dm_hook(uint32_t dm, uint32_t dm_status);
int  fw_render_cleanup_busy(uint32_t cleanup_type, uint32_t resource_fw_addr);
void fw_render_register_pending_frag(volatile struct fw_commoncontext *ctx, uint32_t ctx_fw_addr);
void fw_render_poll_pending(void);

/* Multi-context ready-queue scheduler (specs/07_multi_context_scheduling.md). */
void     fw_sched_init(void);
bool     fw_sched_is_enabled(void);
int      fw_sched_enqueue(uint32_t dm, volatile struct fw_commoncontext *ctx,
			  uint32_t ctx_fw_addr);
bool     fw_sched_is_ctx_queued(uint32_t ctx_fw_addr);
bool     fw_sched_dm_is_empty(uint32_t dm);
uint32_t fw_sched_queue_count(uint32_t dm);
void     fw_sched_run_dm(uint32_t dm);
void     fw_sched_on_ufo_update(void);
void     fw_sched_on_dm_complete(uint32_t dm, volatile struct fw_commoncontext *ctx,
				 uint32_t ctx_fw_addr);
void     fw_cdm_hwr_abort(void);
void     fw_render_hwr_abort(uint32_t dm);
void     fw_hwr_abort_dm(uint32_t dm);
void     fw_hwr_resume_queues(void);

/* Extension hooks (weak defaults in M2; overridden in M3/M4/M5/M6/M7 and tests). */
int  fw_mmu_cache_op(const struct fw_mmucachedata *data);
int  fw_cleanup_resource(uint32_t cleanup_type, uint32_t resource_fw_addr);
void fw_dm_kick(const struct fw_kccb_cmd_kick_data *kick);
void fw_irq_mmu_fault_hook(uint32_t status);
int  fw_irq_dm_hook(uint32_t dm, uint32_t dm_status);

void fw_gpu_hw_init(void);
int  fw_init(void);

#endif /* OPEN_RGX_FW_ABI_H */
