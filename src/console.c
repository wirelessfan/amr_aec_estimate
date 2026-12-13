#if !defined(__riscv)
/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : console.c
Description : QEMU virt 串口（PL011 UART0）输出。
History:
***************************************************************************/

#include <stdint.h>

#include "console.h"

#if DEVICE_MPS2_AN386
/* QEMU mps2-an386：ARM CMSDK APB UART0 @ 0x40004000 */
#define CMSDK_UART0_BASE    0x40004000u
#define CMSDK_UART_DATA     0x00u
#define CMSDK_UART_STATE    0x04u
#define CMSDK_UART_CTRL     0x08u
#define CMSDK_UART_BAUDDIV  0x10u
#define CMSDK_STATE_TXFULL  0x01u
#define CMSDK_CTRL_TXEN     0x01u
#else
/* QEMU virt：UART0 @ 0x09000000，-nographic 下接到 stdio */
#define PL011_BASE          0x09000000u
#define PL011_DR            0x00u
#define PL011_FR            0x18u
#define PL011_FR_TXFF       0x20u
#endif

static inline uint32_t mmio_read(uint32_t addr)
{
    return *(volatile uint32_t *)addr;
}

static inline void mmio_write(uint32_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}

#if DEVICE_MPS2_AN386
void console_putc(int ch)
{
    static int s_inited;
    if (!s_inited)
    {
        mmio_write(CMSDK_UART0_BASE + CMSDK_UART_BAUDDIV, 16u);
        mmio_write(CMSDK_UART0_BASE + CMSDK_UART_CTRL, CMSDK_CTRL_TXEN);
        s_inited = 1;
    }
    while ((mmio_read(CMSDK_UART0_BASE + CMSDK_UART_STATE) & CMSDK_STATE_TXFULL) != 0u)
    {
    }
    mmio_write(CMSDK_UART0_BASE + CMSDK_UART_DATA, (uint32_t)(uint8_t)ch);
}
#else
/* QEMU 里 PL011 不需要初始化，上电就能用 */
void console_putc(int ch)
{
    while ((mmio_read(PL011_BASE + PL011_FR) & PL011_FR_TXFF) != 0u)
    {
    }
    mmio_write(PL011_BASE + PL011_DR, (uint32_t)(uint8_t)ch);
}
#endif

#endif
