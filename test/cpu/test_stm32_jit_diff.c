/* Differential test of the STM32 Thumb JIT against thumb_execute_run(). */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "target_cpu.h"
#include "device.h"
#include "memory_window.h"
#include "mpu.h"
#include "arm_common/arm_m_exception.h"
#include "std_errno.h"
#include "same_memory.h"

#define ROM_BASE 0x08000000U
#define ROM_SIZE 0x4000U
#define CODE_BASE (ROM_BASE + 0x100U)
#define RAM_BASE 0x20000000U
#define RAM_SIZE 0x1000U
#define DEVICE_ADDR 0x40000000U

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
static Stm32DeviceState test_device;
#else
CpuType virtual_cpu;
#define test_device virtual_cpu.target_state.device
#endif
static const AthrillIdleSpinHaltState halt;
/* Both runs use the same ROM; the interpreter warms the cache for the JIT. */
static TargetCoreType cache_owner;

static uint8 rom[ROM_SIZE];
static uint8 ram_a[RAM_SIZE];
static uint8 ram_b[RAM_SIZE];
static uint8 ram_seed[RAM_SIZE];
static uint8 *active_ram;
static uint32 device_value;
static uint32 device_writes;
static int failures;
static uint64 checks;
static uint64 memory_cases;
static uint64 memory_native_cases;
static uint64 memory_called_cases;
static TargetCoreType last_interpreter;
static TargetCoreType last_jit;

static std_bool holds(uint32 base, uint32 size, uint32 address, uint32 width)
{
	return ((address - base) < size) && ((size - (address - base)) >= width);
}

MpuAddressRegionOperationType default_memory_operation;
static MpuAddressRegionType regions[] = {
	{.type = GLOBAL_MEMORY, .start = RAM_BASE, .size = RAM_SIZE,
	 .mask = MPU_ADDRESS_REGION_MASK_ALL, .ops = &default_memory_operation},
	{.type = READONLY_MEMORY, .start = ROM_BASE, .size = ROM_SIZE, .data = rom,
	 .mask = MPU_ADDRESS_REGION_MASK_ALL, .ops = &default_memory_operation},
};
static MpuAddressMapType map = {.dynamic_map_num = 2U, .dynamic_map = regions};

static const uint64 *device_clock;	/* the run's clock, for the clock device at DEVICE_ADDR + 4 */

static Std_ReturnType memory_read(AthrillAddrType address, void *data, uint32 size)
{
	if (holds(RAM_BASE, RAM_SIZE, (uint32)address, size)) {
		memcpy(data, &active_ram[address - RAM_BASE], size);
	}
	else if (holds(ROM_BASE, ROM_SIZE, (uint32)address, size)) {
		memcpy(data, &rom[address - ROM_BASE], size);
	}
	else {
		if ((address == DEVICE_ADDR) && (size == 4U)) {
			memcpy(data, &device_value, 4U);
			return STD_E_OK;
		}
		if ((address == DEVICE_ADDR + 4U) && (size == 4U) && (device_clock != NULL)) {
			/* a device that reads the clock: what the instruction reading it must see */
			uint32 now = (uint32)*device_clock;

			memcpy(data, &now, 4U);
			return STD_E_OK;
		}
		return STD_E_SEGV;
	}
	return STD_E_OK;
}

static Std_ReturnType memory_write(AthrillAddrType address, const void *data, uint32 size)
{
	if ((address == DEVICE_ADDR) && (size == 4U)) {
		memcpy(&device_value, data, 4U);
		device_writes++;
		test_device.accessed = TRUE;
		return STD_E_OK;
	}
	if (!holds(RAM_BASE, RAM_SIZE, (uint32)address, size)) {
		return STD_E_SEGV;
	}
	memcpy(&active_ram[address - RAM_BASE], data, size);
	return STD_E_OK;
}

Std_ReturnType mpu_get_data8(CoreIdType c, AthrillAddrType a, uint8 *d) { (void)c; return memory_read(a, d, 1U); }
Std_ReturnType mpu_get_data16(CoreIdType c, AthrillAddrType a, uint16 *d) { (void)c; return memory_read(a, d, 2U); }
Std_ReturnType mpu_get_data32(CoreIdType c, AthrillAddrType a, uint32 *d) { (void)c; return memory_read(a, d, 4U); }
Std_ReturnType mpu_put_data8(CoreIdType c, AthrillAddrType a, uint8 d) { (void)c; return memory_write(a, &d, 1U); }
Std_ReturnType mpu_put_data16(CoreIdType c, AthrillAddrType a, uint16 d) { (void)c; return memory_write(a, &d, 2U); }
Std_ReturnType mpu_put_data32(CoreIdType c, AthrillAddrType a, uint32 d) { (void)c; return memory_write(a, &d, 4U); }

Std_ReturnType cpuemu_get_devcfg_value(const char *key, uint32 *value)
{
	(void)key;
	(void)value;
	return STD_E_NOENT;
}
int athrill_host_function_find_from(const struct HostFunctionState *state, AthrillAddrType address)
{
	(void)state;
	(void)address;
	return -1;
}
std_bool athrill_host_function_invoke_from(struct HostFunctionState *state, CoreIdType id, int function_id)
{
	(void)state;
	(void)id;
	(void)function_id;
	return FALSE;
}
AthrillAddrType athrill_idle_spin_halt_idle_pc(void) { return 0U; }
void cpu_trace_pc_record(TargetCoreType *core, uint32 pc) { (void)core; (void)pc; }

static void put16(uint32 address, uint16 value)
{
	uint32 off = address - ROM_BASE;
	rom[off] = (uint8)value;
	rom[off + 1U] = (uint8)(value >> 8);
}

static void put32(uint32 address, uint32 value)
{
	memcpy(&rom[address - ROM_BASE], &value, 4U);
}

/* The decoder represents a 32-bit Thumb instruction as first:second. */
static void put_insn32(uint32 address, uint32 insn)
{
	put16(address, (uint16)(insn >> 16));
	put16(address + 2U, (uint16)insn);
}

static void put_bl(uint32 pc, uint32 target)
{
	uint32 imm = target - (pc + 4U);
	uint32 s = (imm >> 24) & 1U;
	uint32 i1 = (imm >> 23) & 1U;
	uint32 i2 = (imm >> 22) & 1U;
	uint32 j1 = (i1 ^ s) ^ 1U;
	uint32 j2 = (i2 ^ s) ^ 1U;

	put16(pc, (uint16)(0xF000U | (s << 10) | ((imm >> 12) & 0x3FFU)));
	put16(pc + 2U, (uint16)(0xD000U | (j1 << 13) | (j2 << 11) | ((imm >> 1) & 0x7FFU)));
}

static void put_b(uint32 pc, uint32 target)
{
	uint32 imm = (target - (pc + 4U)) >> 1;

	put16(pc, (uint16)(0xE000U | (imm & 0x7FFU)));
}

static void init_core(TargetCoreType *core, uint32 pc)
{
	uint32 i;

	memset(core, 0, sizeof(*core));
	core->context.halt = &halt;
	core->context.mpu = &map;
	core->context.device = &test_device;
	core->context.decode_cache = cache_owner.context.decode_cache;
	core->context.exec_fast = TRUE;
	core->context.fp_host_fast = TRUE;
	ArmMReset(&core->m, 32U, 4U, TRUE);
	core->reg.pc = pc;
	core->reg.next_pc = pc;
	core->reg.r[13] = RAM_BASE + RAM_SIZE - 0x20U;
	core->reg.r[14] = (CODE_BASE + 0x301U);
	core->reg.apsr = ARM_APSR_Q | (0xAU << ARM_APSR_BITPOS_GE);
	core->reg.fpscr = 0x01C00013U;
	for (i = 0U; i < 32U; i++) {
		core->reg.s[i] = 0x01010101U * i;
	}
	core->m.vtor = ROM_BASE;
}

static int same_result(const char *name, Std_ReturnType ea, Std_ReturnType eb,
	uint64 ca, uint64 cb, uint64 xa, uint64 xb, uint32 dva, uint32 dvb,
	uint32 dwa, uint32 dwb, const TargetCoreType *a, const TargetCoreType *b)
{
	checks++;
	if ((ea == eb) && (ca == cb) && (xa == xb) && (dva == dvb) && (dwa == dwb)
		&& (memcmp(a, b, offsetof(TargetCoreType, context)) == 0) && same_memory(ram_a, ram_b, RAM_SIZE)) {
		return 1;
	}
	failures++;
	if (failures <= 20) {
		printf("FAIL %s: err %d/%d clock %llu/%llu executed %llu/%llu pc %08x/%08x next %08x/%08x apsr %08x/%08x device %08x/%08x writes %u/%u mem %s\n",
			name, ea, eb, (unsigned long long)ca, (unsigned long long)cb,
			(unsigned long long)xa, (unsigned long long)xb, a->reg.pc, b->reg.pc,
			a->reg.next_pc, b->reg.next_pc, a->reg.apsr, b->reg.apsr,
			dva, dvb, dwa, dwb, same_memory(ram_a, ram_b, RAM_SIZE) ? "same" : "diff");
	}
	return 0;
}

static ThumbJitDiffStats run_pair(const char *name, const TargetCoreType *initial, uint64 budget)
{
	TargetCoreType a = *initial;
	TargetCoreType b = *initial;
	Std_ReturnType ea;
	Std_ReturnType eb;
	uint64 ca = 17U, cb = 17U, xa = 0U, xb = 0U;
	uint32 dva, dvb, dwa, dwb;
	ThumbJitDiffStats stats;

	memcpy(ram_a, ram_seed, RAM_SIZE);
	memcpy(ram_b, ram_seed, RAM_SIZE);
	thumb_jit_diff_reset();
	thumb_invalidate_code(&cache_owner, ROM_BASE, ROM_SIZE);
	thumb_jit_diff_set_enabled(FALSE);
	regions[0].data = active_ram = ram_a;
	test_device.accessed = FALSE;
	device_value = 0x13579BDFU;
	device_writes = 0U;
	device_clock = &ca;
	ea = thumb_execute_run(&a, budget, &ca, &xa);
	dva = device_value;
	dwa = device_writes;
	thumb_jit_diff_set_enabled(TRUE);
	regions[0].data = active_ram = ram_b;
	test_device.accessed = FALSE;
	device_value = 0x13579BDFU;
	device_writes = 0U;
	device_clock = &cb;
	eb = thumb_execute_run(&b, budget, &cb, &xb);
	device_clock = NULL;
	dvb = device_value;
	dwb = device_writes;
	same_result(name, ea, eb, ca, cb, xa, xb, dva, dvb, dwa, dwb, &a, &b);
	last_interpreter = a;
	last_jit = b;
	thumb_jit_diff_get_stats(&stats);
	return stats;
}

static void require_counter(const char *name, const ThumbJitDiffStats *stats, uint32 which)
{
	if (stats->native[which] == 0U) {
		printf("FAIL %s: native counter %u was not reached\n", name, which);
		failures++;
	}
}

