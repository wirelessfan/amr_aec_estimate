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

    /* SVC 栈放在 RAM 顶部，main 和中断处理共用 */
    _stack_top = ORIGIN(RAM) + LENGTH(RAM);
    _stack_bottom = _stack_top - STACK_SIZE;

    /* 其它特权模式的栈，依次排在 SVC 栈底下。IRQ 栈是 FreeRTOS 的 IRQ 入口要用的
     * （FREERTOS_ENABLE=1），FIQ / ABT / UND 备用。 */
    IRQ_STACK_SIZE = 4K;
    FIQ_STACK_SIZE = 1K;
    ABT_STACK_SIZE = 1K;
    UND_STACK_SIZE = 1K;

    _irq_stack_top = _stack_bottom;
    _irq_stack_bottom = _irq_stack_top - IRQ_STACK_SIZE;
    _fiq_stack_top = _irq_stack_bottom;
    _fiq_stack_bottom = _fiq_stack_top - FIQ_STACK_SIZE;
    _abt_stack_top = _fiq_stack_bottom;
    _abt_stack_bottom = _abt_stack_top - ABT_STACK_SIZE;
    _und_stack_top = _abt_stack_bottom;
    _und_stack_bottom = _und_stack_top - UND_STACK_SIZE;

    /* _end 到 _heap_end 之间整个给 _sbrk（newlib 的 malloc）当堆。
     * FreeRTOS 的堆（pvPortMalloc）是另一块静态数组，在 .bss 里。 */
    _heap_end = _und_stack_bottom;

    ASSERT(_end <= _heap_end, "RAM 溢出：.data/.bss 顶到了栈底")
}
