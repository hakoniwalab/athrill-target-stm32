#ifndef ATHRILL_STM32_DEVICE_STATE_H
#define ATHRILL_STM32_DEVICE_STATE_H

#include "std_types.h"

#define ARM_M_SCS_DEVICE_SIZE	0x1000U
#define ARM_M_DWT_SIZE		0x1000U

struct TargetCoreTypeTag;
struct AthrillDeviceRuntime;
struct MpuAddressMap;
struct ConsoleInputBuffer;
struct AthrillDeviceMmioOps;
struct TargetDeviceState;

#define STM32_MAX_MMIO_ADAPTERS 64U
#define STM32_MAX_HOST_VALUES 32U
#define STM32_MAX_PLUGINS 32U
#define STM32_MAX_PLUGIN_MAPPING 1024U

typedef struct {
	const struct AthrillDeviceMmioOps *ops;
	void *instance;
	struct TargetDeviceState *device;
	uint32 region_index;
	std_bool active;
} MmioAdapter;

typedef struct {
	char key[64];
	char value[32];
} NumericHostValue;

typedef struct TargetDeviceState {
	uint64 systick_last_clock;
	uint64 systick_remainder;
	uint32 demcr;
	uint32 dwt_control;
	uint32 dwt_cycle_count;
	uint64 dwt_last_clock;
	struct TargetCoreTypeTag *core;
	const uint64 *clock;
	std_bool accessed;
	std_bool system_reset_requested;
	void *machine;
	struct MpuAddressMap *map;
	struct ConsoleInputBuffer *console_input;
	uint64 frequency_hz;
	/* Keep frequently accessed fields at small offsets. */
	uint8 scs_data[ARM_M_SCS_DEVICE_SIZE];
	uint8 dwt_data[ARM_M_DWT_SIZE];
	MmioAdapter mmio[STM32_MAX_MMIO_ADAPTERS];
	NumericHostValue numeric_host_values[STM32_MAX_HOST_VALUES];
	uint32 numeric_host_value_count;
	char machine_index[11];
	struct AthrillDeviceRuntime *runtime;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	std_bool failed;
#endif
	char plugin_mappings[STM32_MAX_PLUGINS][STM32_MAX_PLUGIN_MAPPING];
#ifdef EXDEV_ENABLE
	std_bool exdev_initialized;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	std_bool disable_exdev;
#endif
#endif
} Stm32DeviceState;

#endif
