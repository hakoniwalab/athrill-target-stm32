/*
 * Fetch and dispatch of Thumb instructions: a halfword whose bits 15:11 are
 * 0b11101, 0b11110 or 0b11111 starts a 32-bit instruction.
 */
#include "thumb_exec.h"
#include "t32_decode16.h"
#include "t32_decode32.h"
#include "arm_common/arm_m_exception.h"
#include "memory_window.h"
#include "thumb_fast.h"
#include "device.h"
#include "athrill_host_function_internal.h"
#include "athrill_idle_spin_halt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) && defined(ATHRILL_ENABLE_JIT)
#include <malloc.h>
#endif

#if defined(_MSC_VER)
/* MSVC has no __builtin_popcount; count the bits of a register list portably. */
static inline int thumb_popcount(uint32 value)
{
	value = value - ((value >> 1) & 0x55555555U);
	value = (value & 0x33333333U) + ((value >> 2) & 0x33333333U);
	value = (value + (value >> 4)) & 0x0F0F0F0FU;
	return (int)((value * 0x01010101U) >> 24);
}
#else
#define thumb_popcount(value) __builtin_popcount(value)
#endif

static Std_ReturnType fetch(const TargetCoreType *core, uint32 address, uint32 *insn, uint32 *length, bool execute)
{
	uint16 hw1;
	uint16 hw2;

	if (execute && !ArmMMPUAllows(&core->m, address, 2U, ArmMPrivileged(&core->m), ARM_M_MPU_EXEC)) {
		return STD_E_PERM;
	}
	if (bus_get_data16(core->core_id, address, &hw1) != STD_E_OK) {
		return STD_E_SEGV;
	}
	if (t32_decode16(hw1) != T32_16_WIDE) {
		*insn = hw1;
		*length = 2U;
		return STD_E_OK;
	}
	if (execute && !ArmMMPUAllows(&core->m, address + 2U, 2U, ArmMPrivileged(&core->m), ARM_M_MPU_EXEC)) {
		return STD_E_PERM;
	}
	if (bus_get_data16(core->core_id, address + 2U, &hw2) != STD_E_OK) {
		return STD_E_SEGV;
	}
	*insn = ((uint32)hw1 << 16) | hw2;
	*length = 4U;
	return STD_E_OK;
}

/*
 * The decode cache: the executor of the instruction at a PC in memory (ROM
 * or RAM of memory.txt), so that the common case reads the instruction's
 * halfwords straight from the host memory (memory_window.h), compares them
 * with the cached ones (code may change in RAM) and calls the executor
 * without the bus or the decoders. Direct-mapped by PC.
 */
#define DECODE_CACHE_BITS	20U
#define DECODE_CACHE_SIZE	(1U << DECODE_CACHE_BITS)

typedef struct ThumbDecoded {
	uint32 pc;		/* odd: empty */
	uint32 insn;		/* as fetch() returns it */
	uint16 length;
	std_bool rom;		/* fetched from ROM, which the CPU cannot write: not checked again */
	std_bool branch_to_self;
	ThumbExec16 exec16;
	ThumbExec32 exec32;
#ifdef ATHRILL_ENABLE_JIT
	/* The JIT code of the block that starts here, valid in this epoch (thumb_jit_run()). */
	const void *jit_code;
	uint32 jit_epoch;
	uint16 jit_length;
	uint16 jit_bytes;	/* permission check covers all instruction halfwords */
	uint16 jit_visits;	/* arrivals here while it was cold (thumb_jit_is_cold()) */
	uint32 jit_failed_epoch;	/* translation failed in this epoch: not tried again */
#endif
} ThumbDecodedType;

void thumb_init_decode_cache(TargetCoreType *core)
{
	size_t size = DECODE_CACHE_SIZE * sizeof(ThumbDecodedType);

	if (core->context.decode_cache == NULL) {
		core->context.decode_cache = malloc(size);
		if (core->context.decode_cache == NULL) {
			fprintf(stderr, "ERROR: cannot allocate Thumb decode cache\n");
			abort();
		}
		memset(core->context.decode_cache, 0xFF, size);
	}
}

/* B/B<c> whose encoded target is its own address. */
static std_bool branch_to_self(uint32 insn, uint32 length)
{
	if (length == 2U) {
		return (insn == 0xE7FEU) /* B T2 */
			|| (((insn & 0xF0FFU) == 0xD0FEU)
				&& ((insn & 0x0E00U) != 0x0E00U)); /* B<c> T1 */
	}
	return (insn == 0xF7FFBFFEU) /* B T4 */
		|| (((insn & 0xFC3FFFFFU) == 0xF43FAFFEU)
			&& ((insn & 0x03800000U) != 0x03800000U)); /* B<c> T3 */
}

static uint16 halfword(const uint8 *p)
{
	return (uint16)(p[0] | ((uint16)p[1] << 8));
}

#if defined(__GNUC__) || defined(__clang__)
#define COLD_PATH	__attribute__((noinline, cold))
#else
#define COLD_PATH
#endif

/* The executors of an instruction without one: UNDEFINED. */
static Std_ReturnType undefined16(TargetCoreType *core, uint16 insn)
{
	(void)core;
	(void)insn;
	return STD_E_DECODE;
}

static Std_ReturnType undefined32(TargetCoreType *core, uint32 insn)
{
	(void)core;
	(void)insn;
	return STD_E_DECODE;
}

static Std_ReturnType guest_execute16(TargetCoreType *core, uint16 insn)
{
	ThumbExec16 exec = core->context.exec_fast ? thumb_fast_executor16(insn) : NULL;

	if (exec == NULL) {
		exec = thumb_executor16(insn);
	}
	return (exec != NULL) ? exec(core, insn) : undefined16(core, insn);
}

static Std_ReturnType guest_execute32(TargetCoreType *core, uint32 insn)
{
	ThumbExec32 exec = core->context.exec_fast ? thumb_fast_executor32(insn) : NULL;

	if (exec == NULL) {
		exec = thumb_executor32(insn);
	}
	return (exec != NULL) ? exec(core, insn) : undefined32(core, insn);
}

static Std_ReturnType host_execute16(TargetCoreType *core, uint16 insn)
{
	int id = athrill_host_function_find_from(core->context.host_functions, core->reg.pc);

	if ((id >= 0) && athrill_host_function_invoke_from(core->context.host_functions, core->core_id, id)) {
		return STD_E_OK;
	}
	return guest_execute16(core, insn);
}

static Std_ReturnType host_execute32(TargetCoreType *core, uint32 insn)
{
	int id = athrill_host_function_find_from(core->context.host_functions, core->reg.pc);

	if ((id >= 0) && athrill_host_function_invoke_from(core->context.host_functions, core->core_id, id)) {
		return STD_E_OK;
	}
	return guest_execute32(core, insn);
}

/* A miss: the instruction at pc decoded into its cache entry; NULL when pc is not in memory. */
COLD_PATH static const ThumbDecodedType *decode_into(TargetCoreType *core, ThumbDecodedType *e, uint32 pc)
{
	const uint8 *p = memory_window_code_pointer(core, pc, 2U);
	const uint8 *p2;
	uint16 hw1;

	if (p == NULL) {
		return NULL;
	}
	hw1 = halfword(p);
#ifdef ATHRILL_ENABLE_JIT
	e->jit_code = NULL;
	e->jit_failed_epoch = 0U;
	e->jit_visits = 0U;
#endif
	e->rom = memory_window_code_is_rom(core);
	if (t32_decode16(hw1) != T32_16_WIDE) {
		e->pc = pc;
		e->insn = hw1;
		e->length = 2U;
		e->branch_to_self = branch_to_self(e->insn, e->length);
		e->exec16 = core->context.exec_fast ? thumb_fast_executor16(hw1) : NULL;
		if (e->exec16 == NULL) {
			e->exec16 = thumb_executor16(hw1);
		}
		if (e->exec16 == NULL) {
			e->exec16 = undefined16;
		}
		if (athrill_host_function_find_from(core->context.host_functions, pc) >= 0) {
			e->exec16 = host_execute16;
		}
		e->exec32 = NULL;
		return e;
	}
	p2 = memory_window_code_pointer(core, pc + 2U, 2U);
	if (p2 == NULL) {
		return NULL;
	}
	e->rom = e->rom && memory_window_code_is_rom(core);
	e->pc = pc;
	e->insn = ((uint32)hw1 << 16) | halfword(p2);
	e->length = 4U;
	e->branch_to_self = branch_to_self(e->insn, e->length);
	e->exec16 = NULL;
	e->exec32 = core->context.exec_fast ? thumb_fast_executor32(e->insn) : NULL;
	if (e->exec32 == NULL) {
		e->exec32 = thumb_executor32(e->insn);
	}
	if (e->exec32 == NULL) {
		e->exec32 = undefined32;
	}
	if (athrill_host_function_find_from(core->context.host_functions, pc) >= 0) {
		e->exec32 = host_execute32;
	}
	return e;
}

#ifdef ATHRILL_ENABLE_JIT
static void thumb_jit_code_changed(TargetCoreType *core);
#endif
static uint64 thumb_branch_to_self_rest(TargetCoreType *core, uint32 pc, uint64 rest, uint64 *clock);

void thumb_invalidate_code(TargetCoreType *core, AthrillAddrType address, uint32 size)
{
	uint64 first;
	uint64 end;
	uint64 pc;

	if ((core->context.decode_cache == NULL) || (size == 0U)) {
		return;
	}
#ifdef ATHRILL_ENABLE_JIT
	thumb_jit_code_changed(core);
#endif
	first = (address >= 2U) ? ((uint64)address - 2U) : 0U;
	first &= ~1ULL;
	end = (uint64)address + size;
	for (pc = first; (pc < end) && (pc <= UINT32_MAX); pc += 2U) {
		ThumbDecodedType *entry = &core->context.decode_cache[((uint32)pc >> 1) & (DECODE_CACHE_SIZE - 1U)];
		if (entry->pc == (uint32)pc) {
			entry->pc = 1U;
		}
	}
}

/* The cached instruction at pc, decoded on a miss; NULL when pc is not in memory. */
static inline const ThumbDecodedType *decoded_at(TargetCoreType *core, uint32 pc)
{
	ThumbDecodedType *e = &core->context.decode_cache[(pc >> 1) & (DECODE_CACHE_SIZE - 1U)];
	const uint8 *p;

	if (e->pc == pc) {
		if (e->rom) {
			if ((core->m.mpu_ctrl & ARM_M_MPU_ENABLE) && !memory_window_code_pointer(core, pc, e->length)) {
				return NULL;
			}
			return e;
		}
		p = memory_window_code_pointer(core, pc, e->length);
		if ((p != NULL) && ((e->length == 2U) ? (e->insn == halfword(p))
			: (e->insn == (((uint32)halfword(p) << 16) | halfword(p + 2U))))) {
			return e;
		}
	}
	return decode_into(core, e, pc);
}

std_bool thumb_is_branch_to_self(TargetCoreType *core, AthrillAddrType pc)
{
	const ThumbDecodedType *decoded = decoded_at(core, (uint32)pc);
	return (decoded != NULL) && decoded->branch_to_self;
}

/* ExecuteFPCheck() (arm_profile.h): the lazy floating-point context of the M profile. */
Std_ReturnType ArmExecuteFPCheck(TargetCoreType *core)
{
	return ArmMExecuteFPCheck(core);
}

/*
 * Ends a step that takes an exception: the next instruction is its handler.
 */
static Std_ReturnType take(TargetCoreType *core, Std_ReturnType err)
{
	if (err != STD_E_OK) {
		return err;
	}
	core->reg.pc = core->reg.next_pc;
	return STD_E_OK;
}

/*
 * After an instruction: what it asked for (an exception return, an EXC_RETURN
 * value written to PC in Handler mode, or a synchronous exception: SVCall, a
 * fault), in that order, after the IT state has advanced; or its error.
 */
COLD_PATH static Std_ReturnType complete(TargetCoreType *core, Std_ReturnType err)
{
	if (err == STD_E_DECODE) {
		/* UNDEFINED (no executor, or an UNDEFINED case of an encoding): UsageFault UNDEFINSTR */
		core->m.cfsr |= ARM_M_UFSR_UNDEFINSTR << 16;
		return take(core, ArmMTakeSynchronous(core, ARM_M_EXC_USAGEFAULT, core->reg.pc));
	}
	if (err == STD_E_PERM) {
		core->access_fault = TRUE;
		return take(core, ArmMTakeSynchronous(core, ARM_M_EXC_MEMMANAGE, core->reg.pc));
	}
	if (err == STD_E_SEGV) {
		core->access_fault = TRUE;
		if (core->alignment_fault) {
			/* Required-alignment violations are UsageFaults, not BusFaults. */
			core->alignment_fault = FALSE;
			core->data_fault_valid = FALSE;
			core->m.cfsr |= ARM_M_UFSR_UNALIGNED << 16;
			return take(core, ArmMTakeSynchronous(core, ARM_M_EXC_USAGEFAULT, core->reg.pc));
		}
		core->m.cfsr |= ARM_M_BFSR_PRECISERR;
		if (core->data_fault_valid) {
			core->m.bfar = core->data_fault_address;
			core->m.cfsr |= ARM_M_BFSR_BFARVALID;
		}
		core->data_fault_valid = FALSE;
		return take(core, ArmMTakeSynchronous(core, ARM_M_EXC_BUSFAULT, core->reg.pc));
	}
	if (err != STD_E_OK) {
		return err;
	}
	/* ITAdvance() after every instruction but IT, whether its condition
	 * passed or not. */
	if (!core->it_written) {
		core->reg.itstate = ArmITAdvance(core->reg.itstate);
	}
	if (core->exc_return_pending) {
		err = ArmMExceptionReturn(core, core->exc_return);
		if (err != STD_E_OK) {
			return err;
		}
	}
	if (core->sync_exception != 0U) {
		return take(core, ArmMTakeSynchronous(core, core->sync_exception, core->sync_return));
	}
	core->reg.pc = core->reg.next_pc;
	return STD_E_OK;
}

/*
 * A step that may take an exception first (the highest-priority pending
 * exception that preempts, or the UsageFault of EPSR.T clear), or whose
 * instruction is not in memory (fetched through the bus).
 */
COLD_PATH static Std_ReturnType execute_slow(TargetCoreType *core)
{
	uint32 insn;
	uint32 length;
	uint32 n;
	Std_ReturnType err;
	const ThumbDecodedType *decoded;

	if (core->m.lockup) {
		return STD_E_EXEC;
	}
	n = ArmMPendingToTakeFast(&core->m);
	if (n != 0U) {
		return take(core, ArmMExceptionEntry(core, n, core->reg.pc));
	}
	if (!core->m.epsr_t) {
		core->m.cfsr |= ARM_M_UFSR_INVSTATE << 16;
		return take(core, ArmMTakeSynchronous(core, ARM_M_EXC_USAGEFAULT, core->reg.pc));
	}
	cpu_trace_pc(core, core->reg.pc);
	core->it_written = FALSE;
	core->sync_exception = 0U;
	core->exc_return_pending = FALSE;
	decoded = decoded_at(core, core->reg.pc);
	if (decoded != NULL) {
		core->reg.next_pc = core->reg.pc + decoded->length;
		if (decoded->length == 2U) {
			err = decoded->exec16(core, (uint16)decoded->insn);
		}
		else {
			err = decoded->exec32(core, decoded->insn);
		}
		return complete(core, err);
	}
	err = fetch(core, core->reg.pc, &insn, &length, TRUE);
	if (err == STD_E_PERM) {
		core->access_fault = TRUE;
		return take(core, ArmMInstructionFault(core, core->reg.pc));
	}
	if (err != STD_E_OK) {
		core->access_fault = TRUE;
		/* An instruction fetch from an unmapped address is a bus error
		 * (BFSR.IBUSERR). Raise BusFault so it escalates to HardFault and, if
		 * it cannot be taken, to lockup, which halts the core until reset --
		 * as real hardware does -- instead of re-fetching the bad PC forever. */
		core->m.cfsr |= (1U << 8);	/* BFSR.IBUSERR */
		return take(core, ArmMTakeSynchronous(core, ARM_M_EXC_BUSFAULT, core->reg.pc));
	}
	core->reg.next_pc = core->reg.pc + length;
	if (length == 2U) {
		err = thumb_execute16(core, (uint16)insn);
	}
	else {
		err = thumb_execute32(core, insn);
	}
	return complete(core, err);
}

