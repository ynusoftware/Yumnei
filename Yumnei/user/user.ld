ENTRY(_start)
PHDRS { image PT_LOAD FLAGS(7); }
SECTIONS {
  . = 0x40000000;
  .image : { *(.text.start) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) } :image
  /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame) }
}
