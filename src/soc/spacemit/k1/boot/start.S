/* SPDX-License-Identifier: GPL-2.0-only */

.section .text.start, "ax"
.globl _start
_start:
	csrw	mie, zero
	csrci	mstatus, 8
	csrr	a0, mhartid
	bnez	a0, park
	li	sp, 0xc0840000
	la	t0, trap
	csrw	mtvec, t0
	la	t0, _bss
	la	t1, _ebss
1:
	bgeu	t0, t1, 2f
	sd	zero, 0(t0)
	addi	t0, t0, 8
	j	1b
2:
	/* Enable X60 caches and snooping before DDR training. */
	csrsi	0x7c0, 3
	csrsi	0x7f0, 1
	fence	iorw, iorw
	fence.i
	call	k1_boot
park:
	wfi
	j	park

.balign 4
trap:
	csrr	a0, mcause
	csrr	a1, mepc
	csrr	a2, mtval
	call	k1_trap
	j	park
