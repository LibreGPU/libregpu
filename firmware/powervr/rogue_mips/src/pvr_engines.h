/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * PowerVR Rogue MIPS (BXM-4-64 MC1, BVNC 36.56.104.183) Hardware Execution Engines
 *
 * Implements CDM compute, TQ_3D 2D transfer, 3D GEOM/FRAG with PM freelist
 * management, PM OOM partial render / freelist grow, and mid-job VDM/CDM
 * preemption context store/resume.
 */

#ifndef LIBREGPU_PVR_ENGINES_H
#define LIBREGPU_PVR_ENGINES_H

#include <stdbool.h>
#include <stdint.h>

/* CDM compute control registers. */
#define PVR_CR_CDM_CTRL_STREAM_BASE          0x0480U
#define PVR_CR_CDM_MAX_INSTANCES             0x0488U
#define PVR_CR_CDM_RESUME                    0x0490U
#define PVR_CR_CDM_CONTEXT_STATE_BASE        0x0498U
#define PVR_CR_CDM_CONTEXT_STORE_START       0x04A0U
#define PVR_CR_CDM_CONTEXT_PDS0              0x04A8U
#define PVR_CR_CDM_CONTEXT_PDS1              0x04B0U
#define PVR_CR_CDM_TERMINATE_PDS             0x04B8U
#define PVR_CR_CDM_TERMINATE_PDS1            0x04C0U
#define PVR_CR_CDM_CONTEXT_STORE_STATUS      0x04C8U
#define PVR_CR_CDM_CONTEXT_LOAD_PDS0         0x04D8U
#define PVR_CR_CDM_CONTEXT_LOAD_PDS1         0x04E0U
#define PVR_CR_TPU_BORDER_COLOUR_TABLE_CDM   0x17A8U
#define PVR_CR_TPU_TAG_CDM_CTRL              0x1858U