static uint16 mov_i(uint32 d, uint32 imm) { return (uint16)(0x2000U | (d << 8) | imm); }
static uint16 mov_r(uint32 d, uint32 m) { return (uint16)(0x4600U | ((d & 8U) << 4) | (m << 3) | (d & 7U)); }
static uint16 cmp_i(uint32 n, uint32 imm) { return (uint16)(0x2800U | (n << 8) | imm); }
static uint16 cmp_r(uint32 n, uint32 m) { return (uint16)(0x4280U | (m << 3) | n); }
static uint16 add_i3(uint32 d, uint32 n, uint32 imm) { return (uint16)(0x1C00U | (imm << 6) | (n << 3) | d); }
static uint16 sub_i3(uint32 d, uint32 n, uint32 imm) { return (uint16)(0x1E00U | (imm << 6) | (n << 3) | d); }
static uint16 add_i8(uint32 d, uint32 imm) { return (uint16)(0x3000U | (d << 8) | imm); }
static uint16 sub_i8(uint32 d, uint32 imm) { return (uint16)(0x3800U | (d << 8) | imm); }
static uint16 add_r(uint32 d, uint32 n, uint32 m) { return (uint16)(0x1800U | (m << 6) | (n << 3) | d); }
static uint16 sub_r(uint32 d, uint32 n, uint32 m) { return (uint16)(0x1A00U | (m << 6) | (n << 3) | d); }
static uint16 ldr_i(uint32 t, uint32 n, uint32 imm5) { return (uint16)(0x6800U | (imm5 << 6) | (n << 3) | t); }
static uint16 str_i(uint32 t, uint32 n, uint32 imm5) { return (uint16)(0x6000U | (imm5 << 6) | (n << 3) | t); }
static uint16 ldrb_i(uint32 t, uint32 n, uint32 imm5) { return (uint16)(0x7800U | (imm5 << 6) | (n << 3) | t); }
static uint16 ldrh_i(uint32 t, uint32 n, uint32 imm5) { return (uint16)(0x8800U | (imm5 << 6) | (n << 3) | t); }
static uint16 ldr_reg16(uint32 op, uint32 t, uint32 n, uint32 m)
{
	return (uint16)(0x5000U | (op << 9) | (m << 6) | (n << 3) | t);
}

static uint32 wide_imm12(uint16 first, uint32 n, uint32 t, uint32 imm12)
{
	return (((uint32)(first | n)) << 16) | (t << 12) | imm12;
}

static uint32 wide_imm8(uint16 first, uint32 n, uint32 t, uint32 mode, uint32 imm8)
{
	return (((uint32)(first | n)) << 16) | (t << 12) | (mode << 8) | imm8;
}

static uint32 wide_reg(uint16 first, uint32 n, uint32 t, uint32 m, uint32 shift)
{
	return (((uint32)(first | n)) << 16) | (t << 12) | (shift << 4) | m;
}

static ThumbJitDiffStats run_memory_case(const char *name, TargetCoreType *core,
	uint32 insn, uint32 length, uint32 memory_class)
{
	ThumbJitDiffStats stats;
	uint64 native;

	if (length == 2U) {
		put16(core->reg.pc, (uint16)insn);
	} else {
		put_insn32(core->reg.pc, insn);
	}
	put16(core->reg.pc + length, 0xBF00U);
	stats = run_pair(name, core, 1U);
	native = stats.memory_native_class[memory_class];
	memory_cases++;
	memory_native_cases += native;
	memory_called_cases += stats.called;
	if ((native + stats.called) != 1U) {
		printf("FAIL %s: memory path native=%llu called=%llu\n", name,
			(unsigned long long)native, (unsigned long long)stats.called);
		failures++;
	}
	printf("memory path %s: %s\n", name, native != 0U ? "native" : "called");
	return stats;
}

static void one_native(const char *name, TargetCoreType *core, uint16 insn, uint32 counter)
{
	ThumbJitDiffStats stats;

	put16(core->reg.pc, insn);
	put16(core->reg.pc + 2U, 0xBF00U);
	stats = run_pair(name, core, 1U);
	require_counter(name, &stats, counter);
}

static void require_fault_bits(const char *name, uint32 set, uint32 clear, uint32 bfar)
{
	if (((last_interpreter.m.cfsr & set) != set) || ((last_interpreter.m.cfsr & clear) != 0U)
		|| (((set & ARM_M_BFSR_BFARVALID) != 0U) && (last_interpreter.m.bfar != bfar))) {
		printf("FAIL %s: CFSR=%08x BFAR=%08x expected-set=%08x expected-clear=%08x expected-BFAR=%08x\n",
			name, last_interpreter.m.cfsr, last_interpreter.m.bfar, set, clear, bfar);
		failures++;
	}
}

static void test_fault_classification(void)
{
	TargetCoreType core;
	const uint32 unmapped = 0x60000000U;
	const uint32 ram_end = RAM_BASE + RAM_SIZE;

	/* A successful instruction must discard details left by an earlier step, with or without JIT. */
	init_core(&core, CODE_BASE);
	core.data_fault_valid = TRUE;
	core.data_fault_address = 0xDEADBEEFU;
	core.alignment_fault = TRUE;
	put16(CODE_BASE, mov_i(0U, 1U));
	(void)run_pair("fault metadata is instruction-scoped", &core, 1U);
	if (last_interpreter.data_fault_valid || last_interpreter.alignment_fault) {
		printf("FAIL fault metadata is instruction-scoped: valid=%u alignment=%u\n",
			last_interpreter.data_fault_valid, last_interpreter.alignment_fault);
		failures++;
	}

	init_core(&core, CODE_BASE);
	core.reg.r[1] = unmapped;
	put16(CODE_BASE, ldr_i(0U, 1U, 0U));
	(void)run_pair("precise load BusFault records BFAR", &core, 1U);
	require_fault_bits("precise load BusFault records BFAR",
		ARM_M_BFSR_PRECISERR | ARM_M_BFSR_BFARVALID, ARM_M_UFSR_UNALIGNED << 16, unmapped);

	init_core(&core, CODE_BASE);
	core.reg.r[0] = 0x12345678U;
	core.reg.r[1] = unmapped;
	put16(CODE_BASE, str_i(0U, 1U, 0U));
	(void)run_pair("precise store BusFault records BFAR", &core, 1U);
	require_fault_bits("precise store BusFault records BFAR",
		ARM_M_BFSR_PRECISERR | ARM_M_BFSR_BFARVALID, ARM_M_UFSR_UNALIGNED << 16, unmapped);

	/* The split unaligned read must report the byte that actually failed. */
	init_core(&core, CODE_BASE);
	core.reg.r[1] = ram_end - 1U;
	put16(CODE_BASE, ldr_i(0U, 1U, 0U));
	(void)run_pair("split load records first failing byte", &core, 1U);
	require_fault_bits("split load records first failing byte",
		ARM_M_BFSR_PRECISERR | ARM_M_BFSR_BFARVALID, ARM_M_UFSR_UNALIGNED << 16, ram_end);

	/* LDRD uses MemA: misalignment is UsageFault.UNALIGNED, never a data BusFault. */
	init_core(&core, CODE_BASE);
	core.reg.r[7] = RAM_BASE + 0x301U;
	put_insn32(CODE_BASE, 0xE9D78904U);
	(void)run_pair("required alignment raises UsageFault", &core, 1U);
	require_fault_bits("required alignment raises UsageFault", ARM_M_UFSR_UNALIGNED << 16,
		ARM_M_BFSR_PRECISERR | ARM_M_BFSR_BFARVALID, 0U);

	/* Instruction fetch failures set IBUSERR and do not manufacture BFAR evidence. */
	init_core(&core, unmapped);
	(void)run_pair("instruction BusFault does not set BFAR", &core, 1U);
	require_fault_bits("instruction BusFault does not set BFAR", 1U << 8,
		ARM_M_BFSR_PRECISERR | ARM_M_BFSR_BFARVALID, 0U);
}

/* A division by zero with the trap on ends the block: nothing after it runs before its UsageFault. */
static void test_division_by_zero(void)
{
	static const struct {
		const char *name;
		uint32 insn;	/* r2 = r1 / r0 */
	} divisions[] = {
		{"UDIV by zero traps", 0xFBB1F2F0U}, {"SDIV by zero traps", 0xFB91F2F0U}
	};
	TargetCoreType core;
	uint32 i;

	for (i = 0U; i < 2U; i++) {
		init_core(&core, CODE_BASE);
		core.reg.r[0] = 0U;
		core.reg.r[1] = 7U;
		core.m.ccr |= ARM_M_CCR_DIV_0_TRP;
		put_insn32(CODE_BASE, divisions[i].insn);
		put16(CODE_BASE + 4U, add_i8(3U, 1U));
		put16(CODE_BASE + 6U, add_i8(3U, 1U));
		(void)run_pair(divisions[i].name, &core, 3U);
		require_fault_bits(divisions[i].name, ARM_M_UFSR_DIVBYZERO << 16, 0U, 0U);
	}
}

static void test_data(void)
{
	static const uint32 edge[] = { 0U, 1U, 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFFU };
	static const uint32 imm8[] = { 0U, 1U, 0x7FU, 0x80U, 0xFFU };
	TargetCoreType core;
	uint32 i, j;

	for (i = 0U; i < 5U; i++) {
		init_core(&core, CODE_BASE);
		core.reg.apsr |= (i & 0xFU) << 28;
		one_native("MOVS immediate", &core, mov_i(2U, imm8[i]), THUMB_JIT_DIFF_MOV_I);
		init_core(&core, CODE_BASE);
		core.reg.r[3] = edge[i];
		one_native("MOV register", &core, mov_r(9U, 3U), THUMB_JIT_DIFF_MOV_R);
		init_core(&core, CODE_BASE + 2U);
		one_native("MOV from PC", &core, mov_r(4U, 15U), THUMB_JIT_DIFF_MOV_R);
		for (j = 0U; j < 5U; j++) {
			init_core(&core, CODE_BASE);
			core.reg.r[1] = edge[i];
			core.reg.r[2] = edge[j];
			one_native("CMP immediate", &core, cmp_i(1U, imm8[j]), THUMB_JIT_DIFF_CMP_I);
			one_native("CMP register", &core, cmp_r(1U, 2U), THUMB_JIT_DIFF_CMP_R);
			one_native("ADDS imm3", &core, add_i3(1U, 1U, j & 7U), THUMB_JIT_DIFF_ADD_I3);
			one_native("SUBS imm3", &core, sub_i3(1U, 1U, j & 7U), THUMB_JIT_DIFF_SUB_I3);
			one_native("ADDS imm8", &core, add_i8(1U, imm8[j]), THUMB_JIT_DIFF_ADD_I8);
			one_native("SUBS imm8", &core, sub_i8(1U, imm8[j]), THUMB_JIT_DIFF_SUB_I8);
			one_native("ADDS register", &core, add_r(1U, 1U, 2U), THUMB_JIT_DIFF_ADD_R);
			one_native("SUBS register", &core, sub_r(1U, 1U, 2U), THUMB_JIT_DIFF_SUB_R);
			core.reg.r[2] = core.reg.r[1];
			one_native("ADDS Rn equals Rm", &core, add_r(1U, 2U, 2U), THUMB_JIT_DIFF_ADD_R);
			one_native("SUBS Rn equals Rm", &core, sub_r(1U, 2U, 2U), THUMB_JIT_DIFF_SUB_R);
		}
	}
}

static void test_branches(void)
{
	TargetCoreType core;
	ThumbJitDiffStats stats;
	uint32 cond, nzcv, value;

	for (cond = 0U; cond < 14U; cond++) {
		for (nzcv = 0U; nzcv < 16U; nzcv++) {
			init_core(&core, CODE_BASE);
			core.reg.apsr = (core.reg.apsr & 0x0FFFFFFFU) | (nzcv << 28);
			put16(CODE_BASE, (uint16)(0xD000U | (cond << 8) | 1U));
			stats = run_pair("B conditional", &core, 1U);
			require_counter("B conditional", &stats, THUMB_JIT_DIFF_B_COND);
		}
	}
	for (value = 0U; value < 2U; value++) {
		init_core(&core, CODE_BASE);
		core.reg.r[3] = value;
		put16(CODE_BASE, (uint16)(0xB100U | (1U << 3) | 3U));
		stats = run_pair("CBZ", &core, 1U);
		require_counter("CBZ", &stats, THUMB_JIT_DIFF_CBZ);
		put16(CODE_BASE, (uint16)(0xB900U | (1U << 3) | 3U));
		stats = run_pair("CBNZ", &core, 1U);
		require_counter("CBNZ", &stats, THUMB_JIT_DIFF_CBNZ);
	}
	init_core(&core, CODE_BASE);
	put16(CODE_BASE, 0xE002U);
	stats = run_pair("B forward", &core, 1U);
	require_counter("B forward", &stats, THUMB_JIT_DIFF_B);
	init_core(&core, CODE_BASE + 8U);
	put16(CODE_BASE + 8U, 0xE7FAU);
	stats = run_pair("B backward", &core, 1U);
	require_counter("B backward", &stats, THUMB_JIT_DIFF_B);
	init_core(&core, CODE_BASE);
	put_bl(CODE_BASE, CODE_BASE + 12U);
	stats = run_pair("BL forward", &core, 1U);
	require_counter("BL forward", &stats, THUMB_JIT_DIFF_BL);
	if (last_interpreter.reg.r[14] != last_jit.reg.r[14]) {
		printf("FAIL BL forward LR differs\n"); failures++;
	}
	init_core(&core, CODE_BASE + 16U);
	put_bl(CODE_BASE + 16U, CODE_BASE);
	stats = run_pair("BL backward", &core, 1U);
	require_counter("BL backward", &stats, THUMB_JIT_DIFF_BL);
}

