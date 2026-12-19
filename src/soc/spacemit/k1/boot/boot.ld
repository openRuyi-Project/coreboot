/* SPDX-License-Identifier: GPL-2.0-only */
OUTPUT_ARCH(riscv)
ENTRY(_start)
PHDRS
{
	code PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
}
SECTIONS
{
	. = 0xc0801000;
	.text : { KEEP(*(.text.start)) *(.text .text.*) } :code
	.rodata : { *(.rodata .rodata.* .srodata .srodata.*) }
	.data : { *(.data .data.* .sdata .sdata.*) } :data
	.bss (NOLOAD) : ALIGN(8) {
		_bss = .;
		*(.bss .bss.* .sbss .sbss.* COMMON)
		. = ALIGN(8);
		_ebss = .;
	}
	ASSERT(_ebss <= 0xc0832000, "SRAM image overlaps the DDR training program")
	/DISCARD/ : { *(.comment .eh_frame .note.*) }
}
