/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : app.h
Description : 工程自带的测试入口（main.c）。FREERTOS_ENABLE=1 时在 FreeRTOS 的任务里调用。
History:
***************************************************************************/

#ifndef APP_H
#define APP_H

/* 跑全部自检和算法测试，返回 0 表示通过（含义同 main 的返回值） */
int app_run_tests(void);

#endif /* APP_H */
