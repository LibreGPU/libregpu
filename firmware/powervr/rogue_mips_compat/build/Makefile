# SPDX-License-Identifier: GPL-2.0-only OR MIT
#
# Build system for LibreGPU PowerVR Rogue MIPS firmware.
# Usage:
#   make                          # Build default target (36.56.104.183)
#   make TARGET=36.56.104.183     # Build specific BVNC target
#   make all-targets              # Build all targets in ../targets/*.mk
#   make test                     # Build and run all host unit tests

ROOT_DIR    := ../../../..
VERSION_STR := $(strip $(shell cat $(ROOT_DIR)/VERSION 2>/dev/null || echo 1.0.0))
VER_PARTS   := $(subst ., ,$(VERSION_STR))
VER_MAJOR   := $(word 1,$(VER_PARTS))
VER_MINOR   := $(word 2,$(VER_PARTS))
VER_PATCH   := $(word 3,$(VER_PARTS))
FW_BUILD    ?= $(shell expr $(VER_MAJOR) \* 10000 + $(VER_MINOR) \* 100 + $(VER_PATCH))

TARGET  ?= 36.56.104.183
TGT_DIR := ../targets
ALL_TARGETS := $(basename $(notdir $(wildcard $(TGT_DIR)/*.mk)))

include $(TGT_DIR)/$(TARGET).mk

CC      := mipsel-linux-gnu-gcc
LD      := mipsel-linux-gnu-ld
HOSTCC  := gcc
PYTHON  := python3
PYTEST  := pytest

SRC_DIR := ../src
TST_DIR := ../tests

REPRO_FLAGS := \
	-fno-ident \
	-ffile-prefix-map=$(abspath $(ROOT_DIR))=. \
	-frandom-seed=libregpu

COMMON_FLAGS := \
	-march=mips32r2 \
	-mmicromips \
	-EL \
	-mabi=32 \
	-msoft-float \
	-ffreestanding \
	-nostdlib \
	-fno-builtin \
	-fno-pic \
	-mno-abicalls \
	-G 0 \
	-Os \
	-Wall \
	-Wextra \
	-Werror \
	-ffunction-sections \
	-fdata-sections \
	$(REPRO_FLAGS) \
	$(TARGET_CFLAGS)

CFLAGS      := -std=c11 $(COMMON_FLAGS)
CFLAGS_HOT  := -std=c11 $(filter-out -Os,$(COMMON_FLAGS)) -O2
ASFLAGS     := $(COMMON_FLAGS)
LDFLAGS     := -EL -nostdlib --gc-sections --build-id=none -T open_rgx_fw.ld
HOST_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -DFW_HOST_TEST $(TARGET_CFLAGS) -I$(SRC_DIR)

OBJS := boot.o exceptions.o fast_ops.o tlb.o irq.o kccb.o mmu_bif.o power_hwr.o cdm.o render.o sched.o init.o main.o
ELF  := open_rgx_fw.elf
FW   := $(TARGET_FW)

HOST_TEST_01      := test_01_boot_and_init
HOST_TEST_01_SRCS := $(TST_DIR)/test_01_boot_and_init.c $(SRC_DIR)/tlb.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c $(SRC_DIR)/init.c

HOST_TEST_02      := test_02_kccb_and_irq
HOST_TEST_02_SRCS := $(TST_DIR)/test_02_kccb_and_irq.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c

HOST_TEST_03      := test_03_mmu_and_bif
HOST_TEST_03_SRCS := $(TST_DIR)/test_03_mmu_and_bif.c $(SRC_DIR)/mmu_bif.c $(SRC_DIR)/tlb.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c

HOST_TEST_04      := test_04_power_and_hwr
HOST_TEST_04_SRCS := $(TST_DIR)/test_04_power_and_hwr.c $(SRC_DIR)/power_hwr.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c

HOST_TEST_05      := test_05_cdm_compute
HOST_TEST_05_SRCS := $(TST_DIR)/test_05_cdm_compute.c $(SRC_DIR)/cdm.c $(SRC_DIR)/mmu_bif.c $(SRC_DIR)/tlb.c $(SRC_DIR)/power_hwr.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c

HOST_TEST_06      := test_06_geom_frag_render
HOST_TEST_06_SRCS := $(TST_DIR)/test_06_geom_frag_render.c $(SRC_DIR)/sched.c $(SRC_DIR)/render.c $(SRC_DIR)/cdm.c $(SRC_DIR)/mmu_bif.c $(SRC_DIR)/tlb.c $(SRC_DIR)/power_hwr.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c

HOST_TEST_07      := test_07_multi_context_scheduling
HOST_TEST_07_SRCS := $(TST_DIR)/test_07_multi_context_scheduling.c $(SRC_DIR)/sched.c $(SRC_DIR)/render.c $(SRC_DIR)/cdm.c $(SRC_DIR)/mmu_bif.c $(SRC_DIR)/tlb.c $(SRC_DIR)/power_hwr.c $(SRC_DIR)/irq.c $(SRC_DIR)/kccb.c

.PHONY: all all-targets test clean

all: $(FW)

all-targets:
	@for t in $(ALL_TARGETS); do \
		$(MAKE) TARGET=$$t all || exit 1; \
	done

boot.o: $(SRC_DIR)/boot.S
	$(CC) $(ASFLAGS) -c $< -o $@

exceptions.o: $(SRC_DIR)/exceptions.S
	$(CC) $(ASFLAGS) -c $< -o $@

fast_ops.o: $(SRC_DIR)/fast_ops.S
	$(CC) $(ASFLAGS) -c $< -o $@

tlb.o: $(SRC_DIR)/tlb.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS) -c $< -o $@

irq.o: $(SRC_DIR)/irq.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS_HOT) -c $< -o $@

kccb.o: $(SRC_DIR)/kccb.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS_HOT) -c $< -o $@

mmu_bif.o: $(SRC_DIR)/mmu_bif.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS_HOT) -c $< -o $@

power_hwr.o: $(SRC_DIR)/power_hwr.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS) -c $< -o $@

cdm.o: $(SRC_DIR)/cdm.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS_HOT) -c $< -o $@

render.o: $(SRC_DIR)/render.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS_HOT) -c $< -o $@

sched.o: $(SRC_DIR)/sched.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS_HOT) -c $< -o $@

init.o: $(SRC_DIR)/init.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS) -c $< -o $@

main.o: $(SRC_DIR)/main.c $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(CC) $(CFLAGS) -c $< -o $@

$(ELF): $(OBJS) open_rgx_fw.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

$(FW): $(ELF) pack_v3_fw.py
	$(PYTHON) pack_v3_fw.py $(TARGET_PACK_FLAGS) --build $(FW_BUILD) $(ELF) $@

$(HOST_TEST_01): $(HOST_TEST_01_SRCS) $(TST_DIR)/mock_hw.h $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_01_SRCS) -o $@

$(HOST_TEST_02): $(HOST_TEST_02_SRCS) $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_02_SRCS) -o $@

$(HOST_TEST_03): $(HOST_TEST_03_SRCS) $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_03_SRCS) -o $@

$(HOST_TEST_04): $(HOST_TEST_04_SRCS) $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_04_SRCS) -o $@

$(HOST_TEST_05): $(HOST_TEST_05_SRCS) $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_05_SRCS) -o $@

$(HOST_TEST_06): $(HOST_TEST_06_SRCS) $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_06_SRCS) -o $@

$(HOST_TEST_07): $(HOST_TEST_07_SRCS) $(SRC_DIR)/fw_abi.h $(SRC_DIR)/mmio.h
	$(HOSTCC) $(HOST_CFLAGS) $(HOST_TEST_07_SRCS) -o $@

test: all $(HOST_TEST_01) $(HOST_TEST_02) $(HOST_TEST_03) $(HOST_TEST_04) $(HOST_TEST_05) $(HOST_TEST_06) $(HOST_TEST_07)
	$(PYTEST) -v $(TST_DIR)/test_00_v3_format.py
	./$(HOST_TEST_01)
	./$(HOST_TEST_02)
	./$(HOST_TEST_03)
	./$(HOST_TEST_04)
	./$(HOST_TEST_05)
	./$(HOST_TEST_06)
	./$(HOST_TEST_07)

clean:
	rm -f $(OBJS) $(ELF) rogue_*_v1.fw $(HOST_TEST_01) $(HOST_TEST_02) $(HOST_TEST_03) $(HOST_TEST_04) $(HOST_TEST_05) $(HOST_TEST_06) $(HOST_TEST_07)
