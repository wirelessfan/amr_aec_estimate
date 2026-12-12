/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : bsp_gic.h
Description : Cortex-A7 interrupt controller setup and dispatch.
History:
***************************************************************************/

#ifndef BSP_GIC_H
#define BSP_GIC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*bsp_isr_t)(void);

void bsp_gic_init(void);
void bsp_gic_set_priority_trigger(uint32_t int_id, uint8_t priority, uint8_t edge);
void bsp_gic_set_target_cpu0(uint32_t int_id);
void bsp_gic_enable(uint32_t int_id);
uint32_t bsp_gic_get_priority(uint32_t int_id);

void bsp_gic_register_handler(uint32_t int_id, bsp_isr_t isr);
bsp_isr_t bsp_gic_get_handler(uint32_t int_id);
void bsp_gic_disable(uint32_t int_id);

#ifdef __cplusplus
}
#endif

#endif /* BSP_GIC_H */
