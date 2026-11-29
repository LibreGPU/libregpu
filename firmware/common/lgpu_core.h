/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * LibreGPU Vendor-Neutral Firmware Core (Ring, Fence, Capability, Dispatch)
 */

#ifndef LIBREGPU_FW_CORE_H
#define LIBREGPU_FW_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include <libregpu/lgpu_abi.h>

struct lgpu_hw_ops {
	int  (*hw_init)(volatile struct lgpu_control_block *cb);
	int  (*vm_bind)(uint16_t vm_id, uint64_t pgd_pa);
	int  (*vm_unbind)(uint16_t vm_id);
	int  (*tlb_flush)(uint16_t vm_id, uint64_t iova, uint64_t size);
	int  (*submit_compute)(uint16_t vm_id, uint64_t desc_iova, uint64_t size);
	int  (*submit_2d)(uint16_t vm_id, uint64_t desc_iova, uint64_t size);
	int  (*submit_3d)(uint16_t vm_id, uint64_t geom_iova, uint64_t frag_iova, uint64_t rt_iova);
	int  (*power_ctrl)(uint16_t pwr_op);
	void (*cache_flush)(uint32_t engine);
	void (*mem_barrier)(void);
	void (*signal_host_irq)(void);
	int  (*vm_bind_ext)(uint16_t vm_id, uint64_t pgd_pa,
			    uint64_t arg1, uint64_t arg2, uint64_t arg3);
};

struct lgpu_fw_ctx {
	volatile struct lgpu_control_block *cb;
	volatile struct lgpu_cmd           *cmd_ring;
	volatile struct lgpu_evt           *evt_ring;
	volatile uint64_t                  *fences;
	const struct lgpu_hw_ops           *ops;
	uint32_t                            evt_seq;
};

int      lgpu_fw_init(struct lgpu_fw_ctx *ctx, void *shm_base, const struct lgpu_hw_ops *ops);
uint16_t lgpu_fw_validate_2d_flags(uint64_t caps_features, uint32_t flags_2d);
uint16_t lgpu_fw_validate_subpixel_order(uint8_t order);
uint32_t lgpu_fw_poll_commands(struct lgpu_fw_ctx *ctx);
void     lgpu_fw_report_fault(struct lgpu_fw_ctx *ctx, uint16_t vm_id, uint32_t engine,
			      uint64_t fault_iova, uint64_t hw_status);

#endif /* LIBREGPU_FW_CORE_H */
