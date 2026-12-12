/*
 * Cortex-A7 裸机启动（QEMU virt）。
 * - ARM 状态执行；C 代码编译成 Thumb，由链接器插 veneer 完成 interworking。
 * - 设置 VBAR、开启 VFP/NEON、建立 SVC 栈、清 .bss，然后进 main。
 * - 异常向量：打印现场后以退出码 2 退出，出错不会静默挂死。
 */

    .syntax unified
    .arm
    .fpu neon

#define SVC_MODE_MASKED     0xD3
#define CPACR_CP10_CP11     (0xF << 20)
#define FPEXC_EN            (1 << 30)

    .section .vectors, "a"
    .align 7
.global vectors
vectors:
    b   _start               /* 0x00 Reset */
    b   vector_undef         /* 0x04 Undefined instruction */
    b   vector_swi           /* 0x08 SVC */
    b   vector_pabt          /* 0x0c Prefetch abort */
    b   vector_dabt          /* 0x10 Data abort */
    b   vector_reserved      /* 0x14 Hyp / reserved */
    b   vector_irq           /* 0x18 IRQ */
    b   vector_fiq           /* 0x1c FIQ */

    .section .text.reset, "ax"
.global _start
.type _start, %function
_start:
    cpsid   if

    /* SCTLR：MMU / cache / 分支预测全关（QEMU 不建模 cache） */
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #(1 << 0)      /* M  MMU */
    bic     r0, r0, #(1 << 2)      /* C  D-cache */
    bic     r0, r0, #(1 << 11)     /* Z  branch prediction */
    bic     r0, r0, #(1 << 12)     /* I  I-cache */
    bic     r0, r0, #(1 << 25)     /* EE little-endian */
    mcr     p15, 0, r0, c1, c0, 0
    isb

    ldr     r0, =vectors
    mcr     p15, 0, r0, c12, c0, 0    /* VBAR */

    /* 开启 VFP/NEON：CPACR 放行 cp10/cp11，再置 FPEXC.EN */
    mov     r0, #CPACR_CP10_CP11
    mcr     p15, 0, r0, c1, c0, 2
    isb
    mov     r0, #FPEXC_EN
    vmsr    fpexc, r0

    ldr     sp, =_stack_top

    /* 清 .bss */
    ldr     r0, =_sbss
    ldr     r1, =_ebss
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b

    bl      main
    bl      exit                    /* main 的返回值在 r0 */
2:  wfi
    b       2b
    .size _start, . - _start

    .section .text.exc, "ax"
/* 异常入口。进来时用的是异常模式自己的栈（没初始化过），所以先把现场放进寄存器，
 * 切回 SVC 再调用 C 处理函数：
 *   r0 = 异常号, r1 = LR_mode, r2 = SPSR_mode（被打断程序的 CPSR） */
.macro EXCEPTION_ENTRY name, kind
\name:
    mov     r0, #\kind
    mov     r1, lr
    mrs     r2, spsr
    msr     cpsr_c, #SVC_MODE_MASKED
    b       exception_handler
    .type \name, %function
    .size \name, . - \name
.endm

EXCEPTION_ENTRY vector_undef, 1
EXCEPTION_ENTRY vector_swi, 2
EXCEPTION_ENTRY vector_pabt, 3
EXCEPTION_ENTRY vector_dabt, 4
EXCEPTION_ENTRY vector_reserved, 5
EXCEPTION_ENTRY vector_irq, 6
EXCEPTION_ENTRY vector_fiq, 7
