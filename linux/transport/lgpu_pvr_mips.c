// SPDX-License-Identifier: GPL-2.0-only
/*
 * PowerVR Rogue MIPS Transport Shim for LibreGPU DRM Driver
 *
 * Handles only hardware-specific MCU boot (REMAP1..REMAP3, SOFT_RESET),
 * doorbell, and wrapper IRQ ack. All DRM/UAPI/ring/fence logic is shared
 * in libregpu_drv.c.
 */

#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/io.h>
#include <linux/property.h>

#include "../lgpu_drv.h"

#define PVR_FW_NAME                     "libregpu/libregpu_rogue_36.56.104.183.bin"
#define PVR_CODE_BUF_SIZE               SZ_64K

#define PVR_CR_CLK_CTRL                 0x0000U
#define PVR_CR_SOFT_RESET               0x0100U
#define PVR_CR_MIPS_WRAPPER_CONFIG      0x0810U
#define PVR_CR_MIPS_ADDR_REMAP1_CFG1    0x0818U
#define PVR_CR_MIPS_ADDR_REMAP1_CFG2    0x0820U
#define PVR_CR_MIPS_ADDR_REMAP2_CFG1    0x0828U
#define PVR_CR_MIPS_ADDR_REMAP2_CFG2    0x0830U
#define PVR_CR_MIPS_ADDR_REMAP3_CFG1    0x0838U
#define PVR_CR_MIPS_ADDR_REMAP3_CFG2    0x0840U
#define PVR_CR_MIPS_UNMAPPED_STATUS     0x0868U
#define PVR_CR_MIPS_WRAPPER_IRQ_STATUS  0x08A8U
#define PVR_CR_MIPS_WRAPPER_IRQ_CLEAR   0x08B0U
#define PVR_CR_MIPS_DEBUG_CONFIG        0x08C8U
#define PVR_CR_MTS_GARTEN_WRAPPER_CFG   0x0B50U
#define PVR_CR_SLC_CTRL_MISC            0x3800U
#define PVR_CR_AXI_ACE_LITE_CONFIG      0x38C0U
#define PVR_CR_SYS_BUS_SECURE           0xA100U
#define PVR_CR_CLK_CTRL2                0xD200U

#define PVR_SOFT_RESET_MASKFULL         0xFFEFFFFFFFFFFC3DULL
#define PVR_SOFT_RESET_RASCALDUSTS      0x000001F8E0000000ULL
#define PVR_SOFT_RESET_GARTEN           0x0000000100000000ULL
#define PVR_AXI_ACE_LITE_DEFAULT        0x000000008882AF00ULL

static inline void pvr_w32(struct lgpu_device *ldev, u32 off, u32 val)
{
	writel(val, ldev->regs + off);
}

static inline void pvr_w64(struct lgpu_device *ldev, u32 off, u64 val)
{
	writeq(val, ldev->regs + off);
}

static inline u32 pvr_r32(struct lgpu_device *ldev, u32 off)
{
	return readl(ldev->regs + off);
}

