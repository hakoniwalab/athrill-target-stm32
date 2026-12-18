/*
 * See target_host.h: the STM32 target's implementation of the athrill-device
 * required interface.
 *
 * A model whose register access must end the CPU batch reports it itself
 * (end_batch); the target keeps no list of such addresses.
 *
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#include "target_host.h"
#include "athrill_machine_thread.h"

#include "bus.h"
#include "concrete_executor/target/dbg_target_serial.h"
#include "cpuemu_ops.h"
#include "device.h"
#include "mpu.h"
#include "target_cpu.h"
#include "config/cpu_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static MmioAdapter *mmio_of(MpuAddressRegionType *region)
{
	return (MmioAdapter *)region->data;
}

static Std_ReturnType mmio_get8(MpuAddressRegionType *region, CoreIdType core,
                                AthrillAddrType address, uint8 *data)
{
	uint64 value;
	MmioAdapter *adapter = mmio_of(region);
	(void)core;
	if (!adapter->active ||
	    adapter->ops->read(adapter->instance, address, 1U, &value) != 0) {
		return STD_E_INVALID;
	}
	*data = (uint8)value;
	return STD_E_OK;
}
static Std_ReturnType mmio_get16(MpuAddressRegionType *region, CoreIdType core,
                                 AthrillAddrType address, uint16 *data)
{
	uint64 value;
	MmioAdapter *adapter = mmio_of(region);
	(void)core;
	if (!adapter->active ||
	    adapter->ops->read(adapter->instance, address, 2U, &value) != 0) {
		return STD_E_INVALID;
	}
	*data = (uint16)value;
	return STD_E_OK;
}
static Std_ReturnType mmio_get32(MpuAddressRegionType *region, CoreIdType core,
                                 AthrillAddrType address, uint32 *data)
{
	uint64 value;
	MmioAdapter *adapter = mmio_of(region);
	(void)core;
	if (!adapter->active ||
	    adapter->ops->read(adapter->instance, address, 4U, &value) != 0) {
		return STD_E_INVALID;
	}
	*data = (uint32)value;
	return STD_E_OK;
}
static Std_ReturnType mmio_put8(MpuAddressRegionType *region, CoreIdType core,
                                AthrillAddrType address, uint8 data)
{
	MmioAdapter *adapter = mmio_of(region);
	(void)core;
	adapter->device->accessed = TRUE;
	return (!adapter->active ||
	        adapter->ops->write(adapter->instance, address, 1U, data) != 0) ? STD_E_INVALID : STD_E_OK;
}
static Std_ReturnType mmio_put16(MpuAddressRegionType *region, CoreIdType core,
                                 AthrillAddrType address, uint16 data)
{
	MmioAdapter *adapter = mmio_of(region);
	(void)core;
	adapter->device->accessed = TRUE;
	return (!adapter->active ||
	        adapter->ops->write(adapter->instance, address, 2U, data) != 0) ? STD_E_INVALID : STD_E_OK;
}
static Std_ReturnType mmio_put32(MpuAddressRegionType *region, CoreIdType core,
                                 AthrillAddrType address, uint32 data)
{
	MmioAdapter *adapter = mmio_of(region);
	(void)core;
	adapter->device->accessed = TRUE;
	return (!adapter->active ||
	        adapter->ops->write(adapter->instance, address, 4U, data) != 0) ? STD_E_INVALID : STD_E_OK;
}
static Std_ReturnType mmio_pointer(MpuAddressRegionType *region, CoreIdType core,
                                   AthrillAddrType address, uint8 **data)
{
	(void)region;
	(void)core;
	(void)address;
	(void)data;
	return STD_E_INVALID;
}
static MpuAddressRegionOperationType mmio_region_ops = {
	mmio_get8, mmio_get16, mmio_get32, mmio_put8, mmio_put16, mmio_put32, mmio_pointer
};

sint32 stm32_host_mmio_register(void *context, uint64 address, uint64 size,
                                   const AthrillDeviceMmioOps *ops, void *instance, AthrillDeviceMmioToken *token)
{
	Stm32DeviceState *device = context;
	MmioAdapter *mmio = device->mmio;
	MpuAddressMapType *map = device->map;
	uint32 i;
	MpuAddressRegionType *maps;
	if (address > 0xffffffffULL || size == 0U || size > 0xffffffffULL ||
	    address + size > 0x100000000ULL) {
		return -1;
	}
	for (i = 0U; i < STM32_MAX_MMIO_ADAPTERS; i++)
		if (!mmio[i].active) {
			break;
		}
	if (i == STM32_MAX_MMIO_ADAPTERS) {
		return -1;
	}
	mmio[i].ops = ops;
	mmio[i].instance = instance;
	mmio[i].device = device;
	mmio[i].active = TRUE;
	maps = realloc(map->dynamic_map, sizeof(*maps) * (map->dynamic_map_num + 1U));
	if (maps == NULL) {
		mmio[i].active = FALSE;
		return -1;
	}
	map->dynamic_map = maps;
	mmio[i].region_index = map->dynamic_map_num;
	maps[mmio[i].region_index].type = DEVICE;
	maps[mmio[i].region_index].is_malloc = FALSE;
	maps[mmio[i].region_index].permission = MPU_ADDRESS_REGION_PERM_ALL;
	maps[mmio[i].region_index].start = (AthrillAddrType)address;
	maps[mmio[i].region_index].size = (AthrillAddrType)size;
	maps[mmio[i].region_index].mask = MPU_ADDRESS_REGION_MASK_ALL;
	maps[mmio[i].region_index].data = (uint8 *)&mmio[i];
	maps[mmio[i].region_index].ops = &mmio_region_ops;
	map->dynamic_map_num++;
	token->value = (uint64)i + 1U;
	return 0;
}

void stm32_host_mmio_unregister(void *context, AthrillDeviceMmioToken token)
{
	Stm32DeviceState *device = context;
	MmioAdapter *mmio = device->mmio;
	MpuAddressMapType *map = device->map;
	uint64 i = token.value;
	if (i == 0U || i > STM32_MAX_MMIO_ADAPTERS) {
		return;
	}
	i--;
	if (mmio[i].active) {
		mmio[i].active = FALSE;
		if (mmio[i].region_index < map->dynamic_map_num) {
			map->dynamic_map[mmio[i].region_index].size = 0U;
		}
	}
}

sint32 stm32_host_irq_resolve(void *context, const AthrillDeviceSpecifier *spec,
                                 AthrillDeviceIrqLine *line)
{
	Stm32DeviceState *device = context;
	if (spec == NULL || spec->cell_count == 0U) {
		return -1;
	}
	line->value = spec->cells[0];
	return line->value < device->core->m.num_irq ? 0 : -1;
}
sint32 stm32_host_irq_set(void *context, AthrillDeviceIrqLine line, std_bool asserted)
{
	Stm32DeviceState *device = context;
	TargetCoreType *core = device->core;
	if (line.value >= core->m.num_irq) {
		return -1;
	}
	if (asserted) {
		return stm32_intc_raise_intr(core, (uint32)line.value);
	}
	if (core->m.active[ARM_M_EXC_IRQ0 + (uint32)line.value] == 0U)
		core->m.pending[ARM_M_EXC_IRQ0 +
		                (uint32)line.value] = 0U;
	return 0;
}
std_bool stm32_host_irq_is_active(void *context, AthrillDeviceIrqLine line)
{
	Stm32DeviceState *device = context;
	return line.value <= 0xffffffffU ? stm32_intc_irq_active(device->core, (uint32)line.value) : FALSE;
}
uint64 stm32_host_time_now(void *context)
{
	const Stm32DeviceState *target = context;
	return *target->clock;
}
uint64 stm32_host_time_frequency_hz(void *context)
{
	const Stm32DeviceState *target = context;
	return target->frequency_hz;
}
sint32 stm32_host_clock_frequency_hz(void *context, AthrillDeviceNodeId node,
                                     const char *clock_name, uint64 *frequency)
{
	(void)node;
	(void)clock_name;
	*frequency = stm32_host_time_frequency_hz(context);
	return 0;
}

sint32 stm32_host_memory_read(void *context, uint64 address, void *data, uint32 size)
{
	Stm32DeviceState *device = context;
	MpuAddressMapType *map = device->map;
	uint32 i;
	if (address > 0xffffffffULL || address + size > 0x100000000ULL) {
		return -1;
	}
	/* 1, 2 or 4 bytes: one access of that width (a peripheral data register
	 * is read once, as by the CPU); a larger size is read byte by byte. */
	if (size == 2U) {
		uint16 v16;
		if (mpu_get_data16_for(map, 0U, (AthrillAddrType)address, &v16) != STD_E_OK) {
			printf("ERROR:can not load data:addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=2byte\n", (AthrillAddrType)address);
			return -1;
		}
		memcpy(data, &v16, 2U);
		return 0;
	}
	if (size == 4U) {
		uint32 v32;
		if (mpu_get_data32_for(map, 0U, (AthrillAddrType)address, &v32) != STD_E_OK) {
			printf("ERROR:can not load data:addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=4byte\n", (AthrillAddrType)address);
			return -1;
		}
		memcpy(data, &v32, 4U);
		return 0;
	}
	for (i = 0U; i < size;
	     i++)
		if (mpu_get_data8_for(map, 0U, (AthrillAddrType)(address + i),
		                  &((uint8 *)data)[i]) != STD_E_OK) {
			printf("ERROR:can not load data:addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=1byte\n", (AthrillAddrType)(address + i));
			return -1;
		}
	return 0;
}
sint32 stm32_host_memory_write(void *context, uint64 address, const void *data, uint32 size)
{
	Stm32DeviceState *device = context;
	MpuAddressMapType *map = device->map;
	uint32 i;
	if (address > 0xffffffffULL || address + size > 0x100000000ULL) {
		return -1;
	}
	/* 1, 2 or 4 bytes: one access of that width; a larger size byte by byte. */
	if (size == 2U) {
		uint16 v16;
		memcpy(&v16, data, 2U);
		return (mpu_put_data16_for(map, 0U, (AthrillAddrType)address, v16) == STD_E_OK) ? 0 : -1;
	}
	if (size == 4U) {
		uint32 v32;
		memcpy(&v32, data, 4U);
		return (mpu_put_data32_for(map, 0U, (AthrillAddrType)address, v32) == STD_E_OK) ? 0 : -1;
	}
	for (i = 0U; i < size;
	     i++)
		if (mpu_put_data8_for(map, 0U, (AthrillAddrType)(address + i),
		                  ((const uint8 *)data)[i]) != STD_E_OK) {
			return -1;
		}
	return 0;
}

