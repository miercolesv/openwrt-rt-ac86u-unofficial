/* The gap between the ROM patches and their table: zero in the file, and given
 * to the memory pool at start, which build.py turns off. */
SECTIONS
{
	. = 0x203090;
	.wpa3 : { *(.text .text.*) *(.rodata .rodata.*) *(.data .data.*) *(.bss .bss.* COMMON) . = ALIGN(4); }
	/DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .note* .ARM.attributes) }
}
ASSERT(SIZEOF(.wpa3) <= 0x204000 - 0x203090, "does not fit into the gap")
