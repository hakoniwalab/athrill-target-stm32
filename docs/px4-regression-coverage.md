# Beyond SITL: target-firmware regression testing with Athrill STM32

**A successful simulated flight does not necessarily exercise the firmware that runs on a flight controller.**
SITL and Athrill STM32 address different parts of the regression-testing problem. The goal is to add
board-firmware checks to CI without requiring a physical board for every run, not to replace SITL or hardware tests.

## 1. The execution boundary

![PX4 Gazebo SITL versus Athrill STM32 PILS: host-native flight stack and simulation interface versus board ELF, NuttX, native drivers and virtual MCU and device models.](px4-sitl-vs-athrill.svg)

The diagram compares ordinary PX4 Gazebo SITL with processor-in-the-loop simulation (PILS) using the **native
drivers** on Athrill. It is an execution-layer diagram; the arrows summarize the simulated sensor/actuator path,
not every function call or transport. PX4's codebase is shared, but module selection, build flags and platform
implementations differ.

- **SITL:** build PX4 for the host POSIX platform (see [SITL board configuration][sitl-board]).
  A simulation interface delivers sensor observations to PX4 and takes actuator commands back to the simulated
  vehicle. It is an effective place to test estimation, control, missions, failsafes and vehicle behavior.
  A virtual IMU reading is not a transaction with the target board's IMU chip.
- **Athrill STM32:** execute the unmodified ARM ELF built for the flight controller (for example,
  [FMUv6C][v6c-board]), including board configuration, NuttX and the native PX4 drivers. The drivers
  access virtual STM32 peripherals, through which the emulated sensor chips provide register/FIFO data and
  motor commands reach the modeled actuator interface. External physics closes the loop through these devices.
  See [Hakoniwa](hakoniwa.md), [Gazebo](gazebo.md) and [DShot](dshot.md).

The simulator's physics accuracy is a separate question from **which firmware path is executed**.
The same physical input can reach the flight stack at different abstraction levels. The latter path can expose
defects before the data becomes a uORB message, after an actuator command leaves uORB, or in the target's
startup, operating system and resource management.

This document refers to a conventional configuration of SITL, not everything that can be tested by a host
unit test, custom mock, or fault-injection harness. Conversely, running [SIH on Athrill](sih.md) exercises
the board ELF and NuttX, but bypasses the native sensor drivers; use the external physics/device path
for the driver trials below.

## 2. Which regression classes are added?

A class is an additional coverage opportunity when (1) the failing execution path or required target
state is absent from conventional SITL, (2) Athrill executes that path, and (3) its models implement the
behavior required to trigger and observe the defect. Having an ELF or a model is not sufficient by itself.

| Class | Recurring regression mechanism | Why ordinary SITL does not exercise the same path | Candidate CI assertion on Athrill |
| --- | --- | --- | --- |
| C1 — Board build and startup | A new module needs a target-only configuration, board initialization or build option that is omitted in one firmware variant. | Host build, platform and startup configuration are different. | Boot the exact board ELF; required module starts, reaches ready state and remains responsive. |
| C2 — RTOS behavior | A change assumes particular scheduler, mutex, timer, work-queue or task-lifecycle semantics. | POSIX execution does not run the target's NuttX implementation. | Exercise a specified operation and task lifecycle; no observed crash, deadlock or missed completion within a virtual-time bound. |
| C3 — CPU and target resource constraints | Deeper startup scripts or new tasks exceed a configured stack/heap; target ABI or instruction behavior differs. | Host ISA, memory layout and resource limits differ. | Measure target stack high-water mark and allocation failures; verify progress and exception state where implemented. |
| C4 — Native driver and peripheral protocol | An IMU driver mishandles a FIFO word, scale, range or interrupt; an actuator driver encodes a wrong command. | The simulated sensor/actuator interface bypasses the corresponding target driver and peripheral protocol. | Feed documented raw device values; compare decoded samples and their metadata, or compare the emitted peripheral frame with the expected protocol value. |
| C5 — Stateful device transitions | A driver caches a register bank or mode but the chip retains a different state after a partial reset. | The simulator supplies observations, not the chip's persistent register state and reset domains. | Restart only the relevant component; verify correct re-probe, configuration and sample recovery without an unnecessary power cycle. |
| C6 — Target storage and communication | SD commands fail or a target-side UART/DMA operation times out and a recovery path fails. | Host-backed files or communication interfaces do not necessarily traverse the target filesystem/controller path. | Inject a documented device response or transport failure at the modeled boundary; assert bounded recovery, persistence or an appropriate error. |
| C7 — Physical timing and hardware interactions | Bus contention, cache coherency, electrical faults or a timing-dependent DMA race changes the result. | The host has neither the target's physical mechanisms nor their timings. | Only assert behavior for independently validated modeled events. Otherwise defer to timing-aware models or hardware. |

