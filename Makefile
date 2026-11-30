# SPDX-License-Identifier: GPL-3.0-or-later
#
# Top-level Makefile for LibreGPU (vendor-neutral control-plane ABI + firmware + tests).

HOSTCC := gcc
HOST_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -DLGPU_HOST_TEST \
	-Iinclude -Ifirmware/common -Ifirmware/powervr/rogue_mips/src

TEST_BIN  := tests/test_lgpu_core
TEST_SRCS := \
	tests/test_lgpu_core.c \
	firmware/common/lgpu_core.c \
	firmware/powervr/rogue_mips/src/pvr_backend.c

COMP_TEST_BIN  := tests/test_lgpu_compositor
COMP_TEST_SRCS := \
	tests/test_lgpu_compositor.c \
	firmware/common/lgpu_core.c \
	firmware/powervr/rogue_mips/src/pvr_backend.c

ENG_TEST_BIN  := tests/test_pvr_engines
ENG_TEST_SRCS := \
	tests/test_pvr_engines.c \
	firmware/powervr/rogue_mips/src/pvr_hw_init.c \
	firmware/powervr/rogue_mips/src/pvr_engines.c

HWR_TEST_BIN  := tests/test_pvr_hwr_telemetry
HWR_TEST_SRCS := \
	tests/test_pvr_hwr_telemetry.c \
	firmware/powervr/rogue_mips/src/pvr_hwr_irq.c

.PHONY: all firmware firmware-neutral firmware-compat test dist verify-repro version clean

all: firmware

firmware: firmware-neutral firmware-compat

firmware-neutral:
	$(MAKE) -C firmware/powervr/rogue_mips/build all-targets

firmware-compat:
	$(MAKE) -C firmware/powervr/rogue_mips_compat/build all-targets

$(TEST_BIN): $(TEST_SRCS) include/libregpu/lgpu_abi.h firmware/common/lgpu_core.h
	$(HOSTCC) $(HOST_CFLAGS) $(TEST_SRCS) -o $@

$(COMP_TEST_BIN): $(COMP_TEST_SRCS) include/libregpu/lgpu_abi.h firmware/common/lgpu_core.h
	$(HOSTCC) $(HOST_CFLAGS) $(COMP_TEST_SRCS) -o $@

$(ENG_TEST_BIN): $(ENG_TEST_SRCS) firmware/powervr/rogue_mips/src/pvr_engines.h firmware/powervr/rogue_mips/src/pvr_hw_init.h
	$(HOSTCC) $(HOST_CFLAGS) $(ENG_TEST_SRCS) -o $@

$(HWR_TEST_BIN): $(HWR_TEST_SRCS) firmware/powervr/rogue_mips/src/pvr_hwr_irq.h
	$(HOSTCC) $(HOST_CFLAGS) $(HWR_TEST_SRCS) -o $@

test: firmware $(TEST_BIN) $(COMP_TEST_BIN) $(ENG_TEST_BIN) $(HWR_TEST_BIN)
	./$(TEST_BIN)
	./$(COMP_TEST_BIN)
	./$(ENG_TEST_BIN)
	./$(HWR_TEST_BIN)
	$(MAKE) -C firmware/powervr/rogue_mips_compat/build test

dist:
	./scripts/make_dist.sh

verify-repro:
	./scripts/verify_repro.sh

version:
	@cat VERSION

clean:
	$(MAKE) -C firmware/powervr/rogue_mips/build clean
	$(MAKE) -C firmware/powervr/rogue_mips_compat/build clean
	rm -rf dist $(TEST_BIN) $(COMP_TEST_BIN) $(ENG_TEST_BIN) $(HWR_TEST_BIN)
