/* SPDX-License-Identifier: GPL-2.0-only */

.section .text.cache_as_ram, "ax", %progbits
.globl cache_as_ram
cache_as_ram:
	csrw	mie, zero
	csrr	t0, mhartid
	bnez	t0, 2f

	/* The ROM image supplies file bytes only. Clear BSS before C entry. */
	la	t0, _bss
	la	t1, _ebss
1:
	bgeu	t0, t1, 3f
	sd	zero, 0(t0)
	addi	t0, t0, 8
	j	1b
2:
	wfi
	j	2b
3:
	ret