static inline void thumb_spin_halt(TargetCoreType *core, uint32 pc)
{
	const AthrillIdleSpinHaltState *halt = core->context.halt;

	if (halt->spin_halt && stm32_halt_ready(core) && thumb_is_branch_to_self(core, pc)) {
		core->is_halt = TRUE;
	}
}

/*
 * One step. The common case, kept short: no exception to look at, the
 * instruction in the decode cache, nothing asked for after it.
 */
static inline Std_ReturnType execute_one(TargetCoreType *core)
{
	const ThumbDecodedType *decoded;
	Std_ReturnType err;
	uint32 pc = core->reg.pc;
	std_bool in_it = core->reg.itstate != 0U;

	/* The address/alignment information is scoped to this instruction. */
	core->data_fault_valid = FALSE;
	core->alignment_fault = FALSE;
	if (core->m.pending_check || core->m.priority_check || core->m.lockup || !core->m.epsr_t) {
		return execute_slow(core);
	}
	decoded = decoded_at(core, core->reg.pc);
	if (decoded == NULL) {
		return execute_slow(core);
	}
	cpu_trace_pc(core, core->reg.pc);
	core->reg.next_pc = core->reg.pc + decoded->length;
	core->it_written = FALSE;
	core->sync_exception = 0U;
	core->exc_return_pending = FALSE;
	if (decoded->length == 2U) {
		err = decoded->exec16(core, (uint16)decoded->insn);
	}
	else {
		err = decoded->exec32(core, decoded->insn);
	}
	if ((err != STD_E_OK) || core->exc_return_pending || (core->sync_exception != 0U)) {
		return complete(core, err);
	}
	if ((core->reg.itstate != 0U) && !core->it_written) {
		core->reg.itstate = ArmITAdvance(core->reg.itstate);
	}
	core->reg.pc = core->reg.next_pc;
	if ((core->reg.pc == pc) && decoded->branch_to_self && !in_it) {
		thumb_spin_halt(core, pc);
	}
	return STD_E_OK;
}

Std_ReturnType thumb_execute(TargetCoreType *core)
{
	return execute_one(core);
}

#ifdef ATHRILL_ENABLE_JIT
/*
 * JIT of straight-line blocks (experiment, DEVICE_CONFIG_STM32_JIT 1).
 *
 * A block: the cached instructions of ROM from a PC on, each the one after
 * the other, up to THUMB_JIT_MAX_LENGTH, ending before an instruction that
 * is not cached, not in ROM, a host function or at the idle PC, and after an
 * IT. A block runs only with ITSTATE 0 and nothing for execute_slow() to do
 * (no exception to look at, no lockup, EPSR.T set), so no instruction of it
 * is in an IT block and the IT state stays 0 until its IT.
 *
 * Every instruction is called (its executor with its encoding, directly),
 * as execute_one() runs it: the clock counted before it, PC, next_pc and the
 * per-instruction fields set, then the executor. After it, the block ends
 * as execute_one() and thumb_execute_run() would stop or go elsewhere:
 *   - an error, an exception return or a synchronous exception: to C, which
 *     runs complete() (exit THUMB_JIT_EXIT_COMPLETE);
 *   - next_pc not the next instruction: PC = next_pc; to itself: to C for the
 *     spin-halt check (THUMB_JIT_EXIT_SELF); elsewhere through the core's
 *     indirect table (another block straight on) or back to C;
 *   - a device accessed, a halt, a reset, something for execute_slow():
 *     back to C before the next instruction.
 * The end of a block is a chain exit to the next PC (not after an IT: the
 * next block would start inside an IT block, and not to the idle PC).
 *
 * Only hot code is translated: a block starts where the core has arrived
 * DEVICE_CONFIG_STM32_JIT_THRESHOLD times (thumb_jit_is_cold()); until then
 * the interpreter runs it.
 */
#include "athrill_jit.h"
#include "cpuemu_ops.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>

#define THUMB_JIT_MAX_LENGTH 32U
#define THUMB_JIT_DEFAULT_THRESHOLD 16U
#define THUMB_JIT_THRESHOLD_MAX 60000U
#define THUMB_JIT_NOWHERE 1U	/* an odd PC: no instruction is there */

enum {
	THUMB_JIT_EXIT_NONE = 0,
	THUMB_JIT_EXIT_COMPLETE,
	THUMB_JIT_EXIT_SELF
};

typedef struct {
	uint64 bias;	/* scratch for a native access within a multiple transfer */
	uint64 clock_base;	/* the clock when the run started: the clock is clock_base + done */
	uint64 budget;		/* clocks this run may use: a block's entry check */
	uint64 chain_slot;	/* the unlinked chain exit the run ended at (0: none) */
	uint64 indirect_miss;	/* 1: ended at a branch whose target was not in the table */
	uint32 exit_kind;
	uint32 err;
	uint32 fx;	/* flag computations: the operands, the result, a scratch value */
	uint32 fy;
	uint32 fr;
	uint32 ft;
} ThumbJitCtx;

typedef struct {
	std_bool known;
	uint32 start;
	uint32 size;
	uint8 *data;
	std_bool dynamic;
	uint64 end;
	uint64 bias;
} ThumbJitRegion;

/* the plain RAM regions, the stack's first; an access tries them in this order */
#define THUMB_JIT_MAX_RAMS 8U
typedef struct ThumbJitState {
	int mode;	/* -1: not read yet, 0: off, 1: on */
	AthrillJitState *engine;
	AthrillJitCache *cache;
	uint64 *clock;
	uint32 epoch;
	AthrillJitChainSlot *pending_slot;
	std_bool pending_indirect;
	uint32 threshold;	/* arrivals before a translation; 0: the first one translates */
	uint32 cold_next;	/* the PC after the cold instruction run last, or THUMB_JIT_NOWHERE */
	ThumbJitCtx ctx;
	uint64 runs;
	uint64 insns;
	uint64 translated;
	uint64 failures;
	uint64 flushes;	/* the cache's flushes seen (each one ends an epoch) */
	std_bool protected;
	uint64 mpu_generation;
	ThumbJitRegion rams[THUMB_JIT_MAX_RAMS];
	uint32 ram_count;
	const ThumbJitRegion *cur;	/* the RAM region the access being emitted is for */
	ThumbJitRegion rom;
	FILE *diagnostics;
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	ThumbJitDiffStats diff_stats;
#endif
} ThumbJitState;

static ThumbJitState process_jit = { .mode = -1, .epoch = 1U };

static inline ThumbJitState *thumb_jit_state(const TargetCoreType *core)
{
#if defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE) && !defined(ATHRILL_STM32_JIT_DIFF_TEST)
	return core->context.jit;
#else
	(void)core;
	return &process_jit;
#endif
}

#define TJ_CORE(field, width) athrill_jit_core((uint32)offsetof(TargetCoreType, field), width)
#define TJ_CTX(field, width) athrill_jit_ctx((uint32)offsetof(ThumbJitCtx, field), width)
#define TJ_T0 athrill_jit_temp(0U, 8)
#define TJ_T1 athrill_jit_temp(1U, 8)


static void thumb_jit_report(ThumbJitState *jit)
{
	AthrillJitCacheStats st;

	athrill_jit_cache_get_stats(jit->cache, &st);
	fprintf(jit->diagnostics, "INFO: JIT block runs from C=%" PRIu64 " insns=%" PRIu64 " translated=%" PRIu64
		" failed=%" PRIu64 " held=%u code=%" PRIu64 " bytes links=%u\n", jit->runs, jit->insns,
		jit->translated, jit->failures, st.blocks, st.code_bytes, athrill_jit_state_links(jit->engine));
}

static void thumb_jit_process_report(void)
{
	thumb_jit_report(&process_jit);
}

#if defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
void thumb_jit_init(TargetCoreType *core, std_bool process, FILE *diagnostics)
{
	if (core->context.jit != NULL) {
		if (!process) {
			/* The image may have been reloaded while the machine was stopped. */
			ThumbJitState *jit = core->context.jit;
			thumb_jit_code_changed(core);
			if (jit->cache != NULL) {
				athrill_jit_cache_flush(jit->cache);
			}
			jit->clock = NULL;
			memset(&jit->rom, 0, sizeof(jit->rom));
			if (core->context.decode_cache != NULL) {
				memset(core->context.decode_cache, 0xFF, DECODE_CACHE_SIZE * sizeof(ThumbDecodedType));
			}
		}
		return;
	}
	if (process) {
		core->context.jit = &process_jit;
		return;
	}
	ThumbJitState *jit;
#ifdef _WIN32
	jit = (ThumbJitState *)_aligned_malloc((sizeof(*jit) + 127U) & ~(size_t)127U, 128U);
#else
	void *storage = NULL;
	if (posix_memalign(&storage, 128U, (sizeof(*jit) + 127U) & ~(size_t)127U) != 0) {
		return;
	}
	jit = (ThumbJitState *)storage;
#endif
	if (jit != NULL) {
		memset(jit, 0, sizeof(*jit));
		jit->mode = -1;
		jit->epoch = 1U;
		jit->diagnostics = diagnostics;
	}
	core->context.jit = jit;
}

void thumb_jit_finish(const TargetCoreType *core)
{
	ThumbJitState *jit = thumb_jit_state(core);

	if ((jit != NULL) && (jit->mode == 1)) {
		thumb_jit_report(jit);
	}
}

void thumb_jit_destroy(TargetCoreType *core)
{
	ThumbJitState *jit = thumb_jit_state(core);

	if ((jit != NULL) && (jit != &process_jit)) {
		athrill_jit_cache_destroy(jit->cache);
		athrill_jit_state_destroy(jit->engine);
#ifdef _WIN32
		_aligned_free(jit);
#else
		free(jit);
#endif
		core->context.jit = NULL;
	}
}
#endif

/* Keep the configuration lookup's stack frame on the first-use path. */
COLD_PATH static int thumb_jit_read_mode(ThumbJitState *jit)
{
	uint32 value = 0U;

	jit->mode = 0;
	if ((cpuemu_get_devcfg_value("DEVICE_CONFIG_STM32_JIT", &value) == STD_E_OK) && (value == 1U)) {
		if (jit == &process_jit) {
			jit->engine = athrill_jit_process_state();
			jit->diagnostics = stderr;
		} else {
			jit->engine = athrill_jit_state_create();
		}
		if (jit->engine != NULL) {
			jit->cache = athrill_jit_cache_create(65536U);
		}
		if (jit->cache != NULL) {
			jit->mode = 1;
			jit->threshold = THUMB_JIT_DEFAULT_THRESHOLD;
			if ((cpuemu_get_devcfg_value("DEVICE_CONFIG_STM32_JIT_THRESHOLD", &value) == STD_E_OK)
				&& (value <= THUMB_JIT_THRESHOLD_MAX)) {
				jit->threshold = value;
			}
			fprintf(jit->diagnostics, "INFO: STM32 JIT on (experiment)\n");
			if (jit == &process_jit) {
				(void)atexit(thumb_jit_process_report);
			}
		}
	}
	return jit->mode;
}

#ifdef ATHRILL_STM32_JIT_DIFF_TEST
void thumb_jit_diff_reset(void)
{
	ThumbJitState *jit = &process_jit;
	jit->engine = athrill_jit_process_state();
	jit->diagnostics = stderr;
	athrill_jit_state_unlink_all(jit->engine);
	athrill_jit_cache_destroy(jit->cache);
	jit->cache = NULL;
	jit->mode = 0;
	jit->clock = NULL;
	jit->pending_slot = NULL;
	jit->pending_indirect = FALSE;
	jit->epoch++;
	jit->runs = 0U;
	jit->insns = 0U;
	jit->translated = 0U;
	jit->flushes = 0U;
	memset(&jit->diff_stats, 0, sizeof(jit->diff_stats));
}

void thumb_jit_diff_set_threshold(uint32 threshold)
{
	process_jit.threshold = threshold;
}

void thumb_jit_diff_set_enabled(std_bool enabled)
{
	ThumbJitState *jit = &process_jit;
	jit->engine = athrill_jit_process_state();
	jit->diagnostics = stderr;
	if (enabled && (jit->cache == NULL)) {
		jit->cache = athrill_jit_cache_create(256U);
	}
	jit->mode = (enabled && (jit->cache != NULL)) ? 1 : 0;
}

void thumb_jit_diff_get_stats(ThumbJitDiffStats *stats)
{
	ThumbJitState *jit = &process_jit;
	AthrillJitCacheStats cache_stats;

	*stats = jit->diff_stats;
	stats->runs = jit->runs;
	stats->insns = jit->insns;
	stats->translated = jit->translated;
	stats->chain_links = athrill_jit_state_links(athrill_jit_process_state());
	if (jit->cache != NULL) {
		athrill_jit_cache_get_stats(jit->cache, &cache_stats);
		stats->cache_inserts = cache_stats.inserts;
		stats->cache_flushes = cache_stats.flushes;
		stats->cache_blocks = cache_stats.blocks;
	}
}

static void thumb_jit_diff_count(AthrillJitBuilder *b, uint64 *counter)
{
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_abs(counter, 8),
		athrill_jit_abs(counter, 8), athrill_jit_imm(1));
}
#define THUMB_JIT_DIFF_COUNT(b, n) thumb_jit_diff_count((b), &jit->diff_stats.native[(n)])
#else
#define THUMB_JIT_DIFF_COUNT(b, n) ((void)jit)
#endif

/* Code changed: no compiled block, link or table entry stays. */
static void thumb_jit_code_changed(TargetCoreType *core)
{
	ThumbJitState *jit = thumb_jit_state(core);

	if (jit == NULL) {
		return;
	}
	if (jit->engine != NULL) {
		athrill_jit_state_unlink_all(jit->engine);
	}
	jit->pending_slot = NULL;
	jit->pending_indirect = FALSE;
	jit->epoch++;
}

static std_bool thumb_jit_is_it(const ThumbDecodedType *e)
{
	return (e->length == 2U) && ((e->insn & 0xFF00U) == 0xBF00U) && ((e->insn & 0x000FU) != 0U);
}

static std_bool thumb_jit_is_host(const ThumbDecodedType *e)
{
	return (e->exec16 == host_execute16) || (e->exec32 == host_execute32);
}

/* The cached ROM entry for pc, or NULL (no check of the bytes needed: ROM). */
static inline ThumbDecodedType *thumb_jit_entry(const TargetCoreType *core, uint32 pc)
{
	ThumbDecodedType *e = &core->context.decode_cache[(pc >> 1) & (DECODE_CACHE_SIZE - 1U)];

	if ((e->pc != pc) || !e->rom) {
		return NULL;
	}
	return e;
}

/* An exit to a known PC (PC written): straight on to its block when linked. */
static void thumb_jit_exit_to(ThumbJitState *jit, AthrillJitBuilder *b, uint32 pc)
{
	AthrillAddrType idle_pc = athrill_idle_spin_halt_idle_pc();

	/* Protected blocks return to the entry check before every new PC. */
	if (jit->protected || (AthrillAddrType)pc == idle_pc) {
		athrill_jit_exit(b);
		return;
	}
	athrill_jit_chain_exit(b, TJ_CTX(chain_slot, 8), pc);
}

/* exit_if(field != 0) for a 4-byte flag of the core */
static void thumb_jit_exit_if_set(AthrillJitBuilder *b, AthrillJitOperand flag)
{
	athrill_jit_exit_if(b, ATHRILL_JIT_NE, flag, athrill_jit_imm(0));
}

/*
 * ArmMPendingToTakeFast() for the case it settles alone: only the execution
 * priority changed (MSR, CPS; priority_check without pending_check) and the
 * pending exception of the last check (if any) is still not taken at the new
 * priority. Then priority_check is cleared, as there, and the instructions go
 * on: 0. Otherwise nothing is changed and the C path decides: 1.
 */