/* one 32-bit instruction (then a NOP), run with a budget of one */
static void one_native32(const char *name, TargetCoreType *core, uint32 insn, uint32 counter)
{
	ThumbJitDiffStats stats;

	put_insn32(core->reg.pc, insn);
	put16(core->reg.pc + 4U, 0xBF00U);
	stats = run_pair(name, core, 1U);
	require_counter(name, &stats, counter);
}

/* the high-register, SP, extend, shift, barrier, MOVW and wide-branch forms the JIT emits natively */
static void test_more_natives(void)
{
	static const uint32 edge[] = { 0U, 1U, 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFFU, 0x12345678U, 0x80FF7F01U };
	static const uint32 amounts[] = { 0U, 1U, 5U, 16U, 31U };
	static const uint32 imm16s[] = { 0U, 0xFFFFU, 0x1234U, 0x8A5CU };
	TargetCoreType core;
	uint32 i, j, k, op, c, cond, nzcv;

	for (i = 0U; i < 7U; i++) {
		for (j = 0U; j < 7U; j++) {
			init_core(&core, CODE_BASE);
			core.reg.r[2] = edge[i]; core.reg.r[3] = edge[j]; core.reg.r[9] = edge[j]; core.reg.r[12] = edge[i];
			core.reg.apsr = (core.reg.apsr & 0x0FFFFFFFU) | (((i * 7U + j) & 0xFU) << 28);
			one_native("CMP high Rn", &core, (uint16)(0x4500U | (1U << 7) | (3U << 3) | 1U), THUMB_JIT_DIFF_CMP_HI);	/* CMP r9, r3 */
			one_native("CMP high Rm", &core, (uint16)(0x4500U | (12U << 3) | 2U), THUMB_JIT_DIFF_CMP_HI);		/* CMP r2, r12 */
			one_native("ADD high Rd", &core, (uint16)(0x4400U | (1U << 7) | (3U << 3) | 1U), THUMB_JIT_DIFF_ADD_HI);	/* ADD r9, r3 */
			one_native("ADD high Rm", &core, (uint16)(0x4400U | (12U << 3) | 2U), THUMB_JIT_DIFF_ADD_HI);		/* ADD r2, r12 */
		}
		init_core(&core, CODE_BASE);
		core.reg.r[5] = edge[i];
		one_native("UXTB", &core, (uint16)(0xB2C0U | (5U << 3) | 1U), THUMB_JIT_DIFF_EXTEND);
		one_native("UXTH", &core, (uint16)(0xB280U | (5U << 3) | 1U), THUMB_JIT_DIFF_EXTEND);
		one_native("SXTB", &core, (uint16)(0xB240U | (5U << 3) | 1U), THUMB_JIT_DIFF_EXTEND);
		one_native("SXTH", &core, (uint16)(0xB200U | (5U << 3) | 5U), THUMB_JIT_DIFF_EXTEND);
		for (op = 0U; op < 3U; op++) {
			for (k = 0U; k < 5U; k++) {
				for (c = 0U; c < 2U; c++) {
					if ((op != 0U) && (amounts[k] == 0U)) {
						continue;	/* LSR/ASR #32: called */
					}
					init_core(&core, CODE_BASE);
					core.reg.r[6] = edge[i];
					core.reg.apsr = (core.reg.apsr & 0x0FFFFFFFU) | (c ? ARM_APSR_C : 0U) | ARM_APSR_V;
					one_native(op == 0U ? "LSLS/MOVS imm" : op == 1U ? "LSRS imm" : "ASRS imm", &core,
						(uint16)((op << 11) | (amounts[k] << 6) | (6U << 3) | 4U), THUMB_JIT_DIFF_MOVS_SHIFT);
				}
			}
		}
	}
	for (k = 0U; k < 4U; k++) {
		init_core(&core, CODE_BASE + 0x40U);
		one_native("ADD Rd, SP, imm", &core, (uint16)(0xA800U | (3U << 8) | (k * 77U)), THUMB_JIT_DIFF_SP_IMM);
		one_native("ADD SP, imm", &core, (uint16)(0xB000U | (k * 31U)), THUMB_JIT_DIFF_SP_IMM);
		one_native("SUB SP, imm", &core, (uint16)(0xB080U | (k * 31U)), THUMB_JIT_DIFF_SP_IMM);
		init_core(&core, CODE_BASE + 0x40U);
		one_native32("MOVW", &core, (((uint32)(0xF240U | (((imm16s[k] >> 11) & 1U) << 10) | (imm16s[k] >> 12))) << 16)
			| (((imm16s[k] >> 8) & 7U) << 12) | (7U << 8) | (imm16s[k] & 0xFFU), THUMB_JIT_DIFF_MOVW);
	}
	init_core(&core, CODE_BASE + 0x40U);
	one_native32("DMB", &core, 0xF3BF8F5FU, THUMB_JIT_DIFF_BARRIER);
	one_native32("DSB", &core, 0xF3BF8F4FU, THUMB_JIT_DIFF_BARRIER);
	one_native32("ISB", &core, 0xF3BF8F6FU, THUMB_JIT_DIFF_BARRIER);
	for (cond = 0U; cond < 14U; cond++) {
		for (nzcv = 0U; nzcv < 16U; nzcv++) {
			init_core(&core, CODE_BASE + 0x40U);
			core.reg.apsr = (core.reg.apsr & 0x0FFFFFFFU) | (nzcv << 28);
			one_native32("B.W conditional forward", &core, ((uint32)(0xF000U | (cond << 6)) << 16) | 0x8000U | 4U,
				THUMB_JIT_DIFF_B_COND_W);
			one_native32("B.W conditional backward", &core,
				((uint32)(0xF000U | (1U << 10) | (cond << 6) | 0x3FU) << 16) | 0x8000U | (1U << 13) | (1U << 11) | 0x7F8U,
				THUMB_JIT_DIFF_B_COND_W);
		}
	}
	init_core(&core, CODE_BASE + 0x40U);
	one_native32("B.W forward", &core, (0xF000U << 16) | 0x9000U | (1U << 13) | (1U << 11) | 4U, THUMB_JIT_DIFF_B_W);
	one_native32("B.W backward", &core, ((uint32)(0xF000U | (1U << 10) | 0x3FFU) << 16) | 0x9000U | (1U << 13) | (1U << 11) | 0x7F8U,
		THUMB_JIT_DIFF_B_W);
}

/* ADD{S}.W, SUB{S}.W, CMP.W and MOV{S}.W with a modified immediate (every ThumbExpandImm form) */
static uint32 dp_imm(uint32 first, uint32 n, uint32 d, uint32 imm12)
{
	return ((first | (((imm12 >> 11) & 1U) << 10) | n) << 16) | (((imm12 >> 8) & 7U) << 12) | (d << 8) | (imm12 & 0xFFU);
}

static void test_wide_dp_imm(void)
{
	static const uint32 imm12s[] = { 0x000U, 0x0FFU, 0x1ABU, 0x2CDU, 0x3EFU, 0x100U, 0x400U, 0x4FFU, 0x7FFU, 0xFFFU, 0x8A5U };
	static const uint32 edge[] = { 0U, 1U, 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFFU, 0x00AB00ABU };
	static const struct { const char *name; uint32 first; std_bool cmp; } ops[] = {
		{ "ADD.W imm", 0xF100U, FALSE }, { "ADDS.W imm", 0xF110U, FALSE }, { "SUB.W imm", 0xF1A0U, FALSE },
		{ "SUBS.W imm", 0xF1B0U, FALSE }, { "CMP.W imm", 0xF1B0U, TRUE } };
	TargetCoreType core;
	uint32 i, j, k, c;

	for (k = 0U; k < sizeof(imm12s) / sizeof(imm12s[0]); k++) {
		for (j = 0U; j < 6U; j++) {
			for (i = 0U; i < 5U; i++) {
				init_core(&core, CODE_BASE + 0x40U);
				core.reg.r[2] = edge[j];
				core.reg.apsr = (core.reg.apsr & 0x0FFFFFFFU) | (((j + k) & 0xFU) << 28);
				one_native32(ops[i].name, &core, dp_imm(ops[i].first, 2U, ops[i].cmp ? 15U : 6U, imm12s[k]),
					THUMB_JIT_DIFF_DP_IMM_W);
			}
		}
		for (c = 0U; c < 2U; c++) {
			init_core(&core, CODE_BASE + 0x40U);
			core.reg.apsr = (core.reg.apsr & 0x0FFFFFFFU) | (c ? (ARM_APSR_C | ARM_APSR_V) : ARM_APSR_N);
			one_native32("MOV.W imm", &core, dp_imm(0xF040U, 15U, 6U, imm12s[k]), THUMB_JIT_DIFF_DP_IMM_W);
			one_native32("MOVS.W imm", &core, dp_imm(0xF050U, 15U, 6U, imm12s[k]), THUMB_JIT_DIFF_DP_IMM_W);
		}
	}
}

static void test_literals(void)
{
	TargetCoreType core;
	ThumbJitDiffStats stats;

	init_core(&core, CODE_BASE);
	put16(CODE_BASE, 0x4800U);
	put32(CODE_BASE + 4U, 0x89ABCDEFU);
	stats = run_pair("LDR literal aligned PC", &core, 1U);
	require_counter("LDR literal aligned PC", &stats, THUMB_JIT_DIFF_LDR_LITERAL);
	init_core(&core, CODE_BASE + 2U);
	put16(CODE_BASE + 2U, 0x4900U);
	put32(CODE_BASE + 4U, 0x76543210U);
	stats = run_pair("LDR literal Align(PC,4)", &core, 1U);
	require_counter("LDR literal Align(PC,4)", &stats, THUMB_JIT_DIFF_LDR_LITERAL);
}

static void seed_load_value(uint32 address, uint32 size, std_bool top_set)
{
	uint32 off = address - RAM_BASE;

	if (size == 1U) {
		ram_seed[off] = top_set ? 0x80U : 0x7FU;
	} else {
		ram_seed[off] = 0x34U;
		ram_seed[off + 1U] = top_set ? 0x80U : 0x7FU;
	}
}