static int pvr_mips_boot_mcu(struct lgpu_device *ldev)
{
	const struct firmware *fw;
	const char *fw_name = PVR_FW_NAME;
	int ret;

	(void)device_property_read_string(ldev->dev, "firmware-name", &fw_name);

	ret = request_firmware(&fw, fw_name, ldev->dev);
	if (ret) {
		dev_err(ldev->dev, "failed to load %s: %d\n", fw_name, ret);
		return ret;
	}
	if (fw->size == 0 || fw->size > PVR_CODE_BUF_SIZE) {
		dev_err(ldev->dev, "invalid firmware size %zu\n", fw->size);
		release_firmware(fw);
		return -EINVAL;
	}

	ldev->code_cpu = dma_alloc_coherent(ldev->dev, PVR_CODE_BUF_SIZE,
					    &ldev->code_dma, GFP_KERNEL);
	if (!ldev->code_cpu) {
		release_firmware(fw);
		return -ENOMEM;
	}

	memset(ldev->code_cpu, 0, PVR_CODE_BUF_SIZE);
	memcpy(ldev->code_cpu, fw->data, fw->size);
	release_firmware(fw);
	dma_wmb();

	/* Disable sys_bus_secure and enable internal GPU clocks (AUTO). */
	pvr_w32(ldev, PVR_CR_SYS_BUS_SECURE, 0U);
	pvr_w64(ldev, PVR_CR_CLK_CTRL, 0xAAAAAA002AAAAAAAULL);
	pvr_w32(ldev, PVR_CR_CLK_CTRL2, 0x00000002U);

	/* Reset Rogue, release Rascal/Dusts, hold only MIPS/Garten in reset. */
	pvr_w64(ldev, PVR_CR_SOFT_RESET, PVR_SOFT_RESET_MASKFULL);
	(void)pvr_r32(ldev, PVR_CR_SOFT_RESET);
	pvr_w64(ldev, PVR_CR_SOFT_RESET, PVR_SOFT_RESET_MASKFULL ^ PVR_SOFT_RESET_RASCALDUSTS);
	(void)pvr_r32(ldev, PVR_CR_SOFT_RESET);
	pvr_w64(ldev, PVR_CR_SOFT_RESET, PVR_SOFT_RESET_GARTEN);
	(void)pvr_r32(ldev, PVR_CR_SOFT_RESET);

	/* SLC hash1 + bypass burst combiner, and AXI-ACE-Lite before first BIF access. */
	pvr_w32(ldev, PVR_CR_SLC_CTRL_MISC, 0x00000201U);
	pvr_w64(ldev, PVR_CR_AXI_ACE_LITE_CONFIG, PVR_AXI_ACE_LITE_DEFAULT);

	/* Enable MIPS-to-Host wrapper IRQ and set regbank physical window 0x1F800000 (kseg1 0xBF800000). */
	pvr_w32(ldev, 0x08A0U, 1U);
	pvr_w32(ldev, PVR_CR_MIPS_WRAPPER_CONFIG, 0x00011F80U);

	/* REMAP1: 0x1FC00000 (64 KB, pow2=16) -> code_dma (kseg1 0xBFC00000). */
	pvr_w64(ldev, PVR_CR_MIPS_ADDR_REMAP1_CFG1, 0x1FC00000ULL | 1ULL);
	pvr_w64(ldev, PVR_CR_MIPS_ADDR_REMAP1_CFG2, (ldev->code_dma & 0x000000FFFFFFF000ULL) | 16ULL);

	/* REMAP2: 0x1FC10000 (16 KB, pow2=14) -> shm_dma (kseg1 0xBFC10000). */
	pvr_w64(ldev, PVR_CR_MIPS_ADDR_REMAP2_CFG1, 0x1FC10000ULL | 1ULL);
	pvr_w64(ldev, PVR_CR_MIPS_ADDR_REMAP2_CFG2, (ldev->shm_dma & 0x000000FFFFFFF000ULL) | 14ULL);

	/* REMAP3: 0x1F800000 (64 KB, pow2=16) -> GPU CR phys (kseg1 0xBF800000). */
	pvr_w64(ldev, PVR_CR_MIPS_ADDR_REMAP3_CFG1, 0x1F800000ULL | 1ULL);
	pvr_w64(ldev, PVR_CR_MIPS_ADDR_REMAP3_CFG2, ((u64)ldev->regs_phys & 0x000000FFFFFFF000ULL) | 16ULL);

	pvr_w64(ldev, PVR_CR_MTS_GARTEN_WRAPPER_CFG, 1ULL);
	pvr_w32(ldev, PVR_CR_MIPS_DEBUG_CONFIG, 0U);
	udelay(5);

	/* Release MIPS MCU from reset! */
	pvr_w64(ldev, PVR_CR_SOFT_RESET, 0ULL);
	(void)pvr_r32(ldev, PVR_CR_SOFT_RESET);
	udelay(5);

	dev_info(ldev->dev, "PowerVR MIPS MCU released (code=%pad shm=%pad regs=%pa)\n",
		 &ldev->code_dma, &ldev->shm_dma, &ldev->regs_phys);
	return 0;
}

static void pvr_mips_stop_mcu(struct lgpu_device *ldev)
{
	pvr_w64(ldev, PVR_CR_SOFT_RESET, PVR_SOFT_RESET_MASKFULL);
	if (ldev->code_cpu) {
		dma_free_coherent(ldev->dev, PVR_CODE_BUF_SIZE, ldev->code_cpu, ldev->code_dma);
		ldev->code_cpu = NULL;
	}
}

static bool pvr_mips_ack_irq(struct lgpu_device *ldev)
{
	if (!(pvr_r32(ldev, PVR_CR_MIPS_WRAPPER_IRQ_STATUS) & 1U))
		return false;
	pvr_w32(ldev, PVR_CR_MIPS_WRAPPER_IRQ_CLEAR, 1U);
	return true;
}

const struct lgpu_transport_ops lgpu_pvr_mips_transport = {
	.name          = "powervr-rogue-mips",
	.boot_mcu      = pvr_mips_boot_mcu,
	.stop_mcu      = pvr_mips_stop_mcu,
	.ring_doorbell = NULL,
	.ack_irq       = pvr_mips_ack_irq,
	.vm_init       = lgpu_pvr_mmu_init,
	.vm_fini       = lgpu_pvr_mmu_fini,
	.vm_map        = lgpu_pvr_mmu_map,
	.vm_unmap       = lgpu_pvr_mmu_unmap,
	.vm_translate   = lgpu_pvr_mmu_translate,
	.vm_get_pm_cats = lgpu_pvr_mmu_get_pm_cats,
};
