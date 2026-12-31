/* Flat SMOD image. The loader zeros the bytes after __smod_bss. */
SECTIONS {
  . = 0;
  .image : ALIGN(4) {
    *(.text .text.*)
    *(.rodata .rodata.*)
    *(.data .data.*)
    . = ALIGN(4);
  }
  __smod_bss = .;
  .bss (NOLOAD) : ALIGN(4) { *(.bss .bss.* COMMON) . = ALIGN(4); }
  /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .note* .eh_frame*) }
}
