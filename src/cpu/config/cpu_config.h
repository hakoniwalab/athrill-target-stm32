#ifndef ATHRILL_STM32_CPU_CONFIG_H
#define ATHRILL_STM32_CPU_CONFIG_H
#include "std_types.h"
#include "device_state.h"
#include <stdio.h>
#define CPU_CONFIG_CORE_NUM 1
#define CPU_CONFIG_CORE_ID_0 0
#define ATHRILL_TARGET_CPU_CONTEXT
#define ATHRILL_TARGET_DEVICE_CONTEXT

#define PC_SAMPLE_MAX 4096U

typedef struct TargetCpuState {
	std_bool initialized;	/* cpu_init() also runs at a host reset */
	uint32 nvic_num_irq;
	uint32 nvic_priority_bits;
	uint32 mpu_regions;
	uint32 pc_sample_used;
	uint64 sampled_clocks;
	uint64 halted_samples;
	uint32 sample_countdown;
	std_bool pc_sampling;
	uint32 pc_sample_start;
	uint64 run_steps;
	FILE *pc_trace;
	std_bool pc_trace_clocks;
	uint32 pc_trace_skip_remaining;
	uint32 pc_trace_remaining;
	std_bool print_state_hash;
	Stm32DeviceState device;
	/* Keep frequently accessed fields at small offsets. */
	uint32 pc_sample_block[PC_SAMPLE_MAX];
	uint32 pc_sample_count[PC_SAMPLE_MAX];
} TargetCpuStateType;

#endif