/* PM / Freelist control registers. */
#define PVR_CR_PM_MLIST_LOAD                 0x0190U
#define PVR_CR_PM_MLIST_RESET                0x0198U
#define PVR_CR_PM_3D_CTRL0                   0x01C0U
#define PVR_CR_PM_3D_CTRL1                   0x01C8U
#define PVR_CR_PM_LOCAL_FL_LOAD_CTX1         0x0200U
#define PVR_CR_PM_LOCAL_FL_LOAD_CTX0         0x0208U
#define PVR_CR_PM_LOCAL_FL_BASE_CTX0         0x0210U
#define PVR_CR_PM_LOCAL_FL_BASE_CTX1         0x0218U
#define PVR_CR_PM_LOCAL_FL_STACK_TOP_CTX0    0x0220U
#define PVR_CR_PM_LOCAL_FL_STACK_TOP_CTX1    0x0230U
#define PVR_CR_PM_VHEAP_TABLE                0x0248U
#define PVR_CR_PM_VHEAP_RESUME               0x0250U
#define PVR_CR_PM_VHEAP_RESET                0x0258U
#define PVR_CR_PM_TA_NON_LAST_SYNC           0x0260U
#define PVR_CR_PM_ALIST_STACK_PTR_CTX0       0x0268U
#define PVR_CR_PM_ALIST_STACK_PTR_STORE      0x0270U
#define PVR_CR_PM_ALIST_STACK_PTR_CTX1       0x0278U
#define PVR_CR_PM_ALIST_STACK_PTR_STORE_CTX1 0x0280U
#define PVR_CR_PM_ALIST_LOAD                 0x0288U
#define PVR_CR_PM_ALIST_RESET                0x0290U
#define PVR_CR_PM_3D_CTRL2                   0x0298U
#define PVR_CR_PM_FL_ENABLE                  0x02B0U
#define PVR_CR_PM_MLIST_STACK_PTR_CTX0       0x02B8U
#define PVR_CR_PM_MLIST_STACK_PTR_STORE      0x02C0U
#define PVR_CR_PM_MLIST_STACK_PTR_CTX1       0x02C8U
#define PVR_CR_PM_MLIST_STACK_PTR_STORE_CTX1 0x02D0U
#define PVR_CR_PM_MLIST_BASE_CTX0            0x02D8U
#define PVR_CR_PM_MLIST_BASE_CTX1            0x02E0U
#define PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX0   0x0348U
#define PVR_CR_PM_LOCAL_FL_STACK_TOP_STORE_CTX1   0x0350U
#define PVR_CR_PM_LOCAL_FL_ALLOC_CTX0             0x0390U
#define PVR_CR_PM_LOCAL_FL_ALLOC_CTX1             0x0398U
#define PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX0 0x03A0U
#define PVR_CR_PM_LOCAL_FL_ALLOC_PAGES_STORE_CTX1 0x03A8U
#define PVR_CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX0   0x2000U
#define PVR_CR_PM_LOCAL_FL_ALLOC_MMU_STORE_CTX1   0x2008U
#define PVR_CR_PM_GLOBAL_FL_BASE_CTX1             0x2078U
#define PVR_CR_PM_GLOBAL_FL_STACK_TOP_CTX1        0x2080U
#define PVR_CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX1  0x2088U
#define PVR_CR_PM_GLOBAL_FL_ALLOC_CTX1            0x2090U
#define PVR_CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX1 0x2098U
#define PVR_CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX1  0x20A0U
#define PVR_CR_PM_GLOBAL_FL_LOAD_CTX1             0x20A8U
#define PVR_CR_PM_GLOBAL_FL_LOAD_CTX0             0x20B0U
#define PVR_CR_PM_GLOBAL_FL_BASE_CTX0             0x20B8U
#define PVR_CR_PM_GLOBAL_FL_STACK_TOP_CTX0        0x20C0U
#define PVR_CR_PM_GLOBAL_FL_STACK_TOP_STORE_CTX0  0x20C8U
#define PVR_CR_PM_GLOBAL_FL_ALLOC_CTX0            0x20D0U
#define PVR_CR_PM_GLOBAL_FL_ALLOC_PAGES_STORE_CTX0 0x20D8U
#define PVR_CR_PM_GLOBAL_FL_ALLOC_MMU_STORE_CTX0  0x20E0U
#define PVR_CR_PM_CTX_CTRL                        0x03D0U
#define PVR_CR_PM_3D_RTA_IDX                      0x03D8U
#define PVR_CR_PM_3D_START                        0x03E0U

/* VDM geometry and preemption registers. */
#define PVR_CR_VDM_CTRL_STREAM_BASE          0x0408U
#define PVR_CR_VDM_CALL_STACK_POINTER        0x0418U
#define PVR_CR_VDM_CONTEXT_STORE_START       0x0420U
#define PVR_CR_VDM_CONTEXT_STORE_STATUS      0x0428U
#define PVR_CR_VDM_CONTEXT_LOAD              0x0430U
#define PVR_CR_VDM_CONTEXT_STORE_TASK0       0x0438U
#define PVR_CR_VDM_CONTEXT_STORE_TASK1       0x0440U
#define PVR_CR_VDM_CONTEXT_STORE_TASK2       0x0448U
#define PVR_CR_VDM_CONTEXT_RESUME_TASK0      0x0450U
#define PVR_CR_VDM_CONTEXT_RESUME_TASK1      0x0458U
#define PVR_CR_VDM_CONTEXT_RESUME_TASK2      0x0460U

/* PDS / TE / PPP / RTA / ISP / PBE / BIFPM / USC / TPU registers. */
#define PVR_CR_EVENT_PIXEL_PDS_CODE          0x0618U
#define PVR_CR_EVENT_PIXEL_PDS_DATA          0x0620U
#define PVR_CR_EVENT_PIXEL_PDS_INFO          0x0628U
#define PVR_CR_PDS_CACHE_INVAL               0x0688U
#define PVR_CR_PDS_BGND0_BASE                0x06A0U
#define PVR_CR_PDS_BGND1_BASE                0x06A8U
#define PVR_CR_PDS_BGND3_SIZEINFO            0x06B8U
#define PVR_CR_PDS_PIXELMERGE_CTRL           0x06D0U

