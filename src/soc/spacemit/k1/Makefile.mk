# SPDX-License-Identifier: GPL-2.0-only
ifeq ($(CONFIG_SOC_SPACEMIT_K1),y)

CPPFLAGS_common += -I$(src)/soc/spacemit/k1/include

bootblock-y += entry.S romstage.c
bootblock-y += boot_device.c timer.c uart.c
ramstage-y += boot_device.c timer.c uart.c chip.c

endif
