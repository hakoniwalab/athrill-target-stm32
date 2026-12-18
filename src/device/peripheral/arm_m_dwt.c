/*
 * Cortex-M7 DWT registers used by firmware for cycle counting.  CYCCNT is
 * advanced from Athrill's virtual CPU clock when both DEMCR.TRCENA and
 * DWT_CTRL.CYCCNTENA are set.  No per-clock work is needed.
 */
#include "arm_m_dwt.h"
#include "arm_m_scs_device.h"
#include "device.h"
#include <stddef.h>
#include "std_errno.h"

#define DWT_CTRL_OFFSET		0x000U
#define DWT_CYCCNT_OFFSET	0x004U
#define DWT_CTRL_CYCCNTENA	(1U << 0)
#define DWT_CTRL_NUMCOMP	(4U << 28)

static Stm32DeviceState *device_of(MpuAddressRegionType *region)
{
	return (Stm32DeviceState *)(region->data - offsetof(Stm32DeviceState, dwt_data));
}

static uint32 access_mask(uint32 addr, uint32 size)
{
	uint32 bytes;

	bytes = (size >= 4U) ? 0xFFFFFFFFU : ((1U << (8U * size)) - 1U);
	return bytes << (8U * (addr & 3U));
}

static inline uint32 cycle_count_at(Stm32DeviceState *device, uint64 clock)
{
	if (clock > device->dwt_last_clock && arm_m_scs_trace_enabled(device) && ((device->dwt_control & DWT_CTRL_CYCCNTENA) != 0U)) {
		return device->dwt_cycle_count + (uint32)(clock - device->dwt_last_clock);
	}
	return device->dwt_cycle_count;
}

static void advance_to(Stm32DeviceState *device, uint64 clock)
{
	if (clock > device->dwt_last_clock) {
		device->dwt_cycle_count = cycle_count_at(device, clock);
		device->dwt_last_clock = clock;
	}
}

void arm_m_dwt_reset(Stm32DeviceState *device)
{
	device->dwt_control = 0U;
	device->dwt_cycle_count = 0U;
	device->dwt_last_clock = 0U;
}

void arm_m_dwt_trace_changed(Stm32DeviceState *device)
{
	advance_to(device, *device->clock);
}

void arm_m_dwt_snapshot(Stm32DeviceState *device, uint64 clock, uint32 *ctrl, uint32 *cyccnt)
{
	*ctrl = DWT_CTRL_NUMCOMP | device->dwt_control;
	*cyccnt = cycle_count_at(device, clock);
}

uint32 arm_m_dwt_read(Stm32DeviceState *device, uint32 addr, uint32 size)
{
	uint32 offset = addr - ARM_M_DWT_BASE;
	uint32 value;

	advance_to(device, *device->clock);
	switch (offset & ~3U) {
	case DWT_CTRL_OFFSET:
		value = DWT_CTRL_NUMCOMP | device->dwt_control;
		break;
	case DWT_CYCCNT_OFFSET:
		value = device->dwt_cycle_count;
		break;
	default:
		value = 0U;
		break;
	}
	return (value & access_mask(addr, size)) >> (8U * (addr & 3U));
}

void arm_m_dwt_write(Stm32DeviceState *device, uint32 addr, uint32 size, uint32 value)
{
	uint32 offset = addr - ARM_M_DWT_BASE;
	uint32 mask = access_mask(addr, size);
	uint32 shifted = value << (8U * (addr & 3U));

	advance_to(device, *device->clock);
	switch (offset & ~3U) {
	case DWT_CTRL_OFFSET:
		device->dwt_control = ((device->dwt_control & ~mask) | (shifted & mask)) & DWT_CTRL_CYCCNTENA;
		break;
	case DWT_CYCCNT_OFFSET:
		device->dwt_cycle_count = (device->dwt_cycle_count & ~mask) | (shifted & mask);
		break;
	default:
		break;
	}
}

static Std_ReturnType get8(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 *d)
{
	(void)c;
	*d = (uint8)arm_m_dwt_read(device_of(r), (uint32)a, 1U);
	return STD_E_OK;
}

static Std_ReturnType get16(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint16 *d)
{
	(void)c;
	*d = (uint16)arm_m_dwt_read(device_of(r), (uint32)a, 2U);
	return STD_E_OK;
}

static Std_ReturnType get32(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint32 *d)
{
	(void)c;
	*d = arm_m_dwt_read(device_of(r), (uint32)a, 4U);
	return STD_E_OK;
}

static Std_ReturnType put8(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 d)
{
	(void)c;
	arm_m_dwt_write(device_of(r), (uint32)a, 1U, d);
	return STD_E_OK;
}

static Std_ReturnType put16(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint16 d)
{
	(void)c;
	arm_m_dwt_write(device_of(r), (uint32)a, 2U, d);
	return STD_E_OK;
}

static Std_ReturnType put32(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint32 d)
{
	(void)c;
	arm_m_dwt_write(device_of(r), (uint32)a, 4U, d);
	return STD_E_OK;
}

static Std_ReturnType get_pointer(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 **d)
{
	(void)c;
	*d = &r->data[a - r->start];
	return STD_E_OK;
}

MpuAddressRegionOperationType arm_m_dwt_ops = { get8, get16, get32, put8, put16, put32, get_pointer };
