/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : semihost.h
Description : ARM semihosting 调用接口。
History:
***************************************************************************/

#ifndef SEMIHOST_H
#define SEMIHOST_H

#ifdef __cplusplus
extern "C" {
#endif

/* semihosting 调用号（ARM semihosting spec） */
#define SEMIHOST_SYS_OPEN       0x01
#define SEMIHOST_SYS_CLOSE      0x02
#define SEMIHOST_SYS_WRITE      0x05
#define SEMIHOST_SYS_READ       0x06
#define SEMIHOST_SYS_SEEK       0x0A
#define SEMIHOST_SYS_FLEN       0x0C
#define SEMIHOST_SYS_CLOCK      0x10
#define SEMIHOST_SYS_EXIT       0x18

/* 通用调用：r0 = op，r1 = 参数块地址，返回值在 r0。 */
long semihost_call(unsigned long op, void *param);

/* 带退出码结束 QEMU（QEMU 需 -semihosting-config enable=on）。 */
void semihost_exit(int code) __attribute__((noreturn));

/* QEMU 启动以来的毫秒数。只是墙钟时间，不能当作目标板周期数。 */
long semihost_clock_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* SEMIHOST_H */
