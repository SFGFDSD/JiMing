OUTPUT_FORMAT(elf64-x86-64)
ENTRY(start)
SECTIONS {
 . = 0xffffffff80100000;
 .text : { *(.entry) *(.text*) }
 .rodata ALIGN(4096) : { *(.rodata*) }
 .data ALIGN(4096) : { *(.data*) }
 .bss ALIGN(4096) (NOLOAD) : { bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4096); bss_end = .; }
 /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}