C1–C3 are exercised by the board ELF subject to CPU/board-model fidelity. C4–C6 additionally
require the matching device, protocol, state and trigger to be modeled. C7 is deliberately limited:
the emulator is functional, not cycle-accurate, and cannot stand in for physical qualification.
See [Speed and fidelity](speed-and-fidelity.md) for the exact modeling policy. In particular, SPI
transfer time and DMA bus arbitration are abstracted; cache effects, USB and the PX4IO co-processor
are not modeled in the documented setups. Some memory protection/fault behavior is not enforced
([Design decisions](design.md)). A deterministic incorrect model can still produce deterministic
incorrect results.

An application-level symptom may also be reachable on SITL through another route: a common-code
I/O error, for example, can be induced with fault injection. The claim is about **target execution
paths**, not that every symptom is unique to PILS.

## 3. Historical PX4 regressions as trials

The following are upstream issues and merged fixes selected using the above classes. Except where a result is
given (Trial B), they are **planned reproduction trials, not Athrill reproduction results**. Current model
availability makes a trial plausible, not proven.

### Dependency policy: open-source, headless regression tests

The upstream PX4 CI trials must be reproducible from public, open-source components, with no dependency
on Hakoniwa Drone PRO, the non-commercial Hakoniwa Drone binary distribution, or any other paid or private tool.
This applies to commercial as well as non-commercial users of the regression tests.

- **Driver and RTOS regressions:** use Athrill STM32 built from its open-source parts (athrill-target-stm32,
  athrill-device and athrill-arm-common under the MIT License; the Athrill core under the TOPPERS License; sljit
  under a two-clause BSD license), the unmodified PX4 board ELF,
  and a public, open-source headless test harness. Prefer deterministic, scripted sensor inputs at the
  existing device-model interface and capture native driver outputs or raw peripheral traces. Trials A and B
  do not require a full flight or a physics engine; retain the actual firmware driver and protocol path.
- **Closed-loop flight regressions, when needed:** use the open-source Gazebo backend and PX4 vehicle models
  (see the headless route in [Gazebo](gazebo.md)). No PRO or non-commercial binary is required by this
  intended CI path.
- Publish the harness, input data/configurations, commands, dependency revisions and test evidence. A clean
  CI worker must be able to fetch/build and run the test without a paid license, private repository,
  proprietary runner or license key. Record this dependency check as part of the regression evidence.

Existing Hakoniwa-based flight and px4bench demonstrations remain useful references, but are not required
dependencies of these trials. Trial B's headless harness ([examples/px4-v6c-dshot-3d](../examples/px4-v6c-dshot-3d))
meets this policy (see the Trial B result below); Trial A's harness still needs to be implemented and validated.

### Trial A — IMU FIFO scaling (C4): first candidate