static std_bool thumb_priority_settled(TargetCoreType *core)
{
	ArmMStateType *m = &core->m;

	if (!m->priority_check) {
		return TRUE;
	}
	if (m->pending_check) {
		return FALSE;
	}
	if ((m->pending_group == ARM_M_NO_PENDING) || (m->pending_group >= ArmMExecutionPriority(m))) {
		m->priority_check = FALSE;
		return TRUE;
	}
	return FALSE;
}

static int thumb_jit_priority_quick(void *core, uint32 unused)
{
	(void)unused;
	return thumb_priority_settled((TargetCoreType *)core) ? 0 : 1;
}

/* exit only when a priority change may take an exception (thumb_priority_settled) */
static void thumb_jit_priority_check(AthrillJitBuilder *b)
{
	AthrillJitLabel *settled = athrill_jit_label_new(b);

	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_CORE(m.priority_check, 4), athrill_jit_imm(0), settled);
	athrill_jit_call_value(b, thumb_jit_priority_quick, 0U);
	athrill_jit_exit_if(b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0));
	athrill_jit_label_place(b, settled);
}

/*
 * What an executor may touch, from the decoder's name of its encoding:
 *   PURE: registers and APSR only (data processing, ADR, B, BL, CBZ/CBNZ);
 *     it can only fail (an UNPREDICTABLE case: its result) or branch
 *     (next_pc), nothing else needs a check after it;
 *   MEMORY: loads, stores, the floating-point instructions (memory, the lazy
 *     FP context): a device, the NVIC/SCS, a fault, an exception return;
 *   OTHER: everything else (system, hints, BX/BLX, exceptions): every check.
 */
enum {
	THUMB_JIT_PURE = 0,
	THUMB_JIT_MEMORY,
	THUMB_JIT_OTHER
};

static std_bool thumb_jit_name_is(const char *name, const char *const *prefixes)
{
	uint32 i;

	for (i = 0U; prefixes[i] != NULL; i++) {
		if (strncmp(name, prefixes[i], strlen(prefixes[i])) == 0) {
			return TRUE;
		}
	}
	return FALSE;
}

static uint32 thumb_jit_kind(const ThumbDecodedType *e)
{
	static const char *const pure[] = {
		"ADD_", "ADC_", "SUB_", "SBC_", "RSB_", "MOV_", "MVN_", "CMP_", "CMN_", "AND_", "ORR_", "ORN_", "EOR_",
		"BIC_", "TST_", "TEQ_", "MUL_", "MLA_", "MLS_", "UMULL", "SMULL", "UMLAL", "SMLAL", "SXT", "UXT", "REV",
		"RBIT", "CLZ", "BFI", "BFC", "UBFX", "SBFX", "ADR_", "LSL", "LSR", "ASR", "ROR",
		"B_T", "BL_", "CBZ", "CBNZ", "NOP", NULL
	};
	static const char *const memory[] = {
		"LDR", "STR", "PUSH", "POP", "LDM", "STM", "TBB", "TBH", "V", "PLD", "PLI", NULL
	};
	const char *name = (e->length == 2U) ? t32_decode16_names[t32_decode16((uint16)e->insn)]
		: t32_decode32_names[t32_decode32(e->insn)];

	if (thumb_jit_name_is(name, pure)) {
		return THUMB_JIT_PURE;
	}
	if (thumb_jit_name_is(name, memory)) {
		return THUMB_JIT_MEMORY;
	}
	return THUMB_JIT_OTHER;
}

/*
 * Native instructions. A block runs outside IT blocks (ITSTATE 0), so each
 * of these is what its executor does there: the condition is AL, the
 * 16-bit data-processing forms set the flags, InITBlock() is FALSE.
 */
#define TJ_R(n) TJ_CORE(reg.r[n], 4)
#define TJ_APSR TJ_CORE(reg.apsr, 4)
#define TJ_T0W athrill_jit_temp(0U, 4)
#define TJ_T1W athrill_jit_temp(1U, 4)
#define TJ_NZCV (ARM_APSR_N | ARM_APSR_Z | ARM_APSR_C | ARM_APSR_V)

typedef struct {
	AthrillJitLabel *label;
	uint32 target;
} ThumbJitTaken;

/*
 * R[d] (d < 0: none) = AddWithCarry(x, y, 0) or (x, NOT(y), 1), with APSR.NZCV:
 * N the result's bit 31, Z result == 0, C the carry out (add: result < x;
 * subtract: x >= y, no borrow), V the signed overflow (add: (x^r)&(y^r);
 * subtract: (x^y)&(x^r), bit 31). Q and GE are kept.
 */
static void thumb_jit_add_sub(AthrillJitBuilder *b, sint32 d, AthrillJitOperand x, AthrillJitOperand y, std_bool sub)
{
	athrill_jit_mov(b, TJ_CTX(fx, 4), x);
	athrill_jit_mov(b, TJ_CTX(fy, 4), y);
	athrill_jit_alu(b, sub ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD, TJ_CTX(fr, 4), TJ_CTX(fx, 4), TJ_CTX(fy, 4));
	if (d >= 0) {
		athrill_jit_mov(b, TJ_R(d), TJ_CTX(fr, 4));
	}
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T0W, TJ_CTX(fr, 4), athrill_jit_imm((sint64)ARM_APSR_N));
	athrill_jit_set_if(b, ATHRILL_JIT_EQ, TJ_T1W, TJ_CTX(fr, 4), athrill_jit_imm(0));
	athrill_jit_alu(b, ATHRILL_JIT_SHL, TJ_T1W, TJ_T1W, athrill_jit_imm(ARM_APSR_BITPOS_Z));
	athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_T0W, TJ_T0W, TJ_T1W);
	if (sub) {
		athrill_jit_set_if(b, ATHRILL_JIT_GEU, TJ_T1W, TJ_CTX(fx, 4), TJ_CTX(fy, 4));
	} else {
		athrill_jit_set_if(b, ATHRILL_JIT_LTU, TJ_T1W, TJ_CTX(fr, 4), TJ_CTX(fx, 4));
	}
	athrill_jit_alu(b, ATHRILL_JIT_SHL, TJ_T1W, TJ_T1W, athrill_jit_imm(ARM_APSR_BITPOS_C));
	athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_T0W, TJ_T0W, TJ_T1W);
	if (sub) {
		athrill_jit_alu(b, ATHRILL_JIT_XOR, TJ_T1W, TJ_CTX(fx, 4), TJ_CTX(fy, 4));
		athrill_jit_alu(b, ATHRILL_JIT_XOR, TJ_CTX(ft, 4), TJ_CTX(fx, 4), TJ_CTX(fr, 4));
	} else {
		athrill_jit_alu(b, ATHRILL_JIT_XOR, TJ_T1W, TJ_CTX(fx, 4), TJ_CTX(fr, 4));
		athrill_jit_alu(b, ATHRILL_JIT_XOR, TJ_CTX(ft, 4), TJ_CTX(fy, 4), TJ_CTX(fr, 4));
	}
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_T1W, TJ_CTX(ft, 4));
	athrill_jit_alu(b, ATHRILL_JIT_SHR, TJ_T1W, TJ_T1W, athrill_jit_imm(31));
	athrill_jit_alu(b, ATHRILL_JIT_SHL, TJ_T1W, TJ_T1W, athrill_jit_imm(ARM_APSR_BITPOS_V));
	athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_T0W, TJ_T0W, TJ_T1W);
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_APSR, TJ_APSR, athrill_jit_imm((sint64)(~TJ_NZCV & 0xFFFFFFFFU)));
	athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_APSR, TJ_APSR, TJ_T0W);
}

/* The NZCV values (bit n = nzcv value n) for which ConditionHolds(cond). */
static uint32 thumb_jit_cond_mask(uint32 cond)
{
	uint32 nzcv;
	uint32 mask = 0U;

	for (nzcv = 0U; nzcv < 16U; nzcv++) {
		if (ConditionHolds(cond, nzcv << 28)) {
			mask |= 1U << nzcv;
		}
	}
	return mask;
}

/* A word of ROM at address, for a literal load (FALSE: not ROM). */
static std_bool thumb_jit_rom_word(TargetCoreType *core, uint32 address, uint32 *value)
{
	const uint8 *p;

	/* A literal is a data read. Its permissions can change after translation. */
	if (core->m.mpu_ctrl & ARM_M_MPU_ENABLE) {
		return FALSE;
	}
	p = memory_window_code_pointer(core, address, 4U);

	if ((p == NULL) || !memory_window_code_is_rom(core)) {
		return FALSE;
	}
	memcpy(value, p, 4U);
	return TRUE;
}

static void thumb_jit_checks(AthrillJitBuilder *b, const TargetCoreType *core, uint32 kind);

/* jumps to skip unless CurrentModeIsPrivileged() (Handler mode, or CONTROL.nPRIV 0) */
static void thumb_jit_skip_unprivileged(AthrillJitBuilder *b, AthrillJitLabel *skip)
{
	AthrillJitLabel *privileged = athrill_jit_label_new(b);

	athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_CORE(m.handler_mode, 4), athrill_jit_imm(0), privileged);
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T0W, TJ_CORE(m.control, 4), athrill_jit_imm((sint64)ARM_M_CONTROL_NPRIV));
	athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_T0W, athrill_jit_imm(0), skip);
	athrill_jit_label_place(b, privileged);
}

/* after a native instruction that may change the execution priority: on at next, with the checks of a called one */
static void thumb_jit_after_priority(AthrillJitBuilder *b, const TargetCoreType *core, uint32 next)
{
	athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)next));
	athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)next));
	thumb_jit_checks(b, core, THUMB_JIT_OTHER);
}

/* a conditional branch to target (taken when cond holds for APSR.NZCV): its taken exit added to taken */
static void thumb_jit_cond_branch(AthrillJitBuilder *b, uint32 cond, uint32 target, ThumbJitTaken *taken,
				  uint32 *taken_count)
{
	athrill_jit_alu(b, ATHRILL_JIT_SHR, TJ_T0W, TJ_APSR, athrill_jit_imm(28));
	athrill_jit_mov(b, TJ_T1W, athrill_jit_imm((sint64)thumb_jit_cond_mask(cond)));
	athrill_jit_alu(b, ATHRILL_JIT_SHR, TJ_T1W, TJ_T1W, TJ_T0W);
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_T1W, athrill_jit_imm(1));
	taken[*taken_count].label = athrill_jit_label_new(b);
	taken[*taken_count].target = target;
	athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_T1W, athrill_jit_imm(0), taken[*taken_count].label);
	(*taken_count)++;
}

/*
 * Emits e natively; FALSE: not one of these (it is called). *ends: the block
 * ends after it (an unconditional branch, written as a chain exit to its
 * target). A conditional branch adds its taken exit to *taken.
 */
