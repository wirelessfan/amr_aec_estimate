/*
 * FreeRTOS GCC/ARM_CA7 端口的汇编部分（SVC/IRQ 入口、任务切换、启动第一个任务）。
 *
 * Makefile 的汇编规则只认 src/ 下的 .S（要过 C 预处理），内核目录里的 portASM.s
 * 原样不动，经这个壳文件编进来。
 */
#include "kernel/portable/GCC/ARM_CA7/portASM.s"
