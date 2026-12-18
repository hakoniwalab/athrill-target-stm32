#include "mpu.h"
#include "cpu.h"
#include "cpu_config.h"
#include "peripheral/arm_m_scs_device.h"
#include "peripheral/arm_m_dwt.h"

/* Flash and SRAM come from memory.txt (ROM and RAM lines); the Cortex-M
 * system devices are here; every SoC peripheral is an athrill-device model
 * created from the Devicetree (its MMIO windows are added at run time). An
 * access to an address none of them takes fails. */
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
#define DEVICE_DATA(member) NULL
#else
#define DEVICE_DATA(member) virtual_cpu.target_state.device.member
#endif

ATHRILL_MPU_MAP_DEFINITION = {.dynamic_map_num = 0, .dynamic_map = NULL, .map = {
		{.type = DEVICE, .is_malloc = FALSE, .permission = MPU_ADDRESS_REGION_PERM_ALL, .start = ARM_M_DWT_BASE, .size = ARM_M_DWT_SIZE, .mask = MPU_ADDRESS_REGION_MASK_ALL, .data = DEVICE_DATA(dwt_data), .ops = &arm_m_dwt_ops},
		{.type = DEVICE, .is_malloc = FALSE, .permission = MPU_ADDRESS_REGION_PERM_ALL, .start = ARM_M_SCS_DEVICE_BASE, .size = ARM_M_SCS_DEVICE_SIZE, .mask = MPU_ADDRESS_REGION_MASK_ALL, .data = DEVICE_DATA(scs_data), .ops = &arm_m_scs_ops},
	}
};

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
void target_mpu_init(MpuAddressMapType *map)
{
	Stm32DeviceState *device = &virtual_cpu.target_state.device;

	map->map[0].data = device->dwt_data;
	map->map[1].data = device->scs_data;
}
#endif
