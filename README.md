# Athrill STM32 — unmodified STM32 firmware, without the board

[![ctest](https://github.com/hakoniwalab/athrill-target-stm32/actions/workflows/ctest.yml/badge.svg)](https://github.com/hakoniwalab/athrill-target-stm32/actions/workflows/ctest.yml)
[![px4](https://github.com/hakoniwalab/athrill-target-stm32/actions/workflows/px4.yml/badge.svg)](https://github.com/hakoniwalab/athrill-target-stm32/actions/workflows/px4.yml)

**PX4, ArduPilot and Zephyr, built for real STM32F7 and STM32H7 boards, run unchanged on your computer. The boards
are built from their Devicetree, and every run driven by virtual time repeats bit for bit.**

![QGroundControl (left) takes off and flies "Go to location" legs with PX4 SIH on the emulated Pixhawk 4; PX4's own console (right) reports PX4 v1.17.0 on an STM32F76x, the arming, the ULog file and the takeoff. 4x speed.](docs/qgc-flight.gif)

*QGroundControl flying PX4 v1.17.0 on the emulated Pixhawk 4, with PX4's console on the right (4× speed).*

This is the Armv7-M (Cortex-M7) target of [Athrill](https://github.com/toppers/athrill), a lightweight
microcontroller emulator with an exact virtual clock. The firmware is the file you would flash: the same ELF,
with its RTOS, interrupts, DMA and drivers. Nothing is rebuilt for the host.

## What runs

| Firmware | Board (SoC) | What is shown |
| --- | --- | --- |
| PX4 v1.17.0 `px4_fmu-v5_default` | Pixhawk 4 (STM32F765) | SIH flight from QGroundControl; PX4's own drivers on the emulated sensor chips; the Hakoniwa Drone x500 in MuJoCo, flown by those drivers |
| PX4 v1.17.0 `px4_fmu-v6c_default` | Pixhawk 6C (STM32H743) | arms and flies the x500 in Hakoniwa |
| ArduCopter V4.7.2, the official `Pixhawk4` binary | Pixhawk 4 | boots with its own drivers, flies the x500; faster than ArduPilot's Renode setup |
| ArduCopter V4.7.2 `Pixhawk6C` | Pixhawk 6C | flies the x500 in Hakoniwa |
| Zephyr samples, built for Zephyr's `nucleo_f767zi` and `nucleo_h743zi` | NUCLEO-F767ZI, NUCLEO-H743ZI | `hello_world`, `synchronization`, `philosophers` |

The same Athrill core also runs PX4 and Zephyr on RISC-V: see
[Athrill RISC-V](https://github.com/hakoniwalab/athrill-target-riscv).

## Boards from Devicetree

There is no board code in this target. A board is a Devicetree blob from
[athrill-device](https://github.com/hakoniwalab/athrill-device), and the blob names the models Athrill builds: the
STM32 USART, SPI, I2C, DMA, timers and PWM, GPIO, EXTI, SDMMC, and the sensor chips on their buses.

- The SoC description is Zephyr's own `stm32f765Xi.dtsi` or `stm32h743Xi.dtsi`, included unchanged.
- The Nucleo boards include Zephyr's whole board file, `nucleo_f767zi.dts`. A Zephyr application built for that
  board and the board Athrill emulates come from one description.
- A node that is enabled but has no model stops Athrill at start with its path. Nothing is silently left out.
- The Pixhawk boards have regression references (instruction count, console, F-RAM, SD card image). CI compares
  Pixhawk 4's on every change.

To add a board, see
[Adding a board from a Devicetree](https://github.com/hakoniwalab/athrill-device/blob/main/docs/adding-a-board.md).

## Try it in two minutes

You need one of:

- macOS 14 or later on Apple silicon, with git, curl, tar, Python 3 and `shasum`
- Linux x86_64 with glibc 2.39 or later (Ubuntu 24.04, also in WSL2), with git, curl, tar, Python 3 and `sha256sum`.
  On WSL2, work in the Linux file system (for example `~/athrill`), not under `/mnt/c`.
- Windows 11 x64, natively (no WSL2): run the commands below in **Git Bash** from
  [Git for Windows](https://gitforwindows.org), which brings git, curl, tar and `sha256sum`, with Python 3 installed
  for Windows. The `athrill3.exe` download needs no Visual Studio or other runtime.

### PX4 on Pixhawk 4

In an empty directory, download `athrill3` for your system (macOS arm64, Linux x86_64 or Windows x64) and the PX4 ELF.
[versions.txt](versions.txt) gives `tools/versions.sh` the release and the athrill-device commit for the Pixhawk 4
Devicetree. Keep the two checkouts side by side.

```sh
git clone https://github.com/hakoniwalab/athrill-target-stm32.git
. athrill-target-stm32/tools/versions.sh
git -C athrill-target-stm32 checkout -q "$ATHRILL_RELEASE"
curl -LO "$ATHRILL_RELEASE_URL/$ATHRILL3_DIR.tar.gz"
curl -LO "$ATHRILL_RELEASE_URL/px4_fmu-v5_default.elf"
curl -L -o SHA256SUMS "$ATHRILL_RELEASE_URL/SHA256SUMS"
athrill_sha256 -c --ignore-missing SHA256SUMS
tar xzf "$ATHRILL3_DIR.tar.gz"
git clone https://github.com/hakoniwalab/athrill-device.git
git -C athrill-device checkout -q "$ATHRILL_DEVICE_COMMIT"
```

Run the later commands from this directory in the same shell. In a new shell, source
`athrill-target-stm32/tools/versions.sh` again from this directory.

For a headless PX4 SIH flight and a ULog, follow [Repeating a run and comparing it](docs/verification.md#repeating-a-run-and-comparing-it).

For PX4 SIH with QGroundControl, run

```sh
athrill-target-stm32/examples/px4-sih/run.sh px4_fmu-v5_default.elf "$ATHRILL3"
```

then add a TCP link to `127.0.0.1:5760` in QGroundControl, arm and take off. The vehicle starts at PX4's SIH home
(Zurich). [docs/sih.md](docs/sih.md) explains each setting. QGroundControl warns that HITL is enabled
(`SYS_HITL=2` is how SIH runs) and asks for radio setup: both are expected.

### Zephyr samples

Use the `athrill3` download and the pinned athrill-device checkout above. Zephyr's sample ELFs are in their own
release, also selected by `tools/versions.sh`.

```sh
curl -LO "$ZEPHYR_SAMPLES_URL/$ZEPHYR_SAMPLES.tar.gz"
curl -L -o SHA256SUMS.zephyr "$ZEPHYR_SAMPLES_URL/SHA256SUMS"
athrill_sha256 -c --ignore-missing SHA256SUMS.zephyr
tar xzf "$ZEPHYR_SAMPLES.tar.gz"
athrill-target-stm32/examples/zephyr/run.sh nucleo_f767zi "$ZEPHYR_SAMPLES/philosophers-nucleo_f767zi.elf" 10 "$ATHRILL3"
```

See [examples/zephyr](examples/zephyr) to check all six sample runs or build the ELFs yourself.

### ArduPilot on Pixhawk 4

For ArduPilot, take the official binary from ArduPilot's firmware server. ArduPilot is GPL-3.0, so this project
does not redistribute it; the version directory and the SHA-256 pin the file the results come from (ArduCopter
V4.7.2 for the Pixhawk 4):

```sh
curl -LO https://firmware.ardupilot.org/Copter/stable-4.7.2/Pixhawk4/arducopter.elf
athrill_sha256 arducopter.elf   # cfa1b3f04f326ab91760c53b93503b669d4d62e2d43dd1ffc4d09cb15198eb2c
athrill-target-stm32/examples/ardupilot-bench/run.sh arducopter.elf 4320000000 "$ATHRILL3"
python3 athrill-target-stm32/examples/ardupilot-bench/check-mavlink.py athrill-target-stm32/examples/ardupilot-bench/mavlink.raw
```

ArduCopter boots with its own drivers for 20 virtual seconds and ends with `steps=722036516` and
`FINAL pc=0x08138a48`, the same on every run. `check-mavlink.py` (needs pymavlink) reports 23 HEARTBEAT messages
on TELEM1. [examples/ardupilot-bench](examples/ardupilot-bench) and [docs/ardupilot.md](docs/ardupilot.md) have
more, and [docs/hakoniwa.md](docs/hakoniwa.md#ardupilot) flies it.

## Fly in Hakoniwa (Processor-in-the-Loop)

The firmware's own drivers read the emulated IMU, barometer, magnetometer and GPS chips. Their samples come from
the [Hakoniwa Drone](https://github.com/toppers/hakoniwa-drone-core) x500 in MuJoCo. The firmware's PWM outputs go
back as motor commands, in lockstep. Two ways to connect:

- **Hakoniwa link**: Athrill and the Hakoniwa Drone aircraft service run as two Hakoniwa assets. Other Hakoniwa
  assets and viewers can join.
- **In process**: the aircraft runs inside Athrill, so one process steps the firmware and the vehicle. Good for
  firmware tests, tuning and regression runs.

Measured on an Apple M2 Pro, no viewer: `fly.py` takes off to 2.5 m and checks the hover. The real-time factor
is over the 40 s of vehicle time after the take-off command (climb and hover), 3 runs each:

| Firmware on board, in process | Holds 2.5 m | Interpreter | **JIT and tick skip** |
| --- | --- | ---: | ---: |
| PX4, Pixhawk 4 | 6/6 | 1.67–1.80 | **2.76–2.84** |
| ArduCopter, Pixhawk 4 | 6/6 | 1.18–1.19 | **1.98–2.00** |
| PX4, Pixhawk 6C (DShot, no motor stop) | 6/6 | 1.11–1.13 | **1.47–1.52** |
| ArduCopter, Pixhawk 6C (400 MHz) | 6/6 | 0.60–0.61 | **0.96–1.00** |

2026-11-14, athrill-device 701fd49, athrill-target-stm32 4e36aa0. The Pixhawk 6C runs more instructions per
second of flight (its H743 at 480 MHz for PX4, 400 MHz for ArduPilot, against the Pixhawk 4's 216 MHz), so its
factor is lower for the same work per instruction. The PX4 6C row flies `examples/px4-v6c-hakoniwa-dshot` without
the motor stop: it is the 6C flight example.

Earlier rows, interpreter only, the same `fly.py`, not measured again:

| Firmware on board | Runs | Real-time factor | Measured |
| --- | --- | ---: | --- |
| PX4, Pixhawk 4, Hakoniwa link | 3/3 hold 2.5 m | 1.61–1.65 | 2026-11-08 |
| ArduCopter, Pixhawk 4, Hakoniwa link | 3/3 hold 2.5 m | 0.99–1.09 | 2026-11-08 |

- **Pixhawk 6C regression run, measured differently.** The 6C's regression run boots PX4 and arms it from NSH. It
  takes off at 50 s, and the run ends at 90 virtual s, ground time included. Over the whole run the interpreter
  gives 0.91 and the JIT with tick skip 1.19 (3 runs each, 2026-11-11). Every run is bit-identical to the regression
  reference (console, PWM and sensor-device traces). These figures are not comparable with the `fly.py` rows.

[docs/hakoniwa.md](docs/hakoniwa.md) has the setup: a Hakoniwa Business Pack Recipe runs the flight and the motor failure
in Athrill Studio with the free edition of Hakoniwa Drone. The sensor
device and both links are in athrill-device
([in-process aircraft](https://github.com/hakoniwalab/athrill-device/blob/main/docs/in-process-aircraft.md)).

**Gazebo.** The same stock PX4 ELF also flies PX4's own Gazebo x500: gz-sim runs inside the Athrill process and is
stepped by Athrill's virtual time, with no gz-transport and no ROS on the control path; QGroundControl flies it and a
browser shows it ([docs/gazebo.md](docs/gazebo.md)).

**DShot ESCs.** The motors can also run on DShot600 through emulated ESCs, with their KISS telemetry and a motor that
stops on schedule or from a browser: PX4 detects the failure from the telemetry and the x500 falls. The firmware's
own DShot driver runs unchanged, the timer DMA burst included ([docs/dshot.md](docs/dshot.md)).

## ArduPilot, and a race with Renode

ArduPilot also runs this firmware on Renode, so we compared the two on one Apple M2 Pro with the same ELF, the same
IMU (Renode started with `--num-imus 1`), both halting at the idle loop, over virtual 20 to 80 s:

| | Real-time factor |
| --- | ---: |
| Renode, ArduPilot's performance branch | 0.60 |
| Athrill STM32, interpreter | 1.24 |
| **Athrill STM32 with its JIT and tick skip** (below) | **2.27** |

Where the time goes, per virtual second:

| | Renode | Athrill, JIT and tick skip |
| --- | ---: | ---: |
| Host time | 1.68 s | 0.44 s |
| ... in the device models | 0.74 s | 0.11 s |
| Device register accesses by the CPU | 0.76 M | 1.01 M |

- **Our reading:** the difference is the cost of each device access. Renode's device models are C#, behind its system
  bus; Athrill's CPU and models are C on one thread, and an access is one function call.
- Not the idle loop: Renode also halts at the firmware's `b .`. Not the time framework: 5% of Renode's emulation thread.
- With its default three IMUs, Renode does about three times the SPI and DMA work and runs at 0.30; an earlier
  version of this README compared against that.
- The PC traces of the two emulators agree on 411,627 of the 411,873 instructions that Renode traced from reset; they
  differ only where the firmware waits on hardware timing.

[docs/ardupilot.md](docs/ardupilot.md) has the conditions, the profiles, the access counts and the commands to
reproduce them. [docs/speed-and-fidelity.md](docs/speed-and-fidelity.md) describes how Athrill is made fast, what its
device models leave out, and how a model can be made closer to the chip.

## Faster: a block JIT and tick skip

Two options make the same runs about 1.8 times faster, **with every output bit-identical**:

- **The JIT** translates each basic block of the firmware into host code once, with [sljit](https://github.com/zherczeg/sljit),
  and chains the blocks. Instructions it does not translate, device accesses and exceptions take the interpreter's own code.
- **Tick skip** ([athrill-device](https://github.com/hakoniwalab/athrill-device/blob/main/docs/design/tick-skip.md))
  ticks a device model only when that tick can change something: a timer before its next event, an idle UART or a GPIO
  port is skipped.

Real-time factor on an Apple M2 Pro, the same binary, mean of 2 runs (2026-11-10):

| Firmware | Interpreter | JIT | **JIT + tick skip** |
| --- | ---: | ---: | ---: |
| PX4 v1.17.0, the fmu-v5 bench (55.6 virtual s) | 1.80 | 2.87 | **3.19** |
| PX4 v1.17.0 SIH: take off, hover, land (74.1 virtual s) | 1.96 | 3.32 | **3.52** |
| ArduCopter V4.7.2, branch to itself as `WFI` (80 virtual s) | 1.28 | 1.95 | **2.30** |
| ArduCopter V4.7.2, the idle loop executed (80 virtual s) | 1.19 | 1.75 | **2.15** |
| Zephyr `philosophers`, NUCLEO-F767ZI (30 virtual s) | 0.51 | 0.52 | **0.63** |

In every row the three runs give the same output: PX4's console, the SIH run's F-RAM and whole SD card image (equal to
the published run), ArduCopter's MAVLink bytes, Zephyr's console, and the number of executed instructions. A
differential test runs the interpreter and the JIT side by side on the same state and compares the whole core after
every call ([test/cpu/test_stm32_jit_diff.c](test/cpu/test_stm32_jit_diff.c)).

The release's `athrill3` has both built in. They are off by default; a run turns them on with two lines in its
device configuration ([Build from source](#build-from-source) ends with them).

The JIT is an experiment. It is tested on Apple silicon and on x86_64 Linux (WSL2, Ubuntu 24.04): there too the PX4
bench and the SIH flight give the same instruction count, console, F-RAM and SD card image with it as without it
(2026-11-20). Zephyr's `philosophers` spends its time waiting for its
console: the UART model takes the frame time of each character at the configured baud rate, and Zephyr polls it.
Neither option shortens that wait.

## Bit-identical, and checked

[docs/verification.md](docs/verification.md) has the setup and command to fly PX4 SIH end to end (about 2 minutes):

- take off, hover and land three times from the NSH console at fixed virtual times. Two runs use the fast mode and
  one the strict mode (Arm pseudo-code only, no host FPU). The F-RAM, the **whole SD card image including the
  ULog**, normalized console and executed instruction count must match;
- that flight's ULog: EKF2 against SIH's ground truth, attitude tracking, altitude and position hold;
- a QGroundControl-style MAVLink flight (arm, take off, go to 5 m north, land), checked by its log;
- with the release ELF, compare those outputs and the instruction count to the published run.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/verification/altitude-dark.png">
  <img alt="Altitude over time: setpoint, SIH ground truth and EKF2 estimate within about 0.1 m of each other from takeoff through the 2.5 m hover to touchdown" src="docs/verification/altitude-light.png" width="720">
</picture>

CI boots the release PX4 ELF on every change and compares it with the board's regression reference.
[Repeating a run and comparing it](docs/verification.md#repeating-a-run-and-comparing-it) shows how to run the headless
flight on its own, extract the ULog and compare it. Compare TCP-driven flights by event order and timing in their logs.

On the Mac (M2 Pro) PX4 v1.17.0 SIH hovered at RTF 2.22 with QGroundControl and SD logging (2026-11-04, interpreter;
the SIH scenario with the JIT and tick skip is in [Faster](#faster-a-block-jit-and-tick-skip))
([docs/performance.md](docs/performance.md)).

## Debugging with GDB or LLDB

`athrill3 -g<port>` starts a GDB remote server. Break in a PX4, ArduPilot or Zephyr driver, step, read the
backtrace, registers (FPU included) and memory, from GDB, LLDB or VS Code. [docs/debugging.md](docs/debugging.md)
has the steps.

## Build from source

Place five repositories side by side, at the commits of [versions.txt](versions.txt) (the ones the release and the
CI build from):

```sh
git clone https://github.com/hakoniwalab/athrill-target-stm32.git
. athrill-target-stm32/tools/versions.sh
git clone https://github.com/toppers/athrill.git
git -C athrill checkout -q "$ATHRILL_COMMIT"
git clone https://github.com/hakoniwalab/athrill-arm-common.git
git -C athrill-arm-common checkout -q "$ATHRILL_ARM_COMMON_COMMIT"
git clone https://github.com/hakoniwalab/athrill-device.git
git -C athrill-device checkout -q "$ATHRILL_DEVICE_COMMIT"
git clone https://github.com/zherczeg/sljit.git
git -C sljit checkout -q "$SLJIT_COMMIT"
cd athrill-target-stm32

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
(cd build && ctest --output-on-failure)
```

A bare-metal smoke test, with the configuration the build writes (`test/hello/device_config.txt` and the
Pixhawk 4 Devicetree, for its USART3):

```sh
./build/athrill3 -c1 -m test/hello/memory.txt -d build/test-hello-config.txt -t 100000 test/hello/hello.elf
```

It prints `Hello, Athrill STM32!` and stops at its clock limit (`EXIT for timeout(100000).`, exit status 1).

The JIT and tick skip ([above](#faster-a-block-jit-and-tick-skip)) use the `sljit` checkout next to `athrill`. Still in
`athrill-target-stm32`:

```sh
cmake -S . -B build-fast -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON
cmake --build build-fast --parallel
```

`build-fast/athrill3`, like the release's `athrill3`, then runs with both when the run's device configuration has these
two lines:

```text
DEVICE_CONFIG_STM32_JIT 1
DEVICE_CONFIG_DEVICE_TICK_SKIP 1
```

PX4 itself, the stock target, with PX4's build image (about 6 minutes):

```sh
cd ..
git clone --branch v1.17.0 --depth 1 https://github.com/PX4/PX4-Autopilot.git PX4
docker run --rm -v "$PWD/PX4:/src" -w /src px4io/px4-dev:v1.17.0-beta1 make px4_fmu-v5_default
```

Athrill loads the **ELF** (it needs the symbols), not the `.px4` upload file, and starts PX4 at `0x08008000`, past
the bootloader. PX4 `main` works too ([docs/verification.md](docs/verification.md)). The steps were run as written
on an Apple Silicon Mac and on Windows 11 / WSL2 Ubuntu.

## Build with the Hakoniwa Business Pack

The Business Pack Recipe
[`athrill-stm32-build.yaml`](../hakoniwa-business-pack/recipes/examples/athrill-stm32-build.yaml) drives this
repository's `tools/hako.py` lifecycle to check the pinned sibling sources, configure, build, test, run the bare-metal
hello smoke, and install `athrill3` with a Foundation Component Receipt.

From a sibling `hakoniwa-business-pack` checkout, inspect or materialize it with:

```sh
python3 tools/recipe.py plan --recipe recipes/examples/athrill-stm32-build.yaml
python3 tools/recipe.py configure --recipe recipes/examples/athrill-stm32-build.yaml
```

## The emulated hardware

| Area | Implementation |
| --- | --- |
| CPU | Cortex-M7 / Armv7-M Thumb-2, DSP, FPv5-D16; NVIC (lines from the Devicetree), SysTick, exceptions |
| Instructions | decoders generated from Arm's machine-readable architecture data; execution in shared Arm pseudo-code ([athrill-arm-common](https://github.com/hakoniwalab/athrill-arm-common)), with fast paths checked against it bit for bit; compared with QEMU |
| Communications | USART/UART (interrupt, DMA and polling receive), with a localhost TCP bridge for MAVLink |
| Buses and timing | SPI (F7 and the H7 SPI v2), I2C, DMA and DMAMUX, EXTI, timers and PWM outputs |
| Storage | FM25V02A F-RAM on SPI, microSD on SDMMC with DMA, both backed by host files |
| Sensor chips | ICM-20689, ICM-42688-P, BMI055, MS5611, IST8310, u-blox M8 |

These are functional register-level models of what the firmware uses, with an exact virtual clock (one instruction
is one clock), not cycle- or electrically accurate substitutes for the silicon. What a board does not model is listed
in its Devicetree; on the Pixhawk boards the PX4IO co-processor and USB are not modelled. The emulation is not a
substitute for board-level electrical, safety or flight validation.

## Related work

MCU emulation is not new. [QEMU](https://www.qemu.org/docs/master/system/replay.html) counts instructions and can
record and replay, and [Renode](https://ardupilot.org/dev/docs/renode-emulation.html) models the STM32F7 for
ArduPilot and, since 2026-09, flies it with ArduPilot's SITL physics. Athrill's differences:

- unmodified firmware of three kinds (PX4, ArduPilot, Zephyr) on boards built from Zephyr's Devicetree;
- external physics (Hakoniwa, MuJoCo), faster than real time;
- decoders generated from Arm's data, and a strict mode that a whole PX4 flight matches bit for bit.

[docs/athrill.md](docs/athrill.md) explains Athrill and how it differs from QEMU and Renode, and
[docs/related-work.md](docs/related-work.md) compares the ArduPilot setups. Against Renode we have the one measured
comparison above, on ArduCopter; against QEMU, none. Feedback on test cases, missing models and limitations is welcome.

## Documents and license

- [Configuration reference](docs/configuration.md): every STM32 target parameter
- [Athrill, and how it differs from QEMU and Renode](docs/athrill.md)
- [Design decisions](docs/design.md), [survey of existing approaches](docs/survey.md)
- [Testing](docs/testing.md), [verification](docs/verification.md), [performance](docs/performance.md)
- [ArduPilot and Renode](docs/ardupilot.md), [virtual time and the clock skip](docs/time-skip.md)
- [DShot ESCs](docs/dshot.md): DShot600, ESC telemetry and motor-fault injection with Hakoniwa Drone
- [Speed and fidelity](docs/speed-and-fidelity.md): how Athrill is made fast, and what its device models reproduce

`src/cpu/decoder/t32_decode16.{h,c}` and `t32_decode32.{h,c}` are generated from Arm's Architecture Machine Readable
Specification and are provided under Arm's BSD 3-clause licence, reproduced in those files (Copyright 2010–2026 Arm
Limited or its affiliates). The rest of this repository is under the [MIT licence](LICENSE). The Zephyr sample ELFs
of the release carry their own licenses ([examples/zephyr](examples/zephyr#licenses-of-the-elfs)).
