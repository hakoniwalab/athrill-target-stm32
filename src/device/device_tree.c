/*
 * athrill-device target adapter for the STM32 target.
 *
 * Builds the Devicetree runtime (athrill_device_build) and hands it the full
 * AthrillDeviceTargetOps table:
 *   REQUIRED operations   implemented in target_host.c (stm32_host_*)
 *   TO BE REMOVED bridges all NULL: every peripheral, the GPIO lines and the
 *                         sensor source are athrill-device models now
 *                         (hakoniwalab/athrill-device#13)
 * Calls into target_host.c: the REQUIRED operations through the table,
 * stm32_host_value/stm32_host_config_string for host values and plugin
 * mappings, stm32_host_reset_values at each build.
 *
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#include "device_tree.h"

#include "athrill_device_if.h"
#include "console_input_buffer.h"
#include "athrill_machine_thread.h"
#include "machine/machine_state.h"
#include "bus.h"
#include "cpuemu_ops.h"
#include "device.h"
#include "mpu.h"
#include "shared_library.h"
#include "std_errno.h"
#include "target_console_input.h"
#include "target_cpu.h"
#include "arm_common/arm_m_types.h"
#include "target_host.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static std_bool stm32_console_read(void *context, uint32 channel, uint64 since, uint8 *data)
{
	Stm32DeviceState *device = context;
	return (channel == 0U) ? console_input_read(device->console_input, since, data) : FALSE;
}

static std_bool restoring(void *target)
{
	(void)target;
	return athrill_machine_restoring();
}

static const char *changes_directory(void *target)
{
	(void)target;
	return athrill_machine_changes_directory();
}

static const AthrillDeviceTargetOps target_ops = {
	ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDeviceTargetOps),
	/* REQUIRED operations: target_host.c */
	stm32_host_mmio_register, stm32_host_mmio_unregister, stm32_host_irq_resolve, stm32_host_irq_set,
	stm32_host_irq_is_active, stm32_host_time_now, stm32_host_time_frequency_hz,
	stm32_host_clock_frequency_hz, stm32_host_memory_read, stm32_host_memory_write,
	/* TO BE REMOVED bridge operations: all NULL (the layout of ABI 1.x) */
	NULL, NULL, NULL,	/* spi_bind, spi_set_chip_select, spi_exchange_byte: the SPI controllers are athrill-device models */
	NULL, NULL,	/* i2c_bind, i2c_transfer: the I2C controller is an athrill-device model */
	NULL, NULL, NULL,	/* uart_bind, uart_peripheral, uart_controller: the UARTs are athrill-device models */
	NULL, NULL, NULL, NULL,	/* gpio_resolve, gpio_read, gpio_drive, gpio_subscribe: the runtime's GPIO lines (ABI 1.16) */
	NULL, NULL,	/* dma_resolve, dma_request: the DMA is an athrill-device model on request lines */
	NULL /* model_adapter_connect: no adapters left */, NULL /* spi_bind_node */, stm32_host_value,
	NULL /* sensor_sample: the bench sensor source model */, NULL /* i2c_bind_node */, NULL /* uart_bind_nodes */,
	NULL /* uart_send_from_node */, NULL /* gps_sample */, NULL /* actuator_output */,
	NULL,	/* gpio_outputs: the runtime keeps the output levels */
	/* ABI 1.10 REQUIRED operations: target_host.c */
	stm32_host_console_write, stm32_host_end_batch,
	/* ABI 1.23 REQUIRED operation: target_host.c */
	stm32_host_request_system_reset,
	/* ABI 1.25: clock-stamped terminal input */
	stm32_console_read,
	.restoring = restoring,
	.changes_directory = changes_directory,
};

