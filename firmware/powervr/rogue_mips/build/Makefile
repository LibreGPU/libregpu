# SPDX-License-Identifier: GPL-2.0-only OR MIT
#
# Build system for LibreGPU vendor-neutral PowerVR Rogue MIPS firmware.

ROOT_DIR    := ../../../..
VERSION_STR := $(strip $(shell cat $(ROOT_DIR)/VERSION 2>/dev/null || echo 1.0.0))
VER_PARTS   := $(subst ., ,$(VERSION_STR))
VER_MAJOR   := $(word 1,$(VER_PARTS))
VER_MINOR   := $(word 2,$(VER_PARTS))
VER_PATCH   := $(word 3,$(VER_PARTS))

TARGET      ?= 36.56.104.183
TGT_DIR     := ../targets
ALL_TARGETS := $(basename $(notdir $(wildcard $(TGT_DIR)/*.mk)))

include $(TGT_DIR)/$(TARGET).mk

CC      := mipsel-linux-gnu-gcc
LD      := mipsel-linux-gnu-ld
OBJCOPY := mipsel-linux-gnu-objcopy
HOSTCC  := gcc

INC_DIR := ../../../../include
COM_DIR := ../../../common
SRC_DIR := ../src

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
	-O2 \
	-Wall \
	-Wextra \
	-Werror \
	-ffunction-sections \
	-fdata-sections \
	$(REPRO_FLAGS) \
	-DLGPU_VERSION_MAJOR=$(VER_MAJOR)U \
	-DLGPU_VERSION_MINOR=$(VER_MINOR)U \
	-DLGPU_VERSION_PATCH=$(VER_PATCH)U \
	-I$(INC_DIR) \
	-I$(COM_DIR) \
	-I$(SRC_DIR) \
	$(TARGET_CFLAGS)

CFLAGS  := -std=c11 $(COMMON_FLAGS)
ASFLAGS := $(COMMON_FLAGS)
LDFLAGS := -EL -nostdlib --gc-sections --build-id=none -T lgpu_rogue_mips.ld

OBJS := pvr_boot.o lgpu_core.o pvr_backend.o pvr_hw_init.o pvr_engines.o pvr_hwr_irq.o pvr_main.o
ELF  := $(TARGET_ELF)
BIN  := $(basename $(TARGET_ELF)).bin

.PHONY: all all-targets clean

all: $(ELF) $(BIN)

all-targets:
	@for t in $(ALL_TARGETS); do \
		$(MAKE) TARGET=$$t all || exit 1; \
	done

pvr_boot.o: $(SRC_DIR)/pvr_boot.S
	$(CC) $(ASFLAGS) -c $< -o $@

lgpu_core.o: $(COM_DIR)/lgpu_core.c $(COM_DIR)/lgpu_core.h $(INC_DIR)/libregpu/lgpu_abi.h
	$(CC) $(CFLAGS) -c $< -o $@

pvr_backend.o: $(SRC_DIR)/pvr_backend.c $(SRC_DIR)/pvr_backend.h $(SRC_DIR)/pvr_regs.h $(COM_DIR)/lgpu_core.h
	$(CC) $(CFLAGS) -c $< -o $@

pvr_hw_init.o: $(SRC_DIR)/pvr_hw_init.c $(SRC_DIR)/pvr_hw_init.h $(SRC_DIR)/pvr_regs.h
	$(CC) $(CFLAGS) -c $< -o $@

pvr_engines.o: $(SRC_DIR)/pvr_engines.c $(SRC_DIR)/pvr_engines.h $(SRC_DIR)/pvr_regs.h
	$(CC) $(CFLAGS) -c $< -o $@

pvr_hwr_irq.o: $(SRC_DIR)/pvr_hwr_irq.c $(SRC_DIR)/pvr_hwr_irq.h $(SRC_DIR)/pvr_regs.h
	$(CC) $(CFLAGS) -c $< -o $@

pvr_main.o: $(SRC_DIR)/pvr_main.c $(SRC_DIR)/pvr_backend.h $(SRC_DIR)/pvr_regs.h $(COM_DIR)/lgpu_core.h
	$(CC) $(CFLAGS) -c $< -o $@

$(ELF): $(OBJS) lgpu_rogue_mips.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

$(BIN): $(ELF)
	$(OBJCOPY) -O binary $< $@

clean:
	rm -f $(OBJS) libregpu_rogue_*.elf libregpu_rogue_*.bin
