/*
 * ARM MPS2 AN386 链接脚本（QEMU -M mps2-an386 -cpu cortex-m4）。
 *
 * MPS2 AN386 内存映射：
 *   ZBT SSRAM1 (Code/Flash 视图) : 0x00000000, 4 MB（向量表、.text、.rodata）
 *   ZBT SSRAM2/3 (SRAM 视图)     : 0x20000000, 4 MB（.data、.bss、堆、主栈）
 *
 * 换到真实 384 MHz M4+Codec 芯片时，仅需按芯片 Datasheet 修改 MEMORY 里的
 * FLASH / SRAM 起始地址与长度，以及 STACK_SIZE。
 */

OUTPUT_FORMAT("elf32-littlearm", "elf32-littlearm", "elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(Reset_Handler)

STACK_SIZE = 64K;

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
    SRAM  (rwx) : ORIGIN = 0x20000000, LENGTH = 4M
}

SECTIONS
{
    .vectors :
    {
        . = ALIGN(128);
        KEEP(*(.vectors))
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text.reset)
        *(.text*)
        . = ALIGN(4);
    } > FLASH

    .rodata :
    {
        . = ALIGN(16);
        *(.rodata*)
        . = ALIGN(16);
    } > FLASH

    .ARM.extab :
    {
        *(.ARM.extab*)
    } > FLASH

    .ARM.exidx :
    {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } > FLASH

    _sidata = LOADADDR(.data);

    .data :
    {
        . = ALIGN(16);
        _sdata = .;
        *(.data*)
        . = ALIGN(16);
        _edata = .;
    } > SRAM AT> FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(16);
        _sbss = .;
        __bss_start__ = _sbss;
        *(.bss*)
        *(COMMON)
        . = ALIGN(16);
        _ebss = .;
        __bss_end__ = _ebss;
    } > SRAM

    . = ALIGN(16);
    _end = .;
    PROVIDE(end = .);

    _stack_top = ORIGIN(SRAM) + LENGTH(SRAM);
    _stack_bottom = _stack_top - STACK_SIZE;
    _heap_end = _stack_bottom;

    ASSERT(_end <= _heap_end, "SRAM 溢出：.data/.bss 顶到了栈底")
}