static uint32 collect_host_values(Stm32DeviceState *device, AthrillDeviceHostValue values[STM32_MAX_HOST_VALUES])
{
	static const char *const keys[] = {
		"DEVICE_CONFIG_STM32_FRAM_FILE", "DEVICE_CONFIG_STM32_SDCARD_IMAGE",
		"DEVICE_CONFIG_STM32_UART_RX_FILE", "DEVICE_CONFIG_STM32_UART_TX_FILE",
		"DEVICE_CONFIG_STM32_ACTUATOR_FILE", "DEVICE_CONFIG_STM32_SENSOR_BENCH",
		"DEVICE_CONFIG_STM32_SENSOR_DEVICE", "DEVICE_CONFIG_STM32_UART2_TCP_PORT",
		"HAKO_SENSOR_DEVICE_ASSET", "HAKO_SENSOR_DEVICE_ROBOT",
		"HAKO_SENSOR_DEVICE_SENSOR_CHANNEL", "HAKO_SENSOR_DEVICE_GPS_CHANNEL",
		"HAKO_SENSOR_DEVICE_ACTUATOR_CHANNEL", "HAKO_AIRCRAFT_CONFIG_PATH",
		"HAKO_AIRCRAFT_WORKER", "HAKO_SENSOR_DEVICE_TRACE_PATH",
		"DEVICE_CONFIG_DEVICE_TICK_SKIP"	/* athrill-device tick skipping (experiment) */
	};
	uint32 count = 0U, i;
	const char *value;
	for (i = 0U; i < sizeof(keys) / sizeof(keys[0]) && count < STM32_MAX_HOST_VALUES; i++) {
		value = NULL;
		if (stm32_host_value(device, keys[i], &value) == 0) {
			values[count].key = keys[i];
			values[count].value = value;
			count++;
		}
	}
	return count;
}

static int collect_plugins(Stm32DeviceState *device, AthrillDevicePluginPath plugins[STM32_MAX_PLUGINS])
{
	uint32 i;
	char key[64];
	char *mapping;
	for (i = 0U; i < STM32_MAX_PLUGINS; i++) {
		char *equals;
		snprintf(key, sizeof(key), "DEVICE_CONFIG_DEVICE_PLUGIN_%u", i);
		mapping = NULL;
		if (stm32_host_config_string(device, key, &mapping) != STD_E_OK) {
			break;
		}
		if (strlen(mapping) >= sizeof(device->plugin_mappings[i])) {
			return -1;
		}
		strcpy(device->plugin_mappings[i], mapping);
		mapping = device->plugin_mappings[i];
		equals = strchr(mapping, '=');
		if (equals == NULL || equals == mapping || equals[1] == 0) {
			return -1;
		}
		*equals = 0;
		{
			char *encoded;
			while ((encoded = strstr(mapping, "%2C")) != NULL ||
			       (encoded = strstr(mapping, "%2c")) != NULL) {
				*encoded = ',';
				memmove(encoded + 1, encoded + 3, strlen(encoded + 3) + 1U);
			}
		}
		plugins[i].compatible = mapping;
		plugins[i].library_path = equals + 1;
	}
	return (int)i;
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
int target_machine_validate_config(void *machine, void *process_state_plugin)
{
	char *value;
	uint32 address;
	const AthrillDevicePlugin *plugin = athrill_shared_library_symbol(
		process_state_plugin, "athrill_device_plugin_v1", NULL, 0);
	const std_bool inproc_sensor = plugin != NULL &&
		plugin->magic == ATHRILL_DEVICE_PLUGIN_MAGIC &&
		plugin->plugin_name != NULL && strcmp(plugin->plugin_name, "hakoniwa-sensor-device") == 0;
	const std_bool has_aircraft = athrill_machine_get_devcfg_string(machine,
		"HAKO_AIRCRAFT_CONFIG_PATH", &value, FALSE) == STD_E_OK;
	if (has_aircraft && !inproc_sensor) {
		fprintf(stderr, "ERROR: HAKO_AIRCRAFT_CONFIG_PATH is unavailable for multiple machines\n");
		return -1;
	}
	// The in-process sensor ignores the PDU asset settings when an aircraft path is present.
	if (!(has_aircraft && inproc_sensor) && athrill_machine_get_devcfg_string(machine,
		"HAKO_SENSOR_DEVICE_ASSET", &value, FALSE) == STD_E_OK) {
		fprintf(stderr, "ERROR: HAKO_SENSOR_DEVICE_ASSET is unavailable for multiple machines\n");
		return -1;
	}
	if (athrill_machine_get_devcfg_string(machine, "DEVICE_CONFIG_STM32_SENSOR_DEVICE", &value, FALSE) == STD_E_OK ||
	    athrill_machine_get_devcfg_value_hex(machine, "DEVICE_CONFIG_STM32_SENSOR_DEVICE", &address) == STD_E_OK ||
	    athrill_machine_get_devcfg_value(machine, "DEVICE_CONFIG_STM32_SENSOR_DEVICE", &address) == STD_E_OK) {
		fprintf(stderr, "ERROR: DEVICE_CONFIG_STM32_SENSOR_DEVICE is unavailable for multiple machines\n");
		return -1;
	}
	return 0;
}
#endif

void stm32_device_fail(Stm32DeviceState *device)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!athrill_machine_is_process(device->machine)) {
		device->failed = TRUE;
		return;
	}
