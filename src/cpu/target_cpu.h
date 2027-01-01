#ifndef ATHRILL_STM32_TARGET_CPU_H
#define ATHRILL_STM32_TARGET_CPU_H

#include "std_types.h"
#include "athrill_idle_spin_halt.h"
#include "arm_common/arm_m_types.h"

#define ATHRILL_TARGET_ARCH "ARMv7-M"
#define ATHRILL_TARGET_VERSION "1.2.0"
#define CPU_REG_SP 13U
#define CPU_REG_LR 14U
#define CPU_REG_PC 15U

typedef enum { CpuMemoryAccess_NONE = 0, CpuMemoryAccess_READ, CpuMemoryAccess_WRITE, CpuMemoryAccess_EXEC } CpuMemoryAccessType;
typedef enum { OpCodeId_Illegal = 0, OpCodeId_Num } OpCodeId;
typedef struct { uint32 instruction; uint8 length; } OpDecodedCodeType;

/* Vector table address at reset (VTOR): STM32 booting from its internal flash. */
#define STM32_RESET_VTOR 0x08000000U

typedef struct {
    uint32 r[16];	/* r13 is the current stack pointer; r15 is not used (see pc) */
    uint32 pc;	/* address of the instruction being executed */
    uint32 next_pc;	/* address of the next instruction (written by a branch) */
    uint32 apsr;
    uint32 itstate;	/* EPSR.IT<7:0> (ITSTATE) */
    uint32 s[32];	/* S0-S31; D[n] = S[2n+1]:S[2n] (FPv5-D16: D0-D15) */
    uint32 fpscr;
} CpuRegisterType;

struct MpuAddressMap;
struct ThumbDecoded;
struct TargetCpuState;
struct HostFunctionState;
struct TargetDeviceState;
struct ThumbJitState;

typedef struct {
	uint32 start;
	uint32 size;		/* 0: empty */
	uint8 *data;
	std_bool writable;	/* RAM; a ROM region is read only, as the bus has it */
} MemoryWindowType;

/* Host state persists across a guest reset. */
typedef struct {
	const AthrillIdleSpinHaltState *halt;
	const struct MpuAddressMap *mpu;
	struct ThumbDecoded *decode_cache;
	MemoryWindowType memory_windows[2];
	MemoryWindowType memory_code_window;
	uint64 mpu_generation;	/* Host permission cache key */
	std_bool exec_fast;
	std_bool fp_host_fast;
	struct TargetCpuState *trace;
	struct HostFunctionState *host_functions;
	struct TargetDeviceState *device;
#if defined(ATHRILL_ENABLE_JIT) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
	struct ThumbJitState *jit;
#endif
} Stm32CoreContext;

typedef struct TargetCoreTypeTag {
    CoreIdType core_id;
    CpuRegisterType reg;
    std_bool is_halt;
    std_bool reset_pending;	/* SP and PC still to be read from the vector table */
    std_bool access_fault;
    std_bool data_fault_valid;	/* failed data access has a precise fault address */
    uint32 data_fault_address;
    std_bool alignment_fault;	/* MemA/LDREX misalignment is a UsageFault */
    std_bool exclusive_valid;	/* local exclusive monitor (LDREX/STREX) */
    uint32 exclusive_address;
    std_bool it_written;	/* this instruction was IT: the IT state does not advance */
    ArmMStateType m;		/* the exception model (athrill-arm-common arm_m_exception.h) */
    ArmMSysTickType systick;
    ArmMScsConfigType scs;
    uint32 sync_exception;	/* an exception this instruction raised (SVCall, a fault), taken after it */
    uint32 sync_return;		/* its return address */
    std_bool exc_return_pending;	/* this instruction wrote an EXC_RETURN value to PC in Handler mode */
    uint32 exc_return;
    std_bool wfe;		/* halted by WFE (an event also wakes it) */
    OpDecodedCodeType *decoded_code;
    uint64 internal_cycle;
	Stm32CoreContext context;
} TargetCoreType;

static inline AthrillAddrType cpu_get_pc(const TargetCoreType *core) { return core->reg.pc; }
static inline uint32 cpu_get_sp(const TargetCoreType *core) { return core->reg.r[CPU_REG_SP]; }