Std_ReturnType stm32_host_config_string(Stm32DeviceState *device, const char *key, char **value)
{
	(void)fflush(stdout);
	return athrill_machine_get_devcfg_string(device->machine, key, value, FALSE);
}

static sint32 lookup_host_value(Stm32DeviceState *device, const char *key, const char **value)
{
	char *configured = NULL;
	uint32 number;
	uint32 i;
	if (key == NULL || value == NULL) {
		return -1;
	}
	if (strcmp(key, ATHRILL_DEVICE_INDEPENDENT_HOST_VALUE) == 0) {
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		*value = athrill_machine_is_process(device->machine) ? "0" : "1";
#else
		*value = "0";
#endif
		return 0;
	}
	if (strcmp(key, ATHRILL_DEVICE_STOP_REQUESTED_HOST_VALUE) == 0) {
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		*value = athrill_machine_stop_requested(device->machine) ? "1" : "0";
#else
		*value = "0";
#endif
		return 0;
	}
	if (strcmp(key, ATHRILL_DEVICE_MACHINE_INDEX_HOST_VALUE) == 0) {
		*value = device->machine_index;
		return 0;
	}
	if (stm32_host_config_string(device, key, &configured) == STD_E_OK) {
		*value = configured;
		return 0;
	}
	for (i = 0U; i < device->numeric_host_value_count; i++) {
		if (strcmp(device->numeric_host_values[i].key, key) == 0) {
			*value = device->numeric_host_values[i].value;
			return 0;
		}
	}
	if ((athrill_machine_get_devcfg_value(device->machine, key, &number) != STD_E_OK &&
	     athrill_machine_get_devcfg_value_hex(device->machine, key, &number) != STD_E_OK) ||
	    device->numeric_host_value_count >= STM32_MAX_HOST_VALUES || strlen(key) >=
	    sizeof(device->numeric_host_values[0].key)) {
		return -1;
	}
	strcpy(device->numeric_host_values[device->numeric_host_value_count].key, key);
	snprintf(device->numeric_host_values[device->numeric_host_value_count].value,
		sizeof(device->numeric_host_values[0].value), "%u", number);
	*value = device->numeric_host_values[device->numeric_host_value_count].value;
	device->numeric_host_value_count++;
	return 0;
}