#else
	(void)device;
#endif
	exit(1);
}

static void destroy_at_exit(void *context)
{
	stm32_device_tree_destroy(context);
}

std_bool stm32_device_tree_build(CpuType *cpu)
{
	Stm32DeviceState *device = &cpu->target_state.device;
	static const char *const target_compatibles[] = {
		"arm,cortex-m7", "arm,v7m-nvic", "arm,armv7m-systick",
		"arm,armv7m-mpu", "arm,armv7m-dwt", "arm,dtcm"
	};
	AthrillDeviceBuildOptions options;
	AthrillDevicePluginPath plugins[STM32_MAX_PLUGINS];
	AthrillDeviceHostValue host_values[STM32_MAX_HOST_VALUES];
	char *path = NULL;
	char *legacy_value = NULL;
	uint32 mhz;
	int plugin_count;
	stm32_host_reset_values(device);
	if (athrill_machine_get_devcfg_string(device->machine, "DEVICE_CONFIG_DEVICE_TREE", &path, TRUE) != STD_E_OK) {
		char *board = NULL;
		stm32_device_tree_destroy(device);
		/* The boards built by C code are gone (hakoniwalab/athrill-device#13):
		 * a configuration that still names one must not run without a board. */
		if (stm32_host_config_string(device, "DEVICE_CONFIG_STM32_BOARD", &board) == STD_E_OK) {
			printf("ERROR: DEVICE_CONFIG_STM32_BOARD %s needs DEVICE_CONFIG_DEVICE_TREE "
			       "(athrill-device boards/<board>/<board>.dtb); boards are built only from the Devicetree\n", board);
			stm32_device_fail(device);
		}
		return FALSE;
	}
	/* The C path makes these two configuration echoes while attaching its
	 * board and F-RAM.  The DT path consumes the same values through the graph;
	 * keep their one visible lookup so normalized consoles remain identical. */
	(void)athrill_machine_get_devcfg_string(device->machine, "DEVICE_CONFIG_STM32_BOARD", &legacy_value, TRUE);
	(void)athrill_machine_get_devcfg_string(device->machine, "DEVICE_CONFIG_STM32_FRAM_FILE", &legacy_value, TRUE);
	plugin_count = collect_plugins(device, plugins);
	if (plugin_count < 0) {
		stm32_device_tree_destroy(device);
		printf("DEVICE_TREE_ERROR code=plugin-config node=/ property=DEVICE_CONFIG_DEVICE_PLUGIN reason=expected-compatible=path\n");
		stm32_device_fail(device);
		return FALSE;
	}
	memset(&options, 0, sizeof(options));
	options.dtb_path = path;
	options.plugins = plugins;
	options.plugin_count = (uint32)plugin_count;
	options.target_compatibles = target_compatibles;
	options.target_compatible_count = sizeof(target_compatibles) / sizeof(target_compatibles[0]);
	options.maximum_dtb_size = 16U * 1024U * 1024U;
	if (athrill_machine_get_devcfg_value(device->machine, "DEVICE_CPU_FREQ", &mhz) != STD_E_OK) {
		printf("WARNING: no DEVICE_CPU_FREQ: the CPU and the devices run at %u MHz\n", cpu->cpu_freq);
	}
	device->frequency_hz = (uint64)cpu->cpu_freq * 1000000U;
	options.host_values = host_values;
	options.host_value_count = collect_host_values(device, host_values);
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	{
		const AthrillMachineDeviceBus bus = athrill_machine_device_bus(device->machine);

		options.bus.ops = bus.ops;
		options.bus.bus = bus.bus;
		options.bus.machine = bus.machine;
	}
#endif
	if (athrill_device_rebuild(device->runtime, &options, &target_ops, device, &device->runtime) != 0) {
		printf("ERROR: DEVICE_CONFIG_DEVICE_TREE build failed\n");
		stm32_device_fail(device);
		return FALSE;
	}
	/* The NVIC's size from its node (#62): the lines (athrill,num-irqs, which
	 * ICTR reports) and the implemented priority bits. */
	{
		uint32 num_irq, priority_bits;
		if (athrill_device_target_node_u32(device->runtime, "arm,v7m-nvic", "athrill,num-irqs",
				0U, &num_irq) != 0 || num_irq == 0U || num_irq > ARM_M_EXC_NUM - ARM_M_EXC_IRQ0 ||
		    athrill_device_target_node_u32(device->runtime, "arm,v7m-nvic",
				"arm,num-irq-priority-bits", 0U, &priority_bits) != 0 ||
		    priority_bits == 0U || priority_bits > 8U) {
			printf("DEVICE_TREE_ERROR code=nvic node=arm,v7m-nvic property=athrill,num-irqs "
			       "reason=needs athrill,num-irqs (1..%u) and arm,num-irq-priority-bits (1..8)\n",
			       ARM_M_EXC_NUM - ARM_M_EXC_IRQ0);
			stm32_device_fail(device);
			stm32_device_tree_destroy(device);
			return FALSE;
		}
		uint32 mpu_regions = 8U;
		if (athrill_device_target_node_u32(device->runtime, "arm,cortex-m7",
				"athrill,num-mpu-regions", 0U, &mpu_regions) == 0 &&
				mpu_regions != 8U && mpu_regions != 16U) {
			printf("DEVICE_TREE_ERROR code=mpu node=arm,cortex-m7 property=athrill,num-mpu-regions "
			       "reason=expected 8 or 16\n");
			stm32_device_fail(device);
			stm32_device_tree_destroy(device);
			return FALSE;
		}
		stm32_cpu_configure_nvic(cpu, num_irq, priority_bits, mpu_regions);
	}
	if (athrill_machine_register_device_cleanup(device->machine, destroy_at_exit, device) != 0) {
		printf("ERROR: can not register device tree cleanup\n");
		stm32_device_fail(device);
		stm32_device_tree_destroy(device);
		return FALSE;
	}
	return TRUE;
}

