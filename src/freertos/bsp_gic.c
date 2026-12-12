/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : bsp_gic.c
Description : Cortex-A7 interrupt controller setup and dispatch.
              Copied from freertos_bw Projects/t4mod/common/bsp/bsp_gic.c.
              Only the base addresses and the handler table size differ,
              and both follow the board (make DEVICE=qemu_virt|u560).
History:
***************************************************************************/

#include "bsp_gic.h"

#include "FreeRTOS.h"

#if DEVICE_QEMU_VIRT
/* QEMU virt GICv2 model: distributor at 0x08000000, CPU interface at +0x10000. */
#define GIC_DIST_BASE   0x08000000u
#define GIC_CPU_BASE    0x08010000u
#elif DEVICE_U560
/* U560 P1 GIC-400 base addresses, same as the product. */
#define GIC_DIST_BASE   0x65001000u
#define GIC_CPU_BASE    0x65002000u
#else
#error "DEVICE_QEMU_VIRT or DEVICE_U560 must be 1 (make DEVICE=qemu_virt|u560)"
#endif

#define GICD_CTLR     0x000u
#define GICD_TYPER    0x004u
#define GICD_ISENABLER 0x100u
#define GICD_ICENABLER 0x180u
#define GICD_IPRIORITYR 0x400u
#define GICD_ITARGETSR  0x800u
#define GICD_ICFGR      0xC00u

#define GICC_CTLR     0x000u
#define GICC_PMR      0x004u
#define GICC_BPR      0x008u

#if DEVICE_QEMU_VIRT
/* Upper bound of the handler table; the real line count comes from GICD_TYPER. */
#define BSP_GIC_MAX_IRQS   512u
#else
#define BSP_GIC_MAX_IRQS   160u     /* U560 P1: 128 SPIs + 32, same as the product */
#endif

static bsp_isr_t s_isr_table[BSP_GIC_MAX_IRQS];
static uint32_t s_gic_line_count;
static int s_gic_initialized;

static inline uint32_t mmio_read(uint32_t addr)
{
    return *(volatile uint32_t *)addr;
}

static inline void mmio_write(uint32_t addr, uint32_t v)
{
    *(volatile uint32_t *)addr = v;
}

static inline uint8_t mmio_read8(uint32_t addr)
{
    return *(volatile uint8_t *)addr;
}

static inline void mmio_write8(uint32_t addr, uint8_t v)
{
    *(volatile uint8_t *)addr = v;
}

static uint8_t prvPriorityShiftFromField(uint32_t priority_field)
{
    uint8_t shift = 0u;

    if (priority_field == 0u)
    {
        return 0u;
    }

    while (((priority_field & 0x1u) == 0u) && (shift < 7u))
    {
        priority_field >>= 1u;
        shift++;
    }

    return shift;
}

void bsp_gic_register_handler(uint32_t int_id, bsp_isr_t isr)
{
    if (int_id < BSP_GIC_MAX_IRQS)
    {
        s_isr_table[int_id] = isr;
    }
}

bsp_isr_t bsp_gic_get_handler(uint32_t int_id)
{
    if (int_id < BSP_GIC_MAX_IRQS)
    {
        return s_isr_table[int_id];
    }
    return (bsp_isr_t)0;
}

