#include "athrill_machine_program.h"
#include "cpu.h"
#include "bus.h"
#include "std_cpu_ops.h"
#include "mpu.h"
#include "cpuemu_ops.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "arm_common/arm_m_exception.h"
#include "symbol_ops.h"
#include "device.h"
#include "device_tree.h"
#include "thumb_exec.h"
#include "athrill_idle_spin_halt.h"
#include "state_hash.h"
#include "athrill_machine_thread.h"
#include "machine/machine_state.h"

/* STM32F76x/H743: 4 priority bits, FPv5-D16; Cortex-M7 r1p0. */
#define STM32_CPUID		0x411FC270U
#define STM32_CCR_WRITABLE	0x0007031BU

ATHRILL_CPU_DEFINITION

/*
 * Rare paths called from cpu_supply_clock(), the hot path: kept out of line,
 * or their stack frames (symbol lookup buffers) would be set up at every
 * instruction.
 */
#if defined(__GNUC__) || defined(__clang__)
#define COLD_PATH	__attribute__((noinline, cold))
#else
#define COLD_PATH
#endif

COLD_PATH static void reset_core(const TargetCpuStateType *state, TargetCoreType *core)
{
	CoreIdType id = core->core_id;
	Stm32CoreContext context = core->context;

	memset(core, 0, sizeof(*core));
	core->core_id = id;
	core->context = context;
	core->reset_pending = TRUE;
	ArmMReset(&core->m, state->nvic_num_irq, state->nvic_priority_bits, TRUE);
	ArmMMPUReset(&core->m, state->mpu_regions);
	memory_window_invalidate(core);
	core->scs.cpuid = STM32_CPUID;
	core->scs.ccr_writable = STM32_CCR_WRITABLE;
}

/*
 * Reset as Armv7-M does it: the main stack pointer and the reset handler's
 * address are read from the first two words of the vector table. This is done
 * at the first clock, once the program has been loaded.
 */
COLD_PATH static Std_ReturnType take_reset(TargetCoreType *core)
{
	uint32 sp;
	uint32 entry;
	uint32 boot = STM32_RESET_VTOR;

	/* DEVICE_CONFIG_STM32_BOOT_ADDR: the vector table to boot from (BOOT_ADD0),
	 * e.g. an application after a bootloader */
	if (cpuemu_get_devcfg_value_hex("DEVICE_CONFIG_STM32_BOOT_ADDR", &boot) != STD_E_OK) {
		(void)cpuemu_get_devcfg_value("DEVICE_CONFIG_STM32_BOOT_ADDR", &boot);
	}
	if ((bus_get_data32(core->core_id, boot, &sp) != STD_E_OK)
		|| (bus_get_data32(core->core_id, boot + 4U, &entry) != STD_E_OK)) {
		printf("ERROR: no vector table at 0x%08x\n", boot);
		return STD_E_SEGV;
	}
	core->m.vtor = boot;	/* the boot address: the flash, aliased at 0 on the device */
	core->reg.r[CPU_REG_SP] = sp & ~3U;
	core->reg.pc = entry & ~1U;
	core->reg.r[CPU_REG_LR] = 0xFFFFFFFFU;
	core->reset_pending = FALSE;
	return STD_E_OK;
}

/* PROVISIONAL, for investigation: the instructions executed, and with
 * DEBUG_PC_SAMPLE_START (the instruction count to start at) a PC sample every
 * PC_SAMPLE_INTERVAL instructions (in 64-byte blocks), printed when the run ends. */
#define PC_SAMPLE_INTERVAL	1000U
static void record_sample(TargetCpuStateType *state, const TargetCoreType *core);

void cpu_trace_pc_record(TargetCoreType *core, uint32 pc)
{
	TargetCpuStateType *state = core->context.trace;

	if (state->pc_trace_skip_remaining != 0U) {
		state->pc_trace_skip_remaining--;
		return;
	}
	if (state->pc_trace_clocks) {
		fprintf(state->pc_trace, "%llu 0x%08X\n",
			(unsigned long long)*stm32_core_device(core)->clock, pc);
	}
	else {
		fprintf(state->pc_trace, "0x%08X\n", pc);
	}
	state->pc_trace_remaining--;
	if (state->pc_trace_remaining == 0U) {
		if (fclose(state->pc_trace) != 0) {
			fprintf(stderr, "ERROR: could not finish ARM PC trace\n");
		}
		state->pc_trace = NULL;
		core->context.trace = NULL;
	}
}