#define PVR_CR_TE_AA                         0x0C00U
#define PVR_CR_TE_MTILE1                     0x0C08U
#define PVR_CR_TE_MTILE2                     0x0C10U
#define PVR_CR_TE_SCREEN                     0x0C18U
#define PVR_CR_TE_MTILE_STRIDE               0x0C20U
#define PVR_CR_TE_PSG                        0x0C28U
#define PVR_CR_TE_PSGREGION_ADDR             0x0C38U
#define PVR_CR_TE_TPC_ADDR                   0x0C40U
#define PVR_CR_TE_TPC_STRIDE                 0x0C48U
#define PVR_CR_TE_TPC_FLUSH                  0x0C50U
#define PVR_CR_TE_TPC_CLEAR                  0x0C68U

#define PVR_CR_PPP_MULTISAMPLECTL            0x0C80U
#define PVR_CR_PPP_CTRL                      0x0C88U
#define PVR_CR_PPP_SCREEN                    0x0C98U
#define PVR_CR_TA_RTC_ADDR_BASE              0x0CB0U
#define PVR_CR_TA_RTC_ENABLE                 0x0CB8U
#define PVR_CR_TA_RTA_MODE                   0x0CE0U
#define PVR_CR_TA_RTA_ACTIVE                 0x0D20U

#define PVR_CR_ISP_RENDER                    0x0F08U
#define PVR_CR_ISP_RGN                       0x0F10U
#define PVR_CR_ISP_MTILE_SIZE                0x0F18U
#define PVR_CR_ISP_RGN_BASE                  0x0F20U
#define PVR_CR_ISP_RGN_STRIDE                0x0F28U
#define PVR_CR_ISP_AA                        0x0F30U
#define PVR_CR_ISP_CTL                       0x0F38U
#define PVR_CR_ISP_ZLSCTL                    0x0F48U
#define PVR_CR_ISP_ZLOAD_BASE                0x0F50U
#define PVR_CR_ISP_ZSTORE_BASE               0x0F58U
#define PVR_CR_ISP_STENCIL_LOAD_BASE         0x0F60U
#define PVR_CR_ISP_STENCIL_STORE_BASE        0x0F68U
#define PVR_CR_ISP_BGOBJDEPTH                0x0F80U
#define PVR_CR_ISP_BGOBJVALS                 0x0F88U
#define PVR_CR_ISP_MULTISAMPLECTL            0x0FA8U
#define PVR_CR_ISP_SCISSOR_BASE              0x0FB0U
#define PVR_CR_ISP_DBIAS_BASE                0x0FB8U
#define PVR_CR_ISP_RENDER_ORIGIN             0x0FC8U
#define PVR_CR_ISP_TILES_IN_FLIGHT           0x0FD8U

#define PVR_CR_BIFPM_CAT_BASE_VCE0           0x1248U
#define PVR_CR_BIFPM_CAT_BASE_TE0            0x1250U
#define PVR_CR_BIFPM_CAT_BASE_ALIST0         0x1260U
#define PVR_CR_BIFPM_CAT_BASE_VCE1           0x1268U
#define PVR_CR_BIFPM_CAT_BASE_TE1            0x1270U
#define PVR_CR_BIFPM_CAT_BASE_ALIST1         0x1280U

#define PVR_CR_TPU_CACHE_INVAL               0x1488U
#define PVR_CR_PBE_WORD0_BASE                0x1510U
#define PVR_CR_PBE_WORD1_BASE                0x1550U
#define PVR_CR_TPU_BORDER_COLOUR_TABLE_PDM   0x1790U
#define PVR_CR_TPU_BORDER_COLOUR_TABLE_VDM   0x17A0U
#define PVR_CR_PBE_SCREEN                    0x3E40U

#define PVR_CR_USC_CACHE_INVAL               0x4000U
#define PVR_CR_USC_PIXEL_OUTPUT_CTRL         0x4070U
#define PVR_CR_USC_CLEAR_REGISTER_BASE       0x4078U
#define PVR_CR_USC_VIEW_IDX_GEOM             0x4098U
#define PVR_CR_USC_VIEW_IDX_FRAG             0x40A0U
#define PVR_CR_USC_GEOM_CTRL                 0x40A8U

