# Instructions of the NuttX start-up

Which Thumb instructions PX4's NuttX firmware for FMUv5 (STM32F765) runs while
it starts, counted by `tools/insn_usage.py`, to decide what to execute next.

## How it is counted

The firmware is PX4 `px4_fmu-v5_default`, built from PX4 commit
`216039a12b` in the toolchain image (`px4io/px4-dev:v1.17.0-beta1`). Its
disassembly (GNU objdump) is decoded with this target's generated decoders,
so every instruction is named by its encoding in Arm's data (`LDR_i_T3`, ...).
The start-up is the code reachable from the reset entry `__start` through
direct branches and calls; calls through pointers are not followed, so it is
a lower bound of what runs.

With PX4 built in `../PX4` (see [Build from source](build-manual.md)) and this target built in
`build` (with `BUILD_TESTING`, for `decode_dump`), and the toolchain image
of [testing](testing.md) built (`docker build -t athrill-stm32-toolchain
docker/`), from this checkout:

```bash
docker run --rm -v "$PWD/../PX4/build/px4_fmu-v5_default:/w" -w /w athrill-stm32-toolchain sh -c 'arm-none-eabi-objdump -d px4_fmu-v5_default.elf > fmuv5.lst'
python tools/insn_usage.py ../PX4/build/px4_fmu-v5_default/fmuv5.lst build/decode_dump __start --stop=nx_start
python tools/insn_usage.py ../PX4/build/px4_fmu-v5_default/fmuv5.lst build/decode_dump __start
```

## Result

| Part | Functions | Instructions | Encodings used | With an executor, at the first measurement / now |
|---|---|---|---|---|
| Before the OS (`__start` without `nx_start`) | 30 | 1,087 | 93 | 21 / 93 |
| With the OS start (`nx_start` and what it calls directly) | 358 | 11,637 | 184 | 26 / 184 |
| Whole firmware | 11,628 | 483,143 | | 100 % now (step 9 below) |

Before the OS, the code is the chip and board set-up: `__start`,
`stm32_clockconfig`, `stm32_lowsetup`, `stm32_boardinitialize`,
`mpu_early_reset`, `up_enable_icache`/`dcache`, `arm_fpuconfig`,
`arm_earlyserialinit`, GPIO configuration, `memcpy`/`memset`.

### Before the OS: 57 instructions

By instruction (all encodings of one instruction share one pseudo-code
function). Done: B, LDR (immediate), LDR (literal), ADD (immediate), NOP, BX.

| Kind | Instructions (uses) |
|---|---|
| Data processing, immediate | MOV (84), CMP (40), ORR (38), BIC (34), SUB (26), AND (20), RSB (5), TST (2), MVN (1) |
| Data processing, register | MOV (46), ORR (19), CMP (15), shifts by register (13), AND (8), BIC (6), ADD (4), SUB (3), ADC (2), MVN (1) |
| Load and store | STR imm (103), LDRB/STRB imm (21), LDR/STR reg (14), LDRH/STRH imm (11), LDM/STM/STMDB (15), PUSH (19), POP (16), LDRSB (1) |
| Branch | BL (36), CBZ (24), CBNZ (2) |
| SP arithmetic | ADD SP (4), SUB SP (1) |
| Multiply, divide, bit field, extend | UBFX (8), UXTB (7), UXTH (4), MUL (3), CLZ, BFC, BFI, UDIV (1 each) |
| M profile (this target) | MSR (16), MRS (11), IT (8), DSB (8), ISB (6), CPSID (5) |

The first six rows are common pseudo-code (athrill-arm-common); the last row
is the M profile's own and goes into this target.

### With the OS start: 110 instructions

Besides the above, `nx_start` reaches more of the same kinds (more encodings
of STR, LDRB/STRB, ADD/SUB register, STRD/LDRD, MLA, MLS, SDIV, UMULL, TBB,
SBFX, SXTB/SXTH, ...) and these, which need more than an instruction:

