#if !defined(__riscv)
/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : semihost.c
Description : ARM semihosting 调用接口。
History:
***************************************************************************/

#include <stddef.h>

#include "semihost.h"

/* ADP_Stopped_ApplicationExit：SYS_EXIT 的正常退出原因 */
#define ADP_STOPPED_APPLICATION_EXIT   0x20026

/*
 * 触发 semihosting 的指令随执行状态而变（QEMU 的 A-profile 只认 SVC）：
 *   ARM   : svc #0x123456
 *   Thumb : svc #0xAB       （bkpt 0xAB 只在 M-profile 上有效，这里会变成 prefetch abort）
 */
#if defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_6M__)
#define SEMIHOST_TRAP            "bkpt 0xab"
#elif defined(__thumb__)
#define SEMIHOST_TRAP            "svc 0xab"
#else
#define SEMIHOST_TRAP            "svc 0x123456"
#endif

long semihost_call(unsigned long op, void *param)
{
    register long r0 __asm__("r0") = (long)op;
    register long r1 __asm__("r1") = (long)param;

    __asm__ volatile (SEMIHOST_TRAP : "+r"(r0) : "r"(r1) : "memory");

    return r0;
}

void semihost_exit(int code)
{
    /* 32 位 semihosting：r1 = 原因，r2 = 退出码 */
    register long r0 __asm__("r0") = SEMIHOST_SYS_EXIT;
    register long r1 __asm__("r1") = ADP_STOPPED_APPLICATION_EXIT;
    register long r2 __asm__("r2") = code;

    __asm__ volatile (SEMIHOST_TRAP : "+r"(r0) : "r"(r1), "r"(r2) : "memory");

    /* semihosting 没使能时这条指令会触发异常，正常走不到这里 */
    for (;;)
    {
    }
}

long semihost_clock_ms(void)
{
    return semihost_call(SEMIHOST_SYS_CLOCK, NULL);
}

#else
long semihost_clock_ms(void) { return 0; }
#endif
