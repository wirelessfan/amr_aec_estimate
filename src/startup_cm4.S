/*
 * Cortex-M4 裸机启动（QEMU mps2-an386，全 Thumb-2 + FPv4-SP-D16）。
 * - 0x00000000 处放置标准 ARMv7E-M 向量表（初始 MSP + Reset + 系统异常）。
 * - 使能 SCB->CPACR 的 CP10/CP11（单精度硬件 FPU），搬运 .data、清 .bss，进 main。
 * - 异常入口调用 exception_handler(kind, lr, xpsr) 并以退出码 2 退出。
 */

    .syntax unified
    .cpu cortex-m4
    .thumb

#define SCB_CPACR_ADDR      0xE000ED88
#define CPACR_CP10_CP11     (0xF << 20)

    .section .vectors, "a"
    .align 7
.global vectors
vectors:
    .word   _stack_top              /* 0x00 Initial MSP */
    .word   Reset_Handler           /* 0x04 Reset */
    .word   NMI_Handler             /* 0x08 NMI */
    .word   HardFault_Handler       /* 0x0C HardFault */
    .word   MemManage_Handler       /* 0x10 MemManage */
    .word   BusFault_Handler        /* 0x14 BusFault */
    .word   UsageFault_Handler      /* 0x18 UsageFault */
    .word   0                       /* 0x1C Reserved */
    .word   0                       /* 0x20 Reserved */
    .word   0                       /* 0x24 Reserved */
    .word   0                       /* 0x28 Reserved */
    .word   SVC_Handler             /* 0x2C SVCall */
    .word   DebugMon_Handler        /* 0x30 DebugMonitor */
    .word   0                       /* 0x34 Reserved */
    .word   PendSV_Handler          /* 0x38 PendSV */
    .word   SysTick_Handler         /* 0x3C SysTick */

    .section .text.reset, "ax"
.global Reset_Handler
.thumb_func
.type Reset_Handler, %function
Reset_Handler:
    cpsid   i

    /* 使能 FPv4-SP 单精度 FPU：SCB->CPACR[23:20] = 0b1111 */
    ldr     r0, =SCB_CPACR_ADDR
    ldr     r1, [r0]
    orr     r1, r1, #CPACR_CP10_CP11
    str     r1, [r0]
    dsb
    isb

    /* 搬运 .data（FLASH -> SRAM） */
    ldr     r0, =_sdata
    ldr     r1, =_edata
    ldr     r2, =_sidata
    cmp     r0, r2
    beq     2f
1:  cmp     r0, r1
    bhs     2f
    ldr     r3, [r2], #4
    str     r3, [r0], #4
    b       1b
2:

    /* 清 .bss */
    ldr     r0, =_sbss
    ldr     r1, =_ebss
    movs    r2, #0
3:  cmp     r0, r1
    bhs     4f
    str     r2, [r0], #4
    b       3b
4:

    cpsie   i
    bl      main
    bl      exit
5:  wfi
    b       5b
    .size Reset_Handler, . - Reset_Handler

    .section .text.exc, "ax"
.macro CM4_FAULT_ENTRY name, kind
.global \name
.thumb_func
.type \name, %function
\name:
    movs    r0, #\kind
    mov     r1, lr
    mrs     r2, xpsr
    b       exception_handler
    .size \name, . - \name
.endm

CM4_FAULT_ENTRY NMI_Handler,        1
CM4_FAULT_ENTRY HardFault_Handler,  2
CM4_FAULT_ENTRY MemManage_Handler,  3
CM4_FAULT_ENTRY BusFault_Handler,   4
CM4_FAULT_ENTRY UsageFault_Handler, 5
CM4_FAULT_ENTRY SVC_Handler,        6
CM4_FAULT_ENTRY DebugMon_Handler,   7
CM4_FAULT_ENTRY PendSV_Handler,     8
CM4_FAULT_ENTRY SysTick_Handler,    9