static void test_load_extensions(void)
{
	typedef struct {
		const char *name;
		uint16 insn;
		uint32 address;
		uint32 size;
		uint32 reg_offset;
	} NarrowLoad;
	static const NarrowLoad narrow[] = {
		{ "LDRB imm T1", 0x7842U, RAM_BASE + 0x301U, 1U, 0U },
		{ "LDRH imm T1", 0x8842U, RAM_BASE + 0x302U, 2U, 0U },
		{ "LDRB reg T1", 0x5C42U, RAM_BASE + 0x301U, 1U, 1U },
		{ "LDRH reg T1", 0x5A42U, RAM_BASE + 0x302U, 2U, 2U },
		{ "LDRSB reg T1", 0x5642U, RAM_BASE + 0x301U, 1U, 1U },
		{ "LDRSH reg T1", 0x5E42U, RAM_BASE + 0x302U, 2U, 2U }
	};
	static const struct {
		const char *name;
		uint16 imm_first;
		uint16 reg_first;
		uint32 size;
	} wide[] = {
		{ "LDRB", 0xF890U, 0xF810U, 1U },
		{ "LDRH", 0xF8B0U, 0xF830U, 2U },
		{ "LDRSB", 0xF990U, 0xF910U, 1U },
		{ "LDRSH", 0xF9B0U, 0xF930U, 2U }
	};
	TargetCoreType core;
	char name[96];
	uint32 i, set;
	uint32 base = RAM_BASE + 0x300U;

	for (i = 0U; i < sizeof(narrow) / sizeof(narrow[0]); i++) {
		for (set = 0U; set < 2U; set++) {
			seed_load_value(narrow[i].address, narrow[i].size, set != 0U);
			init_core(&core, CODE_BASE + 0x1000U);
			core.reg.r[0] = base;
			core.reg.r[1] = narrow[i].reg_offset;
			snprintf(name, sizeof(name), "%s top-bit-%s", narrow[i].name, set ? "set" : "clear");
			run_memory_case(name, &core, narrow[i].insn, 2U, THUMB_JIT_DIFF_MEMORY_LOAD);
		}
	}
	for (i = 0U; i < sizeof(wide) / sizeof(wide[0]); i++) {
		for (set = 0U; set < 2U; set++) {
			uint32 t = set ? 8U : 2U;
			uint32 address = base + 0x20U;

			seed_load_value(address, wide[i].size, set != 0U);
			init_core(&core, CODE_BASE + 0x1000U);
			core.reg.r[7] = base;
			snprintf(name, sizeof(name), "%s imm12 wide R%u top-bit-%s", wide[i].name, t,
				set ? "set" : "clear");
			run_memory_case(name, &core, wide_imm12(wide[i].imm_first, 7U, t, 0x20U), 4U,
				THUMB_JIT_DIFF_MEMORY_LOAD);

			init_core(&core, CODE_BASE + 0x1000U);
			core.reg.r[7] = base;
			core.reg.r[6] = 0x20U;
			snprintf(name, sizeof(name), "%s reg wide R%u top-bit-%s", wide[i].name, t,
				set ? "set" : "clear");
			run_memory_case(name, &core, wide_reg(wide[i].reg_first, 7U, t, 6U, 0U), 4U,
				THUMB_JIT_DIFF_MEMORY_LOAD);
		}
	}
	/* The signed wide immediate T2 forms also have an imm8 negative-offset encoding. */
	for (i = 2U; i < 4U; i++) {
		for (set = 0U; set < 2U; set++) {
			uint32 t = set ? 9U : 3U;
			uint32 address = RAM_BASE + 0x380U;

			seed_load_value(address, wide[i].size, set != 0U);
			init_core(&core, CODE_BASE + 0x1000U);
			core.reg.r[7] = address + 12U;
			snprintf(name, sizeof(name), "%s imm8 offset wide R%u top-bit-%s", wide[i].name, t,
				set ? "set" : "clear");
			run_memory_case(name, &core, wide_imm8(wide[i].reg_first, 7U, t, 0xCU, 12U), 4U,
				THUMB_JIT_DIFF_MEMORY_LOAD);
		}
	}
}

static void test_wide_immediate(void)
{
	static const struct {
		const char *name;
		uint16 imm12_first;
		uint16 imm8_first;
		uint32 memory_class;
	} op[] = {
		{ "LDR.W", 0xF8D0U, 0xF850U, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "STR.W", 0xF8C0U, 0xF840U, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "LDRB.W", 0xF890U, 0xF810U, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "STRB.W", 0xF880U, 0xF800U, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "LDRH.W", 0xF8B0U, 0xF830U, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "STRH.W", 0xF8A0U, 0xF820U, THUMB_JIT_DIFF_MEMORY_STORE }
	};
	static const struct {
		const char *name;
		uint32 mode;
		sint32 base_adjust;
	} mode[] = {
		{ "offset-sub", 0xCU, 12 }, { "pre-add-wb", 0xFU, -12 },
		{ "pre-sub-wb", 0xDU, 12 }, { "post-add-wb", 0xBU, 0 },
		{ "post-sub-wb", 0x9U, 0 }
	};
	TargetCoreType core;
	char name[96];
	uint32 i, j;
	uint32 target = RAM_BASE + 0x500U;

	memcpy(&ram_seed[target - RAM_BASE], (uint32[]){ 0x89ABCDEFU, 0x01234567U }, 8U);
	for (i = 0U; i < sizeof(op) / sizeof(op[0]); i++) {
		init_core(&core, CODE_BASE + 0x1100U);
		core.reg.r[7] = target - 0x20U;
		core.reg.r[8] = 0xD6C5B4A3U;
		snprintf(name, sizeof(name), "%s imm12 T3", op[i].name);
		run_memory_case(name, &core, wide_imm12(op[i].imm12_first, 7U, 8U, 0x20U), 4U,
			op[i].memory_class);
		for (j = 0U; j < sizeof(mode) / sizeof(mode[0]); j++) {
			init_core(&core, CODE_BASE + 0x1100U);
			core.reg.r[7] = target + (uint32)mode[j].base_adjust;
			core.reg.r[8] = 0xD6C5B4A3U;
			snprintf(name, sizeof(name), "%s imm8 T4 %s", op[i].name, mode[j].name);
			run_memory_case(name, &core,
				wide_imm8(op[i].imm8_first, 7U, 8U, mode[j].mode, 12U), 4U,
				op[i].memory_class);
		}
	}
}

static void test_wide_register_dual_multiple(void)
{
	static const struct {
		const char *name;
		uint32 insn;
		sint32 base_adjust;
		uint32 memory_class;
	} dual[] = {
		{ "LDRD offset add", 0xE9D78904U, -16, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "LDRD offset subtract", 0xE9578904U, 16, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "LDRD pre-index add write-back", 0xE9F78904U, -16, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "LDRD pre-index subtract write-back", 0xE9778904U, 16, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "LDRD post-index add write-back", 0xE8F78904U, 0, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "LDRD post-index subtract write-back", 0xE8778904U, 0, THUMB_JIT_DIFF_MEMORY_LOAD },
		{ "STRD offset add", 0xE9C78904U, -16, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "STRD offset subtract", 0xE9478904U, 16, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "STRD pre-index add write-back", 0xE9E78904U, -16, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "STRD pre-index subtract write-back", 0xE9678904U, 16, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "STRD post-index add write-back", 0xE8E78904U, 0, THUMB_JIT_DIFF_MEMORY_STORE },
		{ "STRD post-index subtract write-back", 0xE8678904U, 0, THUMB_JIT_DIFF_MEMORY_STORE }
	};
	TargetCoreType core;
	char name[80];
	uint32 i;
	uint32 target = RAM_BASE + 0x600U;
	uint32 sp;

	memcpy(&ram_seed[target - RAM_BASE], (uint32[]){ 0x10213243U, 0x90A1B2C3U, 0x55667788U }, 12U);
	for (i = 0U; i < 4U; i++) {
		init_core(&core, CODE_BASE + 0x1200U);
		core.reg.r[7] = target - (1U << i);
		core.reg.r[6] = 1U;
		snprintf(name, sizeof(name), "LDR.W register LSL #%u", i);
		run_memory_case(name, &core, wide_reg(0xF850U, 7U, 8U, 6U, i), 4U,
			THUMB_JIT_DIFF_MEMORY_LOAD);
	}
	for (i = 0U; i < sizeof(dual) / sizeof(dual[0]); i++) {
		init_core(&core, CODE_BASE + 0x1200U);
		core.reg.r[7] = target + (uint32)dual[i].base_adjust;
		core.reg.r[8] = 0x44332211U;
		core.reg.r[9] = 0x88776655U;
		run_memory_case(dual[i].name, &core, dual[i].insn, 4U, dual[i].memory_class);
	}

	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDRD Rt equals Rt2 UNPREDICTABLE", &core, 0xE9D78804U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDR.W base equals loaded register", &core, 0xF8D77000U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDR.W write-back base equals Rt UNPREDICTABLE", &core, 0xF8577B04U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);

	/* LDMIA without/with write-back, with PC, and the Rn-in-list UNPREDICTABLE form. */
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDMIA.W without write-back", &core, 0xE8970105U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDMIA.W with write-back", &core, 0xE8B70105U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);
	memcpy(&ram_seed[target - RAM_BASE],
		(uint32[]){ 0x01020304U, 0x11223344U, CODE_BASE + 0x1301U }, 12U);
	put16(CODE_BASE + 0x1300U, 0xBF00U);
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDMIA.W with PC", &core, 0xE8B78005U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target;
	run_memory_case("LDMIA.W write-back with Rn in list UNPREDICTABLE", &core, 0xE8B70181U, 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);

	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[7] = target + 16U;
	core.reg.r[0] = 0x11111111U; core.reg.r[2] = 0x22222222U; core.reg.r[8] = 0x88888888U;
	run_memory_case("STMDB.W write-back", &core, 0xE9270105U, 4U,
		THUMB_JIT_DIFF_MEMORY_STORE);
	init_core(&core, CODE_BASE + 0x1200U);
	core.reg.r[0] = 0x11111111U; core.reg.r[2] = 0x22222222U; core.reg.r[8] = 0x88888888U;
	core.reg.r[14] = 0xEEEEEEEEU;
	run_memory_case("PUSH.W", &core, 0xE92D4105U, 4U, THUMB_JIT_DIFF_MEMORY_PUSH);

	init_core(&core, CODE_BASE + 0x1200U);
	sp = core.reg.r[13];
	memcpy(&ram_seed[sp - RAM_BASE], (uint32[]){ 0x10101010U, 0x20202020U, 0x80808080U }, 12U);
	run_memory_case("POP.W", &core, 0xE8BD0105U, 4U, THUMB_JIT_DIFF_MEMORY_POP);
	init_core(&core, CODE_BASE + 0x1200U);
	sp = core.reg.r[13];
	memcpy(&ram_seed[sp - RAM_BASE],
		(uint32[]){ 0x10101010U, 0x20202020U, CODE_BASE + 0x1301U }, 12U);
	run_memory_case("POP.W including PC", &core, 0xE8BD8005U, 4U, THUMB_JIT_DIFF_MEMORY_POP);
}