static std_bool thumb_jit_native(ThumbJitState *jit, TargetCoreType *core, AthrillJitBuilder *b, const ThumbDecodedType *e, std_bool *ends,
				 ThumbJitTaken *taken, uint32 *taken_count)
{
	uint32 pc = e->pc;
	uint32 pc4 = pc + 4U;	/* ArmPC() */
	uint32 target;
	uint32 value;
	uint32 d;
	uint32 m;
	uint16 insn;

	*ends = FALSE;
	if (e->length == 4U) {
		switch (t32_decode32(e->insn)) {
		case T32_32_DMB_T1:
		case T32_32_DSB_T1:
		case T32_32_ISB_T1:
			/* barriers: no effect here (one core, accesses in order), as their executors */
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_BARRIER);
			return TRUE;
		case T32_32_MOV_i_T3:
			d = t32w_MOV_i_T3_Rd(e->insn);
			if ((d == 13U) || (d == 15U)) {
				return FALSE;	/* UNPREDICTABLE: the executor's result */
			}
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_MOVW);
			value = (t32w_MOV_i_T3_imm4(e->insn) << 12)
				| (t32w_MOV_i_T3_i(e->insn) << 11) | (t32w_MOV_i_T3_imm3(e->insn) << 8) | t32w_MOV_i_T3_imm8(e->insn);
			athrill_jit_mov(b, TJ_R(d), athrill_jit_imm((sint64)value));
			return TRUE;
		case T32_32_B_T3:
			{
				uint32 imm21 = (t32w_B_T3_S(e->insn) << 20) | (t32w_B_T3_J2(e->insn) << 19)
					| (t32w_B_T3_J1(e->insn) << 18) | (t32w_B_T3_imm6(e->insn) << 12)
					| (t32w_B_T3_imm11(e->insn) << 1);

				target = (pc4 + SignExtend(imm21, 21U)) & ~1U;
			}
			if ((target == pc) || (*taken_count >= THUMB_JIT_MAX_LENGTH)) {
				return FALSE;	/* to itself: the spin-halt check in C */
			}
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_B_COND_W);
			thumb_jit_cond_branch(b, t32w_B_T3_cond(e->insn), target, taken, taken_count);
			return TRUE;
		case T32_32_B_T4:
			{
				uint32 sbit = t32w_B_T4_S(e->insn);
				uint32 i1 = (t32w_B_T4_J1(e->insn) ^ sbit) ^ 1U;
				uint32 i2 = (t32w_B_T4_J2(e->insn) ^ sbit) ^ 1U;
				uint32 imm25 = (sbit << 24) | (i1 << 23) | (i2 << 22) | (t32w_B_T4_imm10(e->insn) << 12)
					| (t32w_B_T4_imm11(e->insn) << 1);

				target = (pc4 + SignExtend(imm25, 25U)) & ~1U;
			}
			if (target == pc) {
				return FALSE;
			}
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_B_W);
			athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)target));
			athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)target));
			thumb_jit_exit_to(jit, b, target);
			*ends = TRUE;
			return TRUE;
		case T32_32_ADD_i_T3:
		case T32_32_ADDS_i_T3:
		case T32_32_SUB_i_T3:
		case T32_32_SUBS_i_T3:
		case T32_32_CMP_i_T2:
			{
				/* ADD{S}.W / SUB{S}.W / CMP.W #<const>: the constant from ThumbExpandImm(), as their executors */
				T32Decode32Id id32 = t32_decode32(e->insn);
				std_bool sub = (id32 == T32_32_SUB_i_T3) || (id32 == T32_32_SUBS_i_T3) || (id32 == T32_32_CMP_i_T2);
				std_bool setflags = (id32 == T32_32_ADDS_i_T3) || (id32 == T32_32_SUBS_i_T3) || (id32 == T32_32_CMP_i_T2);
				uint32 n = (e->insn >> 16) & 0xFU;	/* Rn: first halfword bits 3:0 */
				uint32 imm12 = (((e->insn >> 26) & 1U) << 11) | (((e->insn >> 12) & 7U) << 8) | (e->insn & 0xFFU);
				uint32 imm32 = ThumbExpandImm(imm12);

				d = (id32 == T32_32_CMP_i_T2) ? 16U : ((e->insn >> 8) & 0xFU);
				if ((n == 15U) || ((d != 16U) && ((d == 13U) || (d == 15U)))) {
					return FALSE;	/* UNPREDICTABLE: the executor's result */
				}
				THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_DP_IMM_W);
				if (setflags) {
					thumb_jit_add_sub(b, (d == 16U) ? -1 : (sint32)d, TJ_R(n), athrill_jit_imm((sint64)imm32), sub);
				} else {
					athrill_jit_alu(b, sub ? ATHRILL_JIT_SUB : ATHRILL_JIT_ADD, TJ_R(d), TJ_R(n),
							athrill_jit_imm((sint64)imm32));
				}
			}
			return TRUE;
		case T32_32_MOV_i_T2:
		case T32_32_MOVS_i_T2:
			{
				/* MOV{S}.W #<const>: MOVS sets N, Z of the constant and C to its carry (kept for an unrotated one) */
				uint32 imm12 = (((e->insn >> 26) & 1U) << 11) | (((e->insn >> 12) & 7U) << 8) | (e->insn & 0xFFU);
				bool carry = FALSE;
				uint32 imm32 = ThumbExpandImm_C(imm12, FALSE, &carry);
				std_bool rotated = ((imm12 >> 10) & 3U) != 0U;
				uint32 clear = ARM_APSR_N | ARM_APSR_Z | (rotated ? ARM_APSR_C : 0U);
				uint32 set = (imm32 & ARM_APSR_N) | ((imm32 == 0U) ? ARM_APSR_Z : 0U) | ((rotated && carry) ? ARM_APSR_C : 0U);

				d = (e->insn >> 8) & 0xFU;
				if ((d == 13U) || (d == 15U)) {
					return FALSE;
				}
				THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_DP_IMM_W);
				athrill_jit_mov(b, TJ_R(d), athrill_jit_imm((sint64)imm32));
				if (t32_decode32(e->insn) == T32_32_MOVS_i_T2) {
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_APSR, TJ_APSR, athrill_jit_imm((sint64)(~clear & 0xFFFFFFFFU)));
					if (set != 0U) {
						athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_APSR, TJ_APSR, athrill_jit_imm((sint64)set));
					}
				}
			}
			return TRUE;
		case T32_32_MRS_T1_AS:
			/* PRIMASK, BASEPRI, BASEPRI_MAX, FAULTMASK: readable in any mode; nothing else changes */
			d = t32w_MRS_T1_AS_Rd(e->insn);
			value = e->insn & 0xFFU;
			if ((d == 13U) || (d == 15U) || (t32w_MRS_T1_AS_R(e->insn) != 0U) || (value < 16U) || (value > 19U)) {
				return FALSE;
			}
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_MRS);
			if (value == 16U) {
				athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_R(d), TJ_CORE(m.primask, 4), athrill_jit_imm(1));
			} else if (value == 19U) {
				athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_R(d), TJ_CORE(m.faultmask, 4), athrill_jit_imm(1));
			} else {
				athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_R(d), TJ_CORE(m.basepri, 4), athrill_jit_imm(0xFF));
			}
			return TRUE;
		case T32_32_MSR_r_T1_AS:
			{
				/* PRIMASK, BASEPRI, BASEPRI_MAX (privileged only): then the checks after a priority change */
				uint32 n = t32w_MSR_r_T1_AS_Rn(e->insn);
				uint32 mask = t32w_MSR_r_T1_AS_mask(e->insn);
				AthrillJitLabel *skip;

				value = e->insn & 0xFFU;
				if ((n == 13U) || (n == 15U) || (t32w_MSR_r_T1_AS_R(e->insn) != 0U) || ((mask & 3U) != 0U)
				    || ((mask >> 2) != 2U) || (value < 16U) || (value > 18U)) {
					return FALSE;
				}
				THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_MSR);
				skip = athrill_jit_label_new(b);
				thumb_jit_skip_unprivileged(b, skip);
				athrill_jit_mov(b, TJ_CORE(m.priority_check, 4), athrill_jit_imm(1));
				if (value == 16U) {
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_CORE(m.primask, 4), TJ_R(n), athrill_jit_imm(1));
				} else {
					/* the implemented priority bits: (0xFF00 >> priority_bits) & 0xFF */
					athrill_jit_mov(b, TJ_T1W, athrill_jit_imm(0xFF00));
					athrill_jit_alu(b, ATHRILL_JIT_SHR, TJ_T1W, TJ_T1W, TJ_CORE(m.priority_bits, 4));
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_T1W, athrill_jit_imm(0xFF));
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_T1W, TJ_R(n));
					if (value == 17U) {
						athrill_jit_mov(b, TJ_CORE(m.basepri, 4), TJ_T1W);
					} else {
						/* BASEPRI_MAX: only a nonzero value that raises the priority (or BASEPRI 0) */
						AthrillJitLabel *write = athrill_jit_label_new(b);

						athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_T1W, athrill_jit_imm(0), skip);
						athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_CORE(m.basepri, 4), athrill_jit_imm(0), write);
						athrill_jit_jump_if(b, ATHRILL_JIT_GEU, TJ_T1W, TJ_CORE(m.basepri, 4), skip);
						athrill_jit_label_place(b, write);
						athrill_jit_mov(b, TJ_CORE(m.basepri, 4), TJ_T1W);
					}
				}
				athrill_jit_label_place(b, skip);
				thumb_jit_after_priority(b, core, pc + 4U);
			}
			return TRUE;
		case T32_32_BL_i_T1:
			break;
		default:
			return FALSE;
		}
		{
			uint32 sbit = t32w_BL_i_T1_S(e->insn);
			uint32 i1 = (t32w_BL_i_T1_J1(e->insn) ^ sbit) ^ 1U;
			uint32 i2 = (t32w_BL_i_T1_J2(e->insn) ^ sbit) ^ 1U;
			uint32 imm32 = SignExtend((sbit << 24) | (i1 << 23) | (i2 << 22) | (t32w_BL_i_T1_imm10(e->insn) << 12)
				| (t32w_BL_i_T1_imm11(e->insn) << 1), 25U);

			target = (pc4 + imm32) & ~1U;
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_BL);
		athrill_jit_mov(b, TJ_R(14U), athrill_jit_imm((sint64)(pc4 | 1U)));	/* LR */
		athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)target));
		athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)target));
		thumb_jit_exit_to(jit, b, target);
		*ends = TRUE;
		return TRUE;
	}
	insn = (uint16)e->insn;
	switch (t32_decode16(insn)) {
	case T32_16_MOV_i_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_MOV_I);
		value = t32_MOV_i_T1_imm8(insn);
		athrill_jit_mov(b, TJ_R(t32_MOV_i_T1_Rd(insn)), athrill_jit_imm((sint64)value));
		athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_APSR, TJ_APSR,
				athrill_jit_imm((sint64)(~(ARM_APSR_N | ARM_APSR_Z) & 0xFFFFFFFFU)));
		if (value == 0U) {
			athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_APSR, TJ_APSR, athrill_jit_imm((sint64)ARM_APSR_Z));
		}
		return TRUE;
	case T32_16_MOV_r_T1:
		d = (t32_MOV_r_T1_D(insn) << 3) | t32_MOV_r_T1_Rd(insn);
		m = t32_MOV_r_T1_Rm(insn);
		if (d == ARM_REG_PC) {
			return FALSE;	/* ALUWritePC */
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_MOV_R);
		if (m == ARM_REG_PC) {
			athrill_jit_mov(b, TJ_R(d), athrill_jit_imm((sint64)pc4));
		} else {
			athrill_jit_mov(b, TJ_R(d), TJ_R(m));
		}
		return TRUE;
	case T32_16_CMP_i_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_CMP_I);
		thumb_jit_add_sub(b, -1, TJ_R(t32_CMP_i_T1_Rn(insn)), athrill_jit_imm(t32_CMP_i_T1_imm8(insn)), TRUE);
		return TRUE;
	case T32_16_CMP_r_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_CMP_R);
		thumb_jit_add_sub(b, -1, TJ_R(t32_CMP_r_T1_Rn(insn)), TJ_R(t32_CMP_r_T1_Rm(insn)), TRUE);
		return TRUE;
	case T32_16_ADD_i_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_ADD_I3);
		thumb_jit_add_sub(b, (sint32)t32_ADD_i_T1_Rd(insn), TJ_R(t32_ADD_i_T1_Rn(insn)),
				  athrill_jit_imm(t32_ADD_i_T1_imm3(insn)), FALSE);
		return TRUE;
	case T32_16_SUB_i_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_SUB_I3);
		thumb_jit_add_sub(b, (sint32)t32_SUB_i_T1_Rd(insn), TJ_R(t32_SUB_i_T1_Rn(insn)),
				  athrill_jit_imm(t32_SUB_i_T1_imm3(insn)), TRUE);
		return TRUE;
	case T32_16_ADD_i_T2:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_ADD_I8);
		d = t32_ADD_i_T2_Rdn(insn);
		thumb_jit_add_sub(b, (sint32)d, TJ_R(d), athrill_jit_imm(t32_ADD_i_T2_imm8(insn)), FALSE);
		return TRUE;
	case T32_16_SUB_i_T2:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_SUB_I8);
		d = t32_SUB_i_T2_Rdn(insn);
		thumb_jit_add_sub(b, (sint32)d, TJ_R(d), athrill_jit_imm(t32_SUB_i_T2_imm8(insn)), TRUE);
		return TRUE;
	case T32_16_ADD_r_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_ADD_R);
		thumb_jit_add_sub(b, (sint32)t32_ADD_r_T1_Rd(insn), TJ_R(t32_ADD_r_T1_Rn(insn)),
				  TJ_R(t32_ADD_r_T1_Rm(insn)), FALSE);
		return TRUE;
	case T32_16_SUB_r_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_SUB_R);
		thumb_jit_add_sub(b, (sint32)t32_SUB_r_T1_Rd(insn), TJ_R(t32_SUB_r_T1_Rn(insn)),
				  TJ_R(t32_SUB_r_T1_Rm(insn)), TRUE);
		return TRUE;
	case T32_16_LDR_l_T1:
		if (!thumb_jit_rom_word(core, (pc4 & ~3U) + (t32_LDR_l_T1_imm8(insn) << 2), &value)) {
			return FALSE;
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_LDR_LITERAL);
		athrill_jit_mov(b, TJ_R(t32_LDR_l_T1_Rt(insn)), athrill_jit_imm((sint64)value));
		return TRUE;
	case T32_16_B_T1:
		target = (pc4 + SignExtend(t32_B_T1_imm8(insn) << 1, 9U)) & ~1U;
		if ((target == pc) || (*taken_count >= THUMB_JIT_MAX_LENGTH)) {
			return FALSE;	/* to itself: the spin-halt check in C */
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_B_COND);
		thumb_jit_cond_branch(b, t32_B_T1_cond(insn), target, taken, taken_count);
		return TRUE;
	case T32_16_CBZ_T1:
	case T32_16_CBNZ_T1:
		if (*taken_count >= THUMB_JIT_MAX_LENGTH) {
			return FALSE;
		}
		THUMB_JIT_DIFF_COUNT(b, (t32_decode16(insn) == T32_16_CBZ_T1)
			? THUMB_JIT_DIFF_CBZ : THUMB_JIT_DIFF_CBNZ);
		if (t32_decode16(insn) == T32_16_CBZ_T1) {
			target = pc4 + ((t32_CBZ_T1_i(insn) << 6) | (t32_CBZ_T1_imm5(insn) << 1));
			m = t32_CBZ_T1_Rn(insn);
		} else {
			target = pc4 + ((t32_CBNZ_T1_i(insn) << 6) | (t32_CBNZ_T1_imm5(insn) << 1));
			m = t32_CBNZ_T1_Rn(insn);
		}
		taken[*taken_count].label = athrill_jit_label_new(b);
		taken[*taken_count].target = target & ~1U;
		athrill_jit_jump_if(b, (t32_decode16(insn) == T32_16_CBZ_T1) ? ATHRILL_JIT_EQ : ATHRILL_JIT_NE,
				    TJ_R(m), athrill_jit_imm(0), taken[*taken_count].label);
		(*taken_count)++;
		return TRUE;
	case T32_16_B_T2:
		target = (pc4 + SignExtend(t32_B_T2_imm11(insn) << 1, 12U)) & ~1U;
		if (target == pc) {
			return FALSE;
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_B);
		athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)target));
		athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)target));
		thumb_jit_exit_to(jit, b, target);
		*ends = TRUE;
		return TRUE;
	case T32_16_CPSID_T1_AS:
	case T32_16_CPSIE_T1_AS:
		{
			/* CPSID i / CPSIE i (PRIMASK only; privileged only): then the checks after a priority change */
			std_bool disable = (t32_decode16(insn) == T32_16_CPSID_T1_AS);
			uint32 i_bit = disable ? t32_CPSID_T1_AS_I(insn) : t32_CPSIE_T1_AS_I(insn);
			uint32 f_bit = disable ? t32_CPSID_T1_AS_F(insn) : t32_CPSIE_T1_AS_F(insn);
			uint32 a_bit = disable ? t32_CPSID_T1_AS_A(insn) : t32_CPSIE_T1_AS_A(insn);
			AthrillJitLabel *skip;

			if ((i_bit == 0U) || (f_bit != 0U) || (a_bit != 0U)) {
				return FALSE;	/* FAULTMASK (ExecutionPriority), or UNPREDICTABLE */
			}
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_CPS);
			skip = athrill_jit_label_new(b);
			thumb_jit_skip_unprivileged(b, skip);
			athrill_jit_mov(b, TJ_CORE(m.priority_check, 4), athrill_jit_imm(1));
			athrill_jit_mov(b, TJ_CORE(m.primask, 4), athrill_jit_imm(disable ? 1 : 0));
			athrill_jit_label_place(b, skip);
			thumb_jit_after_priority(b, core, pc + 2U);
		}
		return TRUE;
	case T32_16_CMP_r_T2:
		d = (t32_CMP_r_T2_N(insn) << 3) | t32_CMP_r_T2_Rn(insn);
		m = t32_CMP_r_T2_Rm(insn);
		if (((d < 8U) && (m < 8U)) || (d == 15U) || (m == 15U)) {
			return FALSE;	/* UNPREDICTABLE */
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_CMP_HI);
		thumb_jit_add_sub(b, -1, TJ_R(d), TJ_R(m), TRUE);
		return TRUE;
	case T32_16_ADD_r_T2:
		d = (t32_ADD_r_T2_DN(insn) << 3) | t32_ADD_r_T2_Rdn(insn);
		m = t32_ADD_r_T2_Rm(insn);
		if ((d == 15U) || (m == 15U)) {
			return FALSE;	/* ALUWritePC, or PC read */
		}
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_ADD_HI);
		athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_R(d), TJ_R(d), TJ_R(m));	/* no flags */
		return TRUE;
	case T32_16_ADD_SP_i_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_SP_IMM);
		athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_R(t32_ADD_SP_i_T1_Rd(insn)), TJ_R(13U),
				athrill_jit_imm((sint64)(t32_ADD_SP_i_T1_imm8(insn) << 2)));
		return TRUE;
	case T32_16_ADD_SP_i_T2:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_SP_IMM);
		athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_R(13U), TJ_R(13U),
				athrill_jit_imm((sint64)(t32_ADD_SP_i_T2_imm7(insn) << 2)));
		return TRUE;
	case T32_16_SUB_SP_i_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_SP_IMM);
		athrill_jit_alu(b, ATHRILL_JIT_SUB, TJ_R(13U), TJ_R(13U),
				athrill_jit_imm((sint64)(t32_SUB_SP_i_T1_imm7(insn) << 2)));
		return TRUE;
	case T32_16_UXTB_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_EXTEND);
		athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_R(t32_UXTB_T1_Rd(insn)), TJ_R(t32_UXTB_T1_Rm(insn)), athrill_jit_imm(0xFF));
		return TRUE;
	case T32_16_UXTH_T1:
		THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_EXTEND);
		athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_R(t32_UXTH_T1_Rd(insn)), TJ_R(t32_UXTH_T1_Rm(insn)), athrill_jit_imm(0xFFFF));
		return TRUE;
	case T32_16_SXTB_T1:
	case T32_16_SXTH_T1:
		{
			std_bool half = (t32_decode16(insn) == T32_16_SXTH_T1);
			uint32 bits = half ? 16U : 24U;

			d = half ? t32_SXTH_T1_Rd(insn) : t32_SXTB_T1_Rd(insn);
			m = half ? t32_SXTH_T1_Rm(insn) : t32_SXTB_T1_Rm(insn);
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_EXTEND);
			athrill_jit_alu(b, ATHRILL_JIT_SHL, TJ_T0W, TJ_R(m), athrill_jit_imm(bits));
			athrill_jit_alu(b, ATHRILL_JIT_SAR, TJ_R(d), TJ_T0W, athrill_jit_imm(bits));
		}
		return TRUE;
	case T32_16_MOV_r_T2:
		{
			/* MOVS Rd, Rm and LSLS/LSRS/ASRS Rd, Rm, #1..31: N, Z of the result, C the last bit out (none: kept) */
			uint32 op = t32_MOV_r_T2_op(insn);
			uint32 n = t32_MOV_r_T2_imm5(insn);
			AthrillJitAluOp shift = (op == 0U) ? ATHRILL_JIT_SHL : (op == 1U) ? ATHRILL_JIT_SHR : ATHRILL_JIT_SAR;
			uint32 flags = ARM_APSR_N | ARM_APSR_Z;

			if ((op > 2U) || ((op != 0U) && (n == 0U))) {
				return FALSE;	/* RRX/ROR elsewhere; LSR/ASR #32 */
			}
			d = t32_MOV_r_T2_Rd(insn);
			THUMB_JIT_DIFF_COUNT(b, THUMB_JIT_DIFF_MOVS_SHIFT);
			athrill_jit_mov(b, TJ_CTX(fx, 4), TJ_R(t32_MOV_r_T2_Rm(insn)));
			if (n == 0U) {
				athrill_jit_mov(b, TJ_CTX(fr, 4), TJ_CTX(fx, 4));
			} else {
				athrill_jit_alu(b, shift, TJ_CTX(fr, 4), TJ_CTX(fx, 4), athrill_jit_imm((sint64)n));
				athrill_jit_alu(b, ATHRILL_JIT_SHR, TJ_CTX(ft, 4), TJ_CTX(fx, 4),
						athrill_jit_imm((sint64)((op == 0U) ? (32U - n) : (n - 1U))));
				athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_CTX(ft, 4), TJ_CTX(ft, 4), athrill_jit_imm(1));
				athrill_jit_alu(b, ATHRILL_JIT_SHL, TJ_CTX(ft, 4), TJ_CTX(ft, 4), athrill_jit_imm(ARM_APSR_BITPOS_C));
				flags |= ARM_APSR_C;
			}
			athrill_jit_mov(b, TJ_R(d), TJ_CTX(fr, 4));
			athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T0W, TJ_CTX(fr, 4), athrill_jit_imm((sint64)ARM_APSR_N));
			athrill_jit_set_if(b, ATHRILL_JIT_EQ, TJ_T1W, TJ_CTX(fr, 4), athrill_jit_imm(0));
			athrill_jit_alu(b, ATHRILL_JIT_SHL, TJ_T1W, TJ_T1W, athrill_jit_imm(ARM_APSR_BITPOS_Z));
			athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_T0W, TJ_T0W, TJ_T1W);
			if (n != 0U) {
				athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_T0W, TJ_T0W, TJ_CTX(ft, 4));
			}
			athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_APSR, TJ_APSR, athrill_jit_imm((sint64)(~flags & 0xFFFFFFFFU)));
			athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_APSR, TJ_APSR, TJ_T0W);
		}
		return TRUE;
	default:
		return FALSE;
	}
}

