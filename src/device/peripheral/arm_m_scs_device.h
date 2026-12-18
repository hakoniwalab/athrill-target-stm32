/*
 * The core's System Control Space (0xE000E000-0xE000EFFF): NVIC, SCB,
 * SysTick and the FPU's context registers, over the exception model of
 * athrill-arm-common (arm_m_scs.h).
 */
#ifndef ATHRILL_STM32_ARM_M_SCS_DEVICE_H
#define ATHRILL_STM32_ARM_M_SCS_DEVICE_H

#include "std_types.h"
#include "device_state.h"
#include "cpu.h"
#include "mpu_types.h"
#include "std_device_ops.h"

#define ARM_M_SCS_DEVICE_BASE	0xE000E000U

extern MpuAddressRegionOperationType arm_m_scs_ops;

void arm_m_scs_reset(Stm32DeviceState *device);
std_bool arm_m_scs_trace_enabled(Stm32DeviceState *device);
/* Bring copies of the exception and SysTick state to the given clock and return DEMCR. */
uint32 arm_m_scs_snapshot(Stm32DeviceState *device, uint64 clock, ArmMStateType *m, ArmMSysTickType *systick);
/* SysTick up to the device clock; the clocks to its next interrupt into min_intr_interval. */
void arm_m_scs_tick(Stm32DeviceState *device, DeviceClockType *clock);

#endif /* ATHRILL_STM32_ARM_M_SCS_DEVICE_H */