Upstream [PX4 PR #28134][imu-fix] fixes premature FIFO scaling changes in the Invensense
ICM42688P/IIM42652/IIM42653 drivers; [issue #29049][imu-backport] tracks its backport
to release/1.18. The 20-bit value was compared with a 16-bit bound before the conversion
shift. The ICM42688P gyro could switch scale around 125 degrees/s and the accelerometer
around 1 g. GyroFFT resets when the input scale changes.

- **Future regression class:** sensor-driver conversion and metadata errors at raw-data boundaries,
  even when the vehicle still flies.
- **Why ordinary SITL misses that path:** simulated IMU messages do not go through the ICM42688P
  hardware FIFO decoding code.
- **Model and target:** the [Pixhawk 6C per-sensor configuration][v6c-model] includes an
  [ICM42688P model][imu-model] that emits high-resolution FIFO records from input samples.
- **Stimulus:** on one chip axis, drive reproducible, settled plateaus below and above the reported
  boundary (start with 100 and 150 degrees/s; optionally acceleration plateaus around 1 g).
  Ensure the selected driver is publishing, its FIFO is in the intended mode, and batches cover the
  plateaus; keep the physical inputs below full scale.
- **Oracle:** observe the selected device's `sensor_gyro_fifo.scale` and decoded angular velocity.
  After startup, the scale must stay fixed over the sequence and the decoded values must agree with
  the known input within a predeclared quantization/filter tolerance. Record any GyroFFT resets as
  secondary evidence (only if that driver is selected and GyroFFT is active).
- **Expected outcome:** at least one old-build scale transition; the fixed build has none, using the
  same model and stimulus. The result is pending until these traces exist.

### Trial B — DShot reversible-mode neutral command (C4)

[PX4 PR #26685][dshot-fix] corrects a throttle-offset error and a deadband boundary error in
DShot 3D (reversible) mode. An intended stop could be transmitted as a throttle command.

- **Future regression class:** actuator protocol encoding and inclusive/exclusive boundary mistakes.
- **Why ordinary SITL misses that path:** it uses simulated actuator outputs rather than the board's
  timer/DMA-generated DShot frame.
- **Model and target:** the [Pixhawk 6C DShot configuration][v6c-model] runs the native DShot
  driver and the [ESC model][esc-model] decodes the transmitted frames.
- **Stimulus:** configure a supported reversible motor and default deadband; exercise the exact
  neutral command, the two deadband boundaries and adjacent values while armed in a virtual bench test.
- **Oracle:** check the valid CRC and decoded raw command value from the ESC trace
  (`DEVICE_CONFIG_DSHOT_ESC_FILE`, with the ESC fault hook disabled); neutral/deadband must transmit motor-stop command 0.
  The trace, not the model's motor thrust or a real motor's rotation, is the primary assertion.
- **Expected outcome:** old firmware emits a nonzero throttle code at the affected input, fixed firmware
  emits stop.

#### Trial B result (2026-12-20)

Reproduced with [examples/px4-v6c-dshot-3d](../examples/px4-v6c-dshot-3d), headless, on athrill-device's
`pixhawk6c-dshot` board (DShot ESCs, the vehicle at rest from the bench sensor source; no Hakoniwa, no physics
engine, no plugin). The motor test (`actuator_test`, motor 1, with no thrust curve) holds each mixer output for 1 s;
the ESC trace gives the value of every frame (all frames valid, the ESC fault hook passing them unchanged).

| Input (mixer output) | Expected | v1.17.0 release | v1.17.0 + #26685 |
| --- | --- | --- | --- |
| 3D off, 1000 (control) | 1048 | 1048 | 1048 |
| 3D on, deadband 1000..1000, 1000 | 0 | **1048** | 0 |
| 3D on, deadband 950..1050, 949 | 98 | 98 | 98 |
| 3D on, deadband 950..1050, 950 | 0 | **48** | 0 |
| 3D on, deadband 950..1050, 1000 | 0 | **48** | 0 |
| 3D on, deadband 950..1050, 1050 | 0 | **1098** | 0 |
| 3D on, deadband 950..1050, 1051 | 1099 | 1099 | 1099 |
| Assertion | | FAIL (3/7) | PASS (7/7) |

The release sends a throttle code where it should stop: 1048 at the default single-point deadband (the exclusive
upper bound leaves 1000 outside it) and 48 inside a deadband (the stop value goes through the throttle offset); the
upper edge 1050 gives 1098 (again the exclusive bound). Outside the deadband and with 3D off both firmwares agree.

- **Firmware:** the release ELF [px4-v1.17.0-fmu-v6c](https://github.com/hakoniwalab/athrill-target-stm32/releases/tag/px4-v1.17.0-fmu-v6c)
  (PX4 v1.17.0 `d6f12ad`, SHA-256 `e192cd7937ae03252969b12f9339c9a7af2dd4725189235119ed2ddc4c2bd2c4`), and the same source with the two code changes of #26685
  restated for v1.17.0 (`px4-26685-v1.17.0.patch`), built in `px4io/px4-dev:v1.17.0-beta1` by the example's
  `build-px4.sh`. Built the same way without the patch, with the source at the release's build path, the firmware
  equals the release ELF but for PX4's embedded build date (23 bytes).
- **Repeats:** three runs each from a clean state (new F-RAM and SD images); the traces of the three runs are
  byte-identical, on each firmware.
- **SITL baseline:** N/A. The SITL build has no DShot driver (`boards/px4/sitl/default.px4board` has no
  `CONFIG_DRIVERS_DSHOT`); the fmu-v6c build has it.
- **Dependencies:** Athrill STM32, athrill-device, athrill-arm-common and sljit from source, the PX4 ELF, Python 3;
  for the fixed ELF, Docker and PX4's public build image.

### Further candidates and limits

| Historical upstream record | Class | What must be established before claiming a reproduction |
| --- | --- | --- |
| [#26278][zenoh-issue], fixes [#26213][zenoh-fix] and [#27201][zenoh-backport] — Zenoh HardFault on FMUv6X | C1/C2 | Use the actual Zenoh firmware variant and a router connection; the missing NuttX recursive-mutex option is target-specific. Full Ethernet/session behavior on the virtual 6X and exception reporting need validation. |
| [#29390][late-init] — invalid task control block during logger startup | C2 | Custom NuttX late-initialize configuration; upstream issue is not a validated before/after pair yet. |
| [#28268][stack-fix] — nested NSH airframe scripts exhaust stack on Skynode-X | C3 | Exact target configuration and depth; that board's behavior must be validated rather than inferred from another board. |
| [#27117][imu-reset] — IMU re-probe after a soft reset with nonzero register bank | C5 | Validate bank-select/register visibility and the independent reset domains against the chip specification or real traces; do not reset the virtual sensor merely to make the test pass. |
| [#22272][sd-issue] and [#22778][dataman-fix] — SD absence/connectivity symptom and Navigator looping on a Dataman timeout | C6 | The full USB symptom cannot be reproduced with the current USB omission. The Navigator timeout is common code and could also be tested on SITL; a native SD path needs a separately validated trigger. |
| [#22684][spi-race] — SPI/DMA locking issue | C7 | Bus transfer timing and contention are not reproduced faithfully; exclude from the first trials. |

## 4. Evidence required for a CI regression

The objective is not to make an old binary fail somehow. It is to demonstrate a failure attributable to an
upstream defect, and to prevent that class of regression from returning.

1. Pin the upstream failing and fixed revisions (ideally the fix commit and its first parent on the same
   branch), compiler/toolchain, target and build configuration. Prefer release ELFs where appropriate;
   otherwise build unchanged upstream sources using the same configuration and toolchain for both sides.
   Report Git and ELF SHA-256 identifiers. Make no bug-specific changes to the firmware.
2. Pin Athrill, athrill-device, DTB, host/runtime configuration, initial F-RAM/SD images, and any
   input trace or seed. Check model assumptions against the chip/board reference independently of the bug.
   Do not tune a device model to match the failed firmware. If fidelity is missing, document it and qualify
   the model separately before attempting the regression.
3. Run an ordinary SITL baseline on the corresponding revisions and record the result separately. Show
   whether the target path is actually reached. A driver-specific assertion with no such path is **N/A**
   (not a PASS and not evidence of an executed test). A baseline that happens to fail for an unrelated
   reason is not proof of the target regression either.
4. Run the same board-level stimulus and assertions against both ARM ELFs, changing only the firmware
   under test. Include a normal-input control case and require evidence that the target driver/module
   actually ran. Record FAIL on the old and PASS on the fixed build; if either differs, report the actual
   result and investigate rather than changing the expected value.
5. Repeat from identical clean initial state at least three times; publish commands, the run duration,
   logs/traces, assertion results and version hashes. A timeout or failure to boot is not automatically the
   historical defect. Distinguish infrastructure/model failures from firmware assertion failures.
6. Turn the fixed-build assertion into a bounded headless test that can run on a normal CI worker,
   returning nonzero for a real failed assertion, and preserving the evidence on failure. Report duration,
   dependencies and any explicitly skipped checks. Verify the open-source dependency policy above on a clean worker.
   Keep hardware qualification for hardware-only behavior.

| Evidence (initial trial plan) | Conventional SITL, before / after | Athrill, before fix | Athrill, after fix |
| --- | --- | --- | --- |
| Ordinary flight/health baseline | Not run | Not run | Not run |
| Trial A: IMU FIFO scale stability | N/A — native FIFO path absent | Pending; expect FAIL | Pending; expect PASS |
| Trial B: raw DShot neutral frame | N/A — native DShot path absent | FAIL (3/7), 3 runs identical | PASS (7/7), 3 runs identical |

For the existing starting point, [PX4 bench tests](px4bench.md) already documents how upstream px4bench
runs on the unmodified board firmware on Athrill, including observed failures and skipped tests.
It is a baseline for automation, not evidence that either historical trial above has succeeded.

**The CI case:** keep SITL for fast flight-stack testing; add reproducible, target-binary regression tests
for modeled failure paths; keep physical hardware tests for the remaining fidelity gap. The first two
trials aim to establish this with upstream fixes rather than synthetic emulator-only bugs.

[sitl-board]: https://github.com/PX4/PX4-Autopilot/blob/v1.17.0/boards/px4/sitl/default.px4board
[v6c-board]: https://github.com/PX4/PX4-Autopilot/blob/v1.17.0/boards/px4/fmu-v6c/default.px4board
[v6c-model]: https://github.com/hakoniwalab/athrill-device/blob/c4cac0679078a9071f30393b536d43df630a4b6c/boards/pixhawk6c/README.md
[imu-model]: https://github.com/hakoniwalab/athrill-device/blob/c4cac0679078a9071f30393b536d43df630a4b6c/src/models/icm42688p.c
[esc-model]: https://github.com/hakoniwalab/athrill-device/blob/c4cac0679078a9071f30393b536d43df630a4b6c/src/models/dshot_esc.c
[imu-fix]: https://github.com/PX4/PX4-Autopilot/pull/28134
[imu-backport]: https://github.com/PX4/PX4-Autopilot/issues/29049
[dshot-fix]: https://github.com/PX4/PX4-Autopilot/pull/26685
[zenoh-issue]: https://github.com/PX4/PX4-Autopilot/issues/26278
[zenoh-fix]: https://github.com/PX4/PX4-Autopilot/pull/26213
[zenoh-backport]: https://github.com/PX4/PX4-Autopilot/pull/27201
[late-init]: https://github.com/PX4/PX4-Autopilot/issues/29390
[stack-fix]: https://github.com/PX4/PX4-Autopilot/pull/28268
[imu-reset]: https://github.com/PX4/PX4-Autopilot/pull/27117
[sd-issue]: https://github.com/PX4/PX4-Autopilot/issues/22272
[dataman-fix]: https://github.com/PX4/PX4-Autopilot/pull/22778
[spi-race]: https://github.com/PX4/PX4-Autopilot/issues/22684
