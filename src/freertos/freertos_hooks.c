/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : freertos_hooks.c
Description : FreeRTOS 的 tick 中断、IRQ 分发和钩子函数。
              照搬 freertos_bw 的 recovery_hooks.c，只去掉了 U560 的 MMU/cache
              和串口部分，两块板子通用。tick 是通用定时器的 CNTV（PPI 27），
              中断经 bsp_gic 的处理函数表分发。
History:
***************************************************************************/

#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"
#include "bsp_gic.h"

#include "freertos_port.h"

extern void FreeRTOS_Tick_Handler(void);

/* 通用定时器 CNTV 的 PPI 号是 27（QEMU virt 和 U560 相同）。tick 用最低优先级 0xF0，与产品一致 */
#define GTIMER_VIRTUAL_PPI_ID 27U
#define TICK_INT_PRIORITY     0xF0U

static uint32_t s_tick_counts;

/* 任务切换计数，FreeRTOSConfig.h 的 traceTASK_SWITCHED_IN() 往这里加 */
volatile uint32_t ulTaskSwitchIns;

static uint32_t read_cntfrq(void)
{
    uint32_t v;

    __asm__ volatile("mrc p15, 0, %0, c14, c0, 0" : "=r"(v));
    return v;
}

static void write_cntv_tval(uint32_t v)
{
    __asm__ volatile("mcr p15, 0, %0, c14, c3, 0" : : "r"(v) : "memory");
}

static void write_cntv_ctl(uint32_t v)
{
    __asm__ volatile("mcr p15, 0, %0, c14, c3, 1" : : "r"(v) : "memory");
}

uint32_t freertos_timer_hz(void)
{
    uint32_t freq = read_cntfrq();

    return (freq != 0U) ? freq : configCPU_CLOCK_HZ;
}

void vConfigureTickInterrupt(void)
{
    uint32_t freq = read_cntfrq();

    if (freq == 0U) {
        freq = configCPU_CLOCK_HZ;
    }
    s_tick_counts = freq / configTICK_RATE_HZ;
    if (s_tick_counts == 0U) {
        s_tick_counts = 1U;
    }

    bsp_gic_register_handler(GTIMER_VIRTUAL_PPI_ID, FreeRTOS_Tick_Handler);
    bsp_gic_set_priority_trigger(GTIMER_VIRTUAL_PPI_ID, TICK_INT_PRIORITY, 0U);
    bsp_gic_enable(GTIMER_VIRTUAL_PPI_ID);
    write_cntv_ctl(0U);
    write_cntv_tval(s_tick_counts);
    write_cntv_ctl(1U);
    __asm__ volatile("isb");
}

void vClearTickInterrupt(void)
{
    write_cntv_tval(s_tick_counts);
    __asm__ volatile("isb");
}

void vApplicationIRQHandler(uint32_t ulICCIAR)
{
    uint32_t int_id = ulICCIAR & 0x3FFU;
    bsp_isr_t isr;

    if (int_id == 1023U) {
        return;
    }

    __asm__ volatile("cpsie i" : : : "memory");
    isr = bsp_gic_get_handler(int_id);
    if (isr != 0) {
        isr();
    }
}

/* 产品里是打印后原地死循环等看门狗；这里是 QEMU 评估工程，带非 0 退出码结束，
 * make 马上失败，不用等 QEMU_TIMEOUT。 */
void vAssertCalled(const char *pcFile, unsigned long ulLine)
{
    taskDISABLE_INTERRUPTS();
    printf("\r\n[freertos] assert: %s:%lu\r\n", pcFile, ulLine);
    fflush(stdout);
    exit(3);
}

void vApplicationMallocFailedHook(void)
{
    vAssertCalled("pvPortMalloc", 0);
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    printf("\r\n[freertos] stack overflow in task \"%s\"\r\n", name);
    vAssertCalled("stack", 0);
}
