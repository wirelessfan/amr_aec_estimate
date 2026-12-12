/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : FreeRTOSConfig.h
Description : 本工程的 FreeRTOS 配置。
              以 freertos_bw 的 Projects/t4mod/common/main_entry/FreeRTOSConfig.h 为准，
              只有两类改动：和板子有关的几项按 DEVICE 分开（见下），其余与产品不同的
              地方都标了"产品"。
History:
***************************************************************************/

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

/*
 * Cortex-A7 FreeRTOS 配置。
 */

/* ---- 和板子有关的项。板子由 make DEVICE=qemu_virt|u560 选（mk/device.mk），
 * 对应的宏 DEVICE_QEMU_VIRT / DEVICE_U560 其中一个是 1 ---- */
#if DEVICE_QEMU_VIRT
/* QEMU virt 的 GICv2 模型（设备树里叫 arm,cortex-a15-gic）：分发器在 0x08000000，
 * CPU 接口在分发器 + 0x10000。实现了 8 位优先级（256 级），端口移位为 0。 */
#define configINTERRUPT_CONTROLLER_BASE_ADDRESS         ( 0x08000000UL )
#define configINTERRUPT_CONTROLLER_CPU_INTERFACE_OFFSET ( 0x00010000UL )
#define configUNIQUE_INTERRUPT_PRIORITIES               256
/* 通用定时器 CNTFRQ 读到 0 时的后备值：QEMU virt 是 62.5 MHz */
#define configCPU_CLOCK_HZ                              62500000UL
#elif DEVICE_U560
/* 产品 U560 P1 的 GIC-400，与 t4mod 的 FreeRTOSConfig.h 相同：分发器在 0x65001000，
 * CPU 接口在分发器 + 0x1000。32 级优先级，端口移位为 3。 */
#define configINTERRUPT_CONTROLLER_BASE_ADDRESS         ( 0x65001000UL )
#define configINTERRUPT_CONTROLLER_CPU_INTERFACE_OFFSET ( 0x00001000UL )
#define configUNIQUE_INTERRUPT_PRIORITIES               32
/* 通用定时器 CNTFRQ 没被固件写上时的后备值：U560 是 26 MHz */
#define configCPU_CLOCK_HZ                              26000000UL
#else
#error "DEVICE_QEMU_VIRT or DEVICE_U560 must be 1 (make DEVICE=qemu_virt|u560)"
#endif

/* 可以调 FromISR 接口的中断里优先级最低（数值最大）的那个，必须大于
 * configUNIQUE_INTERRUPT_PRIORITIES / 2。端口按优先级位数移位后写进 GIC：
 * 产品是 32 级配 18，18 << 3 = 0x90；QEMU 是 256 级不移位，写 144（也是 0x90）。
 * 两块板子上 GIC 里的值相同，tick 的 0xF0 和 bsp_gic 的默认优先级也都对得上。 */
#if DEVICE_QEMU_VIRT
#define configMAX_API_CALL_INTERRUPT_PRIORITY         144
#else
#define configMAX_API_CALL_INTERRUPT_PRIORITY         18
#endif

#define configTICK_RATE_HZ                            ( ( TickType_t ) 1000 )

/* 以下与板子无关，按产品的来 */
#define configUSE_PREEMPTION                          1
#define configUSE_IDLE_HOOK                           0     /* 产品为 1（待机处理），本工程没有对应的钩子 */
#define configUSE_TICK_HOOK                           0
#define configUSE_DAEMON_TASK_STARTUP_HOOK            0

#define configUSE_PORT_OPTIMISED_TASK_SELECTION       1
#define configUSE_TICKLESS_IDLE                       0     /* 产品为 1（bw_power 提供休眠），本工程不带 */

#define configMAX_PRIORITIES                          16
#define configMINIMAL_STACK_SIZE                      ( ( unsigned short ) 256 )
#define configTOTAL_HEAP_SIZE                         ( 256 * 1024 )  /* 产品 960 KB，网络等模块也用它；这里只有任务栈和 TCB */
#define configMAX_TASK_NAME_LEN                       16
#define configUSE_16_BIT_TICKS                        0
#define configIDLE_SHOULD_YIELD                       1
#define configUSE_TIME_SLICING                        1

#define configUSE_MUTEXES                             1
#define configUSE_RECURSIVE_MUTEXES                   1
#define configUSE_COUNTING_SEMAPHORES                 1

#define configUSE_TIMERS                              1
#define configTIMER_TASK_PRIORITY                     ( configMAX_PRIORITIES - 1 )
#define configTIMER_QUEUE_LENGTH                      10
#define configTIMER_TASK_STACK_DEPTH                  ( configMINIMAL_STACK_SIZE * 2 )

/* 1：任务默认没有 FPU 上下文，用浮点之前必须先调 vPortTaskUsesFPU()。与产品一致。 */
#define configUSE_TASK_FPU_SUPPORT                    1

#define configUSE_TRACE_FACILITY                      1     /* vTaskList() / uxTaskGetSystemState() 需要；产品的 SystemView 没带 */
#define configGENERATE_RUN_TIME_STATS                 0     /* 产品为 1，计数器取自 U560 的 CNTV；QEMU 下的耗时没有意义 */
#define configUSE_STATS_FORMATTING_FUNCTIONS          1
#define configUSE_MALLOC_FAILED_HOOK                  1

/* 栈溢出检测方法 2：每次任务切换都检查栈水印。vApplicationStackOverflowHook() 在 freertos_hooks.c */
#define configCHECK_FOR_STACK_OVERFLOW                2

#define INCLUDE_vTaskDelay                            1
#define INCLUDE_vTaskDelayUntil                       1
#define INCLUDE_vTaskDelete                           1
#define INCLUDE_vTaskCleanUpResources                 1
#define INCLUDE_vTaskSuspend                          1
#define INCLUDE_eTaskGetState                         1
#define INCLUDE_xQueueGetMutexHolder                  1
#define INCLUDE_xTaskGetIdleTaskHandle                1
#define INCLUDE_xTimerPendFunctionCall                1
#define INCLUDE_uxTaskPriorityGet                    1
#define INCLUDE_uxTaskGetStackHighWaterMark           1
#define INCLUDE_vTaskPrioritySet                      1
#define BLOCKQ_1                                     1

/* tick 用通用定时器的 CNTV，和产品（recovery_hooks.c / bw_power tick.c）一样 */
void vConfigureTickInterrupt(void);
#define configSETUP_TICK_INTERRUPT() vConfigureTickInterrupt()

void vClearTickInterrupt(void);
#define configCLEAR_TICK_INTERRUPT() vClearTickInterrupt()

void vAssertCalled(const char *pcFile, unsigned long ulLine);
#define configASSERT(x) if( ( x ) == 0 ) vAssertCalled( __FILE__, __LINE__ )

/* 每切进一个任务加一次（vTaskSwitchContext）。src/freertos/freertos_app.c 用它证明同优先级
 * 的任务真的在轮转。产品的 SystemView 没带，trace 钩子只留这一个最简单的。 */
extern volatile uint32_t ulTaskSwitchIns;
#define traceTASK_SWITCHED_IN() ( ulTaskSwitchIns++ )

#endif /* FREERTOS_CONFIG_H */
