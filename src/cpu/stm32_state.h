#ifndef ATHRILL_STM32_STATE_H
#define ATHRILL_STM32_STATE_H

#include "athrill_state.h"
#include "target_cpu.h"
#include "device_state.h"

void stm32_core_state(TargetCoreType *core, Stm32DeviceState *device, const AthrillStateIo *io);

#endif