static void close_pc_trace(void)
{
	TargetCpuStateType *state = &virtual_cpu.target_state;

	if (state->pc_trace != NULL) {
		(void)fclose(state->pc_trace);
		state->pc_trace = NULL;
	}
}

static void open_pc_trace(TargetCpuStateType *state)
{
	char *path = NULL;
	uint32 count = 0U;
	uint32 skip = 0U;
	uint32 clocks = 0U;
	Std_ReturnType has_path;
	Std_ReturnType has_count;

	has_path = cpuemu_get_devcfg_string("DEVICE_CONFIG_ARM_PC_TRACE_FILE", &path);
	has_count = cpuemu_get_devcfg_value("DEVICE_CONFIG_ARM_PC_TRACE_COUNT", &count);
	(void)cpuemu_get_devcfg_value("DEVICE_CONFIG_ARM_PC_TRACE_SKIP", &skip);
	(void)cpuemu_get_devcfg_value("DEVICE_CONFIG_ARM_PC_TRACE_CLOCKS", &clocks);
	if ((has_path != STD_E_OK) && (has_count != STD_E_OK)) {
		return;
	}
	if ((has_path != STD_E_OK) || (has_count != STD_E_OK) || (count == 0U)) {
		fprintf(stderr, "WARNING: ARM PC trace needs a file and a nonzero count\n");
		return;
	}
	if (state->pc_trace != NULL) {
		(void)fclose(state->pc_trace);
	}
	state->pc_trace = fopen(path, "w");
	if (state->pc_trace == NULL) {
		fprintf(stderr, "ERROR: cannot open ARM PC trace %s\n", path);
		return;
	}
	state->pc_trace_skip_remaining = skip;
	state->pc_trace_remaining = count;
	state->pc_trace_clocks = clocks != 0U;
	#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (athrill_machine_is_process(athrill_current_thread_machine()))
#endif
	{
		atexit(close_pc_trace);
	}
	fprintf(stderr, "INFO: tracing %u instruction PCs after skipping %u to %s\n",
		count, skip, path);
}

static inline void sample_pc(TargetCpuStateType *state, const TargetCoreType *core)
{
	state->sampled_clocks++;
	if (!state->pc_sampling || (--state->sample_countdown != 0U)) {
		return;
	}
	state->sample_countdown = PC_SAMPLE_INTERVAL;
	record_sample(state, core);
}

COLD_PATH static void record_sample(TargetCpuStateType *state, const TargetCoreType *core)
{
	uint32 block = core->reg.pc >> 6;
	uint32 i;

	if (state->sampled_clocks < state->pc_sample_start) {
		return;
	}
	if (core->is_halt) {
		state->halted_samples++;
		return;
	}
	for (i = 0U; i < state->pc_sample_used; i++) {
		if (state->pc_sample_block[i] == block) {
			state->pc_sample_count[i]++;
			return;
		}
	}
	if (state->pc_sample_used < PC_SAMPLE_MAX) {
		state->pc_sample_block[state->pc_sample_used] = block;
		state->pc_sample_count[state->pc_sample_used] = 1U;
		state->pc_sample_used++;
	}
}

static void print_final_state_to(FILE *stream, std_bool consume)
{
	CpuType *cpu = &virtual_cpu;
	TargetCpuStateType *state = &cpu->target_state;
	const TargetCoreType *core = &cpu->cores[0].core;
	uint32 i;

	fprintf(stream, "SAMPLES halted=%llu steps=%llu\n", (unsigned long long)state->halted_samples,
		(unsigned long long)(state->sampled_clocks + state->run_steps));
	for (i = 0U; i < state->pc_sample_used; i++) {
		fprintf(stream, "SAMPLE 0x%08x %u\n", state->pc_sample_block[i] << 6, state->pc_sample_count[i]);
	}

	fprintf(stream, "FINAL pc=0x%08x lr=0x%08x sp=0x%08x ipsr=%u halt=%d primask=%u basepri=0x%x\n",
		core->reg.pc, core->reg.r[14], core->reg.r[13], core->m.ipsr, (int)core->is_halt, core->m.primask, core->m.basepri);
	if (state->print_state_hash) {
		/* cpu_init() can register this handler again on reset. */
		if (consume) {
			state->print_state_hash = FALSE;
		}
		stm32_print_state_hash(cpuemu_get_clock(), stream);
	}
}

