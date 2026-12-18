/*
 * The core's System Control Space: its registers are athrill-arm-common's
 * arm_m_scs.h over the exception model in the core (core->m, core->systick,
 * core->scs).
 *
 * SysTick advances with the clock as the RISC-V target's mtime does: from
 * the clock it was last brought to, on each device tick and before each
 * register access (a skip of the halted CPU moves the clock by many clocks
 * at once). Its clock is the processor clock (CSR.CLKSOURCE = 1) or, on the
 * STM32, the processor clock divided by 8.
 */
#include "arm_m_scs_device.h"
#include "arm_m_dwt.h"
#include "device.h"
#include <stddef.h>
#include "cpu.h"
#include "arm_common/arm_m_scs.h"

#define STM32_SYSTICK_EXTERNAL_DIVIDER	8U

static Stm32DeviceState *device_of(MpuAddressRegionType *region)
{
	return (Stm32DeviceState *)(region->data - offsetof(Stm32DeviceState, scs_data));
}

#define DEMCR_OFFSET	0xDFCU
#define DEMCR_TRCENA	(1U << 24)

static uint32 systick_divider(const ArmMSysTickType *systick)
{
	return ((systick->csr & ARM_M_SYST_CLKSOURCE) != 0U) ? 1U : STM32_SYSTICK_EXTERNAL_DIVIDER;
}

/* SysTick up to the given clock. */
static void advance_to(Stm32DeviceState *device, TargetCoreType *core, uint64 clock)
{
	uint64 elapsed;
	uint32 divider = systick_divider(&core->systick);

	if (clock <= device->systick_last_clock) {
		return;
	}
	elapsed = (clock - device->systick_last_clock) + device->systick_remainder;
	device->systick_last_clock = clock;
	ArmMSysTickClock(&core->m, &core->systick, elapsed / divider);
	device->systick_remainder = elapsed % divider;
}

void arm_m_scs_reset(Stm32DeviceState *device)
{
	device->systick_last_clock = 0U;
	device->systick_remainder = 0U;
	device->demcr = 0U;
}

std_bool arm_m_scs_trace_enabled(Stm32DeviceState *device)
{
	return (device->demcr & DEMCR_TRCENA) != 0U;
}

uint32 arm_m_scs_snapshot(Stm32DeviceState *device, uint64 clock, ArmMStateType *m, ArmMSysTickType *systick)
{
	/* An MMIO read of CSR would clear COUNTFLAG. */
	if (clock > device->systick_last_clock) {
		uint64 elapsed = (clock - device->systick_last_clock) + device->systick_remainder;

		ArmMSysTickClock(m, systick, elapsed / systick_divider(systick));
	}
	return device->demcr;
}

void arm_m_scs_tick(Stm32DeviceState *device, DeviceClockType *clock)
{
	TargetCoreType *core = device->core;
	uint64 ticks;
	uint64 until;

	advance_to(device, core, clock->clock);
	ticks = ArmMSysTickTicksToInterrupt(&core->systick);
	if (ticks == 0U) {
		return;
	}
	until = (ticks * systick_divider(&core->systick)) - device->systick_remainder;
	if (until < clock->min_intr_interval) {
		clock->min_intr_interval = (until == 0U) ? 1U : until;
	}
}

static uint32 offset_of(MpuAddressRegionType *r, AthrillAddrType a)
{
	return (uint32)(a - r->start);
}

static uint32 read_register(MpuAddressRegionType *r, AthrillAddrType a, uint32 size)
{
	Stm32DeviceState *device = device_of(r);
	TargetCoreType *core = device->core;
	uint32 offset = offset_of(r, a);
	uint32 value;

	advance_to(device, core, *device->clock);
	if ((offset & ~3U) == DEMCR_OFFSET) {
		uint32 mask = (size >= 4U) ? 0xFFFFFFFFU : ((1U << (8U * size)) - 1U);

		return (device->demcr >> (8U * (offset & 3U))) & mask;
	}
	value = ArmMScsRead(&core->m, &core->systick, &core->scs, offset, size);
	ArmMScsReadSideEffects(&core->systick, offset);
	return value;
}

static void write_register(MpuAddressRegionType *r, AthrillAddrType a, uint32 size, uint32 value)
{
	Stm32DeviceState *device = device_of(r);
	TargetCoreType *core = device->core;
	uint32 offset = offset_of(r, a);

	device->accessed = TRUE;
	advance_to(device, core, *device->clock);
	if ((offset & ~3U) == DEMCR_OFFSET) {
		uint32 bytes = (size >= 4U) ? 0xFFFFFFFFU : ((1U << (8U * size)) - 1U);
		uint32 mask = bytes << (8U * (offset & 3U));

		arm_m_dwt_trace_changed(device);
		device->demcr = ((device->demcr & ~mask) | ((value << (8U * (offset & 3U))) & mask)) & DEMCR_TRCENA;
		return;
	}
	ArmMScsWrite(core, &core->m, &core->systick, &core->scs, offset, size, value);
}

static Std_ReturnType get8(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 *d)
{
	(void)c;
	*d = (uint8)read_register(r, a, 1U);
	return STD_E_OK;
}

static Std_ReturnType get16(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint16 *d)
{
	(void)c;
	*d = (uint16)read_register(r, a, 2U);
	return STD_E_OK;
}

static Std_ReturnType get32(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint32 *d)
{
	(void)c;
	*d = read_register(r, a, 4U);
	return STD_E_OK;
}

static Std_ReturnType put8(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 d)
{
	(void)c;
	write_register(r, a, 1U, d);
	return STD_E_OK;
}

static Std_ReturnType put16(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint16 d)
{
	(void)c;
	write_register(r, a, 2U, d);
	return STD_E_OK;
}

static Std_ReturnType put32(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint32 d)
{
	(void)c;
	write_register(r, a, 4U, d);
	return STD_E_OK;
}

static Std_ReturnType get_pointer(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 **d)
{
	(void)c;
	*d = &r->data[a - r->start];
	return STD_E_OK;
}

MpuAddressRegionOperationType arm_m_scs_ops = { get8, get16, get32, put8, put16, put32, get_pointer };
