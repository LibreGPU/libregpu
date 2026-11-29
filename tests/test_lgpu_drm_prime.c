/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Live-silicon DRM PRIME / drm_syncobj / desktop-composition UAPI test suite
 * for LibreGPU (libregpu.ko).
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm/drm.h>
#include <libregpu/lgpu_uapi.h>

static int test_get_info_caps(int fd)
{
	struct drm_lgpu_get_info info;
	const uint64_t required_feats =
		LGPU_FEAT_YUV_NV12 |
		LGPU_FEAT_SRGB |
		LGPU_FEAT_ALPHA_BLEND_2D |
		LGPU_FEAT_DAMAGE_CLIP_2D |
		LGPU_FEAT_DMABUF_IMPORT |
		LGPU_FEAT_PRIORITY_QUEUES |
		LGPU_FEAT_MOD_LINEAR |
		LGPU_FEAT_MOD_TILED;
	const uint64_t forbidden_feats =
		LGPU_FEAT_HW_ROTATE_2D |
		LGPU_FEAT_YUV_P010 |
		LGPU_FEAT_FP64;

	memset(&info, 0, sizeof(info));
	if (ioctl(fd, DRM_IOCTL_LGPU_GET_INFO, &info) != 0) {
		perror("DRM_IOCTL_LGPU_GET_INFO");
		return -1;
	}

	printf("  ABI v%u.%u  vendor=%u  fw_state=%u  caps_features=0x%016llx\n",
	       info.abi_major, info.abi_minor, info.vendor_id, info.fw_state,
	       (unsigned long long)info.caps_features);

	if (info.abi_major != 1 || info.fw_state != LGPU_STATE_READY) {
		fprintf(stderr, "  FAIL: unexpected ABI (%u) or fw_state (%u)\n",
			info.abi_major, info.fw_state);
		return -1;
	}

	uint64_t missing = required_feats & ~info.caps_features;
	if (missing != 0) {
		fprintf(stderr, "  FAIL: missing required desktop-comp features: 0x%016llx\n",
			(unsigned long long)missing);
		return -1;
	}

	uint64_t unexpected = forbidden_feats & info.caps_features;
	if (unexpected != 0) {
		fprintf(stderr, "  FAIL: unadvertised features unexpectedly set: 0x%016llx\n",
			(unsigned long long)unexpected);
		return -1;
	}

	printf("  [PASS] T1_GET_INFO_CAPS (required desktop-comp bits=1, unsupported bits=0)\n");
	return 0;
}

static int test_prime_dmabuf_zero_copy(int fd, const char *dev_path)
{
	const size_t bo_size = 65536;
	const size_t nwords = bo_size / sizeof(uint32_t);
	int fd2 = -1;
	int dmabuf_fd = -1;
	uint32_t *map1 = MAP_FAILED;
	uint32_t *map2 = MAP_FAILED;
	uint32_t handle1 = 0;
	uint32_t handle2 = 0;
	int rc = -1;

	struct drm_lgpu_bo_create create = { .size = bo_size, .flags = 0 };
	if (ioctl(fd, DRM_IOCTL_LGPU_BO_CREATE, &create) != 0) {
		perror("DRM_IOCTL_LGPU_BO_CREATE");
		goto out;
	}
	handle1 = create.handle;

	struct drm_lgpu_bo_mmap_offset mmap1 = { .handle = handle1 };
	if (ioctl(fd, DRM_IOCTL_LGPU_BO_MMAP_OFFSET, &mmap1) != 0) {
		perror("DRM_IOCTL_LGPU_BO_MMAP_OFFSET (src)");
		goto out;
	}

	map1 = mmap(NULL, bo_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)mmap1.offset);
	if (map1 == MAP_FAILED) {
		perror("mmap (src)");
		goto out;
	}

	for (size_t i = 0; i < nwords; i++)
		map1[i] = 0xA5000000U ^ (uint32_t)(i * 2654435761U);

	/* Export GEM handle -> dma-buf FD */
	struct drm_prime_handle exp = {
		.handle = handle1,
		.flags = DRM_CLOEXEC | DRM_RDWR,
		.fd = -1,
	};
	if (ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &exp) != 0) {
		perror("DRM_IOCTL_PRIME_HANDLE_TO_FD");
		goto out;
	}
	dmabuf_fd = exp.fd;

	/* Open a second DRM client FD and import dma-buf -> GEM handle */
	fd2 = open(dev_path, O_RDWR);
	if (fd2 < 0) {
		perror("open (second client)");
		goto out;
	}

	struct drm_prime_handle imp = { .fd = dmabuf_fd };
	if (ioctl(fd2, DRM_IOCTL_PRIME_FD_TO_HANDLE, &imp) != 0) {
		perror("DRM_IOCTL_PRIME_FD_TO_HANDLE");
		goto out;
	}
	handle2 = imp.handle;

	struct drm_lgpu_bo_mmap_offset mmap2 = { .handle = handle2 };
	if (ioctl(fd2, DRM_IOCTL_LGPU_BO_MMAP_OFFSET, &mmap2) != 0) {
		perror("DRM_IOCTL_LGPU_BO_MMAP_OFFSET (imported)");
		goto out;
	}

	map2 = mmap(NULL, bo_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, (off_t)mmap2.offset);
	if (map2 == MAP_FAILED) {
		perror("mmap (imported)");
		goto out;
	}

	for (size_t i = 0; i < nwords; i++) {
		uint32_t expected = 0xA5000000U ^ (uint32_t)(i * 2654435761U);
		if (map2[i] != expected) {
			fprintf(stderr, "  FAIL: PRIME mismatch at word %zu: got 0x%08x exp 0x%08x\n",
				i, map2[i], expected);
			goto out;
		}
	}

	/* Mutate through imported mapping and verify zero-copy visibility on exporter */
	map2[0] = 0x5A123456U;
	map2[nwords - 1] = 0xCAFEBABEU;
	__sync_synchronize();

	if (map1[0] != 0x5A123456U || map1[nwords - 1] != 0xCAFEBABEU) {
		fprintf(stderr, "  FAIL: zero-copy writeback mismatch (got 0x%08x / 0x%08x)\n",
			map1[0], map1[nwords - 1]);
		goto out;
	}

	printf("  [PASS] T2_PRIME_DMABUF_ZERO_COPY (64KB BO export + cross-client import + zero-copy)\n");
	rc = 0;

