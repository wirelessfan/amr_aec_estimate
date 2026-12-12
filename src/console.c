/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : console.c
Description : QEMU virt 串口（PL011 UART0）输出。
History:
***************************************************************************/

#include <stdint.h>

#include "console.h"

/* QEMU virt：UART0 @ 0x09000000，-nographic 下接到 stdio */
#define PL011_BASE          0x09000000u
#define PL011_DR            0x00u
#define PL011_FR            0x18u
#define PL011_FR_TXFF       0x20u

static inline uint32_t mmio_read(uint32_t addr)
{
    return *(volatile uint32_t *)addr;
}

static inline void mmio_write(uint32_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}

/* QEMU 里 PL011 不需要初始化，上电就能用 */
void console_putc(int ch)
{
    while ((mmio_read(PL011_BASE + PL011_FR) & PL011_FR_TXFF) != 0u)
    {
    }
    mmio_write(PL011_BASE + PL011_DR, (uint32_t)(uint8_t)ch);
}