static void test_memory_boundaries_and_literals(void)
{
	TargetCoreType core;
	ThumbJitDiffStats stats;
	uint32 sp;
	uint32 pc = CODE_BASE + 0x1400U;

	ram_seed[0] = 0x81U;
	ram_seed[RAM_SIZE - 1U] = 0xFEU;
	init_core(&core, pc); core.reg.r[0] = RAM_BASE;
	run_memory_case("RAM first byte LDRB", &core, ldrb_i(1U, 0U, 0U), 2U, THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, pc); core.reg.r[0] = RAM_BASE + RAM_SIZE - 1U;
	run_memory_case("RAM last byte LDRB", &core, ldrb_i(1U, 0U, 0U), 2U, THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, pc); core.reg.r[0] = RAM_BASE + RAM_SIZE - 3U;
	run_memory_case("RAM end crossing LDR word", &core, ldr_i(1U, 0U, 0U), 2U,
		THUMB_JIT_DIFF_MEMORY_LOAD);

	init_core(&core, pc); core.reg.r[7] = RAM_BASE + 0x701U;
	run_memory_case("unaligned LDR.W word", &core, wide_imm12(0xF8D0U, 7U, 8U, 0U), 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, pc); core.reg.r[7] = RAM_BASE + 0x703U;
	run_memory_case("unaligned LDRH.W halfword", &core, wide_imm12(0xF8B0U, 7U, 8U, 0U), 4U,
		THUMB_JIT_DIFF_MEMORY_LOAD);

	rom[0x1800U] = 0xE1U;
	init_core(&core, pc); core.reg.r[0] = ROM_BASE + 0x1800U;
	run_memory_case("ROM byte load", &core, ldrb_i(1U, 0U, 0U), 2U, THUMB_JIT_DIFF_MEMORY_LOAD);
	init_core(&core, pc); core.reg.r[0] = ROM_BASE + 0x1800U; core.reg.r[1] = 0x55U;
	run_memory_case("ROM byte store error", &core, 0x7001U, 2U, THUMB_JIT_DIFF_MEMORY_STORE);

	put32(pc + 0x20U, 0x31415926U);
	init_core(&core, pc);
	run_memory_case("LDR.W literal add", &core, 0xF8DF801CU, 4U, THUMB_JIT_DIFF_MEMORY_LOAD);
	put32(pc - 0x20U, 0x27182818U);
	init_core(&core, pc);
	run_memory_case("LDR.W literal subtract", &core, 0xF85F8024U, 4U, THUMB_JIT_DIFF_MEMORY_LOAD);

	/* Distinct values make a reversed native PUSH register order observable. */
	init_core(&core, pc);
	core.reg.r[0] = 0x00112233U; core.reg.r[2] = 0x44556677U; core.reg.r[7] = 0x8899AABBU;
	run_memory_case("PUSH T1 register order", &core, 0xB485U, 2U, THUMB_JIT_DIFF_MEMORY_PUSH);

	/* The odd stacked address must be written to PC with bit zero cleared. */
	init_core(&core, pc);
	sp = core.reg.r[13];
	memcpy(&ram_seed[sp - RAM_BASE], (uint32[]){ CODE_BASE + 0x1501U }, 4U);
	put16(CODE_BASE + 0x1500U, 0xBF00U);
	run_memory_case("POP T1 PC clears bit zero", &core, 0xBD00U, 2U, THUMB_JIT_DIFF_MEMORY_POP);

	/* A wide device store in the middle must return to C before the following instruction. */
	init_core(&core, pc);
	core.reg.r[7] = DEVICE_ADDR; core.reg.r[8] = 0xA1B2C3D4U;
	put16(pc, mov_i(0U, 1U));
	put_insn32(pc + 2U, wide_imm12(0xF8C0U, 7U, 8U, 0U));
	put16(pc + 6U, mov_i(0U, 2U));
	stats = run_pair("wide device store stops block", &core, 3U);
	if ((last_interpreter.reg.pc != pc + 6U) || (stats.called == 0U)) {
		printf("FAIL wide device store did not stop before following instruction\n");
		failures++;
	}
}

static void test_mixed(void)
{
	TargetCoreType core;
	ThumbJitDiffStats stats;
	uint32 sp;

	init_core(&core, CODE_BASE);
	core.reg.r[0] = RAM_BASE + 0x100U;
	put32(CODE_BASE + 0x100U, 0x11223344U);
	memcpy(&ram_seed[0x100U], "\x44\x33\x22\x11", 4U);
	put16(CODE_BASE, mov_i(2U, 5U));
	put16(CODE_BASE + 2U, ldr_i(3U, 0U, 0U));
	put16(CODE_BASE + 4U, add_i8(3U, 1U));
	put16(CODE_BASE + 6U, str_i(3U, 0U, 1U));
	put16(CODE_BASE + 8U, 0xB40CU); /* PUSH {r2,r3} */
	put16(CODE_BASE + 10U, 0xBC30U); /* POP {r4,r5} */
	put16(CODE_BASE + 12U, sub_i8(5U, 1U));
	stats = run_pair("mixed loads stores push pop", &core, 7U);
	require_counter("mixed MOVS", &stats, THUMB_JIT_DIFF_MOV_I);
	require_counter("mixed ADDS", &stats, THUMB_JIT_DIFF_ADD_I8);
	require_counter("mixed SUBS", &stats, THUMB_JIT_DIFF_SUB_I8);
	/* LDR/STR/PUSH/POP to RAM take the JIT's direct path (or are called) */
	if ((stats.called + stats.memory_native) < 4U) {
		printf("FAIL mixed memory count %llu called + %llu native\n", (unsigned long long)stats.called,
			(unsigned long long)stats.memory_native);
		failures++;
	}

	init_core(&core, CODE_BASE + 0x40U);
	core.reg.r[14] = CODE_BASE + 0x81U;
	put16(CODE_BASE + 0x40U, mov_i(0U, 7U));
	put16(CODE_BASE + 0x42U, 0x4770U); /* BX LR */
	put16(CODE_BASE + 0x80U, 0xBF00U);
	stats = run_pair("called BX writes PC", &core, 2U);
	if (stats.called == 0U) { printf("FAIL BX was not called\n"); failures++; }

	init_core(&core, CODE_BASE + 0x50U);
	sp = core.reg.r[13];
	memcpy(&ram_seed[sp - RAM_BASE], (uint32[]){ CODE_BASE + 0x91U }, 4U);
	put16(CODE_BASE + 0x50U, 0xBD00U); /* POP {pc} */
	put16(CODE_BASE + 0x90U, 0xBF00U);
	stats = run_pair("called POP pc", &core, 1U);
	if ((stats.called + stats.memory_native) == 0U) { printf("FAIL POP pc ran neither called nor native\n"); failures++; }

	init_core(&core, CODE_BASE + 0x60U);
	put16(CODE_BASE + 0x60U, mov_i(0U, 1U));
	put16(CODE_BASE + 0x62U, 0xDE00U); /* UDF #0: synchronous UsageFault */
	put16(CODE_BASE + 0x64U, mov_i(0U, 2U));
	stats = run_pair("UDF in middle", &core, 3U);
	if (stats.called == 0U) { printf("FAIL UDF was not called\n"); failures++; }

	init_core(&core, CODE_BASE + 0x70U);
	core.reg.r[0] = DEVICE_ADDR;
	put16(CODE_BASE + 0x70U, mov_i(1U, 0x5AU));
	put16(CODE_BASE + 0x72U, str_i(1U, 0U, 0U));
	put16(CODE_BASE + 0x74U, mov_i(2U, 0xEEU));
	stats = run_pair("device store stops block", &core, 3U);
	if ((last_interpreter.reg.pc != CODE_BASE + 0x74U) || (stats.called == 0U)) {
		printf("FAIL device store did not stop at the following instruction\n"); failures++;
	}
}

static void test_it(void)
{
	TargetCoreType core;
	ThumbJitDiffStats stats;
	uint64 native_total = 0U;
	uint32 i;

	init_core(&core, CODE_BASE + 0xA0U);
	core.reg.apsr |= ARM_APSR_Z;
	put16(CODE_BASE + 0xA0U, 0xBF08U); /* IT EQ */
	put16(CODE_BASE + 0xA2U, mov_i(0U, 1U));
	stats = run_pair("IT EQ", &core, 2U);
	for (i = 0U; i < THUMB_JIT_DIFF_NATIVE_COUNT; i++) native_total += stats.native[i];
	/* the IT block runs inside the block: both called (the executors read ITSTATE), none native, no fallback */
	if ((stats.called < 2U) || (stats.it_fallbacks != 0U) || (native_total != 0U)) {
		printf("FAIL IT EQ path: called=%llu fallback=%llu native=%llu\n",
			(unsigned long long)stats.called, (unsigned long long)stats.it_fallbacks,
			(unsigned long long)native_total); failures++;
	}

	init_core(&core, CODE_BASE + 0xB0U);
	core.reg.apsr |= ARM_APSR_Z;
	put16(CODE_BASE + 0xB0U, 0xBF06U); /* ITTE EQ */
	put16(CODE_BASE + 0xB2U, mov_i(0U, 3U));
	put16(CODE_BASE + 0xB4U, add_i8(1U, 4U));
	put16(CODE_BASE + 0xB6U, sub_i8(2U, 5U));
	stats = run_pair("ITTE conditional instructions", &core, 4U);
	native_total = 0U;
	for (i = 0U; i < THUMB_JIT_DIFF_NATIVE_COUNT; i++) native_total += stats.native[i];
	if ((stats.it_fallbacks != 0U) || (stats.called < 4U) || (native_total != 0U)) {
		printf("FAIL ITTE did not run inside the JIT: called=%llu fallback=%llu native=%llu\n",
			(unsigned long long)stats.called, (unsigned long long)stats.it_fallbacks,
			(unsigned long long)native_total); failures++;
	}

	/* the same with the condition false: the then-instructions skipped, the else one run */
	init_core(&core, CODE_BASE + 0xC0U);
	core.reg.apsr &= ~ARM_APSR_Z;
	put16(CODE_BASE + 0xC0U, 0xBF06U); /* ITTE EQ */
	put16(CODE_BASE + 0xC2U, mov_i(0U, 3U));
	put16(CODE_BASE + 0xC4U, add_i8(1U, 4U));
	put16(CODE_BASE + 0xC6U, sub_i8(2U, 5U));
	(void)run_pair("ITTE condition false", &core, 4U);

	/* instructions after the IT block in the same block; a 16-bit ADD inside IT sets no flags, after it does */
	init_core(&core, CODE_BASE + 0xD0U);
	core.reg.apsr |= ARM_APSR_Z;
	core.reg.r[1] = 0xFFFFFFFFU;
	put16(CODE_BASE + 0xD0U, 0xBF04U); /* ITT EQ */
	put16(CODE_BASE + 0xD2U, add_i8(1U, 1U));	/* ADD (no flags in IT): r1 = 0 */
	put16(CODE_BASE + 0xD4U, mov_i(3U, 7U));
	put16(CODE_BASE + 0xD6U, add_i8(1U, 1U));	/* ADDS after the block: flags from 0 + 1 */
	put16(CODE_BASE + 0xD8U, cmp_i(3U, 7U));
	put16(CODE_BASE + 0xDAU, 0xBF18U);		/* IT NE (false after CMP equal) */
	put16(CODE_BASE + 0xDCU, mov_i(4U, 9U));
	put16(CODE_BASE + 0xDEU, mov_i(5U, 2U));
	stats = run_pair("two IT blocks and instructions between", &core, 8U);
	if (stats.it_fallbacks != 0U) {
		printf("FAIL two IT blocks fell back: %llu\n", (unsigned long long)stats.it_fallbacks); failures++;
	}
}

typedef struct {
	TargetCoreType a;
	TargetCoreType b;
	uint64 ca;
	uint64 cb;
} PersistentPair;

static void persistent_begin(PersistentPair *pair, const TargetCoreType *initial)
{
	pair->a = *initial;
	pair->b = *initial;
	pair->ca = 31U;
	pair->cb = 31U;
	memcpy(ram_a, ram_seed, RAM_SIZE);
	memcpy(ram_b, ram_seed, RAM_SIZE);
	thumb_jit_diff_reset();
	thumb_invalidate_code(&cache_owner, ROM_BASE, ROM_SIZE);
}

static void persistent_call(PersistentPair *pair, const char *name, uint64 budget)
{
	Std_ReturnType ea, eb;
	uint64 xa = 0U, xb = 0U;

	thumb_jit_diff_set_enabled(FALSE);
	regions[0].data = active_ram = ram_a; test_device.accessed = FALSE;
	device_value = 0x13579BDFU; device_writes = 0U;
	device_clock = &pair->ca;
	ea = thumb_execute_run(&pair->a, budget, &pair->ca, &xa);
	thumb_jit_diff_set_enabled(TRUE);
	regions[0].data = active_ram = ram_b; test_device.accessed = FALSE;
	device_value = 0x13579BDFU; device_writes = 0U;
	device_clock = &pair->cb;
	eb = thumb_execute_run(&pair->b, budget, &pair->cb, &xb);
	device_clock = NULL;
	same_result(name, ea, eb, pair->ca, pair->cb, xa, xb,
		device_value, device_value, device_writes, device_writes, &pair->a, &pair->b);
}

static void persistent_set_pc(PersistentPair *pair, uint32 pc)
{
	pair->a.reg.pc = pc;
	pair->a.reg.next_pc = pc;
	pair->b.reg.pc = pc;
	pair->b.reg.next_pc = pc;
}

/*
 * A priority change, then the NOP after it: compared once both have settled priority_check (the
 * JIT right after the instruction, the interpreter before the next one).
 */
