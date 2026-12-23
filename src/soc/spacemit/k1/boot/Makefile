# SPDX-License-Identifier: GPL-2.0-only
CROSS_COMPILE ?= riscv64-linux-gnu-
CC := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy
OUT ?= build
CFLAGS := -Os -march=rv64gc_zicsr_zifencei -mabi=lp64 -mcmodel=medany \
	-ffreestanding -nostdlib -static -fno-pie -fno-stack-protector \
	-mno-relax -ffunction-sections -fdata-sections -Wall -Wextra -Werror
SOURCES := start.S boot.c power.c dram/dram.c mmc.c qspi.c

$(OUT)/loader.bin: $(OUT)/loader.elf
	$(OBJCOPY) -O binary $< $@

$(OUT)/loader.elf: $(SOURCES) boot.ld ../include/soc/boot_settings.h $(OUT)/k1_training.h
	$(CC) $(CFLAGS) -I$(OUT) -I../include -Wl,--build-id=none,--gc-sections -T boot.ld $(SOURCES) -o $@