/* exit if C has something to do before the next instruction (after one of kind) */
static void thumb_jit_checks(AthrillJitBuilder *b, const TargetCoreType *core, uint32 kind)
{
	if (kind == THUMB_JIT_PURE) {
		return;
	}
	thumb_jit_exit_if_set(b, athrill_jit_abs(&stm32_core_device(core)->accessed, 4));
	thumb_jit_exit_if_set(b, TJ_CORE(m.pending_check, 4));
	thumb_jit_priority_check(b);
	if (kind == THUMB_JIT_MEMORY) {
		return;
	}
	thumb_jit_exit_if_set(b, TJ_CORE(is_halt, 4));
	thumb_jit_exit_if_set(b, TJ_CORE(reset_pending, 4));
	thumb_jit_exit_if_set(b, TJ_CORE(scs.reset_requested, 4));
	thumb_jit_exit_if_set(b, TJ_CORE(m.lockup, 4));
	athrill_jit_exit_if(b, ATHRILL_JIT_EQ, TJ_CORE(m.epsr_t, 4), athrill_jit_imm(0));
}

/*
 * The branches a block ends with (basic blocks: a block is then entered at
 * its start, not in its middle, and both ways out are chain exits):
 * B T1, B T2, CBZ, CBNZ, BL. thumb_jit_native() writes them as the exits.
 */
static std_bool thumb_jit_is_unconditional_branch(const ThumbDecodedType *e)
{
	T32Decode16Id id;

	if (e->length == 4U) {
		T32Decode32Id id32 = t32_decode32(e->insn);

		return (id32 == T32_32_BL_i_T1) || (id32 == T32_32_B_T4) || (id32 == T32_32_B_T3);
	}
	id = t32_decode16((uint16)e->insn);
	return (id == T32_16_B_T2) || (id == T32_16_B_T1) || (id == T32_16_CBZ_T1) || (id == T32_16_CBNZ_T1);
}

/*
 * A called instruction: its executor with its encoding, then what its kind
 * needs (complete(), a taken branch, the checks before the next one).
 */
static void thumb_jit_emit_call(ThumbJitState *jit, AthrillJitBuilder *b, const TargetCoreType *core, const ThumbDecodedType *e, uint32 kind,
				AthrillJitLabel *complete_exit, AthrillJitLabel *taken, sint32 it_after)
{
	uint32 next = e->pc + e->length;

	if (kind != THUMB_JIT_PURE) {
		/* the clock the instruction may read (a device): its own included */
		athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_abs(jit->clock, 8), TJ_CTX(clock_base, 8),
				athrill_jit_done());
	}
	athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)e->pc));
	athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)next));
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	thumb_jit_diff_count(b, &jit->diff_stats.called);
#endif
	if (e->length == 2U) {
		athrill_jit_call_value(b, (AthrillJitCallValueFunc)(void *)e->exec16, e->insn);
	} else {
		athrill_jit_call_value(b, (AthrillJitCallValueFunc)(void *)e->exec32, e->insn);
	}
	athrill_jit_jump_if(b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0), complete_exit);
	if (kind != THUMB_JIT_PURE) {
		athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_CORE(exc_return_pending, 4), athrill_jit_imm(0), complete_exit);
		athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_CORE(sync_exception, 4), athrill_jit_imm(0), complete_exit);
	}
	if (it_after >= 0) {
		/* inside an IT block: ITAdvance() after the instruction, as execute_one() (complete() does it itself) */
		athrill_jit_mov(b, TJ_CORE(reg.itstate, 4), athrill_jit_imm((sint64)it_after));
	}
	athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)next), taken);
	athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)next));
	thumb_jit_checks(b, core, kind);
	if (jit->protected && kind != THUMB_JIT_PURE) {
		athrill_jit_exit_if(b, ATHRILL_JIT_NE, TJ_CORE(context.mpu_generation, 8),
			athrill_jit_abs(&jit->mpu_generation, 8));
	}
}

/*
 * Native loads and stores of plain memory: an access inside the RAM region
 * (or, for a load, the ROM region) is the host access the executor makes
 * through memory_window_pointer() / memory_window_write_pointer(); anything
 * else takes the C path: the instruction called, after the block's end
 * (ThumbJitSlow), back to resume.
 */

typedef struct {
	AthrillJitLabel *start;
	AthrillJitLabel *resume;
	const ThumbDecodedType *entry;
} ThumbJitSlow;

/* The plain memory region holding addr (memory_window_region(): the windows unchanged). */
static void thumb_jit_find_region(const TargetCoreType *core, ThumbJitRegion *r, uint32 addr, std_bool writable)
{
	MemoryWindowType region;

	if (!memory_window_region(core, addr, &region) || (region.writable != writable) || (region.size < 4U)) {
		return;
	}
	r->start = region.start;
	r->size = region.size;
	r->data = region.data;
	r->known = TRUE;
}

/* Every writable plain memory region of at least a word, the one holding sp first. */
static void thumb_jit_find_rams(ThumbJitState *jit, const TargetCoreType *core, uint32 sp)
{
	MemoryWindowType all[32];
	ThumbJitRegion stack;
	uint32 n = memory_window_regions(core, all, 32U);
	uint32 i;

	memset(&stack, 0, sizeof(stack));
	thumb_jit_find_region(core, &stack, sp, TRUE);
	jit->ram_count = 0U;
	if (stack.known) {
		jit->rams[jit->ram_count++] = stack;
	}
	for (i = 0U; (i < n) && (jit->ram_count < THUMB_JIT_MAX_RAMS); i++) {
		if (!all[i].writable || (all[i].size < 4U) || (stack.known && (all[i].start == stack.start))) {
			continue;
		}
		jit->rams[jit->ram_count].known = TRUE;
		jit->rams[jit->ram_count].start = all[i].start;
		jit->rams[jit->ram_count].size = all[i].size;
		jit->rams[jit->ram_count].data = all[i].data;
		jit->ram_count++;
	}
	for (i = 0U; i < jit->ram_count; i++) {
		fprintf(jit->diagnostics, "INFO: JIT native RAM %u: 0x%08x size 0x%x\n", i, jit->rams[i].start, jit->rams[i].size);
	}
}

/* Native blocks use these slots by address. Empty slots always miss. */
static void thumb_jit_set_span(ThumbJitRegion *slot, const MemoryWindowType *w)
{
	slot->start = w->start;
	slot->end = (uint64)w->start + w->size;
	slot->bias = (uint64)(uintptr_t)w->data - w->start;
}

static void thumb_jit_protected_regions(ThumbJitState *jit, const TargetCoreType *core)
{
	MemoryWindowType all[32];
	MemoryWindowType stack;
	uint32 n = memory_window_regions(core, all, 32U);
	uint32 used = 0U;
	uint32 i;

	memset(jit->rams, 0, sizeof(jit->rams));
	memset(&jit->rom, 0, sizeof(jit->rom));
	jit->rom.dynamic = TRUE;
	jit->rom.known = TRUE;
	jit->ram_count = THUMB_JIT_MAX_RAMS;
	for (i = 0U; i < jit->ram_count; i++) {
		jit->rams[i].dynamic = TRUE;
	}
	if (memory_window_region(core, core->reg.r[13], &stack) && stack.writable) {
		thumb_jit_set_span(&jit->rams[used++], &stack);
	}
	for (i = 0U; i < n; i++) {
		if (!all[i].writable) {
			if (!jit->rom.end) {
				thumb_jit_set_span(&jit->rom, &all[i]);
			}
		}
		else if (used < jit->ram_count && (!used || all[i].start != jit->rams[0].start)) {
			thumb_jit_set_span(&jit->rams[used++], &all[i]);
		}
	}
	jit->mpu_generation = core->context.mpu_generation;
}

/* T0 = (R[n] + imm) mod 2^32 */
static void thumb_jit_address(AthrillJitBuilder *b, uint32 n, uint32 imm)
{
	athrill_jit_mov(b, TJ_T0, TJ_R(n));
	athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_T0, TJ_T0, athrill_jit_imm((sint64)imm));
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T0, TJ_T0, athrill_jit_imm(0xFFFFFFFFLL));
}

/* jump to slow unless [T0, T0 + size) lies in region (T1 scratch) */
static void thumb_jit_guard(AthrillJitBuilder *b, const ThumbJitRegion *r, uint32 size, AthrillJitLabel *outside)
{
	if (r->dynamic) {
		athrill_jit_jump_if(b, ATHRILL_JIT_LTU, TJ_T0, athrill_jit_abs(&r->start, 4), outside);
		athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_T1, TJ_T0, athrill_jit_imm(size));
		athrill_jit_jump_if(b, ATHRILL_JIT_GTU, TJ_T1, athrill_jit_abs(&r->end, 8), outside);
		return;
	}
	athrill_jit_alu(b, ATHRILL_JIT_SUB, TJ_T1, TJ_T0, athrill_jit_imm((sint64)r->start));
	athrill_jit_jump_if(b, ATHRILL_JIT_GTU, TJ_T1, athrill_jit_imm((sint64)(r->size - size)), outside);
}

static AthrillJitOperand thumb_jit_bias(AthrillJitBuilder *b, const ThumbJitRegion *r, uint32 offset)
{
	if (!r->dynamic) {
		return athrill_jit_imm((sint64)((uint64)(uintptr_t)r->data - r->start + offset));
	}
	if (offset == 0U) {
		return athrill_jit_abs(&r->bias, 8);
	}
	athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_CTX(bias, 8), athrill_jit_abs(&r->bias, 8), athrill_jit_imm(offset));
	return TJ_CTX(bias, 8);
}

/*
 * One native access per RAM region:
 *   for (thumb_jit_ram_begin(b, &t, size, miss, done); thumb_jit_ram_guard(jit, b, &t); thumb_jit_ram_end(b, &t)) {
 *       the access of [T0, T0 + size) in jit->cur
 *   }
 * Each region's copy runs when [T0, T0 + size) lies in that region and jumps to done after the access; when no
 * region holds it, miss. The caller places done (after its miss path, if that falls through to done).
 */
typedef struct {
	uint32 index;
	uint32 size;
	AthrillJitLabel *miss;
	AthrillJitLabel *done;
	AthrillJitLabel *next;
} ThumbJitRamTry;

static void thumb_jit_ram_begin(AthrillJitBuilder *b, ThumbJitRamTry *t, uint32 size, AthrillJitLabel *miss,
				AthrillJitLabel *done)
{
	(void)b;
	t->index = 0U;
	t->size = size;
	t->miss = miss;
	t->done = done;
	t->next = NULL;
}

static std_bool thumb_jit_ram_guard(ThumbJitState *jit, AthrillJitBuilder *b, ThumbJitRamTry *t)
{
	if (t->index >= jit->ram_count) {
		if (jit->ram_count == 0U) {
			athrill_jit_jump(b, t->miss);
		}
		return FALSE;
	}
	jit->cur = &jit->rams[t->index];
	t->next = ((t->index + 1U) < jit->ram_count) ? athrill_jit_label_new(b) : t->miss;
	thumb_jit_guard(b, jit->cur, t->size, t->next);
	return TRUE;
}

static void thumb_jit_ram_end(AthrillJitBuilder *b, ThumbJitRamTry *t)
{
	athrill_jit_jump(b, t->done);
	if (t->next != t->miss) {
		athrill_jit_label_place(b, t->next);
	}
	t->index++;
}


/* R[t] = MemU[T0, size] (zero-extended) from RAM or ROM; else slow */
static void thumb_jit_load(ThumbJitState *jit, AthrillJitBuilder *b, uint32 t, uint32 size, AthrillJitLabel *slow)
{
	AthrillJitLabel *not_ram = athrill_jit_label_new(b);
	AthrillJitLabel *done = athrill_jit_label_new(b);
	ThumbJitRamTry r;

	for (thumb_jit_ram_begin(b, &r, size, not_ram, done); thumb_jit_ram_guard(jit, b, &r); thumb_jit_ram_end(b, &r)) {
		athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 0U), (uint8)size, FALSE);
		athrill_jit_mov(b, TJ_R(t), TJ_T1);
	}
	athrill_jit_label_place(b, not_ram);
	if (!jit->rom.known) {
		athrill_jit_jump(b, slow);
	} else {
		thumb_jit_guard(b, &jit->rom, size, slow);
		athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, &jit->rom, 0U), (uint8)size, FALSE);
		athrill_jit_mov(b, TJ_R(t), TJ_T1);
	}
	athrill_jit_label_place(b, done);
}

/* MemU[T0, size] = R[t] in RAM; else slow */
static void thumb_jit_store(ThumbJitState *jit, AthrillJitBuilder *b, uint32 t, uint32 size, AthrillJitLabel *slow)
{
	AthrillJitLabel *done = athrill_jit_label_new(b);
	ThumbJitRamTry r;

	for (thumb_jit_ram_begin(b, &r, size, slow, done); thumb_jit_ram_guard(jit, b, &r); thumb_jit_ram_end(b, &r)) {
		athrill_jit_store_host(b, TJ_R(t), TJ_T0, thumb_jit_bias(b, jit->cur, 0U), (uint8)size);
	}
	athrill_jit_label_place(b, done);
}

/* jump to slow unless T0 is a multiple of align (MemA: an unaligned access faults) */
static void thumb_jit_aligned(AthrillJitBuilder *b, uint32 align, AthrillJitLabel *slow)
{
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1, TJ_T0, athrill_jit_imm((sint64)(align - 1U)));
	athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_T1, athrill_jit_imm(0), slow);
}

/*
 * ArmExecuteFPCheck() with nothing to do: no lazy state to preserve
 * (FPCCR.LSPACT clear) and no FP context to start (FPCCR.ASPEN clear or
 * CONTROL.FPCA set); otherwise slow.
 */
