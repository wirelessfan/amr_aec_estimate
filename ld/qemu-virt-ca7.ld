/*
 * QEMU virt 链接脚本（Cortex-A7）。
 *
 * virt 的 RAM 从 0x40000000 起，ELF 由 qemu-system-arm -kernel 直接加载进 RAM 执行，
 * 所以 .data 的加载地址与运行地址相同（不需要搬运），.bss 由 startup.S 清零。
 * 换到真实芯片时改 MEMORY，并给 .data 指定 > AT> ROM。
 */

OUTPUT_FORMAT("elf32-littlearm", "elf32-littlearm", "elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(_start)

/* RAM 长度要不大于 QEMU 的 -m（Makefile 里 QEMU_MEMORY，默认 64M） */
STACK_SIZE = 64K;

MEMORY
{
    RAM (rwx) : ORIGIN = 0x40000000, LENGTH = 64M
}

SECTIONS
{
    .vectors :
    {
        . = ALIGN(128);         /* VBAR 只认 [31:5]，低 5 位不参与译码 */
        KEEP(*(.vectors))
    } > RAM

    .text :
    {
        . = ALIGN(4);
        *(.text.reset)
        *(.text*)
        . = ALIGN(4);
    } > RAM

    /* 常量单独成段（不可执行），objdump -d 不会把它当代码反汇编 */
    .rodata :
    {
        . = ALIGN(16);
        *(.rodata*)
        . = ALIGN(16);
    } > RAM

    .ARM.extab :
    {
        *(.ARM.extab*)
    } > RAM

    .ARM.exidx :
    {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } > RAM

    .data :
    {
        . = ALIGN(16);
        _sdata = .;
        *(.data*)
        . = ALIGN(16);
        _edata = .;
    } > RAM

    _sidata = LOADADDR(.data);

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
    } > RAM

    . = ALIGN(16);
    _end = .;
    PROVIDE(end = .);

    /* 栈放在 RAM 顶部，_end 到 _stack_bottom 之间整个给 _sbrk 当堆 */
    _stack_top = ORIGIN(RAM) + LENGTH(RAM);
    _stack_bottom = _stack_top - STACK_SIZE;

    ASSERT(_end <= _stack_bottom, "RAM 溢出：.data/.bss 顶到了栈底")
}
