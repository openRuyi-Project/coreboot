# SPDX-License-Identifier: GPL-2.0-only
ifeq ($(CONFIG_SOC_SOPHGO_SG2044),y)
CPPFLAGS_common += -Isrc/soc/sophgo/sg2044/include
bootblock-y += early.S romstage.c
bootblock-y += boot_device.c memory.c timer.c uart.c
ramstage-y += boot_device.c memory.c timer.c uart.c chip.c pcie.c smbus.c
endif