static void one_priority(const char *name, TargetCoreType *core, uint32 insn, uint32 length, uint32 counter)
{
	ThumbJitDiffStats stats;

	if (length == 4U) {
		put_insn32(core->reg.pc, insn);
	} else {
		put16(core->reg.pc, (uint16)insn);
	}
	put16(core->reg.pc + length, 0xBF00U);
	put16(core->reg.pc + length + 2U, 0xBF00U);
	stats = run_pair(name, core, 2U);
	require_counter(name, &stats, counter);
}

/* MRS, MSR and CPS: in each mode, and the pending exception a lowered priority lets in (at the same instruction) */
static void test_priority_natives(void)
{
	static const uint32 values[] = { 0U, 1U, 0x10U, 0x20U, 0x4FU, 0xFFU, 0x80000020U };
	static const uint32 basepris[] = { 0U, 0x20U, 0x40U };
	TargetCoreType core;
	PersistentPair pair;
	uint32 mode, i, j, sysm;
	uint32 base = CODE_BASE + 0x2400U;
	uint32 handler = CODE_BASE + 0x2600U;
	char name[80];

	for (mode = 0U; mode < 3U; mode++) {	/* privileged Thread, unprivileged Thread, Handler */
		for (i = 0U; i < 7U; i++) {
			for (j = 0U; j < 3U; j++) {
				for (sysm = 16U; sysm <= 19U; sysm++) {
					init_core(&core, base);
					core.m.control = (mode == 1U) ? 1U : 0U;
					core.m.handler_mode = (mode == 2U);
					core.m.basepri = basepris[j];
					core.m.primask = i & 1U;
					core.m.faultmask = (i >> 1) & 1U;
					core.reg.r[4] = values[i];
					snprintf(name, sizeof(name), "MRS r3, %u mode %u", sysm, mode);
					one_native32(name, &core, (0xF3EFU << 16) | 0x8000U | (3U << 8) | sysm, THUMB_JIT_DIFF_MRS);
					if (sysm <= 18U) {
						init_core(&core, base);
						core.m.control = (mode == 1U) ? 1U : 0U;
						core.m.handler_mode = (mode == 2U);
						core.m.basepri = basepris[j];
						core.reg.r[4] = values[i];
						snprintf(name, sizeof(name), "MSR %u, r4 mode %u", sysm, mode);
						one_priority(name, &core, ((0xF380U | 4U) << 16) | 0x8800U | sysm, 4U, THUMB_JIT_DIFF_MSR);
					}
				}
			}
			init_core(&core, base);
			core.m.control = (mode == 1U) ? 1U : 0U;
			core.m.handler_mode = (mode == 2U);
			core.m.primask = i & 1U;
			one_priority("CPSID i", &core, 0xB672U, 2U, THUMB_JIT_DIFF_CPS);
			one_priority("CPSIE i", &core, 0xB662U, 2U, THUMB_JIT_DIFF_CPS);
		}
	}
	/* an interrupt held back by BASEPRI or PRIMASK, then let in by MSR or CPSIE: taken before the next instruction */
	put32(ROM_BASE + 16U * 4U, handler | 1U);
	put16(handler, 0xBF00U);
	put16(handler + 2U, 0xBF00U);
	for (i = 0U; i < 4U; i++) {
		static const uint32 opener[4] = { ((0xF380U | 0U) << 16) | 0x8811U,	/* MSR BASEPRI, r0 (0) */
						  ((0xF380U | 0U) << 16) | 0x8810U,	/* MSR PRIMASK, r0 (0) */
						  ((0xF380U | 1U) << 16) | 0x8812U,	/* MSR BASEPRI_MAX, r1 (0x60: no change) */
						  0U };					/* CPSIE i */
		uint32 pc = base + 0x80U;

		init_core(&core, pc);
		core.m.enabled[16] = 1U;
		core.m.priority[16] = 0x40U;
		core.m.basepri = ((i == 1U) || (i == 3U)) ? 0U : 0x20U;
		core.m.primask = ((i == 1U) || (i == 3U)) ? 1U : 0U;
		core.reg.r[0] = 0U;
		core.reg.r[1] = 0x60U;
		ArmMSetPending(&core.m, 16U);
		put16(pc, 0xBF00U);	/* NOP: the pending check runs, the interrupt stays held */
		if (i < 3U) {
			put_insn32(pc + 2U, opener[i]);
			put16(pc + 6U, 0xBF00U);
			put16(pc + 8U, 0xBF00U);
		} else {
			put16(pc + 2U, 0xB662U);
			put16(pc + 4U, 0xBF00U);
			put16(pc + 6U, 0xBF00U);
		}
		persistent_begin(&pair, &core);
		snprintf(name, sizeof(name), "priority opener %u: held", i);
		persistent_call(&pair, name, 1U);
		snprintf(name, sizeof(name), "priority opener %u: let in", i);
		persistent_call(&pair, name, 4U);
		persistent_call(&pair, name, 4U);
		if ((i != 2U) && (pair.a.m.ipsr != 16U)) {
			printf("FAIL priority opener %u: the interrupt was not taken (IPSR %u)\n", i, pair.a.m.ipsr); failures++;
		}
	}
}

/* straight instructions counted in a batch: a device reading the clock mid-block, exits, budgets */
static void test_batched_count(void)
{
	TargetCoreType core;
	PersistentPair pair;
	uint32 base = CODE_BASE + 0x2800U;
	uint32 pc = base;
	uint32 i;
	uint64 budget;
	char name[64];

	for (i = 0U; i < 4U; i++) {
		put16(pc, add_i8(i & 3U, i + 1U)); pc += 2U;
	}
	put16(pc, ldr_i(5U, 6U, 1U)); pc += 2U;		/* LDR r5, [r6, #4]: the clock device */
	for (i = 0U; i < 3U; i++) {
		put16(pc, add_r(i & 3U, (i + 1U) & 3U, 5U)); pc += 2U;
	}
	put16(pc, cmp_i(0U, 3U)); pc += 2U;
	put16(pc, (uint16)(0xD000U | (1U << 8) | 1U)); pc += 2U;	/* BNE +2: taken or not */
	put16(pc, mov_i(7U, 9U)); pc += 2U;
	put16(pc, ldr_i(4U, 6U, 1U)); pc += 2U;		/* the clock again, after the branch */
	put16(pc, 0xE7FEU);				/* B . */
	for (budget = 1U; budget <= 16U; budget++) {
		init_core(&core, base);
		core.reg.r[6] = DEVICE_ADDR;
		persistent_begin(&pair, &core);
		for (i = 0U; i < 3U; i++) {	/* cached, translated, then the batched block */
			persistent_set_pc(&pair, base);
			pair.a.reg.r[6] = DEVICE_ADDR;
			pair.b.reg.r[6] = DEVICE_ADDR;
			snprintf(name, sizeof(name), "batched count budget %llu run %u", (unsigned long long)budget, i);
			persistent_call(&pair, name, budget);
		}
	}
}

static void test_chaining(void)
{
	TargetCoreType core;
	PersistentPair pair;
	ThumbJitDiffStats stats;
	uint32 i;
	uint32 base = CODE_BASE + 0xC0U;

	put16(base, add_i8(0U, 1U)); put16(base + 2U, 0xE001U);
	put16(base + 8U, sub_i8(1U, 1U)); put16(base + 10U, 0xE001U);
	put16(base + 16U, cmp_i(0U, 3U)); put16(base + 18U, 0xD1F5U);
	init_core(&core, base);
	core.reg.r[1] = 9U;
	persistent_begin(&pair, &core);
	for (i = 0U; i < 6U; i++) persistent_call(&pair, "chained boundary budget", 2U);
	thumb_jit_diff_get_stats(&stats);
	if ((stats.chain_links < 2U) || (stats.block_entries <= stats.runs)) {
		printf("FAIL chaining: links=%u entries=%llu C-runs=%llu\n", stats.chain_links,
			(unsigned long long)stats.block_entries, (unsigned long long)stats.runs); failures++;
	}
}

static void test_cache_refill(void)
{
	enum { BLOCKS = 600 };
	TargetCoreType core;
	PersistentPair pair;
	ThumbJitDiffStats stats;
	uint32 base = CODE_BASE + 0x2000U;
	uint32 i;

	/* Two instructions per basic block; the final BL starts another circuit. */
	for (i = 0U; i < BLOCKS; i++) {
		uint32 pc = base + 4U * i;

		put16(pc, add_i8(0U, 1U));
		if (i + 1U < BLOCKS) {
			put_b(pc + 2U, pc + 4U);
		} else {
			put_bl(pc + 2U, base);
		}
	}
	init_core(&core, base);
	persistent_begin(&pair, &core);
	for (i = 0U; i < 4U; i++) {
		persistent_call(&pair, "cache refill distinct blocks", 300U);
	}
	/* The first blocks were translated before both flushes and must now be rebuilt. */
	persistent_call(&pair, "cache refill revisits old epoch", 64U);
	thumb_jit_diff_get_stats(&stats);
	if ((stats.cache_flushes < 2U) || (stats.translated <= BLOCKS)
		|| (stats.cache_inserts != stats.translated)) {
		printf("FAIL cache refill: flushes=%llu translated=%llu inserts=%llu blocks=%u\n",
			(unsigned long long)stats.cache_flushes,
			(unsigned long long)stats.translated,
			(unsigned long long)stats.cache_inserts, stats.cache_blocks);
		failures++;
	}
	printf("cache refill: flushes=%llu translated=%llu inserts=%llu held=%u\n",
		(unsigned long long)stats.cache_flushes,
		(unsigned long long)stats.translated,
		(unsigned long long)stats.cache_inserts, stats.cache_blocks);
}

