#ifndef ATHRILL_STM32_DEVICE_H
#define ATHRILL_STM32_DEVICE_H
#include "std_types.h"
#include "cpu.h"
#include "mpu.h"
#include "std_device_ops.h"
void device_raise_int(uint16 intno);
/*
 * Set by a device register access that may change when the next interrupt
 * comes (writes, and reads with side effects such as a UART's RDR): ends a
 * batch of instructions (cpu_supply_clocks), so the devices tick and report
 * their next event again. Other reads only bring a device up to the clock;
 * the batch already ends at the next event the devices reported.
 */
static inline Stm32DeviceState *stm32_core_device(const TargetCoreType *core)
{
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	return core->context.device;
#else
	(void)core;
	return &virtual_cpu.target_state.device;
#endif
}
/* Schedule the peripheral side of a system reset at the end of the current
 * device tick. Safe to call from an athrill-device model callback. */
void stm32_device_request_system_reset(Stm32DeviceState *device);
/* Whether interrupt intno is active (its handler running or preempted). */
std_bool stm32_intc_irq_active(TargetCoreType *core, uint32 intno);
int stm32_intc_raise_intr(TargetCoreType *core, uint32 intno);
/* The NVIC of the board (lines, priority bits), from its Devicetree. */
void stm32_cpu_configure_nvic(CpuType *cpu, uint32 num_irq, uint32 priority_bits, uint32 mpu_regions);
#endif