out:
	if (map2 != MAP_FAILED)
		munmap(map2, bo_size);
	if (map1 != MAP_FAILED)
		munmap(map1, bo_size);
	if (handle2 && fd2 >= 0) {
		struct drm_gem_close cl = { .handle = handle2 };
		ioctl(fd2, DRM_IOCTL_GEM_CLOSE, &cl);
	}
	if (handle1) {
		struct drm_gem_close cl = { .handle = handle1 };
		ioctl(fd, DRM_IOCTL_GEM_CLOSE, &cl);
	}
	if (dmabuf_fd >= 0)
		close(dmabuf_fd);
	if (fd2 >= 0)
		close(fd2);
	return rc;
}

static int test_syncobj(int fd)
{
	struct drm_syncobj_create cr = { .flags = 0 };
	if (ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, &cr) != 0) {
		perror("DRM_IOCTL_SYNCOBJ_CREATE (unsignaled)");
		return -1;
	}
	struct drm_syncobj_destroy ds = { .handle = cr.handle };
	if (ioctl(fd, DRM_IOCTL_SYNCOBJ_DESTROY, &ds) != 0) {
		perror("DRM_IOCTL_SYNCOBJ_DESTROY (unsignaled)");
		return -1;
	}

	struct drm_syncobj_create cr_sig = { .flags = DRM_SYNCOBJ_CREATE_SIGNALED };
	if (ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, &cr_sig) != 0) {
		perror("DRM_IOCTL_SYNCOBJ_CREATE (signaled)");
		return -1;
	}
	struct drm_syncobj_destroy ds_sig = { .handle = cr_sig.handle };
	if (ioctl(fd, DRM_IOCTL_SYNCOBJ_DESTROY, &ds_sig) != 0) {
		perror("DRM_IOCTL_SYNCOBJ_DESTROY (signaled)");
		return -1;
	}

	printf("  [PASS] T3_DRM_SYNCOBJ (unsignaled + signaled create/destroy)\n");
	return 0;
}

static int test_ping(int fd)
{
	for (uint64_t i = 0; i < 4; i++) {
		struct drm_lgpu_ping ping;
		memset(&ping, 0, sizeof(ping));
		ping.cookie_in = 0x51A7C0DE00000000ULL | (i + 1);
		if (ioctl(fd, DRM_IOCTL_LGPU_PING, &ping) != 0) {
			perror("DRM_IOCTL_LGPU_PING");
			return -1;
		}
		if (ping.cookie_out != ping.cookie_in || ping.status != LGPU_OK) {
			fprintf(stderr, "  FAIL: ping %llu mismatch (got 0x%llx exp 0x%llx status=%u)\n",
				(unsigned long long)i,
				(unsigned long long)ping.cookie_out,
				(unsigned long long)ping.cookie_in,
				ping.status);
			return -1;
		}
	}

	printf("  [PASS] T4_LGPU_PING (4x MCU round-trip)\n");
	return 0;
}

int main(int argc, char **argv)
{
	const char *dev = (argc > 1) ? argv[1] : "/dev/dri/renderD128";
	int fd = open(dev, O_RDWR);
	if (fd < 0) {
		perror(dev);
		return 1;
	}

	printf("=== LibreGPU DRM PRIME / Syncobj / Desktop-Comp UAPI Suite (%s) ===\n", dev);

	int fails = 0;
	fails += (test_get_info_caps(fd) != 0);
	fails += (test_prime_dmabuf_zero_copy(fd, dev) != 0);
	fails += (test_syncobj(fd) != 0);
	fails += (test_ping(fd) != 0);

	close(fd);
	printf("=== RESULT: %d/4 PASSED (%d FAILED) ===\n", 4 - fails, fails);
	return fails ? 1 : 0;
}