static void thumb_jit_fp_ready(AthrillJitBuilder *b, AthrillJitLabel *slow)
{
	AthrillJitLabel *ready = athrill_jit_label_new(b);

	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_CORE(m.fpccr, 4), athrill_jit_imm((sint64)ARM_M_FPCCR_LSPACT));
	athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_T1W, athrill_jit_imm(0), slow);
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_CORE(m.fpccr, 4), athrill_jit_imm((sint64)ARM_M_FPCCR_ASPEN));
	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_T1W, athrill_jit_imm(0), ready);
	athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_CORE(m.control, 4), athrill_jit_imm((sint64)ARM_M_CONTROL_FPCA));
	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_T1W, athrill_jit_imm(0), slow);
	athrill_jit_label_place(b, ready);
}

#define TJ_S(n) TJ_CORE(reg.s[n], 4)
#define TJ_SREG(vd, dbit) (((vd) << 1) | (dbit))	/* S register number Vd:D (thumb_sreg()) */

/* registers of a list, ascending, at T0 + 4k in RAM: load (R[i] = ...) or store */
static void thumb_jit_transfer_list(ThumbJitState *jit, AthrillJitBuilder *b, uint32 registers, std_bool load)
{
	uint32 i;
	uint32 k = 0U;

	for (i = 0U; i < 16U; i++) {
		if ((registers & (1U << i)) == 0U) {
			continue;
		}
		if (load) {
			athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 4U * k), 4U, FALSE);
			athrill_jit_mov(b, TJ_R(i), TJ_T1);
		} else {
			athrill_jit_store_host(b, TJ_R(i), TJ_T0, thumb_jit_bias(b, jit->cur, 4U * k), 4U);
		}
		k++;
	}
}

/*
 * The 32-bit loads and stores done natively, in their cases without an
 * UNPREDICTABLE condition or PC (the others are called): LDR.W, LDRB.W,
 * STR.W (imm12), LDRD/STRD (offset), LDM.W (no PC), STMDB, VLDR/VSTR and
 * VLDM/VSTM (single precision), VLDR literal from ROM as a constant.
 */
static std_bool thumb_jit_native_memory32(ThumbJitState *jit, TargetCoreType *core, AthrillJitBuilder *b, const ThumbDecodedType *e, ThumbJitSlow *slow)
{
	uint32 insn = e->insn;
	T32Decode32Id id = t32_decode32(insn);
	uint32 t;
	uint32 t2;
	uint32 n;
	uint32 d;
	uint32 imm;
	uint32 registers;
	uint32 count;
	uint32 value;
	uint32 k;

	switch (id) {
	case T32_32_LDR_i_T3:
	case T32_32_LDRB_i_T2:
	case T32_32_STR_i_T3:
		if (id == T32_32_LDR_i_T3) {
			t = t32w_LDR_i_T3_Rt(insn);
			n = t32w_LDR_i_T3_Rn(insn);
			imm = t32w_LDR_i_T3_imm12(insn);
		} else if (id == T32_32_LDRB_i_T2) {
			t = t32w_LDRB_i_T2_Rt(insn);
			n = t32w_LDRB_i_T2_Rn(insn);
			imm = t32w_LDRB_i_T2_imm12(insn);
		} else {
			t = t32w_STR_i_T3_Rt(insn);
			n = t32w_STR_i_T3_Rn(insn);
			imm = t32w_STR_i_T3_imm12(insn);
		}
		if ((t == 15U) || (n == 15U) || (t == 13U)) {
			return FALSE;
		}
		break;
	case T32_32_LDRD_i_T1_off:
	case T32_32_STRD_i_T1_off:
		if (id == T32_32_LDRD_i_T1_off) {
			t = t32w_LDRD_i_T1_off_Rt(insn);
			t2 = t32w_LDRD_i_T1_off_Rt2(insn);
			n = t32w_LDRD_i_T1_off_Rn(insn);
			imm = t32w_LDRD_i_T1_off_imm8(insn) << 2;
			if (t32w_LDRD_i_T1_off_U(insn) == 0U) {
				imm = 0U - imm;
			}
		} else {
			t = t32w_STRD_i_T1_off_Rt(insn);
			t2 = t32w_STRD_i_T1_off_Rt2(insn);
			n = t32w_STRD_i_T1_off_Rn(insn);
			imm = t32w_STRD_i_T1_off_imm8(insn) << 2;
			if (t32w_STRD_i_T1_off_U(insn) == 0U) {
				imm = 0U - imm;
			}
		}
		if ((n == 15U) || (t >= 13U) || (t2 >= 13U) || (t == t2)) {
			return FALSE;
		}
		break;
	case T32_32_LDM_T2:
		n = t32w_LDM_T2_Rn(insn);
		registers = (t32w_LDM_T2_P(insn) << 15) | (t32w_LDM_T2_M(insn) << 14) | t32w_LDM_T2_register_list(insn);
		if ((n == 15U) || (t32w_LDM_T2_P(insn) != 0U) || (thumb_popcount(registers) < 2)
			|| ((registers & (1U << n)) != 0U)) {
			return FALSE;
		}
		break;
	case T32_32_STMDB_T1:
		n = t32w_STMDB_T1_Rn(insn);
		registers = (t32w_STMDB_T1_M(insn) << 14) | t32w_STMDB_T1_register_list(insn);
		if ((n == 15U) || (thumb_popcount(registers) < 2) || ((registers & (1U << n)) != 0U)) {
			return FALSE;
		}
		break;
	case T32_32_VLDR_T1_S:
	case T32_32_VSTR_T1_S:
		if (id == T32_32_VLDR_T1_S) {
			d = TJ_SREG(t32w_VLDR_T1_S_Vd(insn), t32w_VLDR_T1_S_D(insn));
			n = t32w_VLDR_T1_S_Rn(insn);
			imm = t32w_VLDR_T1_S_imm8(insn) << 2;
			if (t32w_VLDR_T1_S_U(insn) == 0U) {
				imm = 0U - imm;
			}
		} else {
			d = TJ_SREG(t32w_VSTR_T1_S_Vd(insn), t32w_VSTR_T1_S_D(insn));
			n = t32w_VSTR_T1_S_Rn(insn);
			imm = t32w_VSTR_T1_S_imm8(insn) << 2;
			if (t32w_VSTR_T1_S_U(insn) == 0U) {
				imm = 0U - imm;
			}
		}
		if (n == 15U) {
			return FALSE;
		}
		break;
	case T32_32_VLDM_T2:
	case T32_32_VSTM_T2:
		if (id == T32_32_VLDM_T2) {
			d = TJ_SREG(t32w_VLDM_T2_Vd(insn), t32w_VLDM_T2_D(insn));
			n = t32w_VLDM_T2_Rn(insn);
			count = t32w_VLDM_T2_imm8(insn);
		} else {
			d = TJ_SREG(t32w_VSTM_T2_Vd(insn), t32w_VSTM_T2_D(insn));
			n = t32w_VSTM_T2_Rn(insn);
			count = t32w_VSTM_T2_imm8(insn);
		}
		if ((n == 15U) || (count == 0U) || ((d + count) > 32U)) {
			return FALSE;
		}
		break;
	case T32_32_VLDR_l_T1_S:
		break;
	default:
		return FALSE;
	}
	if (id == T32_32_VLDR_l_T1_S) {
		/* a constant of ROM; the FP check still runs first */
		imm = t32w_VLDR_l_T1_S_imm8(insn) << 2;
		value = ((e->pc + 4U) & ~3U);
		value = (t32w_VLDR_l_T1_S_U(insn) != 0U) ? (value + imm) : (value - imm);
		if (!thumb_jit_rom_word(core, value, &value)) {
			return FALSE;
		}
		d = TJ_SREG(t32w_VLDR_l_T1_S_Vd(insn), t32w_VLDR_l_T1_S_D(insn));
		slow->start = athrill_jit_label_new(b);
		slow->resume = athrill_jit_label_new(b);
		slow->entry = e;
		thumb_jit_fp_ready(b, slow->start);
		athrill_jit_mov(b, TJ_S(d), athrill_jit_imm((sint64)value));
		athrill_jit_label_place(b, slow->resume);
		return TRUE;
	}
	slow->start = athrill_jit_label_new(b);
	slow->resume = athrill_jit_label_new(b);
	slow->entry = e;
	switch (id) {
	case T32_32_LDR_i_T3:
		thumb_jit_address(b, n, imm);
		thumb_jit_load(jit, b, t, 4U, slow->start);
		break;
	case T32_32_LDRB_i_T2:
		thumb_jit_address(b, n, imm);
		thumb_jit_load(jit, b, t, 1U, slow->start);
		break;
	case T32_32_STR_i_T3:
		thumb_jit_address(b, n, imm);
		thumb_jit_store(jit, b, t, 4U, slow->start);
		break;
	case T32_32_LDRD_i_T1_off:
	case T32_32_STRD_i_T1_off:
		thumb_jit_address(b, n, imm);
		thumb_jit_aligned(b, 4U, slow->start);
		{
			AthrillJitLabel *ram_done = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 8U, slow->start, ram_done); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				if (id == T32_32_LDRD_i_T1_off) {
					/* both words read before either register is written (n may be t or t2) */
					athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 4U), 4U, FALSE);
					athrill_jit_mov(b, TJ_CTX(fy, 4), TJ_T1);
					athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 0U), 4U, FALSE);
					athrill_jit_mov(b, TJ_R(t), TJ_T1);
					athrill_jit_mov(b, TJ_R(t2), TJ_CTX(fy, 4));
				} else {
					athrill_jit_store_host(b, TJ_R(t), TJ_T0, thumb_jit_bias(b, jit->cur, 0U), 4U);
					athrill_jit_store_host(b, TJ_R(t2), TJ_T0, thumb_jit_bias(b, jit->cur, 4U), 4U);
				}
			}
			athrill_jit_label_place(b, ram_done);
		}
		break;
	case T32_32_LDM_T2:
		count = (uint32)thumb_popcount(registers);
		thumb_jit_address(b, n, 0U);
		thumb_jit_aligned(b, 4U, slow->start);
		{
			AthrillJitLabel *ram_done = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U * count, slow->start, ram_done); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				thumb_jit_transfer_list(jit, b, registers, TRUE);
				if (t32w_LDM_T2_W(insn) != 0U) {
					athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_T0, TJ_T0, athrill_jit_imm((sint64)(4U * count)));
					athrill_jit_mov(b, TJ_R(n), TJ_T0);
				}
			}
			athrill_jit_label_place(b, ram_done);
		}
		break;
	case T32_32_STMDB_T1:
		count = (uint32)thumb_popcount(registers);
		thumb_jit_address(b, n, (uint32)(0U - 4U * count));
		thumb_jit_aligned(b, 4U, slow->start);
		{
			AthrillJitLabel *ram_done = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U * count, slow->start, ram_done); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				thumb_jit_transfer_list(jit, b, registers, FALSE);
				if (t32w_STMDB_T1_W(insn) != 0U) {
					athrill_jit_mov(b, TJ_R(n), TJ_T0);
				}
			}
			athrill_jit_label_place(b, ram_done);
		}
		break;
	case T32_32_VLDR_T1_S:
	case T32_32_VSTR_T1_S:
		thumb_jit_fp_ready(b, slow->start);
		thumb_jit_address(b, n, imm);
		thumb_jit_aligned(b, 4U, slow->start);
		if (id == T32_32_VLDR_T1_S) {
			AthrillJitLabel *not_ram = athrill_jit_label_new(b);
			AthrillJitLabel *loaded = athrill_jit_label_new(b);

			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U, not_ram, loaded); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 0U), 4U, FALSE);
			}
			athrill_jit_label_place(b, not_ram);
			if (!jit->rom.known) {
				athrill_jit_jump(b, slow->start);
			} else {
				thumb_jit_guard(b, &jit->rom, 4U, slow->start);
				athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, &jit->rom, 0U), 4U, FALSE);
			}
			athrill_jit_label_place(b, loaded);
			athrill_jit_mov(b, TJ_S(d), TJ_T1);
		} else {
			AthrillJitLabel *stored = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U, slow->start, stored); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				athrill_jit_store_host(b, TJ_S(d), TJ_T0, thumb_jit_bias(b, jit->cur, 0U), 4U);
			}
			athrill_jit_label_place(b, stored);
		}
		break;
	case T32_32_VLDM_T2:
	case T32_32_VSTM_T2:
		thumb_jit_fp_ready(b, slow->start);
		thumb_jit_address(b, n, 0U);
		thumb_jit_aligned(b, 4U, slow->start);
		{
			AthrillJitLabel *ram_done = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U * count, slow->start, ram_done); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				/* Armv7-M: the base register is written before the transfers */
				if (((id == T32_32_VLDM_T2) ? t32w_VLDM_T2_W(insn) : t32w_VSTM_T2_W(insn)) != 0U) {
					athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_T1, TJ_T0, athrill_jit_imm((sint64)(4U * count)));
					athrill_jit_mov(b, TJ_R(n), TJ_T1);
				}
				for (k = 0U; k < count; k++) {
					if (id == T32_32_VLDM_T2) {
						athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 4U * k), 4U, FALSE);
						athrill_jit_mov(b, TJ_S(d + k), TJ_T1);
					} else {
						athrill_jit_store_host(b, TJ_S(d + k), TJ_T0, thumb_jit_bias(b, jit->cur, 4U * k), 4U);
					}
				}
			}
			athrill_jit_label_place(b, ram_done);
		}
		break;
	default:
		return FALSE;
	}
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	thumb_jit_diff_count(b, &jit->diff_stats.memory_native);
	{
		/* STMDB SP! is PUSH.W, LDM SP! is POP.W */
		uint32 cls = THUMB_JIT_DIFF_MEMORY_LOAD;

		if ((id == T32_32_STMDB_T1) && (n == 13U) && (t32w_STMDB_T1_W(insn) != 0U)) {
			cls = THUMB_JIT_DIFF_MEMORY_PUSH;
		} else if ((id == T32_32_LDM_T2) && (n == 13U) && (t32w_LDM_T2_W(insn) != 0U)) {
			cls = THUMB_JIT_DIFF_MEMORY_POP;
		} else if ((id == T32_32_STR_i_T3) || (id == T32_32_STRD_i_T1_off) || (id == T32_32_STMDB_T1)
			|| (id == T32_32_VSTR_T1_S) || (id == T32_32_VSTM_T2)) {
			cls = THUMB_JIT_DIFF_MEMORY_STORE;
		}
		thumb_jit_diff_count(b, &jit->diff_stats.memory_native_class[cls]);
	}
#endif
	athrill_jit_label_place(b, slow->resume);
	return TRUE;
}

/*
 * Floating-point instructions without memory, single precision:
 *   - VADD, VSUB, VMUL, VNMUL, VDIV, VFMA, VFMS, VFNMS: a direct call of
 *     their arithmetic (thumb_gen32.c: thumb_jit_fp_*), which is
 *     ArmFPArith() after its checks;
 *   - VABS, VNEG, VMOV (register): the sign bit cleared, flipped, or the
 *     value copied (FPAbs, FPNeg, a move: no exception, no FPSCR change);
 *   - VMRS (FPSCR to Rt, or its NZCV to APSR), VMOV between Rt and Sn.
 * Both after the condition (AL in a block) and ArmExecuteFPCheck() with
 * nothing to do (thumb_jit_fp_ready()); otherwise the C path.
 */
