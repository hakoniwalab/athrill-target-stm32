#ifndef ATHRILL_STM32_MPU_CONFIG_H
#define ATHRILL_STM32_MPU_CONFIG_H
#include "std_types.h"
#include "loader/elf.h"
#define ATHRILL_TARGET_MPU_INIT
#define MPU_CONFIG_REGION_NUM UINT_C(13)
#define ELF_MACHINE_TYPE EM_ARM
#endif
