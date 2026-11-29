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

.PHONY: all firmware test clean

all: firmware

firmware:
	$(MAKE) -C firmware/powervr/rogue_mips/build all-targets

$(TEST_BIN): $(TEST_SRCS) include/libregpu/lgpu_abi.h firmware/common/lgpu_core.h
	$(HOSTCC) $(HOST_CFLAGS) $(TEST_SRCS) -o $@

$(COMP_TEST_BIN): $(COMP_TEST_SRCS) include/libregpu/lgpu_abi.h firmware/common/lgpu_core.h
	$(HOSTCC) $(HOST_CFLAGS) $(COMP_TEST_SRCS) -o $@

test: firmware $(TEST_BIN) $(COMP_TEST_BIN)
	./$(TEST_BIN)
	./$(COMP_TEST_BIN)

clean:
	$(MAKE) -C firmware/powervr/rogue_mips/build clean
	rm -f $(TEST_BIN) $(COMP_TEST_BIN)
