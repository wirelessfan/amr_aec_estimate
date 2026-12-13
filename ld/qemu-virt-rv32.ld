ENTRY(_start)

MEMORY
{
    RAM (rwx) : ORIGIN = 0x80000000, LENGTH = 64M
}

SECTIONS
{
    .text : {
        *(.text.init.enter)
        *(.text.startup .text.startup.*)
        *(.text .text.*)
    } > RAM

    .rodata : {
        *(.rodata .rodata.* .srodata .srodata.*)
    } > RAM

    .data : ALIGN(8) {
        __data_start = .;
        *(.data .data.*)
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.sdata .sdata.*)
        __data_end = .;
    } > RAM

    __data_source = LOADADDR(.data);
    __data_size   = __data_end - __data_start;

    .bss (NOLOAD) : ALIGN(8) {
        __bss_start = .;
        *(.sbss .sbss.* .bss .bss.* COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } > RAM

    __bss_size   = __bss_end - __bss_start;
    __heap_start = __bss_end;
    __stack      = ORIGIN(RAM) + LENGTH(RAM) - 16;
    __heap_end   = __stack - 256K;
    __heap_size  = __heap_end - __heap_start;

    __tls_base     = __bss_end;
    __tdata_source = __bss_end;
    __tdata_size   = 0;
    __tbss_size    = 0;
    __tls_size     = 0;
}