- SVC (7) and the context switch: the exception model (stacking, SVCall,
  PendSV, SysTick, EXC_RETURN);
- LDREX/STREX (20 each): the exclusive monitor;
- BLX (register, 61), DMB (34), CPSIE (1);
- floating point (VMRS, VLDR, VCMP, VMUL, VADD, VDIV, VCVT, ...: 47 uses),
  double precision as Cortex-M7's FPv5 has it.

## Beyond instructions

The start-up also needs, before any instruction is reached:

- the vector table at 0x08008000: the firmware sits after PX4's bootloader,
  so the reset reads it there (`DEVICE_CONFIG_STM32_BOOT_ADDR 0x08008000`;
  0x08000000 when it is not given);
- RCC and PWR ready flags: `stm32_clockconfig` waits on RCC_CR (HSIRDY,
  HSERDY, PLLRDY, PLLSAIRDY), RCC_CFGR (SWS) and PWR_CSR1 (ODRDY, ODSWRDY),
  forever for some of them, so these registers must answer as the hardware
  does once enabled;
- the system control space it writes: SCB (VTOR, CPACR, CCR, caches), MPU,
  SysTick, NVIC.

## Progress

MRS and MSR count as one encoding each, but only their program status
registers run (SYSm 0-7); the start-up's MRS and MSR are mostly of BASEPRI,
PRIMASK and CONTROL (27 uses before the OS, 303 with it), which still stop
the run. The figures after "without" leave those uses out.

Measured with `tools/coverage.sh` and `tools/encoding_coverage.py --usage`
(share of the start-up's instructions, counted by use):

| Step | Executors | Before the OS: with an executor / tested | With the OS start: with an executor / tested |
|---|---|---|---|
| 1 | 63 encodings (ADD, SUB, CMP, AND, MOV, LDR, B, ...) | 37 of 93 encodings, 60.9% / 58.5% of uses | 50 of 184 encodings, 63.8% / 61.6% of uses |
| 2 | 134 encodings (all data processing) | 50 of 93 encodings, 71.1% / 71.1% of uses | 77 of 184 encodings, 68.8% / 68.8% of uses |
| 3 | 226 encodings (and loads and stores) | 73 of 93 encodings, 86.5% / 86.5% of uses | 120 of 184 encodings, 80.8% / 80.8% of uses |
| 4 | 230 encodings (and BL, BLX, CBZ, CBNZ) | 76 of 93 encodings, 92.2% / 92.2% of uses | 124 of 184 encodings, 91.1% / 91.1% of uses |
| 5 | 290 encodings (and SP-relative ADD/SUB, ADR, MOVT, extend, bitfield, REV/RBIT/CLZ, multiply, divide) | 87 of 93 encodings, 95.0% / 95.0% of uses | 150 of 184 encodings, 94.9% / 94.9% of uses |
| 6 | 300 encodings (and IT, BX in common, MRS/MSR of the program status registers, barriers, hints) | 92 of 93 encodings, 99.5% / 99.5% of uses; 97.0% without the MRS/MSR of other registers | 157 of 184 encodings, 99.0% / 99.0% of uses; 96.4% without the MRS/MSR of other registers |
| 7 | 386 encodings (and the DSP extension; the start-up uses none) | unchanged | unchanged; whole firmware: 97.6% of its instructions have an executor, 2.3% are floating point |
| 8 | 512 encodings (and the FPU, FPv5-D16) | 92 of 93 encodings, 99.5% / 99.5% of uses; 97.0% without the MRS/MSR of other registers | 180 of 184 encodings, 99.4% / 99.4% of uses; 96.8% without the MRS/MSR of other registers; whole firmware: 99.94% (left: CPSID/CPSIE, SVC, UDF) |
| 9 | 523 encodings (and the exception model: CPS, MRS/MSR of all special registers, SVC, WFE/SEV, BKPT, UDF) | 93 of 93 encodings, 100% / 100% of uses | 184 of 184 encodings, 100% / 100% of uses; whole firmware: 100% |
