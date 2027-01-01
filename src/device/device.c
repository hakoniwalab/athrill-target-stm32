#include "device.h"
#include <stdio.h>
#include <stdlib.h>
#include "cpuemu_ops.h"
#include "athrill_machine_thread.h"
#include "console_input_buffer.h"
#include "peripheral/arm_m_scs_device.h"
#include "peripheral/arm_m_dwt.h"
#include "device_tree.h"
#include "machine/machine_state.h"
#include "stm32_state.h"
#include "memory_window.h"
#include "athrill_device_if.h"
#ifdef EXDEV_ENABLE
#include "athrill_device.h"
#endif

void target_cpu_state(const AthrillStateParts *parts)
{
	CpuType *cpu = &virtual_cpu;
	TargetCoreType *core = &cpu->cores[0].core;
	TargetCpuStateType *state = &cpu->target_state;
	if (parts->mode == ATHRILL_STATE_LOADED) {
		cpu->current_core = &cpu->cores[0];
		memory_window_invalidate(core);
		return;
	}
	const AthrillStateIo *io = parts->begin(parts->context, "cpu", "", "stm32", 2);
	if (io) {
		if (io->mode == ATHRILL_STATE_ASK && state->pc_trace) {
			io->refuse(io->context, "DEVICE_CONFIG_ARM_PC_TRACE_FILE is open");
		}
		stm32_core_state(core, &state->device, io);
		parts->end(parts->context);
	}
}

void target_device_state(const AthrillStateParts *parts)
{
	Stm32DeviceState *device = &virtual_cpu.target_state.device;
	if (device->runtime) {
		athrill_device_state(device->runtime, parts);
	}
}

void stm32_device_request_system_reset(Stm32DeviceState *device)
{
	device->system_reset_requested = TRUE;
}

/*
 * The order device_supply_clock() ticks the devices in, written once: the
 * calls and the start-up log (TARGET_TICK lines; "devicetree" is where the
 * athrill-device models tick, in the order of its DEVICE_TICK lines). The
 * regression references record this order, so a change is reported.
 */
#define TARGET_TICKS(X) \
	X(arm_m_scs, arm_m_scs_tick(device, clock)) \
	X(devicetree, stm32_device_tree_tick(device, clock))

static void log_tick_order(void)
{
	static const char *const names[] = {
#define TICK_NAME(name, call)	#name,
		TARGET_TICKS(TICK_NAME)
#undef TICK_NAME
	};
	uint32 i;

	for (i = 0U; i < sizeof(names) / sizeof(names[0]); i++) {
		fprintf(stderr, "TARGET_TICK index=%u name=%s\n", i, names[i]);
	}
}

void device_init(CpuType *cpu, DeviceClockType *clock)
{
	Stm32DeviceState *device = &cpu->target_state.device;

	clock->target_device = device;
	device->core = &cpu->cores[0].core;
	device->clock = &clock->clock;
	device->machine = athrill_current_thread_machine();
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	device->failed = FALSE;
#endif
#if defined(EXDEV_ENABLE) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
	device->disable_exdev = !athrill_machine_is_process(device->machine);
#endif
	(void)snprintf(device->machine_index, sizeof(device->machine_index), "%u",
		athrill_machine_index(device->machine));
	device->map = &mpu_address_map;
	device->console_input = athrill_machine_console_input(device->machine);
	device->system_reset_requested = FALSE;
	clock->clock = 0U;
	clock->intclock = 0U;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	clock->can_skip_clock = TRUE;
	clock->is_halt = FALSE;
	arm_m_scs_reset(device);
	arm_m_dwt_reset(device);
	/* The board comes only from the Devicetree (DEVICE_CONFIG_DEVICE_TREE);
	 * without one, Athrill runs the CPU with these controllers and no board. */
	(void)stm32_device_tree_build(cpu);
	log_tick_order();
}

void device_supply_clock(DeviceClockType *clock)
{
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	Stm32DeviceState *device = clock->target_device;
#else
	Stm32DeviceState *device = &virtual_cpu.target_state.device;
#endif

	clock->can_skip_clock = TRUE;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
#define TICK_CALL(name, call)	call;
	TARGET_TICKS(TICK_CALL)
#undef TICK_CALL
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (device->failed) {
		return;
	}
#endif
	/* A model can request this reset from inside athrill_device_tick(). Defer
	 * it until that call has returned, then reset the existing graph in its
	 * dependency order. The simulation clock remains monotonic. */
	if (device->system_reset_requested) {
		arm_m_scs_reset(device);
		arm_m_dwt_reset(device);
		if (!stm32_device_tree_reset(device)) {
			printf("ERROR: device tree system reset failed\n");
			stm32_device_fail(device);
			return;
		}
		device->system_reset_requested = FALSE;
		clock->min_intr_interval = 1U;
		clock->can_skip_clock = FALSE;
		clock->is_halt = FALSE;
	}
#ifdef EXDEV_ENABLE
	/* External devices (memory.txt DEV) are registered when the program is loaded. */
	#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!device->disable_exdev)
#endif
	{
		if (!device->exdev_initialized) {
			device_init_athrill_exdev();
			device->exdev_initialized = TRUE;
		}
		device_supply_clock_exdev(clock);
	}
#endif
}

void device_reset(CpuType *cpu, DeviceClockType *clock)
{
	device_init(cpu, clock);
}

void device_get_clock(DeviceClockType *clock)
{
	(void)clock;
}

/* An interrupt request of a device: interrupt intno pending in the NVIC. */
void device_raise_int(uint16 intno)
{
	(void)intc_raise_intr(intno);
}

int intc_raise_intr(uint32 intno)
{
	return stm32_intc_raise_intr(virtual_cpu.target_state.device.core, intno);
}

int stm32_intc_raise_intr(TargetCoreType *core, uint32 intno)
{
	if (intno >= core->m.num_irq) {
		return -1;
	}
	core->m.pending[ARM_M_EXC_IRQ0 + intno] = 1U;
	core->m.pending_check = TRUE;
	return 0;
}

std_bool stm32_intc_irq_active(TargetCoreType *core, uint32 intno)
{
	if (intno >= core->m.num_irq) {
		return FALSE;
	}
	return core->m.active[ARM_M_EXC_IRQ0 + intno] != 0U;
}
