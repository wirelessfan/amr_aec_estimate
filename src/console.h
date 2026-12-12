/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : console.h
Description : QEMU virt 串口（PL011 UART0）输出。
History:
***************************************************************************/

#ifndef CONSOLE_H
#define CONSOLE_H

#ifdef __cplusplus
extern "C" {
#endif

void console_putc(int ch);

#ifdef __cplusplus
}
#endif

#endif /* CONSOLE_H */