/* Executes one Thumb instruction at core->reg.pc (thumb_exec.c). */
Std_ReturnType thumb_execute(TargetCoreType *core);
/*
 * Executes instructions in a row, one clock each (*clock counts them), up to
 * max_clocks: stops before an instruction when the core halts, a device was
 * accessed (stm32_device_accessed), a reset is pending or requested, or PC
 * is the idle function's (cpu_supply_clock does those), and after an
 * instruction that returns an error. *executed: the instructions executed.
 */
Std_ReturnType thumb_execute_run(TargetCoreType *core, uint64 max_clocks, uint64 *clock, uint64 *executed);
void thumb_init_decode_cache(TargetCoreType *core);
void thumb_invalidate_code(TargetCoreType *core, AthrillAddrType address, uint32 size);
#if defined(ATHRILL_ENABLE_JIT) && defined(ATHRILL_STM32_JIT_DIFF_TEST)
enum {
    THUMB_JIT_DIFF_MOV_I = 0, THUMB_JIT_DIFF_MOV_R,
    THUMB_JIT_DIFF_CMP_I, THUMB_JIT_DIFF_CMP_R,
    THUMB_JIT_DIFF_ADD_I3, THUMB_JIT_DIFF_SUB_I3,
    THUMB_JIT_DIFF_ADD_I8, THUMB_JIT_DIFF_SUB_I8,
    THUMB_JIT_DIFF_ADD_R, THUMB_JIT_DIFF_SUB_R,
    THUMB_JIT_DIFF_LDR_LITERAL, THUMB_JIT_DIFF_B_COND,
    THUMB_JIT_DIFF_B, THUMB_JIT_DIFF_CBZ, THUMB_JIT_DIFF_CBNZ,
    THUMB_JIT_DIFF_BL, THUMB_JIT_DIFF_BARRIER, THUMB_JIT_DIFF_MOVW,
    THUMB_JIT_DIFF_B_COND_W, THUMB_JIT_DIFF_B_W, THUMB_JIT_DIFF_CMP_HI, THUMB_JIT_DIFF_ADD_HI,
    THUMB_JIT_DIFF_SP_IMM, THUMB_JIT_DIFF_EXTEND, THUMB_JIT_DIFF_MOVS_SHIFT,
    THUMB_JIT_DIFF_MRS, THUMB_JIT_DIFF_MSR, THUMB_JIT_DIFF_CPS, THUMB_JIT_DIFF_DP_IMM_W, THUMB_JIT_DIFF_NATIVE_COUNT
};
enum {
    THUMB_JIT_DIFF_MEMORY_LOAD = 0, THUMB_JIT_DIFF_MEMORY_STORE,
    THUMB_JIT_DIFF_MEMORY_PUSH, THUMB_JIT_DIFF_MEMORY_POP,
    THUMB_JIT_DIFF_MEMORY_COUNT
};
typedef struct {
    uint64 native[THUMB_JIT_DIFF_NATIVE_COUNT];
    uint64 called;
    uint64 memory_native;	/* native loads, stores, PUSH, POP that took the direct path */
    uint64 memory_native_class[THUMB_JIT_DIFF_MEMORY_COUNT];
    uint64 block_entries;
    uint64 it_fallbacks;
    uint64 budget_fallbacks;
    uint64 runs;
    uint64 insns;
    uint64 translated;
    uint64 indirect_misses;
    uint64 cache_inserts;
    uint64 cache_flushes;
    uint32 cache_blocks;
    uint32 chain_links;
} ThumbJitDiffStats;
void thumb_jit_diff_reset(void);
void thumb_jit_diff_set_enabled(std_bool enabled);
void thumb_jit_diff_set_threshold(uint32 threshold);	/* 0 (translate at once) until it is set */
void thumb_jit_diff_get_stats(ThumbJitDiffStats *stats);
#endif
void stm32_host_function_init(void);
void stm32_idle_spin_halt_init(void);
/*
 * The instruction at address as the generated decoders name it (for
 * messages); *insn and *length get its encoding (first halfword in bits 31:16
 * of a 32-bit one) and its length in bytes.
 */
const char *thumb_instruction_at(const TargetCoreType *core, uint32 address, uint32 *insn, uint32 *length);

/*
 * ARM PC tracing (DEVICE_CONFIG_ARM_PC_TRACE_FILE/_COUNT/_SKIP).
 * The core points to the CPU's trace state only while tracing.
 */
void cpu_trace_pc_record(TargetCoreType *core, uint32 pc);

static inline void cpu_trace_pc(TargetCoreType *core, uint32 pc)
{
	if (core->context.trace != NULL) {
		cpu_trace_pc_record(core, pc);
	}
}

#endif