/* Hardware constants and event bits (BVNC 36.56.104.183). */
#define PVR_EVENT_PIXEL_PDS_CODE_3D_CONST    0x00000080U
#define PVR_PM_CTX_CTRL_GEOM_VAL             0x0000000100000100ULL
#define PVR_PM_CTX_CTRL_FRAG_VAL             0x0000010100010100ULL
#define PVR_PM_FL_ENABLE_BOTH                0x00000003U
#define PVR_TE_TPC_FLUSH_BIT                 0x40000000U

#define PVR_ENG_EVT_CDM_FINISHED             0x00000004U
#define PVR_ENG_EVT_PIXELBE_END              0x00000008U
#define PVR_ENG_EVT_FRAG_RENDER_DONE         0x00000018U
#define PVR_ENG_EVT_TA_FINISHED              0x00000020U
#define PVR_ENG_EVT_TA_TERMINATE             0x00000040U
#define PVR_ENG_EVT_PM_OUT_OF_MEMORY         0x00000080U
#define PVR_ENG_EVT_PM_3D_MEM_FREE           0x00000100U

/* Context store status register bits. */
#define PVR_CSTORE_STATUS_COMPLETE           (1U << 0)
#define PVR_CSTORE_STATUS_NEED_RESUME        (1U << 1)

/* Job flags. */
#define PVR_CDM_FLAG_RESUME                  (1U << 0)
#define PVR_GEOM_FLAG_FIRSTKICK              (1U << 0)
#define PVR_GEOM_FLAG_LASTKICK               (1U << 1)
#define PVR_GEOM_FLAG_RESUME                 (1U << 2)
#define PVR_FRAG_FLAG_DISABLE_PIXELMERGE     (1U << 15)

/* Return codes for pvr_engine_handle_pm_oom(). */
#define PVR_OOM_GROWN                        1
#define PVR_OOM_PARTIAL_RENDERED             2

/* CDM compute job descriptor. */
struct pvr_cdm_job {
	uint64_t ctrl_stream_base;
	uint64_t tpu_border_colour_table;
	uint64_t context_state_base;
	uint32_t max_instances;
	uint32_t tpu_tag_cdm_ctrl;
	uint64_t context_pds0;
	uint32_t context_pds1;
	uint64_t terminate_pds;
	uint32_t terminate_pds1;
	uint64_t load_pds0;
	uint32_t load_pds1;
	uint32_t flags;
};

/* TQ_3D 2D transfer job descriptor. */
struct pvr_tq3d_job {
	uint32_t usc_pixel_output_ctrl;
	uint32_t usc_clear_register[4];
	uint32_t frag_screen;
	uint32_t isp_mtile_size;
	uint64_t isp_mtile_base;
	uint32_t isp_rgn_stride;
	uint32_t isp_render;
	uint32_t isp_rgn;
	uint64_t isp_render_origin;
	uint32_t isp_ctl;
	uint32_t isp_aa;
	uint32_t isp_bgobjvals;
	uint64_t pds_bgnd0_base;
	uint64_t pds_bgnd1_base;
	uint64_t pds_bgnd3_sizeinfo;
	uint32_t event_pixel_pds_code;
	uint32_t event_pixel_pds_data;
	uint32_t event_pixel_pds_info;
	uint64_t pbe_word0[3];
	uint64_t pbe_word1[3];
};

/* Parameter Management (PM) freelist state. */
struct pvr_pm_freelist {
	uint64_t base_dev_addr;
	uint64_t current_dev_addr;
	uint32_t current_stack_top;
	uint32_t current_pages;
	uint32_t max_pages;
	uint32_t grow_pages;
	uint32_t allocated_page_count;
	uint32_t allocated_mmu_page_count;
};

/* Per-render-target Parameter Management (PM) context state. */
struct pvr_pm_state {
	struct pvr_pm_freelist local_fl;
	struct pvr_pm_freelist global_fl;
	uint64_t               vheap_table_dev_addr;
	uint64_t               mlist_dev_addr;
	uint64_t               vce_cat_base;
	uint64_t               te_cat_base;
	uint64_t               alist_cat_base;
	uint64_t               alist_stack_ptr;
	uint32_t               mlist_stack_ptr;
	uint32_t               rta_index;
	uint32_t               rta_active_targets;
	uint32_t               partial_render_count;
	uint32_t               oom_count;
};