static void test_cache_links_and_indirect(void)
{
	enum { FILLER_BLOCKS = 270 };
	TargetCoreType core;
	PersistentPair pair;
	ThumbJitDiffStats before;
	ThumbJitDiffStats repeated;
	ThumbJitDiffStats filled;
	ThumbJitDiffStats after_bx;
	ThumbJitDiffStats after_pop;
	uint32 loop = CODE_BASE + 0x3000U;
	uint32 bx = CODE_BASE + 0x3040U;
	uint32 pop = CODE_BASE + 0x3060U;
	uint32 filler = CODE_BASE + 0x3200U;
	uint32 sp;
	uint32 i;

	put_b(loop, loop + 2U);
	put_b(loop + 2U, loop + 4U);
	put_b(loop + 4U, loop);
	put16(bx, 0x4738U); /* BX r7 */
	put_b(bx + 2U, bx + 2U); /* bounds translation; BX exits before it */
	put16(pop, 0xBD00U); /* POP {pc} */
	put_b(pop + 2U, pop + 2U); /* bounds translation; POP exits before it */
	for (i = 0U; i < FILLER_BLOCKS; i++) {
		put_b(filler + 2U * i, filler + 2U * (i + 1U));
	}

	init_core(&core, loop);
	core.reg.r[7] = loop | 1U;
	sp = core.reg.r[13];
	persistent_begin(&pair, &core);
	persistent_call(&pair, "cache links initial loop", 6U);
	thumb_jit_diff_get_stats(&before);
	if (before.chain_links < 3U) {
		printf("FAIL cache links initial loop: links=%u\n", before.chain_links);
		failures++;
	}

	/* Populate the indirect table for BX and POP, then prove the repeat hits it. */
	persistent_set_pc(&pair, bx);
	pair.a.reg.r[7] = loop | 1U;
	pair.b.reg.r[7] = loop | 1U;
	persistent_call(&pair, "cache indirect BX first", 2U);
	persistent_set_pc(&pair, pop);
	pair.a.reg.r[13] = sp;
	pair.b.reg.r[13] = sp;
	memcpy(&ram_a[sp - RAM_BASE], (uint32[]){ loop + 5U }, 4U);
	memcpy(&ram_b[sp - RAM_BASE], (uint32[]){ loop + 5U }, 4U);
	persistent_call(&pair, "cache indirect POP first", 2U);
	thumb_jit_diff_get_stats(&before);

	persistent_set_pc(&pair, bx);
	pair.a.reg.r[7] = loop | 1U;
	pair.b.reg.r[7] = loop | 1U;
	persistent_call(&pair, "cache indirect BX hit", 2U);
	persistent_set_pc(&pair, pop);
	pair.a.reg.r[13] = sp;
	pair.b.reg.r[13] = sp;
	memcpy(&ram_a[sp - RAM_BASE], (uint32[]){ loop + 5U }, 4U);
	memcpy(&ram_b[sp - RAM_BASE], (uint32[]){ loop + 5U }, 4U);
	persistent_call(&pair, "cache indirect POP hit", 2U);
	thumb_jit_diff_get_stats(&repeated);
	if ((before.indirect_misses < 2U) || (repeated.indirect_misses != before.indirect_misses)) {
		printf("FAIL cache indirect hit proof: first=%llu repeated=%llu\n",
			(unsigned long long)before.indirect_misses,
			(unsigned long long)repeated.indirect_misses);
		failures++;
	}

	/* Refill the cache, freeing the linked loop and both indirect return blocks. */
	persistent_set_pc(&pair, filler);
	persistent_call(&pair, "cache links filler flush", FILLER_BLOCKS);
	thumb_jit_diff_get_stats(&filled);
	if (filled.cache_flushes == 0U) {
		printf("FAIL cache links filler did not flush\n");
		failures++;
	}

	persistent_set_pc(&pair, bx);
	pair.a.reg.r[7] = loop | 1U;
	pair.b.reg.r[7] = loop | 1U;
	persistent_call(&pair, "cache indirect BX after flush", 2U);
	thumb_jit_diff_get_stats(&after_bx);
	if ((after_bx.indirect_misses <= filled.indirect_misses)
		|| (after_bx.translated < filled.translated + 2U)) {
		printf("FAIL cache BX refill: misses=%llu/%llu translated=%llu/%llu\n",
			(unsigned long long)filled.indirect_misses,
			(unsigned long long)after_bx.indirect_misses,
			(unsigned long long)filled.translated,
			(unsigned long long)after_bx.translated);
		failures++;
	}

	persistent_set_pc(&pair, pop);
	pair.a.reg.r[13] = sp;
	pair.b.reg.r[13] = sp;
	memcpy(&ram_a[sp - RAM_BASE], (uint32[]){ loop + 5U }, 4U);
	memcpy(&ram_b[sp - RAM_BASE], (uint32[]){ loop + 5U }, 4U);
	persistent_call(&pair, "cache indirect POP after flush", 2U);
	thumb_jit_diff_get_stats(&after_pop);
	if ((after_pop.indirect_misses <= after_bx.indirect_misses)
		|| (after_pop.translated < after_bx.translated + 2U)) {
		printf("FAIL cache POP refill: misses=%llu/%llu translated=%llu/%llu\n",
			(unsigned long long)after_bx.indirect_misses,
			(unsigned long long)after_pop.indirect_misses,
			(unsigned long long)after_bx.translated,
			(unsigned long long)after_pop.translated);
		failures++;
	}
	printf("cache links/indirect: flushes=%llu misses=%llu translated=%llu\n",
		(unsigned long long)after_pop.cache_flushes,
		(unsigned long long)after_pop.indirect_misses,
		(unsigned long long)after_pop.translated);
}

static void test_code_invalidation(void)
{
	TargetCoreType core;
	PersistentPair pair;
	ThumbJitDiffStats before;
	ThumbJitDiffStats invalidated;
	ThumbJitDiffStats after;
	uint32 base = CODE_BASE + 0x3800U;

	put16(base, mov_i(0U, 1U));
	put_b(base + 2U, base + 4U);
	put16(base + 4U, add_i8(1U, 1U));
	put_b(base + 6U, base);
	init_core(&core, base);
	persistent_begin(&pair, &core);
	persistent_call(&pair, "code invalidation warm links", 4U);
	persistent_call(&pair, "code invalidation linked loop", 4U);
	thumb_jit_diff_get_stats(&before);
	if (before.chain_links < 2U) {
		printf("FAIL code invalidation warm links=%u\n", before.chain_links);
		failures++;
	}

	put16(base, mov_i(0U, 2U));
	thumb_invalidate_code(&cache_owner, base, 2U);
	thumb_jit_diff_get_stats(&invalidated);
	if (invalidated.chain_links != 0U) {
		printf("FAIL code invalidation kept %u chain links\n", invalidated.chain_links);
		failures++;
	}
	persistent_call(&pair, "code invalidation recompiles changed block", 2U);
	thumb_jit_diff_get_stats(&after);
	if ((after.translated <= before.translated) || (pair.a.reg.r[0] != 2U)
		|| (pair.b.reg.r[0] != 2U)) {
		printf("FAIL code invalidation: translated=%llu/%llu r0=%08x/%08x\n",
			(unsigned long long)before.translated,
			(unsigned long long)after.translated, pair.a.reg.r[0], pair.b.reg.r[0]);
		failures++;
	}
	printf("code invalidation: links %u->%u translated %llu->%llu\n",
		before.chain_links, invalidated.chain_links,
		(unsigned long long)before.translated,
		(unsigned long long)after.translated);
}

static uint64 random_state = 0xA17E5EED5A17D1FFULL;
static uint32 random32(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return (uint32)(random_state >> 16);
}

static uint64 translated_after(PersistentPair *pair, const char *name, uint32 base, uint32 runs, uint64 budget)
{
	ThumbJitDiffStats stats;
	uint32 i;

	for (i = 0U; i < runs; i++) {
		persistent_set_pc(pair, base);
		persistent_call(pair, name, budget);
	}
	thumb_jit_diff_get_stats(&stats);
	return stats.translated;
}

static void expect_translated(const char *name, uint64 translated, uint64 expected)
{
	checks++;
	if (translated != expected) {
		printf("FAIL %s: %llu blocks translated, expected %llu\n", name, (unsigned long long)translated,
			(unsigned long long)expected);
		failures++;
	}
}

/* Only a place the core arrives at often becomes a block: straight code, then a loop at its end. */
static void test_threshold(void)
{
	TargetCoreType core;
	PersistentPair pair;
	uint32 base = CODE_BASE + 0x2C00U;
	uint32 pc = base;
	uint32 loop;
	uint32 i;

	for (i = 0U; i < 40U; i++) {
		put16(pc, add_i8(i % 3U, 1U)); pc += 2U;
	}
	put16(pc, mov_i(3U, 5U)); pc += 2U;
	loop = pc;
	put16(pc, add_i8(4U, 1U)); pc += 2U;
	put16(pc, sub_i8(3U, 1U)); pc += 2U;
	put16(pc, 0xD1FCU); pc += 2U;			/* BNE loop */
	put16(pc, 0xE7FEU);				/* B . */
	thumb_jit_diff_set_threshold(8U);
	init_core(&core, base);
	/* one run arrives at base, the loop (four times back) and the B . after it; not at the other 41 places */
	persistent_begin(&pair, &core);
	expect_translated("threshold: one run", translated_after(&pair, "threshold", base, 1U, 100U), 0U);
	/* the loop has had 8 arrivals after two runs: translated in the third, base not yet */
	expect_translated("threshold: two runs", translated_after(&pair, "threshold", base, 1U, 100U), 0U);
	expect_translated("threshold: three runs", translated_after(&pair, "threshold", base, 1U, 100U), 1U);
	/* base is hot from the ninth run on */
	expect_translated("threshold: eight runs", translated_after(&pair, "threshold", base, 5U, 100U), 1U);
	/* and no more: the code after base's 32 instructions, and the B . */
	(void)translated_after(&pair, "threshold", base, 40U, 100U);
	expect_translated("threshold: hot", translated_after(&pair, "threshold", base, 40U, 100U), 4U);
	/* a budget too short for any block makes none, however often */
	persistent_begin(&pair, &core);
	expect_translated("threshold: short budget", translated_after(&pair, "threshold", loop, 100U, 31U), 0U);
	expect_translated("threshold: budget for a block", translated_after(&pair, "threshold", loop, 20U, 32U), 1U);
	/* a run that starts where the one before it stopped, among cold code, arrives there: the only block */
	persistent_begin(&pair, &core);
	for (i = 0U; i < 20U; i++) {
		(void)translated_after(&pair, "threshold", base, 1U, 3U);
		persistent_call(&pair, "threshold", 50U);
	}
	expect_translated("threshold: a run goes on", translated_after(&pair, "threshold", base, 1U, 3U), 1U);
	/* new code starts cold */
	persistent_begin(&pair, &core);
	(void)translated_after(&pair, "threshold", base, 7U, 45U);
	thumb_invalidate_code(&cache_owner, ROM_BASE, ROM_SIZE);
	expect_translated("threshold: code changed", translated_after(&pair, "threshold", base, 7U, 41U), 0U);
	/* 0: at once */
	thumb_jit_diff_set_threshold(0U);
	persistent_begin(&pair, &core);
	(void)translated_after(&pair, "threshold", base, 1U, 100U);
	checks++;
	if (translated_after(&pair, "threshold", base, 1U, 100U) == 0U) {
		printf("FAIL threshold 0: nothing translated\n"); failures++;
	}
}

static void test_random(uint32 threshold, uint32 calls, uint32 longest)
{
	const uint64 seed = random_state;
	thumb_jit_diff_set_threshold(threshold);
	uint32 program;
	uint64 native_seen = 0U, called_seen = 0U;

	for (program = 0U; program < 2000U; program++) {
		TargetCoreType core;
		PersistentPair pair;
		ThumbJitDiffStats stats;
		char label[96];
		uint32 base = CODE_BASE + 0x400U;
		uint32 count = 6U + (random32() % 7U);
		uint32 i, pc = base;

		for (i = 0U; i < count; i++) {
			uint32 d = random32() % 6U;
			uint32 n = random32() % 6U;
			uint32 m = random32() % 6U;
			uint32 choice = random32() % 24U;
			uint32 length = 2U;
			switch (choice) {
			case 0: put16(pc, mov_i(d, random32() & 0xFFU)); break;
			case 1: put16(pc, mov_r(8U + (d & 3U), m)); break;
			case 2: put16(pc, cmp_i(n, random32() & 0xFFU)); break;
			case 3: put16(pc, cmp_r(n, m)); break;
			case 4: put16(pc, add_i3(d, n, random32() & 7U)); break;
			case 5: put16(pc, sub_i3(d, n, random32() & 7U)); break;
			case 6: put16(pc, add_i8(d, random32() & 0xFFU)); break;
			case 7: put16(pc, sub_i8(d, random32() & 0xFFU)); break;
			case 8: put16(pc, add_r(d, n, m)); break;
			case 9: put16(pc, sub_r(d, n, m)); break;
			case 10: put16(pc, ldr_i(d, 6U, random32() & 7U)); break;
			case 11: put16(pc, str_i(d, 6U, random32() & 7U)); break;
			case 12: put16(pc, ldrb_i(d, 6U, random32() & 0x1FU)); break;
			case 13: put16(pc, ldrh_i(d, 6U, random32() & 0xFU)); break;
			case 14: put16(pc, ldr_reg16(3U, d, 6U, 7U)); break; /* LDRSB */
			case 15: put16(pc, ldr_reg16(7U, d, 6U, 7U)); break; /* LDRSH */
			case 16:
				put_insn32(pc, wide_imm12(0xF8D0U, 6U, d, random32() & 0x3FU)); length = 4U; break;
			case 17:
				put_insn32(pc, wide_imm12(0xF8C0U, 6U, d, random32() & 0x3FU)); length = 4U; break;
			case 18:
				put_insn32(pc, wide_imm12(0xF890U, 6U, d, random32() & 0x3FU)); length = 4U; break;
			case 19:
				put_insn32(pc, wide_imm12(0xF880U, 6U, d, random32() & 0x3FU)); length = 4U; break;
			case 20:
				put_insn32(pc, wide_imm12(0xF8B0U, 6U, d, random32() & 0x3FU)); length = 4U; break;
			case 21:
				put_insn32(pc, wide_imm12(0xF8A0U, 6U, d, random32() & 0x3FU)); length = 4U; break;
			case 22:
				put_insn32(pc, wide_reg(0xF850U, 6U, d, 7U, random32() & 3U)); length = 4U; break;
			default:
				put_insn32(pc, (random32() & 1U) ? 0xE9D60100U : 0xE9C60100U); length = 4U; break;
			}
			pc += length;
		}
		if ((program & 1U) == 0U) {
			uint32 off = (base - (pc + 4U)) >> 1;
			put16(pc, (uint16)(0xE000U | (off & 0x7FFU)));
		} else {
			uint32 off = (base - (pc + 4U)) >> 1;
			put16(pc, (uint16)(0xD100U | (off & 0xFFU)));
			put16(pc + 2U, (uint16)(0xE000U | (((base - (pc + 6U)) >> 1) & 0x7FFU)));
		}
		init_core(&core, base);
		core.reg.r[6] = RAM_BASE + 0x200U;
		core.reg.r[7] = random32() & 0xFU;
		for (i = 0U; i < 6U; i++) core.reg.r[i] = random32();
		core.reg.apsr |= (random32() & 0xFU) << 28;
		persistent_begin(&pair, &core);
		for (i = 0U; i < calls; i++) {
			snprintf(label, sizeof(label), "random seed=%016llx program=%u call=%u",
				(unsigned long long)seed, program, i);
			persistent_call(&pair, label, 1U + (random32() % longest));
		}
		thumb_jit_diff_get_stats(&stats);
		called_seen += stats.called + stats.memory_native;
		for (i = 0U; i < THUMB_JIT_DIFF_NATIVE_COUNT; i++) native_seen += stats.native[i];
	}
	if ((native_seen == 0U) || (called_seen == 0U)) {
		printf("FAIL random path proof seed=%016llx native=%llu called=%llu\n",
			(unsigned long long)seed, (unsigned long long)native_seen,
			(unsigned long long)called_seen); failures++;
	}
	printf("random seed=%016llx programs=2000 native=%llu called=%llu\n",
		(unsigned long long)seed, (unsigned long long)native_seen,
		(unsigned long long)called_seen);
}