static void print_final_state(void)
{
	print_final_state_to(stderr, TRUE);
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
void target_machine_finish(void)
{
#ifdef ATHRILL_ENABLE_JIT
	thumb_jit_finish(&virtual_cpu.cores[0].core);
#endif
	print_final_state_to(athrill_machine_diagnostics(athrill_current_thread_machine()), FALSE);
	stm32_device_tree_finish(&virtual_cpu.target_state.device);
}

void target_machine_destroy(void)
{
	CpuType *cpu = &virtual_cpu;
	close_pc_trace();
	for (CoreIdType i = 0; i < cpu->core_id_num; i++) {
#ifdef ATHRILL_ENABLE_JIT
		thumb_jit_destroy(&cpu->cores[i].core);
#endif
		free(cpu->cores[i].core.context.decode_cache);
	}
}
#endif

/* A mode of the device configuration: fast (default) or strict (the Arm pseudo-code only). */
static std_bool read_mode(const char *key)
{
	char *mode = NULL;

	if (cpuemu_get_devcfg_string(key, &mode) != STD_E_OK) {
		return TRUE;
	}
	if (strcmp(mode, "strict") == 0) {
		return FALSE;
	}
	if (strcmp(mode, "fast") != 0) {
		printf("WARNING: %s %s: fast or strict; fast is used\n", key, mode);
	}
	return TRUE;
}

void cpu_init(void)
{
	struct HostFunctionState *host_functions = athrill_current_program()->host_functions;
	CpuType *cpu = &virtual_cpu;
	TargetCpuStateType *state = &cpu->target_state;
	const MpuAddressMapType *mpu = &mpu_address_map;
	std_bool fp_host_fast;
	std_bool exec_fast;
	CoreIdType i;

	#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	const std_bool process = athrill_machine_is_process(athrill_current_thread_machine());
	if (process)
#endif
	{
		stm32_host_function_init();
	}
	stm32_idle_spin_halt_init();
	fp_host_fast = read_mode("DEVICE_CONFIG_ARM_FP_MODE");
	exec_fast = read_mode("DEVICE_CONFIG_ARM_EXEC_MODE");
	if (!athrill_machine_restoring()) {
		open_pc_trace(state);
	}
	state->pc_sampling = (cpuemu_get_devcfg_value("DEBUG_PC_SAMPLE_START", &state->pc_sample_start) == STD_E_OK);
	if (!state->initialized) {
		uint32 value;

		state->initialized = TRUE;
		/*
		 * The NVIC: its external interrupt lines and implemented priority bits
		 * come from the board's Devicetree (the NVIC node's athrill,num-irqs and
		 * arm,num-irq-priority-bits, stm32_cpu_configure_nvic after the build).
		 * Without a Devicetree (the instruction tests): the architecture's limit
		 * of lines and the STM32 family's 4 priority bits.
		 */
		state->nvic_num_irq = ARM_M_EXC_NUM - ARM_M_EXC_IRQ0;
		state->nvic_priority_bits = 4U;
		state->mpu_regions = 8U;
		state->sample_countdown = PC_SAMPLE_INTERVAL;
		state->print_state_hash = (cpuemu_get_devcfg_value("DEVICE_CONFIG_STATE_HASH", &value) == STD_E_OK)
			&& (value == 1U);
	}
	#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (process)
#endif
	{
		atexit(print_final_state);
	}
	for (i = 0; i < cpu->core_id_num; i++) {
		TargetCoreType *core = &cpu->cores[i].core;

		core->core_id = i;
		core->context.halt = &cpu->halt;
		core->context.host_functions = host_functions;
		core->context.mpu = mpu;
		core->context.device = &state->device;
		core->context.fp_host_fast = fp_host_fast;
#if defined(ATHRILL_ENABLE_JIT) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
		thumb_jit_init(core, process, athrill_machine_diagnostics(athrill_current_thread_machine()));
#endif
		core->context.exec_fast = exec_fast;
		core->context.trace = (state->pc_trace != NULL) ? state : NULL;
		thumb_init_decode_cache(core);
		reset_core(state, core);
	}
}

void cpu_reset(CoreIdType id)
{
	CpuType *cpu = &virtual_cpu;

	reset_core(&cpu->target_state, &cpu->cores[id].core);
}

void cpu_set_current_core(CoreIdType id)
{
	virtual_cpu.current_core = &virtual_cpu.cores[id];
}

std_bool cpu_is_halt(CoreIdType id)
{
	return virtual_cpu.cores[id].core.is_halt;
}

std_bool cpu_is_halt_all(void)
{
	return cpu_is_halt(0);
}

void cpu_mpu_construct_containers(CoreIdType id)
{
	(void)id;
}

/* The instruction the run stops at. */
COLD_PATH static void report_stop(const TargetCoreType *core, Std_ReturnType err)
{
	uint32 insn;
	uint32 length;
	const char *name = thumb_instruction_at(core, core->reg.pc, &insn, &length);
	const char *what = "unsupported instruction";

	if (err == STD_E_INVALID) {
		what = "UNPREDICTABLE instruction";
	}
	else if (err == STD_E_EXEC) {
		what = "lockup (a fault that cannot be taken) at instruction";
	}
	printf("ERROR: %s 0x%0*x (%s) at 0x%08x\n", what, (int)(length * 2U), insn, name, core->reg.pc);
}

Std_ReturnType cpu_supply_clock(CoreIdType id)
{
	return cpu_supply_clock_for(&virtual_cpu, id);
}

Std_ReturnType cpu_supply_clock_for(CpuType *cpu, CoreIdType id)
{
	TargetCoreType *core = &cpu->cores[id].core;
	Std_ReturnType err;

	if (core->reset_pending) {
		err = take_reset(core);
		if (err != STD_E_OK) {
			return err;
		}
	}
	core->internal_cycle++;
	sample_pc(&cpu->target_state, core);
	cpu->cores[id].elaps++;
	if (core->scs.reset_requested) {
		/* AIRCR.SYSRESETREQ */
		stm32_device_request_system_reset(&cpu->target_state.device);
		reset_core(&cpu->target_state, core);
		return STD_E_OK;
	}
	if (core->m.lockup) {
		/* ARM lockup: the core makes no progress until a reset. Idle so the
		 * clock advances (devices tick, the watchdog fires) instead of stopping
		 * the run; reset_core() clears the lockup when the reset arrives. */
		return STD_E_OK;
	}
	if (core->is_halt) {
		/* WFI, WFE: woken by an exception that would preempt were PRIMASK clear, or by an event (WFE) */
		uint32 primask = core->m.primask;

		core->m.primask = 0U;
		if ((ArmMPendingToTake(&core->m) != 0U) || (core->wfe && core->m.event)) {
			core->is_halt = FALSE;
			if (core->wfe) {
				core->m.event = FALSE;
			}
			core->wfe = FALSE;
		}
		core->m.primask = primask;
		if (core->is_halt) {
			return STD_E_OK;
		}
	}
	if (stm32_idle_ready(core)) {
		core->is_halt = TRUE;
		return STD_E_OK;
	}
	err = thumb_execute(core);
	if (err == STD_E_EXEC) {
		/* STD_E_EXEC == lockup (a fault that cannot be taken), entered this
		 * clock: report it once, then idle (the lockup check above idles the
		 * following clocks) so the watchdog can reset the core. */
		report_stop(core, err);
		return STD_E_OK;
	}
	if ((err == STD_E_DECODE) || (err == STD_E_INVALID)) {
		report_stop(core, err);
	}
	return err;
}

/*
 * Up to max_clocks instructions without the devices in between: stops when
 * the core halts or touches a device register (the devices then tick and
 * recompute their next event). The core's budget never passes a device
 * interrupt (min_intr_interval), and devices read the same clock on access.
 */
Std_ReturnType cpu_supply_clocks(CoreIdType core_id, uint64 max_clocks, uint64 *clock, uint64 *executed)
{
	return cpu_supply_clocks_for(&virtual_cpu, core_id, max_clocks, clock, executed);
}

Std_ReturnType cpu_supply_clocks_for(CpuType *cpu, CoreIdType core_id, uint64 max_clocks, uint64 *clock, uint64 *executed)
{
	TargetCoreType *core = &cpu->cores[core_id].core;
	TargetCpuStateType *state = &cpu->target_state;
	Std_ReturnType err = STD_E_OK;
	uint64 n = 0U;

	state->device.accessed = FALSE;
	while ((n < max_clocks) && !core->is_halt && !state->device.accessed) {
		std_bool special = core->reset_pending || core->scs.reset_requested
			|| core->m.lockup || stm32_idle_ready(core);
		uint64 k;

		if (!special && !state->pc_sampling) {
			/* the common case: instructions in a row, their counts added after */
			err = thumb_execute_run(core, max_clocks - n, clock, &k);
			n += k;
			core->internal_cycle += k;
			cpu->cores[core_id].elaps += k;
			state->run_steps += k;
			if (err == STD_E_EXEC && core->m.lockup) {
				/* The fast execution path must not stop the scheduler on ARM
				 * lockup. Keep advancing the virtual clock so the watchdog can
				 * request a system reset, as in the single-clock path below. */
				report_stop(core, err);
				err = STD_E_OK;
			}
			else if (err != STD_E_OK) {
				if ((err == STD_E_DECODE) || (err == STD_E_INVALID) || (err == STD_E_EXEC)) {
					report_stop(core, err);
				}
				break;
			}
			continue;
		}
		(*clock)++;
		n++;
		if (special) {
			err = cpu_supply_clock_for(cpu, core_id);
		}
		else {
			/* cpu_supply_clock() for a running core with nothing else to do */
			core->internal_cycle++;
			sample_pc(state, core);
			cpu->cores[core_id].elaps++;
			err = thumb_execute(core);
			if (err == STD_E_EXEC) {
				/* lockup: report once, then idle (next clock is 'special' and
				 * goes through cpu_supply_clock, which idles until reset). */
				report_stop(core, err);
				err = STD_E_OK;
			}
			else if ((err == STD_E_DECODE) || (err == STD_E_INVALID)) {
				report_stop(core, err);
			}
		}
		if (err != STD_E_OK) {
			break;
		}
	}
	*executed = n;
	return err;
}

void cpu_illegal_opcode_trap(CoreIdType id)
{
	(void)id;
}

std_bool cpu_illegal_access(CoreIdType id)
{
	std_bool v = virtual_cpu.cores[id].core.access_fault;

	virtual_cpu.cores[id].core.access_fault = FALSE;
	return v;
}

std_bool cpu_has_permission(CoreIdType id, MpuAddressRegionEnumType region,
                            CpuMemoryAccessType access, AthrillAddrType addr, AthrillAddrType size)
{
	(void)id;
	(void)region;
	(void)access;
	(void)addr;
	(void)size;
	return TRUE;
}

uint32 cpu_get_current_core_id(void)
{
	return virtual_cpu.current_core ? virtual_cpu.current_core->core.core_id : 0;
}

uint32 cpu_get_ep(const TargetCoreType *core)
{
	(void)core;
	return 0;
}

uint32 cpu_get_current_core_register(uint32 i)
{
	return virtual_cpu.current_core->core.reg.r[i & 0xFU];
}

AthrillAddrType cpu_get_current_core_pc(void)
{
	return virtual_cpu.current_core->core.reg.pc;
}

void cpu_set_core_pc(CoreIdType id, AthrillAddrType pc)
{
	virtual_cpu.cores[id].core.reg.pc = (uint32)pc;
}

uint32 cpu_get_current_core_sp(void)
{
	return virtual_cpu.current_core->core.reg.r[CPU_REG_SP];
}

uint32 cpu_get_current_core_ep(void)
{
	return 0;
}

AthrillAddrType cpu_get_return_addr(const TargetCoreType *core)
{
	return core->reg.r[CPU_REG_LR];
}

CoreIdType cpu_get_core_id(const TargetCoreType *core)
{
	return core->core_id;
}

/* The board's NVIC (device_tree.c, after the build, before the first
 * instruction): the reset state of every core with that size. */
void stm32_cpu_configure_nvic(CpuType *cpu, uint32 num_irq, uint32 priority_bits, uint32 mpu_regions)
{
	CoreIdType i;

	cpu->target_state.nvic_num_irq = num_irq;
	cpu->target_state.nvic_priority_bits = priority_bits;
	cpu->target_state.mpu_regions = mpu_regions;
	for (i = 0; i < cpu->core_id_num; i++) {
		ArmMReset(&cpu->cores[i].core.m, num_irq, priority_bits, TRUE);
		ArmMMPUReset(&cpu->cores[i].core.m, mpu_regions);
		memory_window_invalidate(&cpu->cores[i].core);
	}
}