void bsp_gic_init(void)
{
    uint32_t i;
    uint32_t typer;
    uint32_t nlines;
    uint32_t priority_field;
    uint8_t priority_shift;
    uint8_t default_priority;

    /* Disable while configuring. */
    mmio_write(GIC_DIST_BASE + GICD_CTLR, 0u);
    mmio_write(GIC_CPU_BASE + GICC_CTLR, 0u);

    typer = mmio_read(GIC_DIST_BASE + GICD_TYPER);
    nlines = ((typer & 0x1Fu) + 1u) * 32u;
    if (nlines > BSP_GIC_MAX_IRQS)
    {
        nlines = BSP_GIC_MAX_IRQS;
    }
    s_gic_line_count = nlines;

    /*
     * Detect the implemented priority width the same way CMSIS GIC_Enable()
     * does: write 0xFF and read back the implemented bits.
     *
     * The shared default must remain compatible with FreeRTOS FromISR APIs,
     * so derive the register shift and place the default bucket at
     * configMAX_API_CALL_INTERRUPT_PRIORITY.  On U560 this becomes 18 << 3
     * = 0x90; on QEMU virt (256 priority levels, shift 0) it is written as is.
     * Both are still above the tick's 0xF0 priority while remaining
     * syscall-safe.
     */
    mmio_write8(GIC_DIST_BASE + GICD_IPRIORITYR, 0xFFu);
    priority_field = mmio_read8(GIC_DIST_BASE + GICD_IPRIORITYR);
    priority_shift = prvPriorityShiftFromField(priority_field);
    default_priority = (uint8_t)(((uint32_t)configMAX_API_CALL_INTERRUPT_PRIORITY << priority_shift) &
                                 priority_field);
    if (default_priority == 0u)
    {
        default_priority = (uint8_t)(priority_field >> 1);
    }

    /* Mask and clear enables for implemented interrupt lines. */
    for (i = 0u; i < (nlines + 31u) / 32u; i++)
    {
        mmio_write(GIC_DIST_BASE + GICD_ICENABLER + (i * 4u), 0xFFFFFFFFu);
    }

    /* SGIs/PPIs: disable, keep PPIs level-triggered, and assign default priority. */
    for (i = 0u; i < 32u; i++)
    {
        if (i > 15u)
        {
            uint32_t cfg_reg = GIC_DIST_BASE + GICD_ICFGR + ((i / 16u) * 4u);
            uint32_t shift = (i % 16u) * 2u;
            uint32_t v = mmio_read(cfg_reg);
            v &= ~(3u << shift);
            mmio_write(cfg_reg, v);
        }

        mmio_write8(GIC_DIST_BASE + GICD_IPRIORITYR + i, default_priority);
    }

    /* Route all SPIs to CPU0 by default, keep them level-triggered, and set a mid priority. */
    for (i = 32u; i < nlines; i++)
    {
        uint32_t cfg_reg = GIC_DIST_BASE + GICD_ICFGR + ((i / 16u) * 4u);
        uint32_t shift = (i % 16u) * 2u;
        uint32_t v = mmio_read(cfg_reg);
        v &= ~(3u << shift);
        mmio_write(cfg_reg, v);

        mmio_write8(GIC_DIST_BASE + GICD_IPRIORITYR + i, default_priority);
        mmio_write8(GIC_DIST_BASE + GICD_ITARGETSR + i, 0x01u);
    }

    /* Priority mask: allow all priorities initially. */
    mmio_write(GIC_CPU_BASE + GICC_PMR, 0xFFu);

    /* Binary point: all bits are pre-emption priority bits. */
    mmio_write(GIC_CPU_BASE + GICC_BPR, 0u);

    /* Enable distributor and CPU interface. */
    mmio_write(GIC_DIST_BASE + GICD_CTLR, 1u);
    mmio_write(GIC_CPU_BASE + GICC_CTLR, 1u);
    s_gic_initialized = 1;
}

void bsp_gic_set_priority_trigger(uint32_t int_id, uint8_t priority, uint8_t edge)
{
    /* Priority is 8-bit; for configUNIQUE_INTERRUPT_PRIORITIES=32 only the top 5 bits matter. */
    if (int_id < s_gic_line_count)
    {
        *(volatile uint8_t *)(GIC_DIST_BASE + GICD_IPRIORITYR + int_id) = priority;

        /* SGIs (0-15) have fixed configuration. */
        if (int_id >= 16u)
        {
            uint32_t cfg_reg = GIC_DIST_BASE + GICD_ICFGR + ((int_id / 16u) * 4u);
            uint32_t shift = (int_id % 16u) * 2u;
            uint32_t v = mmio_read(cfg_reg);
            v &= ~(3u << shift);
            v |= ((edge ? 2u : 0u) << shift); /* 0b10 edge, 0b00 level */
            mmio_write(cfg_reg, v);
        }
    }
}

void bsp_gic_set_target_cpu0(uint32_t int_id)
{
    /* ITARGETSR only applies to SPIs (>= 32). */
    if (int_id >= 32u && int_id < s_gic_line_count)
    {
        *(volatile uint8_t *)(GIC_DIST_BASE + GICD_ITARGETSR + int_id) = 0x01u;
    }
}
void bsp_gic_enable(uint32_t int_id)
{
    if (int_id < s_gic_line_count)
    {
        uint32_t reg = GIC_DIST_BASE + GICD_ISENABLER + ((int_id / 32u) * 4u);
        uint32_t bit = 1u << (int_id % 32u);
        mmio_write(reg, bit);
    }
}

void bsp_gic_disable(uint32_t int_id)
{
    if (int_id < s_gic_line_count)
    {
        uint32_t reg = GIC_DIST_BASE + GICD_ICENABLER + ((int_id / 32u) * 4u);
        uint32_t bit = 1u << (int_id % 32u);
        mmio_write(reg, bit);
    }
}

uint32_t bsp_gic_get_priority(uint32_t int_id)
{
    if (int_id < s_gic_line_count)
    {
        return mmio_read8(GIC_DIST_BASE + GICD_IPRIORITYR + int_id);
    }

    return 0u;
}