static std_bool thumb_jit_native_fp(AthrillJitBuilder *b, const ThumbDecodedType *e, ThumbJitSlow *slow)
{
	uint32 insn = e->insn;
	T32Decode32Id id;
	Std_ReturnType (*arith)(TargetCoreType *, uint32) = NULL;
	uint32 d;
	uint32 n = 0U;
	uint32 m;

	if (e->length != 4U) {
		return FALSE;
	}
	id = t32_decode32(insn);
	switch (id) {
#define TJ_FP3(ID, NAME, FN) \
	case ID: \
		d = TJ_SREG(t32w_##NAME##_Vd(insn), t32w_##NAME##_D(insn)); \
		n = TJ_SREG(t32w_##NAME##_Vn(insn), t32w_##NAME##_N(insn)); \
		m = TJ_SREG(t32w_##NAME##_Vm(insn), t32w_##NAME##_M(insn)); \
		arith = FN; \
		break;
	TJ_FP3(T32_32_VADD_f_T2_S, VADD_f_T2_S, thumb_jit_fp_vadd)
	TJ_FP3(T32_32_VSUB_f_T2_S, VSUB_f_T2_S, thumb_jit_fp_vsub)
	TJ_FP3(T32_32_VMUL_f_T2_S, VMUL_f_T2_S, thumb_jit_fp_vmul)
	TJ_FP3(T32_32_VNMUL_T1_S, VNMUL_T1_S, thumb_jit_fp_vnmul)
	TJ_FP3(T32_32_VDIV_T1_S, VDIV_T1_S, thumb_jit_fp_vdiv)
	TJ_FP3(T32_32_VFMA_T2_S, VFMA_T2_S, thumb_jit_fp_vfma)
	TJ_FP3(T32_32_VFMS_T2_S, VFMS_T2_S, thumb_jit_fp_vfms)
	TJ_FP3(T32_32_VFNMS_T1_S, VFNMS_T1_S, thumb_jit_fp_vfnms)
#undef TJ_FP3
	case T32_32_VABS_T2_S:
		d = TJ_SREG(t32w_VABS_T2_S_Vd(insn), t32w_VABS_T2_S_D(insn));
		m = TJ_SREG(t32w_VABS_T2_S_Vm(insn), t32w_VABS_T2_S_M(insn));
		break;
	case T32_32_VNEG_T2_S:
		d = TJ_SREG(t32w_VNEG_T2_S_Vd(insn), t32w_VNEG_T2_S_D(insn));
		m = TJ_SREG(t32w_VNEG_T2_S_Vm(insn), t32w_VNEG_T2_S_M(insn));
		break;
	case T32_32_VMOV_r_T2_S:
		d = TJ_SREG(t32w_VMOV_r_T2_S_Vd(insn), t32w_VMOV_r_T2_S_D(insn));
		m = TJ_SREG(t32w_VMOV_r_T2_S_Vm(insn), t32w_VMOV_r_T2_S_M(insn));
		break;
	case T32_32_VMRS_T1_AS:
		/* VMRS Rt, FPSCR / APSR_nzcv, FPSCR (Rt 15) */
		d = t32w_VMRS_T1_AS_Rt(insn);
		m = 0U;
		if ((d == 13U) || (t32w_VMRS_T1_AS_reg(insn) != 1U)) {
			return FALSE;
		}
		break;
	case T32_32_VMOV_s_T1:
		/* VMOV Rt, Sn */
		d = t32w_VMOV_s_T1_Rt(insn);
		m = TJ_SREG(t32w_VMOV_s_T1_Vn(insn), t32w_VMOV_s_T1_N(insn));
		if (d >= 13U) {
			return FALSE;
		}
		break;
	case T32_32_VMOV_tos_T1:
		/* VMOV Sn, Rt */
		d = TJ_SREG(t32w_VMOV_tos_T1_Vn(insn), t32w_VMOV_tos_T1_N(insn));
		m = t32w_VMOV_tos_T1_Rt(insn);
		if (m >= 13U) {
			return FALSE;
		}
		break;
	default:
		return FALSE;
	}
	slow->start = athrill_jit_label_new(b);
	slow->resume = athrill_jit_label_new(b);
	slow->entry = e;
	thumb_jit_fp_ready(b, slow->start);
	if (arith != NULL) {
		athrill_jit_call_value(b, (AthrillJitCallValueFunc)(void *)arith, d | (n << 8) | (m << 16));
	} else if (id == T32_32_VABS_T2_S) {
		athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_S(d), TJ_S(m), athrill_jit_imm(0x7FFFFFFFLL));
	} else if (id == T32_32_VNEG_T2_S) {
		athrill_jit_alu(b, ATHRILL_JIT_XOR, TJ_S(d), TJ_S(m), athrill_jit_imm(0x80000000LL));
	} else if (id == T32_32_VMRS_T1_AS) {
		if (d == 15U) {
			athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1W, TJ_CORE(reg.fpscr, 4), athrill_jit_imm((sint64)TJ_NZCV));
			athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_APSR, TJ_APSR, athrill_jit_imm((sint64)(~TJ_NZCV & 0xFFFFFFFFU)));
			athrill_jit_alu(b, ATHRILL_JIT_OR, TJ_APSR, TJ_APSR, TJ_T1W);
		} else {
			athrill_jit_mov(b, TJ_R(d), TJ_CORE(reg.fpscr, 4));
		}
	} else if (id == T32_32_VMOV_s_T1) {
		athrill_jit_mov(b, TJ_R(d), TJ_S(m));
	} else if (id == T32_32_VMOV_tos_T1) {
		athrill_jit_mov(b, TJ_S(d), TJ_R(m));
	} else {
		athrill_jit_mov(b, TJ_S(d), TJ_S(m));
	}
	athrill_jit_label_place(b, slow->resume);
	return TRUE;
}

/*
 * Emits a load or store natively with its C path in *slow (filled in);
 * FALSE: not one of these. POP {.., PC} goes on to the shared taken exit.
 */
static std_bool thumb_jit_native_memory(ThumbJitState *jit, TargetCoreType *core, AthrillJitBuilder *b, const ThumbDecodedType *e, ThumbJitSlow *slow,
					AthrillJitLabel *taken)
{
	uint16 insn = (uint16)e->insn;
	uint32 registers;
	uint32 count;
	uint32 i;
	uint32 k;
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	uint32 memory_class;
#endif

	if (jit->ram_count == 0U) {
		return FALSE;
	}
	if (e->length == 4U) {
		return thumb_jit_native_memory32(jit, core, b, e, slow);
	}
	switch (t32_decode16(insn)) {
	case T32_16_LDRH_i_T1:
	case T32_16_STRH_i_T1:
	case T32_16_LDR_i_T1:
	case T32_16_LDR_i_T2:
	case T32_16_LDRB_i_T1:
	case T32_16_STR_i_T1:
	case T32_16_STR_i_T2:
	case T32_16_STRB_i_T1:
	case T32_16_PUSH_T1:
	case T32_16_POP_T1:
		break;
	default:
		return FALSE;
	}
	if (((t32_decode16(insn) == T32_16_PUSH_T1) && ((((t32_PUSH_T1_M(insn) << 14) | (insn & 0xFFU))) == 0U))
		|| ((t32_decode16(insn) == T32_16_POP_T1) && ((((t32_POP_T1_P(insn) << 15) | (insn & 0xFFU))) == 0U))) {
		return FALSE;	/* no registers: UNPREDICTABLE, the executor decides */
	}
	slow->start = athrill_jit_label_new(b);
	slow->resume = athrill_jit_label_new(b);
	slow->entry = e;
	switch (t32_decode16(insn)) {
	case T32_16_LDR_i_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_LOAD;
#endif
		thumb_jit_address(b, t32_LDR_i_T1_Rn(insn), t32_LDR_i_T1_imm5(insn) << 2);
		thumb_jit_load(jit, b, t32_LDR_i_T1_Rt(insn), 4U, slow->start);
		break;
	case T32_16_LDR_i_T2:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_LOAD;
#endif
		thumb_jit_address(b, 13U, t32_LDR_i_T2_imm8(insn) << 2);
		thumb_jit_load(jit, b, t32_LDR_i_T2_Rt(insn), 4U, slow->start);
		break;
	case T32_16_LDRB_i_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_LOAD;
#endif
		thumb_jit_address(b, t32_LDRB_i_T1_Rn(insn), t32_LDRB_i_T1_imm5(insn));
		thumb_jit_load(jit, b, t32_LDRB_i_T1_Rt(insn), 1U, slow->start);
		break;
	case T32_16_STR_i_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_STORE;
#endif
		thumb_jit_address(b, t32_STR_i_T1_Rn(insn), t32_STR_i_T1_imm5(insn) << 2);
		thumb_jit_store(jit, b, t32_STR_i_T1_Rt(insn), 4U, slow->start);
		break;
	case T32_16_STR_i_T2:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_STORE;
#endif
		thumb_jit_address(b, 13U, t32_STR_i_T2_imm8(insn) << 2);
		thumb_jit_store(jit, b, t32_STR_i_T2_Rt(insn), 4U, slow->start);
		break;
	case T32_16_STRB_i_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_STORE;
#endif
		thumb_jit_address(b, t32_STRB_i_T1_Rn(insn), t32_STRB_i_T1_imm5(insn));
		thumb_jit_store(jit, b, t32_STRB_i_T1_Rt(insn), 1U, slow->start);
		break;
	case T32_16_LDRH_i_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_LOAD;
#endif
		thumb_jit_address(b, t32_LDRH_i_T1_Rn(insn), t32_LDRH_i_T1_imm5(insn) << 1);
		thumb_jit_load(jit, b, t32_LDRH_i_T1_Rt(insn), 2U, slow->start);
		break;
	case T32_16_STRH_i_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_STORE;
#endif
		thumb_jit_address(b, t32_STRH_i_T1_Rn(insn), t32_STRH_i_T1_imm5(insn) << 1);
		thumb_jit_store(jit, b, t32_STRH_i_T1_Rt(insn), 2U, slow->start);
		break;
	case T32_16_PUSH_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_PUSH;
#endif
		/* fast_push_t1(): the registers to SP - 4n (word aligned), SP = SP - 4n */
		registers = (t32_PUSH_T1_M(insn) << 14) | (insn & 0xFFU);
		count = (uint32)thumb_popcount(registers);
		if (count == 0U) {
			return FALSE;
		}
		thumb_jit_address(b, 13U, (uint32)(0U - 4U * count));
		athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1, TJ_T0, athrill_jit_imm(3));
		athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_T1, athrill_jit_imm(0), slow->start);
		{
			AthrillJitLabel *ram_done = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U * count, slow->start, ram_done); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				for (i = 0U, k = 0U; i < 15U; i++) {
					if ((registers & (1U << i)) != 0U) {
						athrill_jit_store_host(b, TJ_R(i), TJ_T0, thumb_jit_bias(b, jit->cur, 4U * k), 4U);
						k++;
					}
				}
				athrill_jit_mov(b, TJ_R(13U), TJ_T0);
			}
			athrill_jit_label_place(b, ram_done);
		}
		break;
	case T32_16_POP_T1:
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		memory_class = THUMB_JIT_DIFF_MEMORY_POP;
#endif
		/* fast_pop_t1(): the registers from SP (word aligned), SP = SP + 4n, PC by LoadWritePC */
		registers = (t32_POP_T1_P(insn) << 15) | (insn & 0xFFU);
		count = (uint32)thumb_popcount(registers);
		if (count == 0U) {
			return FALSE;
		}
		thumb_jit_address(b, 13U, 0U);
		athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1, TJ_T0, athrill_jit_imm(3));
		athrill_jit_jump_if(b, ATHRILL_JIT_NE, TJ_T1, athrill_jit_imm(0), slow->start);
		{
			AthrillJitLabel *ram_done = athrill_jit_label_new(b);
			ThumbJitRamTry ram_try;

			for (thumb_jit_ram_begin(b, &ram_try, 4U * count, slow->start, ram_done); thumb_jit_ram_guard(jit, b, &ram_try);
			     thumb_jit_ram_end(b, &ram_try)) {
				if ((registers & (1U << 15)) != 0U) {
					/* the PC value first: an EXC_RETURN value or a clear bit 0 (EPSR.T) takes the C path */
					athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 4U * (count - 1U)), 4U, FALSE);
					athrill_jit_mov(b, TJ_CTX(fx, 4), TJ_T1);
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1, TJ_T1, athrill_jit_imm(0xF0000000LL));
					athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_T1, athrill_jit_imm(0xF0000000LL), slow->start);
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_T1, TJ_CTX(fx, 4), athrill_jit_imm(1));
					athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_T1, athrill_jit_imm(0), slow->start);
				}
				for (i = 0U, k = 0U; i < 15U; i++) {
					if ((registers & (1U << i)) != 0U) {
						athrill_jit_load_host(b, TJ_T1, TJ_T0, thumb_jit_bias(b, jit->cur, 4U * k), 4U, FALSE);
						athrill_jit_mov(b, TJ_R(i), TJ_T1);
						k++;
					}
				}
				athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_T0, TJ_T0, athrill_jit_imm((sint64)(4U * count)));
				athrill_jit_mov(b, TJ_R(13U), TJ_T0);
				if ((registers & (1U << 15)) != 0U) {
					/* BXWritePC: EPSR.T stays 1, next_pc = the value without bit 0; on as a taken branch */
					athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)e->pc));
					athrill_jit_alu(b, ATHRILL_JIT_AND, TJ_CORE(reg.next_pc, 4), TJ_CTX(fx, 4), athrill_jit_imm(0xFFFFFFFELL));
		#ifdef ATHRILL_STM32_JIT_DIFF_TEST
					thumb_jit_diff_count(b, &jit->diff_stats.memory_native);
					thumb_jit_diff_count(b, &jit->diff_stats.memory_native_class[memory_class]);
		#endif
					athrill_jit_jump(b, taken);
				}
			}
			athrill_jit_label_place(b, ram_done);
		}
		break;
	default:
		return FALSE;
	}
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	thumb_jit_diff_count(b, &jit->diff_stats.memory_native);
	thumb_jit_diff_count(b, &jit->diff_stats.memory_native_class[memory_class]);
#endif
	athrill_jit_label_place(b, slow->resume);
	return TRUE;
}