sint32 stm32_host_value(void *context, const char *key, const char **value)
{
	return lookup_host_value(context, key, value);
}

sint32 stm32_host_console_write(void *context, uint32 channel, uint8 data)
{
	#ifndef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	(void)context;
#endif
	if (channel > 0xFFU) {
		return -1;
	}
	#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	Stm32DeviceState *device = context;
	return athrill_machine_console_write(device->machine, channel, data);
#else
	return dbg_serial_putchar((uint8)channel, data) ? 0 : -1;
#endif
}

void stm32_host_end_batch(void *context)
{
	Stm32DeviceState *device = context;
	device->accessed = TRUE;
}

void stm32_host_request_system_reset(void *context, uint32 reason)
{
	Stm32DeviceState *device = context;

	(void)reason;	/* reserved for a future RCC reset-reason register (IWDGRSTF) */

	/* A hardware watchdog reset is a full system reset: ask every core to
	 * reboot through the same path as AIRCR.SYSRESETREQ (scs.reset_requested
	 * -> reset_core -> take_reset reads SP/PC from the vector table). */
	device->core->scs.reset_requested = TRUE;
	stm32_device_request_system_reset(device);
	/* End the current instruction batch so the reset is taken at once. */
	device->accessed = TRUE;
}

void stm32_host_reset_values(Stm32DeviceState *device)
{
	device->numeric_host_value_count = 0U;
}

