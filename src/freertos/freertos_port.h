/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : freertos_port.h
Description : FreeRTOS 在本工程里的板级接口：tick、IRQ 分发、断言、入口函数。
History:
***************************************************************************/

#ifndef FREERTOS_PORT_H
#define FREERTOS_PORT_H

#include <stdint.h>

/* FreeRTOSConfig.h 里 configSETUP_TICK_INTERRUPT() / configCLEAR_TICK_INTERRUPT()
 * 指到这两个函数（QEMU 的通用定时器 CNTV，PPI 27） */
void vConfigureTickInterrupt(void);
void vClearTickInterrupt(void);

/* 端口的 FreeRTOS_IRQ_Handler 调用它，参数是 ICCIAR 的值；按中断号查 bsp_gic 的处理函数表 */
void vApplicationIRQHandler(uint32_t ulICCIAR);

/* configASSERT 落到这里：打印文件和行号，以退出码 3 结束 */
void vAssertCalled(const char *pcFile, unsigned long ulLine);

/* 通用定时器的频率 CNTFRQ（Hz） */
uint32_t freertos_timer_hz(void);

/* FREERTOS_ENABLE=1 时的 main：起调度器，测试在任务里跑，不返回 */
int freertos_run(void);

#endif /* FREERTOS_PORT_H */