static AthrillJitCode *thumb_jit_translate(ThumbJitState *jit, TargetCoreType *core, uint32 start, uint32 *length_out)
{
	AthrillJitBuilder *b;
	AthrillAddrType idle_pc = athrill_idle_spin_halt_idle_pc();
	ThumbDecodedType *list[THUMB_JIT_MAX_LENGTH];
	sint32 it_before[THUMB_JIT_MAX_LENGTH];	/* inside an IT block: ITSTATE when it runs; -1 outside */
	std_bool it_head[THUMB_JIT_MAX_LENGTH];	/* an IT whose block is in this translation */
	uint32 length = 0U;
	uint32 pc = start;
	uint32 i;
	std_bool ends_with_it = FALSE;
	AthrillJitLabel *complete_exit;
	AthrillJitLabel *taken;
	AthrillJitLabel *self_exit;
	ThumbJitTaken taken_exits[THUMB_JIT_MAX_LENGTH];
	uint32 taken_count = 0U;
	ThumbJitSlow slows[THUMB_JIT_MAX_LENGTH];
	uint32 slow_count = 0U;
	std_bool native_end = FALSE;

	while (length < THUMB_JIT_MAX_LENGTH) {
		ThumbDecodedType *e = thumb_jit_entry(core, pc);

		if ((e == NULL) || thumb_jit_is_host(e) || ((length != 0U) && ((AthrillAddrType)pc == idle_pc))) {
			break;
		}
		list[length] = e;
		it_before[length] = -1;
		it_head[length] = FALSE;
		length++;
		pc += e->length;
		if (thumb_jit_is_it(e)) {
			/* the IT block with it when it fits (cached, not a host function, no IT, not the idle PC) */
			uint32 st = e->insn & 0xFFU;
			uint32 n = 0U;
			uint32 k;
			uint32 body_pc = pc;
			std_bool fits = TRUE;

			for (k = st; k != 0U; k = ArmITAdvance(k)) {
				n++;
			}
			if ((length + n) > THUMB_JIT_MAX_LENGTH) {
				fits = FALSE;
			}
			for (k = 0U; fits && (k < n); k++) {
				ThumbDecodedType *f = thumb_jit_entry(core, body_pc);

				if ((f == NULL) || thumb_jit_is_host(f) || thumb_jit_is_it(f)
					|| ((AthrillAddrType)body_pc == idle_pc)) {
					fits = FALSE;
					break;
				}
				body_pc += f->length;
			}
			if (!fits) {
				ends_with_it = TRUE;
				break;
			}
			it_head[length - 1U] = TRUE;
			for (k = 0U; k < n; k++) {
				ThumbDecodedType *f = thumb_jit_entry(core, pc);

				list[length] = f;
				it_before[length] = (sint32)st;
				it_head[length] = FALSE;
				st = ArmITAdvance(st);
				length++;
				pc += f->length;
			}
			if (thumb_jit_is_unconditional_branch(list[length - 1U])) {
				break;
			}
			continue;
		}
		if (thumb_jit_is_unconditional_branch(e)) {
			break;
		}
	}
	if (length == 0U) {
		return NULL;
	}
	b = athrill_jit_builder_create_in(jit->engine);
	if (b == NULL) {
		return NULL;
	}
	complete_exit = athrill_jit_label_new(b);
	taken = athrill_jit_label_new(b);
	self_exit = athrill_jit_label_new(b);
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	thumb_jit_diff_count(b, &jit->diff_stats.block_entries);
#endif
	/* entry check: a chained run stops before a block that would go over its budget */
	athrill_jit_alu(b, ATHRILL_JIT_ADD, TJ_T0, athrill_jit_done(), athrill_jit_imm((sint64)length));
	athrill_jit_exit_if(b, ATHRILL_JIT_GTU, TJ_T0, TJ_CTX(budget, 8));
	/*
	 * it_written, sync_exception, exc_return_pending, data_fault_valid and alignment_fault are 0 here:
	 * thumb_jit_run() clears them before a run, and an instruction that sets one ends the block (an
	 * error or complete()), so a chained block is entered with them still 0.
	 */
	for (i = 0U; i < length; i++) {
		const ThumbDecodedType *e = list[i];
		uint32 next = e->pc + e->length;
		uint32 kind = thumb_jit_kind(e);
		std_bool ends = FALSE;

		athrill_jit_count(b, 1U);
		if (it_before[i] >= 0) {
			/* in an IT block: the executor takes its condition from ITSTATE; then ITAdvance() */
			thumb_jit_emit_call(jit, b, core, e, kind, complete_exit, taken, (sint32)ArmITAdvance((uint32)it_before[i]));
			continue;
		}
		if (it_head[i]) {
			/* IT: the executor writes ITSTATE; it_written is for complete() of this instruction only */
			thumb_jit_emit_call(jit, b, core, e, kind, complete_exit, taken, -1);
			athrill_jit_mov(b, TJ_CORE(it_written, 4), athrill_jit_imm(0));
			continue;
		}
		if (thumb_jit_native(jit, core, b, e, &ends, taken_exits, &taken_count)) {
			if (ends) {
				native_end = TRUE;
				break;
			}
			continue;
		}
		if (thumb_jit_native_memory(jit, core, b, e, &slows[slow_count], taken)
			|| thumb_jit_native_fp(b, e, &slows[slow_count])) {
			slow_count++;
			continue;
		}
		(void)next;
		thumb_jit_emit_call(jit, b, core, e, kind, complete_exit, taken, -1);
	}
	if (!native_end) {
		/* PC after the last instruction (a native one does not write it) */
		uint32 end_pc = list[length - 1U]->pc + list[length - 1U]->length;

		athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)end_pc));
		athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)end_pc));
		if (!ends_with_it) {
			thumb_jit_exit_to(jit, b, end_pc);
		}
	}
	athrill_jit_exit(b);
	/* the C paths of the native loads and stores: the instruction called, then back */
	for (i = 0U; i < slow_count; i++) {
		athrill_jit_label_place(b, slows[i].start);
		thumb_jit_emit_call(jit, b, core, slows[i].entry, THUMB_JIT_MEMORY, complete_exit, taken, -1);
		athrill_jit_jump(b, slows[i].resume);
	}
	/* the taken exits of the native conditional branches */
	for (i = 0U; i < taken_count; i++) {
		athrill_jit_label_place(b, taken_exits[i].label);
		athrill_jit_mov(b, TJ_CORE(reg.pc, 4), athrill_jit_imm((sint64)taken_exits[i].target));
		athrill_jit_mov(b, TJ_CORE(reg.next_pc, 4), athrill_jit_imm((sint64)taken_exits[i].target));
		thumb_jit_exit_to(jit, b, taken_exits[i].target);
		athrill_jit_exit(b);
	}
	/* complete(): an error, an exception return, a synchronous exception (PC still the instruction's) */
	athrill_jit_label_place(b, complete_exit);
	athrill_jit_mov(b, TJ_CTX(err, 4), athrill_jit_result());
	athrill_jit_mov(b, TJ_CTX(exit_kind, 4), athrill_jit_imm(THUMB_JIT_EXIT_COMPLETE));
	athrill_jit_exit(b);
	/* a branch: to itself (C), or on through the table unless C has something to do */
	athrill_jit_label_place(b, taken);
	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, TJ_CORE(reg.next_pc, 4), TJ_CORE(reg.pc, 4), self_exit);
	athrill_jit_mov(b, TJ_CORE(reg.pc, 4), TJ_CORE(reg.next_pc, 4));
	thumb_jit_checks(b, core, THUMB_JIT_OTHER);
	athrill_jit_exit_if(b, ATHRILL_JIT_NE, TJ_CORE(reg.itstate, 4), athrill_jit_imm(0));
	athrill_jit_mov(b, TJ_T0, TJ_CORE(reg.next_pc, 4));
	if (!jit->protected) {
		athrill_jit_chain_indirect(b, TJ_T0);
		athrill_jit_mov(b, TJ_CTX(indirect_miss, 8), athrill_jit_imm(1));
	}
	athrill_jit_exit(b);
	athrill_jit_label_place(b, self_exit);
	athrill_jit_mov(b, TJ_CTX(exit_kind, 4), athrill_jit_imm(THUMB_JIT_EXIT_SELF));
	athrill_jit_exit(b);
	core->context.decode_cache[(start >> 1) & (DECODE_CACHE_SIZE - 1U)].jit_bytes = (uint16)(pc - start);
	*length_out = length;
	return athrill_jit_builder_finish(b);
}

/*
 * Whether the instruction at pc, where no block starts yet, is left to the interpreter:
 *   - it follows a cold instruction: the core goes on, it has not arrived here. Otherwise every
 *     instruction of a cold stretch would become the start of a block of its own;
 *   - the budget left may be too short for a block, so one made now might not run;
 *   - the core has not arrived here often enough.
 */
static std_bool thumb_jit_is_cold(ThumbJitState *jit, ThumbDecodedType *e, uint64 budget)
{
	std_bool goes_on = (e->pc == jit->cold_next);

	if (jit->threshold == 0U) {
		return FALSE;
	}
	jit->cold_next = e->pc + e->length;
	if (goes_on || (budget < THUMB_JIT_MAX_LENGTH)) {
		return TRUE;
	}
	if (e->jit_visits < jit->threshold) {
		e->jit_visits++;
		return TRUE;
	}
	return FALSE;
}

/*
 * Runs the block at PC as thumb_execute_run() runs its instructions; returns
 * the instructions executed (0: none, the caller runs execute_one()), *err
 * the result of the last one.
 */
static inline uint64 thumb_jit_run(ThumbJitState *jit, TargetCoreType *core, uint64 budget, uint64 *clock, Std_ReturnType *err)
{
	uint32 pc = core->reg.pc;
	ThumbDecodedType *e;
	AthrillJitCode *fresh;
	const AthrillJitCode *code;
	uint32 length = 0U;
	uint64 done;

	*err = STD_E_OK;
	std_bool protected = (core->m.mpu_ctrl & ARM_M_MPU_ENABLE) != 0U;

	if (jit->clock == NULL || protected != jit->protected) {
		/* Static and protected blocks use different guards and exits. */
		if (jit->clock != NULL) {
			thumb_jit_code_changed(core);
		}
		jit->protected = protected;
		jit->clock = clock;
		memset(&jit->rom, 0, sizeof(jit->rom));
		memset(jit->rams, 0, sizeof(jit->rams));
		/* Plain memory for native loads and stores, with the stack first. */
		if (protected) {
			thumb_jit_protected_regions(jit, core);
		}
		else {
			thumb_jit_find_rams(jit, core, core->reg.r[13]);
			thumb_jit_find_region(core, &jit->rom, pc, FALSE);
		}
	}
	else if (protected && jit->mpu_generation != core->context.mpu_generation) {
		thumb_jit_protected_regions(jit, core);
	}
	if (core->m.priority_check && !core->m.pending_check) {
		(void)thumb_priority_settled(core);	/* as execute_slow() would before the instruction */
	}
	if ((clock != jit->clock) || core->m.pending_check || core->m.priority_check || core->m.lockup
		|| !core->m.epsr_t || (core->reg.itstate != 0U)) {
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		if (core->reg.itstate != 0U) {
			jit->diff_stats.it_fallbacks++;
		}
#endif
		return 0U;
	}
	e = thumb_jit_entry(core, pc);
	if ((e == NULL) || thumb_jit_is_host(e)) {
		return 0U;
	}
	if ((e->jit_code == NULL) || (e->jit_epoch != jit->epoch)) {
		if ((e->jit_failed_epoch == jit->epoch) && (e->jit_code == NULL)) {
			return 0U;	/* this block could not be translated in this epoch */
		}
		if (thumb_jit_is_cold(jit, e, budget)) {
			return 0U;
		}
		fresh = thumb_jit_translate(jit, core, pc, &length);
		if (fresh == NULL) {
			e->jit_failed_epoch = jit->epoch;
			jit->failures++;
			return 0U;
		}
		athrill_jit_cache_insert(jit->cache, pc, 0U, jit->epoch, fresh);
		jit->pending_slot = NULL;	/* the insert may have freed the block it belongs to */
		jit->pending_indirect = FALSE;
		{
			/* a full cache frees every block first: no entry's jit_code may stay */
			AthrillJitCacheStats st;

			athrill_jit_cache_get_stats(jit->cache, &st);
			if (st.flushes != jit->flushes) {
				jit->flushes = st.flushes;
				jit->epoch++;
			}
		}
		jit->translated++;
		e->jit_code = fresh;
		e->jit_epoch = jit->epoch;
		e->jit_length = (uint16)length;
	}
	if (e->jit_length > budget) {
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
		jit->diff_stats.budget_fallbacks++;
#endif
		return 0U;
	}
	/* If a block straddles an execute boundary, the interpreter reaches
	 * the first denied instruction with the preceding effects committed. */
	if (protected && !memory_window_code_pointer(core, pc, e->jit_bytes)) {
		return 0U;
	}
	code = (const AthrillJitCode *)e->jit_code;
	/* the run before ended at an exit to this PC: link it here */
	if ((jit->pending_slot != NULL) && (athrill_jit_chain_tag(jit->pending_slot) == pc)) {
		athrill_jit_chain_link(jit->pending_slot, code);
	}
	jit->pending_slot = NULL;
	if (jit->pending_indirect && ((AthrillAddrType)pc != core->context.halt->idle_pc)) {
		athrill_jit_chain_indirect_set(pc, code);
	}
	jit->pending_indirect = FALSE;
	jit->ctx.clock_base = *clock;
	jit->ctx.budget = budget;
	jit->ctx.chain_slot = 0U;
	jit->ctx.indirect_miss = 0U;
	jit->ctx.exit_kind = THUMB_JIT_EXIT_NONE;
	jit->ctx.err = 0U;
	/* set by an instruction only when the block ends right after it (complete()); fault details, as in
	 * execute_one(), belong only to the instruction that set them: none for the blocks of this run */
	core->it_written = FALSE;
	core->sync_exception = 0U;
	core->exc_return_pending = FALSE;
	core->data_fault_valid = FALSE;
	core->alignment_fault = FALSE;
	jit->cold_next = THUMB_JIT_NOWHERE;
	done = athrill_jit_code_run(code, core, &jit->ctx);
	*clock = jit->ctx.clock_base + done;
	jit->runs++;
	jit->insns += done;
#ifdef ATHRILL_STM32_JIT_DIFF_TEST
	if (jit->ctx.indirect_miss != 0U) {
		jit->diff_stats.indirect_misses++;
	}
#endif
	jit->pending_slot = (AthrillJitChainSlot *)(uintptr_t)jit->ctx.chain_slot;
	jit->pending_indirect = (jit->ctx.indirect_miss != 0U);
	if (jit->ctx.exit_kind == THUMB_JIT_EXIT_COMPLETE) {
		/* the last instruction asked for complete(): PC is still its own */
		*err = complete(core, (Std_ReturnType)jit->ctx.err);
	} else if (jit->ctx.exit_kind == THUMB_JIT_EXIT_SELF) {
		const ThumbDecodedType *self = thumb_jit_entry(core, core->reg.pc);

		if ((self != NULL) && self->branch_to_self) {
			thumb_spin_halt(core, core->reg.pc);
			if (done < budget) {
				done += thumb_branch_to_self_rest(core, core->reg.pc, budget - done, clock);
			}
		}
	}
	return done;
}

#endif /* ATHRILL_ENABLE_JIT */

/*
 * A branch to itself that has just run and stayed: without spin-halt,
 * every further run of it until the batch ends is the same (its condition,
 * if any, reads APSR, which it does not change; ITSTATE is 0; exceptions
 * and device events come only between batches). The rest of the budget is
 * those runs, one clock each: counted at once. With spin-halt, a run may
 * halt the core once an interrupt is ready (which can turn true within a
 * batch, e.g. the SysTick computed from the clock), so it is not done.
 * Returns the clocks added (0: not such a branch).
 */
static uint64 thumb_branch_to_self_rest(TargetCoreType *core, uint32 pc, uint64 rest, uint64 *clock)
{
	const ThumbDecodedType *e = &core->context.decode_cache[(pc >> 1) & (DECODE_CACHE_SIZE - 1U)];

	if (core->context.halt->spin_halt || (e->pc != pc) || !e->branch_to_self || core->is_halt
		|| (core->reg.itstate != 0U)
		|| core->m.pending_check || core->m.priority_check || core->m.lockup || !core->m.epsr_t
		|| stm32_core_device(core)->accessed || core->reset_pending || core->scs.reset_requested) {
		return 0U;
	}
	*clock += rest;
	return rest;
}

Std_ReturnType thumb_execute_run(TargetCoreType *core, uint64 max_clocks, uint64 *clock, uint64 *executed)
{
	Std_ReturnType err = STD_E_OK;
	uint64 n = 0U;
	AthrillAddrType idle_pc = core->context.halt->idle_pc;

	const std_bool *accessed = &stm32_core_device(core)->accessed;
#ifdef ATHRILL_ENABLE_JIT
	ThumbJitState *jit = thumb_jit_state(core);
	int jit_mode = (jit != NULL) ? jit->mode : 0;

	if (jit != NULL) {
		jit->cold_next = THUMB_JIT_NOWHERE;	/* a run arrives at its first instruction */
	}
#endif

	while ((n < max_clocks) && !core->is_halt && !*accessed && !core->reset_pending
		&& !core->scs.reset_requested) {
		if (((AthrillAddrType)core->reg.pc == idle_pc) && stm32_idle_ready(core)) {
			break;
		}
#ifdef ATHRILL_ENABLE_JIT
		if (jit_mode < 0) {
			jit_mode = thumb_jit_read_mode(jit);
		}
		if (jit_mode == 1) {
			uint64 done = thumb_jit_run(jit, core, max_clocks - n, clock, &err);

			if (done != 0U) {
				n += done;
				if (err != STD_E_OK) {
					break;
				}
				continue;
			}
		}
#endif
		(*clock)++;
		n++;
		{
			uint32 pc = core->reg.pc;

			err = execute_one(core);
			if (err != STD_E_OK) {
				break;
			}
			if ((core->reg.pc == pc) && (n < max_clocks)) {
				n += thumb_branch_to_self_rest(core, pc, max_clocks - n, clock);
			}
		}
	}
	*executed = n;
	return err;
}

const char *thumb_instruction_at(const TargetCoreType *core, uint32 address, uint32 *insn, uint32 *length)
{
	*insn = 0U;
	*length = 2U;
	if (fetch(core, address, insn, length, FALSE) != STD_E_OK) {
		return "(not readable)";
	}
	if (*length == 2U) {
		return t32_decode16_names[t32_decode16((uint16)*insn)];
	}
	return t32_decode32_names[t32_decode32(*insn)];
}
