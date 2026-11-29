/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Live-silicon verification tool for LibreGPU DRM driver + alternate firmware.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>

#include <libregpu/lgpu_uapi.h>

int main(int argc, char **argv)
{
	const char *dev = (argc > 1) ? argv[1] : "/dev/dri/renderD128";
	int fd = open(dev, O_RDWR);
	if (fd < 0) {
		perror("open");
		return 1;
	}

	struct drm_lgpu_get_info info;
	memset(&info, 0, sizeof(info));
	if (ioctl(fd, DRM_IOCTL_LGPU_GET_INFO, &info) != 0) {
		perror("DRM_IOCTL_LGPU_GET_INFO");
		close(fd);
		return 1;
	}

	printf("=== LibreGPU Live Silicon Info (%s) ===\n", dev);
	printf("  ABI:      v%u.%u\n", info.abi_major, info.abi_minor);
	printf("  Vendor:   %u (PowerVR=%u)\n", info.vendor_id, LGPU_VENDOR_POWERVR);
	printf("  DeviceID: 0x%016llx (BVNC %u.%u.%u.%u)\n",
	       (unsigned long long)info.device_id,
	       (unsigned)((info.device_id >> 48) & 0xFFFF),
	       (unsigned)((info.device_id >> 32) & 0xFFFF),
	       (unsigned)((info.device_id >> 16) & 0xFFFF),
	       (unsigned)(info.device_id & 0xFFFF));
	printf("  FW State: %u (READY=%u)  Cores=%u  VA=%u-bit  PA=%u-bit\n",
	       info.fw_state, LGPU_STATE_READY, info.num_cores, info.va_bits, info.pa_bits);
	printf("  Engines:  0x%016llx (2D=%d 3D=%d COMP=%d VK1.1=%d)\n",
	       (unsigned long long)info.caps_engines,
	       !!(info.caps_engines & LGPU_CAP_2D),
	       !!(info.caps_engines & LGPU_CAP_3D),
	       !!(info.caps_engines & LGPU_CAP_COMPUTE),
	       !!(info.caps_engines & LGPU_CAP_VULKAN_1_1));
	printf("  Features: 0x%016llx (Z=%d S=%d MRT=%d MSAA4X=%d BLIT2D=%d FP64=%d RT=%d)\n",
	       (unsigned long long)info.caps_features,
	       !!(info.caps_features & LGPU_FEAT_DEPTH_BUFFER),
	       !!(info.caps_features & LGPU_FEAT_STENCIL_BUFFER),
	       !!(info.caps_features & LGPU_FEAT_MRT),
	       !!(info.caps_features & LGPU_FEAT_MSAA_4X),
	       !!(info.caps_features & LGPU_FEAT_HW_BLIT_2D),
	       !!(info.caps_features & LGPU_FEAT_FP64),
	       !!(info.caps_features & LGPU_FEAT_RAY_TRACING));
	printf("  Limits:   MRTs=%u MSAA=%ux Tex2D=%u WG=%u Shared=%uB Tile=%ux%u SLC=%uKB\n",
	       info.limits.max_render_targets, info.limits.max_msaa_samples,
	       info.limits.max_texture_dim_2d, info.limits.max_compute_wg_size,
	       info.limits.max_compute_shared_bytes, info.limits.tile_size_x,
	       info.limits.tile_size_y, info.limits.slc_size_kb);

	if (info.abi_major != 1 || info.fw_state != LGPU_STATE_READY ||
	    info.vendor_id != LGPU_VENDOR_POWERVR) {
		fprintf(stderr, "FAIL: unexpected device info!\n");
		close(fd);
		return 1;
	}
	printf("  [PASS] GET_INFO & feature/limits discovery\n");

	for (uint64_t i = 0; i < 10; i++) {
		struct drm_lgpu_ping ping;
		memset(&ping, 0, sizeof(ping));
		ping.cookie_in = 0xDEADBEEFCAFE0000ULL + i;
		if (ioctl(fd, DRM_IOCTL_LGPU_PING, &ping) != 0) {
			perror("DRM_IOCTL_LGPU_PING");
			close(fd);
			return 1;
		}
		if (ping.cookie_out != ping.cookie_in || ping.status != LGPU_OK) {
			fprintf(stderr, "FAIL: ping %llu mismatch (got 0x%llx exp 0x%llx)\n",
				(unsigned long long)i,
				(unsigned long long)ping.cookie_out,
				(unsigned long long)ping.cookie_in);
			close(fd);
			return 1;
		}
	}
	printf("  [PASS] 10x live MCU PING/PONG round-trips over hardware IRQ\n");

	close(fd);
	printf("=== LIBREGPU LIVE SILICON VERIFICATION: ALL PASSED ===\n");
	return 0;
}
