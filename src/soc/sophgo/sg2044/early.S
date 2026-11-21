/* SPDX-License-Identifier: GPL-2.0-only */
/* Cache setup from SOPHGO ZSBL, plat/sg2044/early_setup.S. */
#include <arch/encoding.h>
#define CSR_MCOR     0x7c2
#define CSR_MHCR     0x7c1
#define CSR_MCCR2    0x7c3
#define CSR_MHINT    0x7c5
#define CSR_MHINT2   0x7cc
#define CSR_MHINT4   0x7ce
#define CSR_MXSTATUS 0x7c0
#define CSR_MSMPR    0x7f3

.section .text.cache_as_ram, "ax"
.globl cache_as_ram
cache_as_ram:
	csrr	t0, mhartid
	li	t1, CONFIG_MAX_CPUS
	bgeu	t0, t1, 1f
	li	t0, 0x70013
	csrw	CSR_MCOR, t0

	li	t0, 0x11ff
	csrw	CSR_MHCR, t0

	/* Enable L2 cache ECC. */
	li	t0, 0xe249000b
	csrw	CSR_MCCR2, t0

	li	t0, 1
	csrw	CSR_MSMPR, t0

	/* Disable fence broadcasts. */
	li	t0, 0x3fea32c
	csrw	CSR_MHINT, t0

	li	t0, 0x180
	csrw	CSR_MHINT2, t0

	/* Disable DVM transactions outside the cluster. */
	li	t0, 0x20
	csrw	CSR_MHINT4, t0

	/* Enable T-Head extensions and the CLINT. */
	li	t0, 0x438000
	csrw	CSR_MXSTATUS, t0

	fence.i
	fence	iorw, iorw
	ret
1:	wfi
	j	1b
