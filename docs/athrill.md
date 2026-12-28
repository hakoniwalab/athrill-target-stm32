# Athrill: what it is, and how it differs from QEMU and Renode

## What Athrill is

[Athrill](https://github.com/toppers/athrill) is a CPU emulator of the
TOPPERS project, made to run and debug embedded programs (bare metal or on
a real-time OS) on a virtual microcontroller, first for the V850. The
current generation, `athrill3` (version 3, from v3.0.0), is a
CPU-independent core with one repository per target. These targets include:

| Target | Instruction set | Runs |
| --- | --- | --- |
| [athrill-target-v850e2m](https://github.com/toppers/athrill-target-v850e2m) | V850E2M | TOPPERS real-time OS programs |
| [athrill-target-rh850f1x](https://github.com/toppers/athrill-target-rh850f1x) | RH850 (F1x) | programs for the RH850/F1x microcontrollers |
| [athrill-target-riscv](https://github.com/hakoniwalab/athrill-target-riscv) | RV64IMFC | PX4 on the AIFoundry Erbium board (`aifoundry_erbium_default`, a board in upstream PX4) |
| athrill-target-armv8a | Armv8-A (AArch64 and AArch32) | AArch64 Linux and AArch32 user programs |
| athrill-target-stm32 (this repository) | Armv7-M (Cortex-M7, FPv5-D16) | PX4 on Pixhawk 4 (`px4_fmu-v5_default`) |

The core is under the TOPPERS License; this target is under the MIT
licence (the Arm-generated decoders under Arm's BSD-3-Clause).

## Its characteristics

**A virtual clock.** STM32 uses a decode-cached interpreter and an optional block JIT.
Each instruction advances the clock by one. Devices report their next events so the core can
skip idle time. With the same starting state and inputs at fixed virtual times, the checked
PX4 flights give the same SD image byte for byte
([verification](verification.md#repeating-a-run-and-comparing-it)).

**Instruction semantics you can check against Arm's manual.** The decoders
are generated from Arm's machine-readable architecture data (AARCHMRS) and
cross-checked against GNU objdump and llvm-objdump
([decoder](decoder.md)). The instructions execute through
[athrill-arm-common](https://github.com/hakoniwalab/athrill-arm-common),
which follows the Arm pseudo-code function by function. The instruction tests
compare representative cases for implemented decoder entries with QEMU
([testing](testing.md)). The fast paths include executors for frequent instructions
and the host FPU where IEEE 754 gives the same result, both checked
against the pseudo-code path and switchable off
(`DEVICE_CONFIG_ARM_EXEC_MODE` / `DEVICE_CONFIG_ARM_FP_MODE strict`). A whole
PX4 flight gives the same SD card image in both modes.

**Lightweight models of what the firmware uses.** Peripherals are
register-level functional models (timers, UARTs, SPI, I2C, DMA, SDMMC, ...)
written for what PX4 and NuttX do with them, not every feature of the
silicon. The emphasis is on the chips on the buses: the ICM-20689, BMI055, MS5611,
IST8310, u-blox GPS, F-RAM and microSD card answer PX4's unmodified
drivers. The peripheral models and their tests live in athrill-device.

**Made to be connected.** Device plugins load as shared libraries.
Athrill can run as an asset of the
[Hakoniwa](https://github.com/toppers/hakoniwa) co-simulation environment,
advancing in lockstep with physics simulators such as MuJoCo. UARTs can use
TCP, UDP or a simulated serial bus.

One machine models one MCU and board. A [multi-instance build](two-machines.md)
can run several boards and, on macOS or Linux, mix CPU targets.

**Debugging.** Athrill's interaction mode (`-i`) is a debugger for the
emulated program; a run can also be traced or PC-sampled
(`DEBUG_PC_SAMPLE_START`).

## Compared with QEMU and Renode

QEMU and Renode are mature, widely used emulators, with far broader
coverage than Athrill. This table states how they are built and what they
offer for this use, from their documentation; it is not a benchmark.

| | Athrill (this target) | QEMU | Renode |
| --- | --- | --- | --- |
| CPU execution | Interpreter with a decode cache and optional block JIT | Dynamic binary translation (TCG) | Dynamic binary translation (tlib, derived from QEMU's translator) |
| Instruction semantics | Arm pseudo-code (athrill-arm-common), strict mode keeps to it alone | Hand-written translation per instruction | QEMU-derived translation |
| Scope | One MCU and board per machine, with several machines in one process | Many architectures and machines; no STM32F7 machine upstream (Cortex-M7 only in the MPS2-AN500 FPGA image model) | Many MCUs and boards from platform descriptions, including STM32 families; multi-node systems |
| Time and determinism | Virtual clock by design; identical runs shown for a PX4 flight | Wall-clock by default; instruction counting (`-icount`) and [record/replay](https://www.qemu.org/docs/master/system/replay.html) for reproducible runs | Virtual-time framework aimed at reproducible runs |
| Flight-controller use | PX4 on Pixhawk 4 (this repository) | No STM32F7 board model | [ArduPilot documents firmware emulation with Renode](https://ardupilot.org/dev/docs/renode-emulation.html), with its own SITL physics |
| Co-simulation | Hakoniwa asset (lockstep), external device libraries | Device models in QEMU, external links by sockets or chardevs | Robot Framework testing, sockets and external interfaces |
| Implementation | C device models and a shared core | C, very large | C# (.NET) framework with a C CPU library |
| Licence | Core: TOPPERS License; target: MIT | GPL-2.0 | MIT |

What this comes to:

- **Use QEMU or Renode** for breadth: many boards and processors, speed
  from dynamic translation, multi-node systems, an established ecosystem.
  For ArduPilot on STM32, Renode is the documented path.
- **Athrill** runs PX4 and ArduCopter with their board drivers and connects
  to Hakoniwa. In the 2026-12-21 two-IMU ArduCopter comparison, Athrill
  measured 3.4× Renode's real-time factor without physics and 3.3× with
  physics. See [results and conditions](ardupilot.md#results).

Athrill takes no code from QEMU or Renode ([design](design.md), decision 8).
QEMU is used as a reference only: the instruction tests compare Athrill's
output with the same programs on QEMU.
