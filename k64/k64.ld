/* Linker script for the 64-bit XIE kernel: image at 0x210000 (like the 32-bit one), BSS at 0x100000, entry code first. */
ENTRY(entry32)
SECTIONS
{
  . = 0x210000;
  .text : { *(.text.entry) *(.text .text.*) }
  etext = .;
  .rodata : { *(.rodata .rodata.*) }
  .data : { *(.data .data.*) *(.init_array) *(.ctors) *(.data.rel.ro*) }
  .bss 0x100000 : { __bss_start = .; *(.bss .bss.* COMMON) _end = .; }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gcc_except_table*) }
}
