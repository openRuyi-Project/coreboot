// SPDX-License-Identifier: GPL-2.0-only

#include <console/uart.h>
#include <soc/addressmap.h>

uintptr_t uart_platform_base(unsigned int idx)
{
	return idx == 0 ? K1_UART0_BASE : 0;
}

unsigned int uart_platform_refclk(void)
{
	/* The first-stage loader leaves UART0 on the slow UART clock. */
	return 14745600;
}