static void test_mpu_blocks(void)
{
	const uint32 base = CODE_BASE + 0x600U;
	const uint32 guard = RAM_BASE + 0x200U;
	TargetCoreType core;
	PersistentPair pair;
	ThumbJitDiffStats stats;

	init_core(&core, base);
	ArmMMPUReset(&core.m, 8U);
	core.m.mpu_ctrl = 1U;
	core.m.mpu_rbar[0] = ROM_BASE;
	core.m.mpu_rasr[0] = 0x0600001BU;
	core.m.mpu_rbar[1] = RAM_BASE;
	core.m.mpu_rasr[1] = 0x13000017U;
	core.m.mpu_rbar[2] = guard;
	core.m.mpu_rasr[2] = 0x10000009U;
	core.m.enabled[4] = 1U;
	core.reg.r[6] = guard - 8U;
	put_insn32(base, 0xE9C60100U);	/* STRD r0, r1, [r6] */
	put_insn32(base + 4U, 0xE9D62300U);	/* LDRD r2, r3, [r6] */
	put16(base + 8U, 0xB403U);	/* PUSH {r0,r1} */
	put16(base + 10U, 0xBC03U);	/* POP {r0,r1} */
	put_b(base + 12U, base);
	persistent_begin(&pair, &core);
	persistent_call(&pair, "MPU multiple warm", 5U);
	persistent_call(&pair, "MPU multiple native", 5U);
	thumb_jit_diff_get_stats(&stats);
	for (uint32 i = 0; i < THUMB_JIT_DIFF_MEMORY_COUNT; i++) {
		if (!stats.memory_native_class[i]) {
			printf("FAIL MPU native memory class %u\n", i);
			failures++;
		}
	}
	pair.a.reg.r[6] = pair.b.reg.r[6] = guard - 4U;
	persistent_call(&pair, "MPU partial STRD", 5U);
	if (pair.a.m.mmfar != guard || pair.a.m.cfsr != 0x82U) {
		printf("FAIL MPU partial STRD fault\n");
		failures++;
	}

	/* A cached block spans a newly XN second halfword. */
	put16(base + 28U, mov_i(0U, 99U));
	put_insn32(base + 30U, 0xF04F014DU);
	put_b(base + 34U, base + 28U);
	core.reg.pc = base + 28U;
	persistent_begin(&pair, &core);
	persistent_call(&pair, "MPU wide warm", 3U);
	persistent_call(&pair, "MPU wide native", 3U);
	pair.a.m.mpu_rbar[3] = pair.b.m.mpu_rbar[3] = base + 32U;
	pair.a.m.mpu_rasr[3] = pair.b.m.mpu_rasr[3] = 0x16000009U;
	memory_window_invalidate(&pair.a);
	memory_window_invalidate(&pair.b);
	pair.a.reg.r[0] = pair.b.reg.r[0] = 0U;
	pair.a.reg.r[1] = pair.b.reg.r[1] = 0U;
	persistent_call(&pair, "MPU wide denied", 3U);
	if (pair.a.reg.r[0] != 99U || pair.a.reg.r[1] != 0U || pair.a.m.cfsr != 1U) {
		printf("FAIL MPU wide fetch fault\n");
		failures++;
	}

	/* A literal read uses data permission, even in a cached block. */
	put16(base, 0x4807U);
	put_b(base + 2U, base);
	put32(base + 32U, 0x12345678U);
	core.reg.pc = base;
	persistent_begin(&pair, &core);
	persistent_call(&pair, "MPU literal warm", 2U);
	persistent_call(&pair, "MPU literal native", 2U);
	pair.a.m.mpu_rbar[3] = pair.b.m.mpu_rbar[3] = base + 32U;
	pair.a.m.mpu_rasr[3] = pair.b.m.mpu_rasr[3] = 0x10000009U;
	memory_window_invalidate(&pair.a);
	memory_window_invalidate(&pair.b);
	persistent_call(&pair, "MPU literal denied", 2U);
	if (pair.a.m.mmfar != base + 32U || pair.a.m.cfsr != 0x82U) {
		printf("FAIL MPU literal fault\n");
		failures++;
	}
}

/* Keep the same translated code while changing the guard and the caller. */
static void test_mpu(void)
{
	const uint32 base = CODE_BASE + 0x300U;
	const uint32 guard = RAM_BASE + 0x200U;
	const uint64 seed = random_state;
	TargetCoreType core;
	PersistentPair pair;
	ThumbJitDiffStats before, after;
	uint32 i;
	uint32 denied = 0U;
	uint32 fetched = 0U;
	uint32 native = 0U;

	put16(base, ldr_i(0U, 6U, 0U));
	put16(base + 2U, add_i8(0U, 1U));
	put16(base + 4U, str_i(0U, 6U, 0U));
	put16(base + 6U, ldr_i(1U, 6U, 1U));
	put_b(base + 8U, base);
	put32(ROM_BASE + 16U, CODE_BASE + 0x401U);
	put16(CODE_BASE + 0x400U, 0xE7FEU);
	init_core(&core, base);
	ArmMMPUReset(&core.m, 8U);
	core.m.mpu_ctrl = 1U;
	core.m.mpu_rbar[0] = ROM_BASE;
	core.m.mpu_rasr[0] = 0x0600001BU;
	core.m.mpu_rbar[1] = RAM_BASE;
	core.m.mpu_rasr[1] = 0x13000017U;
	core.m.enabled[4] = 1U;
	core.reg.r[6] = guard;
	thumb_jit_diff_set_threshold(0U);
	persistent_begin(&pair, &core);
	persistent_call(&pair, "MPU warm", 5U);
	thumb_jit_diff_get_stats(&after);
	persistent_call(&pair, "MPU native", 5U);
	thumb_jit_diff_get_stats(&before);
	if (before.memory_native_class[THUMB_JIT_DIFF_MEMORY_LOAD] != after.memory_native_class[THUMB_JIT_DIFF_MEMORY_LOAD] + 2U ||
		before.memory_native_class[THUMB_JIT_DIFF_MEMORY_STORE] != after.memory_native_class[THUMB_JIT_DIFF_MEMORY_STORE] + 1U) {
		printf("FAIL MPU warm block did not use native loads and stores\n");
		failures++;
	}
	for (i = 0U; i < 1000U; i++) {
		uint32 ap = (random32() >> 16) & 7U;
		uint32 srd = random32() & 0xFF00U;
		uint32 attr = 0x1000000FU | (ap << 24) | srd;
		uint32 addr = guard + (random32() & 63U) - 16U;
		uint32 control = (random32() >> 16) & 1U;
		uint32 code = (i % 9U == 0U) ? 0x16000009U : 0U;
		char label[120];

		/* Preserve the warmed decode cache and translated blocks. */
		core.context.mpu_generation = pair.b.context.mpu_generation;
		memory_window_invalidate(&core);
		pair.a = core;
		pair.b = core;
		pair.a.m.control = pair.b.m.control = control;
		pair.a.m.mpu_rbar[2] = pair.b.m.mpu_rbar[2] = guard;
		pair.a.m.mpu_rasr[2] = pair.b.m.mpu_rasr[2] = attr;
		pair.a.m.mpu_rbar[3] = pair.b.m.mpu_rbar[3] = base;
		pair.a.m.mpu_rasr[3] = pair.b.m.mpu_rasr[3] = code;
		pair.a.reg.r[6] = pair.b.reg.r[6] = addr;
		snprintf(label, sizeof(label), "MPU %u attr=%08x addr=%08x control=%u code=%x", i, attr, addr, control, code);
		persistent_call(&pair, label, 5U);
		if (pair.a.m.cfsr & ARM_M_MMFSR_DACCVIOL) {
			denied++;
		}
		if (pair.a.m.cfsr & ARM_M_MMFSR_IACCVIOL) {
			fetched++;
		}
		thumb_jit_diff_get_stats(&after);
		if (after.memory_native > before.memory_native) {
			native++;
		}
		before.memory_native = after.memory_native;
	}
	checks++;
	if (!denied || !fetched || !native || after.translated != before.translated ||
		after.cache_flushes != before.cache_flushes || !after.memory_native_class[THUMB_JIT_DIFF_MEMORY_STORE]) {
		printf("FAIL MPU coverage or unnecessary translation\n");
		failures++;
	}
	printf("MPU seed=%016llx settings=1000 native=%u denied=%u fetch=%u translations=%llu\n",
		(unsigned long long)seed, native, denied, fetched, (unsigned long long)after.translated);
}

int main(void)
{
	thumb_init_decode_cache(&cache_owner);
	memset(rom, 0, sizeof(rom));
	memset(ram_seed, 0xA5, sizeof(ram_seed));
	put32(ROM_BASE + 3U * 4U, CODE_BASE + 0x201U);
	put32(ROM_BASE + 6U * 4U, CODE_BASE + 0x221U);
	test_fault_classification();
	test_division_by_zero();
	test_data();
	test_branches();
	test_more_natives();
	test_priority_natives();
	test_wide_dp_imm();
	test_batched_count();
	test_literals();
	test_load_extensions();
	test_wide_immediate();
	test_wide_register_dual_multiple();
	test_memory_boundaries_and_literals();
	test_mixed();
	test_it();
	test_chaining();
	test_cache_refill();
	test_cache_links_and_indirect();
	test_code_invalidation();
	test_threshold();
	test_random(0U, 4U, 16U);
	test_random(2U, 8U, 100U);	/* cold, hot and half-run blocks, at any budget */
	test_mpu();
	test_mpu_blocks();
	printf("memory cases: %llu native=%llu called=%llu\n", (unsigned long long)memory_cases,
		(unsigned long long)memory_native_cases, (unsigned long long)memory_called_cases);
	printf("stm32-jit-diff: %llu comparisons, %d failures\n", (unsigned long long)checks, failures);
	free(cache_owner.context.decode_cache);
	return failures == 0 ? 0 : 1;
}