void stm32_device_tree_tick(Stm32DeviceState *device, DeviceClockType *clock)
{
	AthrillDeviceTickResult result;
	if (device->runtime == NULL) {
		return;
	}
	if (athrill_device_tick(device->runtime, clock->clock, &result) != 0) {
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		if (athrill_machine_stop_requested(device->machine)) {
			return;
		}
#endif
		printf("ERROR: device tree tick failed\n");
		stm32_device_fail(device);
		return;
	}
	if (result.next_event_interval < clock->min_intr_interval)
		clock->min_intr_interval =
		    result.next_event_interval;
	if (!result.can_skip) {
		clock->can_skip_clock = FALSE;
	}
}

std_bool stm32_device_tree_reset(Stm32DeviceState *device)
{
	return (device->runtime == NULL || athrill_device_reset(device->runtime) == 0) ? TRUE : FALSE;
}

void stm32_device_tree_finish(Stm32DeviceState *device)
{
	athrill_device_finish(device->runtime);
}

void stm32_device_tree_destroy(Stm32DeviceState *device)
{
	if (device->runtime != NULL) {
		athrill_device_destroy(device->runtime);
		device->runtime = NULL;
	}
}

std_bool stm32_device_tree_console_input(uint8 data)
{
	Stm32DeviceState *device = &virtual_cpu.target_state.device;

	return (device->runtime != NULL &&
		athrill_device_console_input(device->runtime, 0U, data) == 0) ? TRUE : FALSE;
}

std_bool target_console_input_supported(void)
{
	Stm32DeviceState *device = &virtual_cpu.target_state.device;

	return (device->runtime != NULL) ? TRUE : FALSE;
}

void target_console_input_arrived(void)
{
	Stm32DeviceState *device = &virtual_cpu.target_state.device;

	(void)athrill_device_console_arrived(device->runtime, 0U);
}
