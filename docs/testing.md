# Testing

When defects are found, see also [defect review](defect-review.md): why each got in, why it was missed, and the
reviews that follow.

How the STM32 target is checked. The layers follow the RISC-V target, which
was checked with riscv-tests, NuttX ostest, trace comparison with another
implementation, and a decoder cross-check.

## Status

Use `ctest --test-dir build -N` to list the configured tests and `ctest --test-dir build --output-on-failure`
to run them. The target and athrill-device each register tests. CI runs CTest on Linux and macOS
([ctest workflow](../.github/workflows/ctest.yml)).

| Check | Status |
| --- | --- |
| Decoder cross-check against GNU objdump and llvm-objdump | done ([decoder](decoder.md)) |
| Instruction tests compared with QEMU (`test/insn`, including floating point and exceptions) | in CTest, in the default and the strict mode |
| Fast executors against the pseudo-code on random encodings and states (`test/cpu`) | in CTest |
| Host-FPU fast path against the pseudo-code on random operands | in athrill-arm-common's tests |
| Peripheral and sensor-chip tests (athrill-device), DWT and Pixhawk 6C sensors (`test/device`) | in CTest |
| Coverage report (`tools/coverage.sh`) | available, run by hand |
| PX4 `px4_fmu-v5_default` boots to NSH | done |
| PX4 SIH flight: determinism, EKF2, control, MAVLink | CI checks the headless flight and log. Run [full verification](verification.md) for MAVLink. |
| Step-by-step comparison of random instruction sequences with QEMU | planned |
| ArduCopter comparison with Renode | [Boot traces and speed](ardupilot.md) with and without physics |
| NuttX ostest on an STM32F7 board configuration | planned |
| ChibiOS / ArduPilot | ArduCopter boots in CI and [flies in Hakoniwa](hakoniwa.md#ardupilot) |
| CI: Pixhawk 4 PX4 bench, SIH and ArduCopter V4.7.2 bench | [Firmware checks](#9-firmware-checks-in-ci-and-before-a-release) |

### Which tests are built

With Python 3 and `sh`, the target checks include:

- `cpu-host-function` for the host-function library, `machine-single-instance` for races and
  `machine-single-instance-missing-memory` for the missing memory map.
- `iwdg-system-reset` for watchdog reset, `hello-state-hash` for the final state, `sd-file-reader` for SD
  extraction, `console-check` and `console-input` for the console, and `ardupilot-dos-oracle`.
- `gdb-remote-hello` with GDB RSP and an Arm GDB, and `stm32-jit-diff` with the JIT enabled at build time.

The single-instance build checks rejection of multi-instance options with `machine-cli-F` and `machine-console-B8`.
With `ATHRILL_ENABLE_MULTI_INSTANCE=ON`, CTest registers the `machine-cli-*`, `machine-console-*` and
`machine-multi-instance*` families and `test-file-console`. On macOS and Linux it also runs
`test-file-copies`, `machine-console-endpoint`, `px4-two-machines-syntax` and `px4-two-machines-config`.
Run the [PX4 and Raspberry Pi OS CAN example](../examples/px4-raspberry-pi-can) separately.

## 1. Toolchain (Docker)

The [Docker image](../docker/Dockerfile) regenerates the bare-metal instruction tests with the Arm GNU
toolchain and QEMU. CMake builds the host tests. CI downloads and checks the PX4 and ArduCopter ELFs.

```bash
docker build -t athrill-stm32-toolchain docker/
```

Run `test/insn/build.sh` to regenerate the instruction test ELFs and QEMU references.

## 2. Instruction set

There is no freely usable official Armv7-M test suite (Arm's compliance kit
is a licensed product), so three kinds of tests are combined:

| Kind | Content | Reference |
|---|---|---|
| Self-checking programs | Per instruction class: results, flags (N, Z, C, V, Q, GE), exceptions; floating point with rounding modes and exception flags. The same form as the RISC-V target's self-tests | Arm's architecture reference manual |
| Generated instruction tests (in use) | One instruction per case with random operands from a fixed seed; all registers (and the memory a store wrote) printed after it and compared with the same program's output on QEMU (below) | QEMU `netduinoplus2` / `mps2-an500`, used as an external tool |
| Random instruction sequences (planned) | Random Thumb-2 sequences run from the same initial state on Athrill and on the reference; registers and memory compared after each instruction | QEMU `mps2-an500` (Cortex-M7), used as an external tool |
| Decoder cross-check | Every 16-bit encoding and sampled 32-bit encodings disassembled and compared (design decision 10) | GNU objdump, llvm-objdump |

### Instruction tests in use

`test/insn` has one program per group of instructions. `insn.S`, `dp.S` and
`dp2.S` are written by hand (ADD/LDR/B, data processing); `ls.S` (loads and
stores), `br.S` (branches), `mx.S` (SP-relative ADD/SUB, ADR, MOVT,
extend, bitfield, bit operations, multiply and divide), `sy.S` (IT blocks,
MRS/MSR, barriers, hints), `dsp.S` (DSP extension, with GE and Q read back
by MRS), the floating-point groups (`fpm.S`: moves, VMRS/VMSR, loads and
stores; `fpa.S`: arithmetic and compare; `fpc.S`: conversions, round to
integral, VMAXNM/VMINNM) are generated by `tools/generate_insn_tests.py`
from case templates with random operands (fixed seed): every case sets
r0-r6, r8-r12 and LR to random values, runs one instruction and prints all of
them (and the memory a store wrote), so a wrong result or a register changed
by mistake shows.

The script builds each program for this target and for QEMU. Integer and exception references use
`netduinoplus2` (Cortex-M4). Floating-point references use `mps2-an500` (Cortex-M7).
The QEMU output is kept as `<test>.expected`. CTest (`insn-<test>`, `test/insn/run.sh`) runs
the program on Athrill and compares its output with that file line by line.
The expected values thus come from an implementation independent of Athrill
and of whoever writes the test.

`tools/check_insn_tests.py` lists the encodings with an executor that no test
program contains; there must be none.

## 3. Coverage

`tools/coverage.sh` builds the target with clang's source-based coverage,
runs the CTest tests and reports:

- code coverage (regions, functions, lines, branches) of the executors, the
  glue, the M-profile implementation and athrill-arm-common's pseudo-code;
- encoding coverage: of the encodings with an executor, which the tests run
  (`tools/encoding_coverage.py`); with `--usage` and the output of
  `tools/insn_usage.py`, also the share of a firmware's start-up that has an
  executor and that is tested.

The aim is every encoding with an executor run by a test. Branches that only
an UNPREDICTABLE encoding takes are not counted against it. athrill-arm-common
measures its pseudo-code by its own unit tests (`tools/coverage.sh` there).

## 4. Exceptions and interrupts

The stacked frame on exception entry, priorities and preemption,
tail-chaining, lazy floating-point stacking, SysTick, PendSV, SVCall and
exception return (EXC_RETURN): `exc.S` ("Exception test" below), compared
with QEMU.

## 5. ArduCopter on Renode

The [ArduCopter comparison](ardupilot.md#results) covers boot traces and speed with and without physics.
It uses the same Pixhawk 4 ELF on both emulators. Renode runs as an external tool.

## 6. Operating systems

- PX4 `px4_fmu-v5_default`, as built, boots to the NSH prompt and flies
  SIH (done; [verification](verification.md)).
- NuttX ostest on an STM32F7 board configuration of NuttX (for example
  Nucleo-F767ZI), with the NuttX version PX4 uses, to run to the end and
  pass (planned).
- ArduCopter on ChibiOS boots on Pixhawk 4 and flies in Hakoniwa on Pixhawk 4 and 6C.

## 7. Peripherals and sensor chips

The target's `test/device` supplies `device-arm-m-dwt` and `device-v6c-sensors`.
Peripheral and chip tests live in athrill-device. They check registers, status bits, interrupts and DMA
transfers, including the sensor registers the firmware uses for identification, setup and data.

## 8. Rules carried over from the RISC-V target

- The design goal is byte-identical output. Current checks compare fast and strict modes, JIT and interpreter,
  and selected firmware outputs. See [performance](performance.md) for the open single-instruction comparison.
- Athrill can write an execution trace (with the virtual clock) for
  comparisons with other implementations.
- CTest runs the configured tests. Firmware checks use the scripts below.

### Floating-point tests

The floating-point groups need double precision, which QEMU's netduinoplus2
(a Cortex-M4) does not have: their expected output comes from QEMU's
mps2-an500, a Cortex-M7 with FPv5-D16. The same source is built for it
(`-DTARGET_AN500`: its CMSDK UART, the CPACR write that enables its FPU,
`link_an500.ld`) and for the STM32 target. The two builds are at different
addresses, so these tests print no address: each case prints r0-r3, FPSCR,
APSR and S0-S31 (and its store slot), starting from one of 16 sets of S0-S31
with zeros, infinities, NaNs and denormals among them, and from an FPSCR
with a random rounding mode, FZ, DN (and AHP for the conversions). Half of
the arithmetic and conversion cases set their operands explicitly: values
close to each other (cancellation, ties), close to integers and halves (the
conversions' rounding), and directed cases for exact ties, FMA's quiet NaN
with infinity times zero and square roots whose remainder decides the
rounding.

### Exception test

`exc.S` is written by hand: each part is a situation of the exception model
rather than an instruction with random operands. All vectors lead to one
handler that logs, per exception, IPSR, EXC_RETURN, the frame's address,
the stacked R0, PC and xPSR, CONTROL and CFSR; a scenario puts an action in
a table the handler calls for an exception. The scenarios: SVC with an
unaligned stack, PendSV and SysTick by ICSR, interrupt priorities with a
nested and a tail-chained interrupt, PRIMASK (with WFI not waiting),
BASEPRI and BASEPRI_MAX, PRIGROUP, the process stack, unprivileged Thread
mode, UsageFaults (UDF, division by zero) and their escalation to HardFault,
INVSTATE, an illegal EXC_RETURN (INVPC), SVC escalated from a handler, the
floating-point context preserved lazily or left, equal priorities, the
hints and BKPT. Its reference is QEMU's netduinoplus2 like the integer
tests (same addresses: the stacked PCs are compared). FPCCR is printed
without bit 10, which QEMU sets (SFRDY of Armv8-M), a reserved bit of
Armv7-M.

## 9. Firmware checks in CI and before a release

The [PX4 workflow](../.github/workflows/px4.yml) runs on pushes to main, pull requests and manual dispatch.
It sets `REGRESSION_STRICT=1` and uses the PX4 v1.17.0 ELF from `v0.1.1` for the pinned reference.
The console check uses the board's allow-list (`examples/console-check.py`).

CI accepts SIH exit status 2 (partial pass) when pymavlink is missing and the MAVLink flight is skipped.
It then installs pymavlink for the ArduCopter bench. Run [full SIH verification](verification.md) with
pymavlink for the separate MAVLink flight.

| Check | What it judges |
| --- | --- |
| `examples/px4-bench/check.sh` (PX4 ELF from v0.1.1, Pixhawk 4) | PX4's sensor drivers, EKF2, preflight; two identical runs; the athrill-device reference |
| `examples/px4-sih/verify/verify.sh` (same ELF) | determinism, the flight log, identity with the published run |
| `examples/ardupilot-bench/check.sh` (ArduCopter V4.7.2 Pixhawk4, SHA-256 pinned) | boot, healthy IMU, compass and barometer, a 3D GPS fix, MAVLink until the end |

Before a release, and when the athrill-device pin moves, run these by hand. They need Hakoniwa Drone (in process:
Drone PRO). The flight scripts fail on a gap of more than 2 s in the position messages, and on 60 s without any
(`examples/mavlink_watch.py`).

| Check | Example | Pass |
| --- | --- | --- |
| Pixhawk 6C regression | `px4-v6c-hakoniwa/verify-armed-inproc.sh` | every reference value, the console allow-list |
| PX4 hover, Pixhawk 4 and 6C | `px4-hakoniwa`, `px4-v6c-hakoniwa-dshot` + `px4-hakoniwa/fly.py` | 2.5 m ± 0.3 m over the last 10 s |
| ArduCopter hover, Pixhawk 4 and 6C | `ardupilot-hakoniwa`, `ardupilot-v6c-hakoniwa` + `ardupilot-hakoniwa/fly.py` | the same |
| DShot motor stop, both firmwares, both boards | the `*-dshot` examples + their `fly-motor-fault.py` | the failure detected (PX4), the vehicle down |
| Performance tables | README, `docs/hakoniwa.md` | measured again, 3 runs each, dated |

When a check finds a defect, review why it got in and why it was missed ([defect-review.md](defect-review.md)).