/* Full 3D GEOM + FRAG job descriptor. */
struct pvr_3d_job {
	/* Geometry (VDM/PPP/TE) state. */
	uint64_t vdm_ctrl_stream_base;
	uint64_t vdm_call_stack_pointer;
	uint64_t vdm_store_task[3];
	uint64_t vdm_resume_task[3];
	uint64_t geom_tpu_border_colour_table;
	uint32_t ppp_ctrl;
	uint32_t screen_pixel_max;
	uint64_t multi_sample_ctl;
	uint32_t te_psg;
	uint32_t te_aa;
	uint32_t te_mtile1;
	uint32_t te_mtile2;
	uint32_t te_screen;
	uint32_t te_mtile_stride;
	uint32_t te_tpc_stride;
	uint64_t rgn_header_dev_addr;
	uint64_t tail_ptrs_dev_addr;
	uint64_t rtc_dev_addr;
	uint32_t geom_view_idx;
	uint32_t geom_flags;

	/* Fragment (ISP/PBE/ZLS/PDS/USC) state. */
	uint32_t usc_pixel_output_ctrl;
	uint32_t usc_clear_register[4];
	uint32_t frag_view_idx;
	uint32_t isp_mtile_size;
	uint32_t rgn_header_size;
	uint64_t isp_scissor_base;
	uint64_t isp_dbias_base;
	uint32_t isp_bgobjdepth;
	uint32_t isp_bgobjvals;
	uint32_t isp_aa;
	uint32_t isp_ctl;
	uint64_t isp_zlsctl;
	uint64_t isp_zload_store_base;
	uint64_t isp_stencil_load_store_base;
	uint32_t event_pixel_pds_data;
	uint32_t event_pixel_pds_info;
	uint64_t pbe_word0[8];
	uint64_t pbe_word1[8];
	uint64_t frag_tpu_border_colour_table;
	uint64_t pds_bgnd[3];
	uint32_t frag_flags;
};

/* Compute (CDM) kickoff and completion. */
int pvr_engine_kick_cdm(const struct pvr_cdm_job *job);

/* 2D Transfer (TQ_3D) kickoff and completion. */
int pvr_engine_kick_tq3d(const struct pvr_tq3d_job *job);

/* 3D Geometry (VDM/TE/PPP + PM ctx 0) kickoff and completion. */
int pvr_engine_kick_geom(const struct pvr_3d_job *job, struct pvr_pm_state *pm);

/* 3D Fragment (ISP/PBE/ZLS + PM ctx 1 + PM_3D_MEM_FREE) kickoff and completion. */
int pvr_engine_kick_frag(const struct pvr_3d_job *job, struct pvr_pm_state *pm);

/* Dynamic PM freelist growth (appends pages and reloads PM ctx 0). */
int pvr_engine_freelist_grow(struct pvr_pm_freelist *fl, uint32_t add_pages,
			     uint64_t new_dev_addr);

/*
 * Handle PM_OUT_OF_MEMORY event during geometry processing:
 * grows freelist if capacity allows (returns PVR_OOM_GROWN), otherwise
 * flushes a partial render (SPM) to recycle PM memory (returns PVR_OOM_PARTIAL_RENDERED).
 */
int pvr_engine_handle_pm_oom(const struct pvr_3d_job *pr_job,
			     struct pvr_pm_state *pm,
			     uint32_t grow_pages,
			     uint64_t new_fl_dev_addr);

/* Mid-job preemption context store and resume for VDM and CDM. */
int pvr_engine_preempt_vdm(uint64_t *saved_csp);
int pvr_engine_resume_vdm(uint64_t saved_csp);
int pvr_engine_preempt_cdm(uint64_t context_state_base);
int pvr_engine_resume_cdm(uint64_t context_state_base);

#endif /* LIBREGPU_PVR_ENGINES_H */
