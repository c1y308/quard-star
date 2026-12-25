OUTPUT_ARCH(riscv)
ENTRY(_start)
MEMORY {
    image (rx) : ORIGIN = 0xb0000000, LENGTH = 1M
    ram (rw)   : ORIGIN = 0xb0100000, LENGTH = 6M
}
SECTIONS {
    .text : {
        KEEP(*(.init))
        *(.text .text.*)
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(8);
    } > image
    .data : ALIGN(8) {
        _data = .;
        __global_pointer$ = . + 0x800;
        *(.data .data.* .sdata .sdata.*)
        . = ALIGN(8);
        _edata = .;
    } > ram AT> image
    _data_lma = LOADADDR(.data);
    .bss (NOLOAD) : ALIGN(16) {
        _bss = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(16);
        _ebss = .;
        . += 16K;
        _stack_top = .;
    } > ram
}
