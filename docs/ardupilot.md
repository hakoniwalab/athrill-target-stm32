# ArduPilot on Athrill STM32, and a comparison with Renode

The unmodified ArduCopter firmware for the Pixhawk 4 boots on Athrill STM32,
the same emulated board that runs PX4. ArduPilot also runs this firmware on
[Renode](https://ardupilot.org/dev/docs/renode-emulation.html), so the two
emulators can be compared on the same ELF.

## Results

Measured 2026-12-21 on one Apple M2 Pro, on AC power, one emulator at a time, in three interleaved rounds
([Conditions](#conditions), [Reproduce](#reproduce)). Both emulators run the same ELF and serve the sensors of the
real Pixhawk 4: the ICM-20689 and BMI055 IMUs, the IST8310 compass, the MS5611 barometer and a u-blox GPS
([The peripherals](#the-peripherals)). Athrill runs with its block JIT and tick skip.

**Without physics.** The firmware boots and runs with its sensors at rest, from the same F-RAM seed and with the same
MAVLink stream requests. The real-time factor (RTF) is measured over virtual 20 to 80 s, after the boot:

| | Run 1 | Run 2 | Run 3 | Mean | Against Renode |
| --- | ---: | ---: | ---: | ---: | ---: |
| Renode, ArduPilot's performance branch | 0.418 | 0.422 | 0.442 | 0.427 | |
| **Athrill STM32, block JIT and tick skip** | 1.416 | 1.502 | 1.497 | **1.472** | **3.4x** |

**With physics, flying.** The same `fly.py` ([examples/ardupilot-hakoniwa](../examples/ardupilot-hakoniwa/)) arms the
vehicle in GUIDED, takes off to 2.5 m and holds for 40 s; it passes if the altitude stays within 0.3 m of the target
in the last 10 s. The RTF is over the 40 s of vehicle time after the take-off command:

| | Physics | Run 1 | Run 2 | Run 3 | Mean | Against Renode | Last 10 s |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| Renode, ArduPilot's performance branch | ArduPilot SITL's quad, a separate process in lockstep over TCP (`renode-physics`) | 0.40 | 0.38 | 0.40 | 0.39 | | 2.50 to 2.52 m |
| **Athrill STM32, block JIT and tick skip** | Hakoniwa Drone's x500 in MuJoCo, inside the Athrill process | 1.31 | 1.31 | 1.32 | **1.31** | **3.3x** | 2.48 to 2.52 m |

- **What the physics costs.** Flying with physics is 11 % slower than at rest without it on Athrill (1.47 to 1.31)
  and 8 % slower on Renode (0.427 to 0.39). The two rows are not the same work: the flying firmware also runs its
  controllers and the motor outputs, and each emulator has its own physics.
- **The vehicles differ.** Renode flies ArduPilot SITL's quad with [its parameters](../examples/ardupilot-bench/renode/copter-physics.parm);
  Athrill flies Hakoniwa Drone's x500 with [its parameters](../examples/ardupilot-hakoniwa/x500-hakoniwa-ardupilot.parm).
  The flight task and its pass criterion are the same; the dynamics, the tuning and the cost of a physics step are not.
- **Renode needed one change to fly** in ArduPilot's own tooling: see [Renode with physics](#renode-with-physics).
  Without it the motors get no thrust: in a first round on 2026-12-21, with the change missing from our checkout,
  Renode's vehicle stayed on the ground in all three flights.
  ArduPilot's own tests fly Renode with physics on other boards; this setup is ours, for the Pixhawk 4 without its
  IOMCU.
- **Instructions.** Both emulators executed the firmware along the same path,
  instruction address for instruction address. The two traces differ only
  where the firmware waits on hardware timing
  ([The same instruction addresses](#the-same-instruction-addresses)).

### Earlier: one IMU on both, no physics (2026-11-10 and 11)

Before the Athrill Pixhawk 4 board gained the BMI055, both emulators were compared with the ICM-20689 only
(Renode started with `--num-imus 1`), with the athrill-device of that time:

| | RTF | Against Renode |
| --- | ---: | ---: |
| Renode, ArduPilot's performance branch, one IMU | 0.596 | |
| Athrill STM32, interpreter | 1.24 | 2.1x |
| Athrill STM32, block JIT | 1.95 | 3.3x |
| Athrill STM32, block JIT and tick skip | 2.27 | 3.8x |

- The firmware does more work with two IMUs. Athrill executed 2,772,625,818 instructions from virtual 20 to 80 s
  with one IMU, and 4,371,453,093 with both; Renode with its default three IMUs ran at 0.30 then.
- Athrill's three configurations gave bit-identical MAVLink output and the same number of instructions.
- The profiles and access counts below are from this measurement.

## Where the time goes

Measured with one IMU on both, 2026-11-10 and 11 ([Earlier](#earlier-one-imu-on-both-no-physics-2026-11-10-and-11)).
Both emulators were profiled with macOS `sample` on their emulation thread, in the steady state.
Renode's JIT-compiled .NET methods were named through the .NET perf map (`DOTNET_PerfMapEnabled=1`).

**Per virtual second of the same run:**

| | Renode, one IMU | Athrill, interpreter | Athrill, JIT and tick skip |
| --- | ---: | ---: | ---: |
| Host time | 1.68 s | 0.81 s | 0.44 s |
| ... in the device models | 0.74 s | 0.18 s | 0.11 s |
| ... in the CPU and everything else | 0.94 s | 0.63 s | 0.33 s |
| Guest instructions executed | 51.0 M | 46.2 M | 46.2 M |
| Device register accesses by the CPU | 0.76 M | 1.01 M | 1.01 M |

**Renode's emulation thread** (share of its host time):

| | Share |
| --- | ---: |
| Device models in .NET, reached from the CPU's bus accesses | 44% |
| ... generic register-file models | 21% |
| ... DMA stream transfers | 16% |
| ... SPI | 15% |
| ... interrupt controller | 9% |
| `setjmp` around each call from .NET into the CPU library (on macOS, two system calls each) | 15% |
| The guest code itself (translated blocks) | 14% |
| The time framework (`Antmicro.Renode.Time`) | 5% |
| Garbage collection | 3% |

**Our reading of the difference:**
- **The cost per device access, not the number of accesses.** Athrill makes 1.3 times as many register accesses, and
  spends a quarter or less of Renode's time in its devices.
- In Renode, the device models are .NET and the CPU is a C library (tlib). Each access crosses that boundary, and
  each call back into the CPU library is guarded by a `setjmp`. In Athrill, the CPU and the models are C on one
  thread, and an access is one function call.
- **Not the time framework:** it is 5% of Renode's thread on this workload.
- **Not the idle loop:** both emulators halt at it.
- Renode's choice buys breadth: many architectures, multi-node systems, and device models that are easy to write in
  C#. Athrill's choices are described in [Speed and fidelity](speed-and-fidelity.md).
- The `setjmp` share was measured on macOS only; with Linux's C library it may be smaller.

**The device models also differ.** Athrill's SPI model is accessed about seven times as often as Renode's: its
transfer completes at once, and the firmware polls its status register more. What each Athrill model reproduces is in
[Speed and fidelity](speed-and-fidelity.md#four-models-in-detail).

## The idle loop

ArduCopter is idle for most of its clocks. Its idle thread is a branch to itself (`b .`, the halfword `e7fe`), and the
firmware contains no `WFI` or `WFE`.
- **Athrill** halts the core at a branch to itself (`DEVICE_CONFIG_SPIN_HALT`) and jumps the clock to the next device
  event. The rule uses only the meaning of the instruction: a `b .` can only be left by an interrupt.
- **Renode does the same:** its CPU library translates a Thumb `b .` as `WFI` (tlib `arch/arm/translate.c`).
  Measured, it executes 51.0 M instructions per virtual second at 216 MIPS, not 216 M.
- So the comparison above is idle against idle. With its idle loop executed instead, Athrill runs at 1.19 (interpreter)
  and 2.15 (JIT and tick skip) over 0 to 80 virtual s, with the same MAVLink output.

## The firmware

| | |
| --- | --- |
| Firmware | ArduCopter V4.7.2, `Pixhawk4`, from [firmware.ardupilot.org](https://firmware.ardupilot.org/Copter/stable/Pixhawk4/) (`arducopter.elf`, git `fb773567`) |
| SHA-256 | `cfa1b3f04f326ab91760c53b93503b669d4d62e2d43dd1ffc4d09cb15198eb2c` |
| Changes | none |

**What Athrill needed for ArduPilot, beyond PX4:**
- **The DWT cycle counter.** ChibiOS reads `DWT_CYCCNT` at start-up. It now
  counts Athrill's virtual clock.
- **UART transmit DMA.** ArduPilot sends MAVLink with DMA. This is off by
  default, so the PX4 runs and their published hashes stay as they were.
- **A board without the IO coprocessor.**
  - The Pixhawk 4's IOMCU is not emulated. Without it, ArduPilot fails to
    update the IO firmware and stays in its configuration-error loop.
  - The example's F-RAM seed therefore stores `BRD_IO_ENABLE=0`, the normal
    ArduPilot setting for a board used without an IOMCU.
  - The seed is parameter data that ArduPilot itself wrote. It contains no
    ArduPilot code.

No ArduPilot, ChibiOS or Renode code is in this repository.

## Speed

### Conditions

| | Renode | Athrill STM32 |
| --- | --- | --- |
| Host | Apple M2 Pro, macOS, on AC power ([Test machine](#test-machine)) | the same |
| Emulator | ArduPilot's performance branch of Renode, `--unthrottled`, `cpu PerformanceInMips 462` (ArduPilot's default) | `build-fast/athrill3`, 216 MHz, `DEVICE_CONFIG_STM32_JIT 1`, `DEVICE_CONFIG_DEVICE_TICK_SKIP 1` |
| Idle | a branch to itself translated as `WFI` (tlib) | `DEVICE_CONFIG_SPIN_HALT 1` ([The idle loop](#the-idle-loop)) |
| Firmware | the same `arducopter.elf` ([The firmware](#the-firmware)) | the same |
| Board | ArduPilot's generated Pixhawk 4 platform (`Tools/renode/run.py Pixhawk4`) | the Pixhawk 4 from Devicetree (athrill-device `boards/pixhawk4`) |
| Sensors | `--imu icm20689 --imu bmi055_a --imu bmi055_g`, u-blox GPS on `SERIAL3`, IST8310 on `I2C1` | the same chips ([The peripherals](#the-peripherals)) |
| F-RAM | every run starts from `examples/ardupilot-bench/fram-brd-io-disabled.bin` (`BRD_IO_ENABLE=0`) | the same seed |
| Ground station, without physics | a heartbeat and a request for all data streams at 2 Hz, every 2 s (`measure-rtf.py`) | the same requests, replayed from `mavlink-request.raw` |
| Physics | `renode-physics --model quad`, exchanging state at 400 Hz in lockstep | Hakoniwa Drone v5.2.0 x500 (MuJoCo) in process (`examples/ardupilot-hakoniwa/run.sh`) |
| Flight parameters | `examples/ardupilot-bench/renode/copter-physics.parm` | `examples/ardupilot-hakoniwa/x500-hakoniwa-ardupilot.parm` |
| RTF without physics | `time_boot_ms` in ArduPilot's MAVLink against the wall clock, virtual 20 to 80 s | 60 s over the difference of the wall times of two runs, to 20 and to 80 virtual s |
| RTF with physics | `fly.py`: 40 s of vehicle time after the take-off command, against the wall clock | the same |

- **Runs:** three rounds, each running the four measurements one after another and one emulator at a time:
  Renode without physics, Athrill without physics, Renode flying, Athrill flying (`examples/ardupilot-bench/compare.sh`).
- **Host load:** `compare.sh` logs the power source and the load average before each measurement; the values are
  listed with the [raw results](#raw-results).

### Raw results

The output of `compare.sh` (Renode's connection retries while it boots removed). The load average rose to about 7
during round 2's Athrill flight and round 3's Renode run; those runs are not the slowest of their kind.

```text
## round 1
# 2026-12-21 08:46:33 'AC Power' load 1.75 2.17 2.43
renode run1 virtual 20.23->80.23 s in 143.42 s wall: RTF 0.418
# 2026-12-21 08:49:38 'AC Power' load 2.11 2.25 2.41
  4320000000 clocks: steps=1197397290
  17280000000 clocks: steps=5568850383
athrill run1 wall 20 s: 11.46 s, 80 s: 53.84 s: RTF 1.416
# 2026-12-21 08:50:44 'AC Power' load 1.76 2.11 2.35
renode fly run1: RTF 0.40 over the hold max 2.52 m, last 10 s 2.50 to 2.52 m (target 2.5 m) PASS 
# 2026-12-21 08:54:40 'AC Power' load 2.15 2.33 2.39
athrill fly run1: RTF 1.31 over the hold max 2.51 m, last 10 s 2.48 to 2.51 m (target 2.5 m) PASS 
## round 2
# 2026-12-21 08:55:41 'AC Power' load 2.36 2.35 2.40
renode run1 virtual 20.22->80.22 s in 142.30 s wall: RTF 0.422
# 2026-12-21 08:58:46 'AC Power' load 3.25 2.90 2.62
  4320000000 clocks: steps=1197397290
  17280000000 clocks: steps=5568850383
athrill run1 wall 20 s: 11.32 s, 80 s: 51.26 s: RTF 1.502
# 2026-12-21 08:59:49 'AC Power' load 2.71 2.84 2.62
renode fly run1: RTF 0.38 over the hold max 2.53 m, last 10 s 2.50 to 2.51 m (target 2.5 m) PASS 
# 2026-12-21 09:03:45 'AC Power' load 7.22 4.61 3.38
athrill fly run1: RTF 1.31 over the hold max 2.52 m, last 10 s 2.49 to 2.52 m (target 2.5 m) PASS 
## round 3
# 2026-12-21 09:04:47 'AC Power' load 6.64 4.89 3.57
renode run1 virtual 20.23->80.23 s in 135.69 s wall: RTF 0.442
# 2026-12-21 09:07:43 'AC Power' load 4.78 5.08 3.91
  4320000000 clocks: steps=1197397290
  17280000000 clocks: steps=5568850383
athrill run1 wall 20 s: 11.30 s, 80 s: 51.39 s: RTF 1.497
# 2026-12-21 09:08:46 'AC Power' load 5.49 5.28 4.07
renode fly run1: RTF 0.40 over the hold max 2.52 m, last 10 s 2.50 to 2.51 m (target 2.5 m) PASS 
# 2026-12-21 09:12:34 'AC Power' load 3.70 4.64 4.11
athrill fly run1: RTF 1.32 over the hold max 2.52 m, last 10 s 2.48 to 2.51 m (target 2.5 m) PASS 
# 2026-12-21 09:13:36 'AC Power' load 3.79 4.42 4.06
```

### Earlier conditions and runs (2026-11-10 and 11)

- the same ELF and F-RAM seed; both emulators received the same MAVLink stream requests;
- Renode was started with `--num-imus 1`; Athrill's board served the ICM-20689 and no BMI055;
- RTF over virtual 20 to 80 s, measured as above.

| | Run 1 | Run 2 | Run 3 | Mean |
| --- | ---: | ---: | ---: | ---: |
| Renode, ArduPilot's performance branch, `--num-imus 1`, 462 MIPS | 0.598 | 0.591 | 0.598 | **0.596** |
| Renode, the same with its default three IMUs, 462 MIPS | 0.304 | 0.296 | | 0.30 |
| Athrill STM32, interpreter | 1.239 | 1.240 | | **1.24** |
| Athrill STM32, block JIT | 1.946 | 1.944 | | **1.95** |
| Athrill STM32, block JIT and tick skip | 2.271 | 2.265 | | **2.27** |

Athrill: 216 MHz, a branch to itself as `WFI`, the clock skip on, the sensor bench and the microSD card. The second
Renode run with three IMUs was taken with the sampler attached. On 2026-11-05, before the boards were built from
Devicetree, the Athrill interpreter measured 1.583 on this workload, and Renode with three IMUs 0.300 at 462 MIPS and
0.307 at 216 MIPS.

### How each was measured

- **Athrill:**
  - two runs of the same workload, one stopped at 20 virtual seconds and one
    at 80;
  - the RTF is 60 s divided by the difference of their wall times;
  - both runs execute the same instructions between the two points, because
    Athrill is deterministic: 4,371,453,093 with both IMUs, the same in all three rounds (2,772,625,818 with one IMU
    in November).
- **Renode:** wall time against `time_boot_ms` in ArduPilot's own MAVLink
  messages.
- **Flying, both:** `fly.py` prints the RTF of the hold: the vehicle time of the 40 s after the take-off command over
  the wall time it took.

**The MIPS setting does not change how many instructions Renode executes here.** Renode halts at the idle loop, so
the firmware runs the same work whatever the setting: 2.14 M device accesses per virtual second at 462 MIPS and
2.09 M at 216 MIPS (three IMUs).

### The peripherals

| | Athrill STM32 | Renode, as started here | Renode, ArduPilot's defaults |
| --- | --- | --- | --- |
| IMUs | ICM-20689, BMI055 (accelerometer and gyro) | ICM-20689, BMI055 (`--imu icm20689 --imu bmi055_a --imu bmi055_g`) | ICM-20689, ICM-20602, BMI055 |
| Compass | IST8310 | IST8310 on `I2C1` | none |
| Barometer | MS5611 | MS5611 | MS5611 |
| GPS | u-blox | u-blox on `SERIAL3` | none |
| IOMCU | none (`BRD_IO_ENABLE=0`) | modelled, unused with `BRD_IO_ENABLE=0` | modelled |
| microSD | yes | yes | yes |

The firmware found the same set in both, from its own messages during the flights: two IMUs (`EKF3 IMU0` and
`IMU1` initialised), the compass (`EKF3 IMU0 MAG0` yaw alignment), the barometer (`Barometer 1 calibration
complete`) and the u-blox GPS (`EKF3 IMU0 is using GPS`; Athrill also prints `GPS 1: detected u-blox`).

In November, before the Athrill board gained the BMI055, Renode was started with `--num-imus 1` (the ICM-20689 only).
With its defaults Renode serves three IMUs, and ArduPilot reads every IMU it finds: about three times the SPI and DMA
work of one IMU. With one IMU on both, the two firmwares accessed DMA2, RCC and the chip-select GPIO port almost the
same number of times: DMA2 exactly, RCC within 3% (counted below).

### Counting the device accesses

Per virtual second, virtual 20.5 to 21.5 s:

| Peripheral | Renode, one IMU (read / write) | Athrill (read / write) |
| --- | ---: | ---: |
| TIM2 | 176,715 / 20,730 | 162,641 / 19,396 |
| DMA2 | 61,300 / 124,900 | 61,300 / 124,900 |
| SPI1 | 12,300 / 28,700 | 132,500 / 148,900 |
| RCC | 64,510 / 43,000 | 65,995 / 43,990 |
| GPIOG (IMU chip select) | 41,297 / 45,100 | 41,300 / 45,100 |
| GPIOF | 99 / 8,600 | 100 / 8,600 |
| I2C3 (compass) | 0 / 0 | 5,148 / 4,158 |
| NVIC and system control space | 118,110 | 125,994 |
| **Total** | **761,215** | **1,008,482** |

- **Renode:** its machine profiler (`machine EnableProfiler`), turned on at virtual 20 s from the monitor; the entries
  are counted by virtual time.
  The table is a run at 216 MIPS. Renode's counts vary from run to run: `count-renode.sh` at 462 MIPS counted 791,361
  accesses and 51.7 M instructions in another run.
- **Athrill:** a counting build: `examples/ardupilot-bench/renode/count-athrill.patch` adds counters to the target's
  device access functions. Two runs, to 20.5 and to 21.5 virtual s; the difference is the window.
  The table was counted with the JIT and tick skip on; the interpreter counts 0.05% fewer reads, with the same output.


## The same instruction addresses

Both emulators can write the address (PC) of every executed instruction,
from reset onwards. Athrill writes them in Renode's text format. Both traced
the same ELF with the same F-RAM seed:
- Athrill: 20 million PCs, with the plain boot configuration of the example
  (a branch to itself as `WFI`; no sensor bench, no microSD card).
- Renode: `cpu Step 20000000` at 216 MIPS. It wrote only the first 411,873
  PCs; we have not found out why.

**Results:**
- The **first 338 instructions** are identical.
- **First difference.** `tools/compare_pc_trace.py` stops there: index 339,
  in `stm32_clock_init`, the poll for the RCC to report a clock ready.
- **Past the differences.** `tools/resync_pc_trace.py` goes on past each
  difference. It searches a little ahead in both traces for the next 64
  identical PCs and continues from there.
  - Of Renode's 411,873 instructions, **411,627 were identical in
    lock-step**.
  - The traces diverged 91 times, always on timing:

| Divergences | Where | Why |
| ---: | --- | --- |
| 89 | entry to a timer interrupt from the idle thread | Athrill executes the `b .` once more before it takes the interrupt; Renode takes it at once. |
| 1 | `stm32_clock_init` | The number of polls until the RCC reports a clock ready |
| 1 | `chSysPolledDelayX` | The number of iterations of ChibiOS's busy-wait delay |

**How many idle iterations precede an interrupt is timing, not meaning.**
- The same comparison with the idle function named gave the opposite: 91
  entries where Renode executed the idle loop once more, and 411,536
  instructions identical.
- In both cases, the instruction boundary at which the interrupt arrives
  decides the count.

**What this shows:**
- **Control flow.** Both emulators took the same branches and called the
  same functions, in the same order, through boot and into the scheduler.
- **Instruction decoding.** A mis-decoded instruction would have sent one of
  them down another path.
- **Configuration.** Renode traced with its microSD card attached and
  Athrill without one. No divergence in the traced range involves the card.
- **What it does not show.** The comparison covers addresses only. Register
  and memory contents were not compared, so it is strong evidence, not a
  proof, that the two executions compute the same values.

## Reproduce

Everything below runs on the [test machine](#test-machine). Fetch the
firmware first:

```sh
mkdir -p ~/ardupilot-bench && cd ~/ardupilot-bench
curl -LO https://firmware.ardupilot.org/Copter/stable-4.7.2/Pixhawk4/arducopter.elf
shasum -a 256 arducopter.elf
```

The hash must be the one in [The firmware](#the-firmware). The `stable` directory moves with each release: since
2026-11-14 it holds a later version.

The helper scripts need python3 with pymavlink:

```sh
python3 -m pip install pymavlink
```

### The whole comparison

The [Results](#results) come from one script that runs the four measurements in turn, three rounds, one emulator at
a time. It needs:
- `build-fast/athrill3` and the in-process sensor device `libhako_sensor_device_inproc.dylib`, built at the commits of
  [versions.txt](../versions.txt) ([Build from source](build-manual.md), and [In process](hakoniwa.md#in-process)
  for the sensor device);
- the Hakoniwa Drone v5.2.0 release, unpacked, as `HAKO_DRONE_ROOT` ([docs/hakoniwa.md](hakoniwa.md));
- Renode and an ArduPilot checkout set up as in [Renode](#renode) and [Renode with physics](#renode-with-physics).

With the five checkouts side by side in `~/athrill-hakoniwa`, as in docs/hakoniwa.md:

```sh
cd ~/athrill-hakoniwa
HAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
  athrill-target-stm32/examples/ardupilot-bench/compare.sh ~/ardupilot ~/renode/renode \
  ~/ardupilot-bench/arducopter.elf athrill-target-stm32/build-fast/athrill3 \
  athrill-device/build-stm32-inproc/libhako_sensor_device_inproc.dylib 2>&1 | tee compare.log
```

It takes about 40 minutes. Each measurement can also be run alone, with a number of runs:
`renode/bench-renode.sh`, `bench-athrill.sh`, `renode/fly-renode.sh` and `fly-athrill.sh` in
`examples/ardupilot-bench`; each prints its usage when started without arguments. Only one may run at a time:
Renode's scripts stop every Renode process when a run ends, and both flights use TCP ports on 127.0.0.1.

### Athrill

Build `athrill3` as in [Build from source](build-manual.md), and `build-fast/athrill3` with the JIT and
tick skip as at the end of that page. The commands below assume this
repository at `~/athrill-target-stm32`. Every run starts from the F-RAM seed and a new microSD image.

The RTF of the interpreter, from two runs to 20 and to 80 virtual s:

```sh
cd ~/athrill-target-stm32
/usr/bin/time -p examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 4320000000 > /dev/null    # 20 virtual s
/usr/bin/time -p examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 17280000000 > /dev/null   # 80 virtual s
examples/ardupilot-bench/inspect-mavlink.py examples/ardupilot-bench/mavlink-full.raw
```

The RTF is 60 divided by the difference of the two `real` times. The same with the JIT and tick skip:

```sh
printf 'DEVICE_CONFIG_STM32_JIT 1\nDEVICE_CONFIG_DEVICE_TICK_SKIP 1\n' > /tmp/athrill-fast.txt
/usr/bin/time -p examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 4320000000 build-fast/athrill3 /tmp/athrill-fast.txt > /dev/null
/usr/bin/time -p examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 17280000000 build-fast/athrill3 /tmp/athrill-fast.txt > /dev/null
```

For the JIT alone, leave out the second line of `/tmp/athrill-fast.txt`.

`bench-athrill.sh` runs the same pair three times and prints each RTF and instruction count:

```sh
examples/ardupilot-bench/bench-athrill.sh ~/ardupilot-bench/arducopter.elf build-fast/athrill3 /tmp/athrill-fast.txt
```

**Flying.** Three `fly.py` flights with the x500 in process; the first run of a new work directory also writes the
x500 parameters (about 2 minutes). From `~/athrill-hakoniwa` of docs/hakoniwa.md:

```sh
HAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
  athrill-target-stm32/examples/ardupilot-bench/fly-athrill.sh ~/ardupilot-bench/arducopter.elf \
  athrill-target-stm32/build-fast/athrill3 athrill-device/build-stm32-inproc/libhako_sensor_device_inproc.dylib \
  /tmp/athrill-fast.txt
```

**Where the time goes.** Start the 80-second run with the JIT and tick skip, and sample it for 30 s from 15 s after
the start:

```sh
examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 17280000000 build-fast/athrill3 /tmp/athrill-fast.txt > /dev/null &
sleep 15
sample "$(pgrep -x athrill3)" 30 -file /tmp/athrill.sample.txt > /dev/null
wait
examples/ardupilot-bench/renode/sample-share.py /tmp/athrill.sample.txt main-thread \
  --group 'device ticks=^athrill_device_tick ' --group 'register accesses=^mmio_(get|put)' \
  --group 'JIT code=^translated or JIT code$'
```

**Counting the device accesses.** `examples/ardupilot-bench/renode/count-athrill.patch` adds counters to the device
access functions. It is for this measurement only; build it in a second checkout next to the first, so that it finds the same sibling repositories:

```sh
git -C ~/athrill-target-stm32 worktree add ~/athrill-target-stm32-count
git -C ~/athrill-target-stm32-count apply examples/ardupilot-bench/renode/count-athrill.patch
cmake -S ~/athrill-target-stm32-count -B ~/athrill-target-stm32-count/build -DCMAKE_BUILD_TYPE=Release
cmake --build ~/athrill-target-stm32-count/build --parallel --target athrill3
CNT_PAGES=/tmp/pages-20.5.txt examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 4428000000 ~/athrill-target-stm32-count/build/athrill3 2>&1 > /dev/null | grep '^COUNT'
CNT_PAGES=/tmp/pages-21.5.txt examples/ardupilot-bench/run-full.sh ~/ardupilot-bench/arducopter.elf 4644000000 ~/athrill-target-stm32-count/build/athrill3 2>&1 > /dev/null | grep '^COUNT'
```

Each `COUNT` line gives the totals from reset; the difference of the two is the window from 20.5 to 21.5 virtual s.
The page files give the reads and writes per 256-byte page.

### Renode

1. Set up ArduPilot's Renode as in [its
   instructions](https://ardupilot.org/dev/docs/renode-emulation.html), with
   two choices:
   - **Renode:** ArduPilot's performance branch `pr-arudpilot-am32-perf`
     of [ArduPilot/renode](https://github.com/ArduPilot/renode), with
     `perf_patches/apply.sh` applied and built with `./build.sh --net`
     (on Apple Silicon, `./build.sh --net --host-arch aarch64`).
     Stock Renode 1.17.0 does not boot this platform, because its STM32F4
     random-number generator model is missing.
   - **ArduPilot checkout:** one with `Tools/renode`, and python3 with what `Tools/renode/run.py` needs
     (pymavlink, pyfatfs).
2. Run the benchmark without physics: three runs with the sensors of [The peripherals](#the-peripherals), each
   started from this repository's F-RAM seed. Run one Renode at a time: each script stops every Renode process when
   it ends.

```sh
examples/ardupilot-bench/renode/bench-renode.sh ~/ardupilot ~/renode/renode ~/ardupilot-bench/arducopter.elf
```

   The November figures with one IMU came from the previous version of this script, which started Renode with
   `--num-imus 1` and then `--num-imus 3` (git history of `examples/ardupilot-bench/renode/bench-renode.sh`).

3. Where the time goes, with one IMU (macOS `sample`, 30 s in the steady state):

```sh
examples/ardupilot-bench/renode/profile-renode.sh ~/ardupilot ~/renode/renode ~/ardupilot-bench/arducopter.elf
```

4. The device accesses, interrupts and instructions per virtual second, with one IMU (Renode's machine profiler):

```sh
examples/ardupilot-bench/renode/count-renode.sh ~/ardupilot ~/renode/renode ~/ardupilot-bench/arducopter.elf
```

`examples/ardupilot-bench/renode/trace.resc` writes Renode's PC trace;
its comments give the command.

### Renode with physics

ArduPilot's Renode tooling has its own physics: `renode-physics`, ArduPilot SITL's vehicle models in a separate
process, exchanging actuator and sensor state with Renode in lockstep over TCP (`Tools/renode/README.md`,
"Standalone physics sidecar"). Build it in the ArduPilot checkout:

```sh
cd ~/ardupilot
./waf configure --board sitl
./waf renode-physics
```

**One change to fly the Pixhawk 4 without its IOMCU.** `Tools/renode/gen_board.py` connects the PWM outputs to the
physics actuators. When the board has an IOMCU, it shifts the FMU's outputs by 8, to actuators 9 to 16, because the
IOMCU drives 1 to 8. With `BRD_IO_ENABLE=0` the firmware drives its motors from the FMU outputs, so the quad (which
reads actuators 1 to 4) gets no thrust. We set that shift (`output_offset`, two places) to 0 in our checkout. The
change is in ArduPilot's GPL tooling and is not in this repository. The other way, Renode's real IOMCU firmware
(`--real-iomcu`), needs an STM32H7 FMU according to the same README; the Pixhawk 4 is an F7.

Then three flights, each from a copy of one F-RAM state into which the first call writes
`renode/copter-physics.parm`:

```sh
examples/ardupilot-bench/renode/fly-renode.sh ~/ardupilot ~/renode/renode ~/ardupilot-bench/arducopter.elf
```

Each flight takes about 4 minutes of wall time, most of it the EKF waiting for the GPS (about 100 virtual s, as on
Athrill).

### Compare the traces

```sh
tools/compare_pc_trace.py examples/ardupilot-bench/athrill-pc-trace.txt renode-pc-trace.txt --elf ~/ardupilot-bench/arducopter.elf
tools/resync_pc_trace.py examples/ardupilot-bench/athrill-pc-trace.txt renode-pc-trace.txt ~/ardupilot-bench/arducopter.elf
```

## Test machine

All figures on this page were measured on one Mac:

| | 2026-12-21 (Results) | 2026-11-10 and 11 (Earlier) |
| --- | --- | --- |
| Machine | Apple M2 Pro, on AC power | Apple M2 Pro |
| OS | macOS 27.2.1 | macOS 27.2 |
| Athrill STM32 | `build-fast/athrill3`, Release, at [versions.txt](../versions.txt): athrill-target-stm32 `98f0522`, athrill `9dfe1df`, athrill-arm-common `fbfc3c9`, athrill-device `a344258`, sljit `23d64b7` | `athrill3` and `build-fast/athrill3`, Release, with athrill `a63d4cd`, athrill-arm-common `60d8098`, athrill-device `ab4de28` |
| Hakoniwa Drone | v5.2.0 release (macOS), in process | not used |
| Renode | ArduPilot's `pr-arudpilot-am32-perf` (`fbea4f40`), `perf_patches` applied, built for arm64 on .NET 10 (`net10.0`), Release | the same |
| ArduPilot (for Renode's `Tools/renode` and `renode-physics`) | `f6f7ff2` (2026-12-01), with the `output_offset` change of [Renode with physics](#renode-with-physics) | `921002b`; `bc544bf` for the trace |
| Runs | three interleaved rounds, one emulator at a time | one emulator at a time, nothing else heavy on the host |

## What comes next

This comparison is an overture. Next:
- **Hakoniwa for ArduPilot: done on main** (for v0.3.0). The same ELF flies
  the Hakoniwa Drone x500 ([hakoniwa.md](hakoniwa.md#ardupilot),
  `examples/ardupilot-hakoniwa`). Release v0.2.0 has PX4 flying in Hakoniwa
  and the `athrill3` of this comparison.
