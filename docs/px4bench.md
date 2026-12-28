# PX4's bench tests on Athrill (px4bench)

[px4bench](https://docs.px4.io/main/en/test_and_ci/bench_testing.html) is PX4's own bench-test suite
(`Tools/bench_test` of PX4-Autopilot). It qualifies a firmware build on a real board on a bench: the board boots,
the work queues run, parameters, missions and logs survive repetition and reboots, and a mission flies. It talks
MAVLink with pymavlink and drives the board's NSH shell.

This page runs the suite on Athrill instead of a board: the stock `px4_fmu-v5_default` firmware on the emulated
Pixhawk 4. px4bench connects over TCP (`tcp:127.0.0.1:5760`), where it would use the board's USB port. Nothing in
px4bench is changed.

The [results](#measured) are from macOS (Apple silicon) and WSL2 (Ubuntu 24.04) on 2026-12-11.

For the execution-boundary comparison with conventional SITL, classes of target-specific defects, and
before/after trials of upstream PX4 fixes, see [Beyond SITL: target-firmware regression testing](px4-regression-coverage.md).

Two ways to give the firmware a vehicle:

| | The vehicle | Sensors reach PX4 through | Page |
| --- | --- | --- | --- |
| [SIH](#1-with-sih) | PX4's SIH model on the board (`SYS_HITL=2`) | `simulator_sih`; the sensor drivers do not start | [sih.md](sih.md) |
| [Hakoniwa, in process](#2-with-the-hakoniwa-drone-in-process) | the Hakoniwa Drone x500 in MuJoCo, inside the Athrill process | the board's emulated chips and PX4's own drivers | [hakoniwa.md](hakoniwa.md#in-process) |

## What runs

| px4bench test | What it checks | SIH | Hakoniwa in process |
| --- | --- | --- | --- |
| `boot_health` | no task in ERROR, the work queues, the uORB topics | yes | yes |
| `param_stress` | 50 parameter set/readback, `param save`, persistence across a reboot | runs; **fails** one check on PX4 v1.17.0 ([why](#measured)) | the same |
| `mission_stress` | a 220-item mission uploaded, read back, compared and cleared, 10 times | yes | yes |
| `storage_stress` | `sd_bench` / `sd_stress` on the SD card | skips: the firmware has neither command | skips |
| `log_transfer` | `logger on/off`, then the newest ULog over MAVFTP | yes | yes |
| `reboot_loop` | 10 reboots, each back with a heartbeat and a shell | yes | yes |
| `flight_mission` (`sih/`) | take-off, a square of three ~55 m legs, Return, landing, auto-disarm, the flight's ULog | yes, as is | [`flight_mission_physics.py`](#the-flight-on-the-hakoniwa-drone) |
| `usb_replug` | the MAVLink instance across USB re-enumeration | no: no USB | no |
| `link_forwarding` | two links at once | no: one link | no |
| `serial_loopback` | a UART through a loopback jumper | no: no jumper | no |

The last three are not in px4bench's default suite either (they need an operator, a fixture or a second link).

## Before you start

- A workspace with this repository, the release's `athrill3` and PX4 ELF, and the athrill-device checkout, as in the
  README's [Try it in two minutes](../README.md#try-it-in-two-minutes). The commands below use
  `$HOME/athrill-hakoniwa`, the workspace of [hakoniwa.md](hakoniwa.md); the block makes it if it is not there.
- python3 3.10 or later; the block puts `pymavlink` 2.4.42 or later (px4bench's MAVFTP needs it) in a virtual
  environment, `px4bench-venv`, which every command below uses.

```bash
mkdir -p "$HOME/athrill-hakoniwa"
cd "$HOME/athrill-hakoniwa"
[ -d athrill-target-stm32 ] || git clone https://github.com/hakoniwalab/athrill-target-stm32.git
git -C athrill-target-stm32 checkout -q main
git -C athrill-target-stm32 pull -q
. athrill-target-stm32/tools/versions.sh
[ -f "$ATHRILL3" ] || { curl -LO "$ATHRILL_RELEASE_URL/$ATHRILL3_DIR.tar.gz" && tar xzf "$ATHRILL3_DIR.tar.gz"; }
[ -f px4_fmu-v5_default.elf ] || curl -LO "$ATHRILL_RELEASE_URL/px4_fmu-v5_default.elf"
curl -L -o SHA256SUMS "$ATHRILL_RELEASE_URL/SHA256SUMS"
athrill_sha256 -c --ignore-missing SHA256SUMS
[ -d athrill-device ] || git clone https://github.com/hakoniwalab/athrill-device.git
git -C athrill-device checkout -q "$ATHRILL_DEVICE_COMMIT"
athrill-target-stm32/examples/px4bench/fetch.sh
[ -d px4bench-venv ] || python3 -m venv px4bench-venv
px4bench-venv/bin/python -m pip install -q 'pymavlink>=2.4.42'
```

Use the example scripts from this checkout and the binaries selected by `versions.txt`.
`fetch.sh` takes only `Tools/bench_test` of PX4-Autopilot, at the commit of [versions.txt](../versions.txt)
(`px4bench`), into `px4bench/`.

## A faster serial link

PX4 talks MAVLink on TELEM1 (USART2). At 57600 bit/s a large log can take longer than px4bench's 300 s
download limit. The SIH launcher sets TELEM1 to 921600 bit/s and `MAV_0_RATE` to 0, saves both in `fram.bin`
and checks them. Use `--baud` with [`run.py`](../examples/px4-sih/run.py) to choose another rate.

For Hakoniwa, set these parameters once as shown below. In the Hakoniwa test the log download went from
5.6 KB/s to 60 KB/s.

## 1. With SIH

In a first terminal, PX4 SIH on Athrill ([sih.md](sih.md)). Its first run selects the SIH airframe:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
athrill-target-stm32/examples/px4-sih/run.sh px4_fmu-v5_default.elf "$ATHRILL3"
```

Once the launcher prints `PX4 on Athrill`, run the default suite in a second terminal.
`--any-firmware` tests the firmware on the board as it is (px4bench would otherwise
offer to flash one), and `--allow-arming` lets the last test arm the simulated vehicle:

```bash
cd "$HOME/athrill-hakoniwa"
px4bench-venv/bin/python px4bench/Tools/bench_test/run_bench_suite.py tcp:127.0.0.1:5760 --any-firmware --allow-arming --report-dir px4bench-reports
```

It prints `[PASS]` or `[FAIL]` for every check and a summary at the end, and writes each test's evidence (shell
outputs, the downloaded logs) under `px4bench-reports/`. `flight_mission` switches the board to the SIH quadcopter
(`SYS_AUTOSTART=1100`, the airframe it already has), reboots, flies and restores the configuration.

Stop PX4 with Ctrl+C in the first terminal.

## 2. With the Hakoniwa Drone, in process

The firmware's own drivers read the emulated IMU, barometer, magnetometer and GPS; the Hakoniwa Drone x500 in
MuJoCo moves with the motor commands ([hakoniwa.md, In process](hakoniwa.md#in-process)).

The in-process sensor device is built from the athrill-device checkout. It needs:

- the Hakoniwa core installed in `/usr/local/hakoniwa`: [hakoniwa.md, step 1](hakoniwa.md#1-hakoniwa-core) (`sudo`).
  The device does not call the core in process, but its build configuration asks for the core's CMake package,
  and it takes the PDU types from the `hakoniwa-core-pro` checkout of that step. If that checkout and a core of the
  same revision are already there, skip the step.
- Hakoniwa Drone, its repository and its release binaries (`mac.zip`, or `lnx.zip` on Linux), and the Athrill
  source for the device interface:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
[ -d hakoniwa-drone-core ] || git clone --branch "$HAKONIWA_DRONE_RELEASE" https://github.com/toppers/hakoniwa-drone-core.git
[ -f "hakoniwa-drone-core/$HAKONIWA_DRONE_ZIP" ] || curl -L -o "hakoniwa-drone-core/$HAKONIWA_DRONE_ZIP" "$HAKONIWA_DRONE_RELEASE_URL/$HAKONIWA_DRONE_ZIP"
(cd hakoniwa-drone-core && unzip -qo "$HAKONIWA_DRONE_ZIP")
git -C hakoniwa-drone-core submodule update --init thirdparty/glm
[ -d athrill ] || git clone https://github.com/toppers/athrill.git
git -C athrill checkout -q "$ATHRILL_COMMIT"
```

Then the device alone (the target `hako_sensor_device_inproc`; the rest of the build is the Hakoniwa-link device):

```bash
cd "$HOME/athrill-hakoniwa"
cmake -S athrill-device/board/common -B athrill-device/build-stm32-inproc -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/usr/local/hakoniwa -DATHRILL_ADDRESS_WIDTH=32 -DATHRILL_SOURCE_DIR="$PWD/athrill" \
  -DHAKO_SENSOR_DEVICE_BUILD_INPROC=ON -DHAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
  -DHAKO_PDU_REGISTRY_DIR="$PWD/hakoniwa-core-pro/hakoniwa-pdu-registry"
cmake --build athrill-device/build-stm32-inproc --target hako_sensor_device_inproc -j
```

In a first terminal, PX4 with the aircraft in process, with the JIT and tick skip:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
printf 'DEVICE_CONFIG_STM32_JIT 1\nDEVICE_CONFIG_DEVICE_TICK_SKIP 1\n' > fast.txt
case "$(uname -s)" in Darwin) INPROC_EXT=dylib ;; *) INPROC_EXT=so ;; esac
HAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
HAKO_AIRCRAFT_CONFIG_PATH="$PWD/hakoniwa-drone-core/config/drone/x500-athrill-px4" \
  athrill-target-stm32/examples/px4-hakoniwa/run.sh \
  px4_fmu-v5_default.elf "$ATHRILL3" "athrill-device/build-stm32-inproc/libhako_sensor_device_inproc.$INPROC_EXT" fast.txt
```

On Linux, put the Hakoniwa core's libraries on the path first, as for the sensor device
([On Linux](hakoniwa.md#on-linux)): `export LD_LIBRARY_PATH=/usr/local/hakoniwa/lib`.

In a second terminal, once it prints `PX4 on Athrill with the aircraft in process`, set the fast link (once):

```bash
cd "$HOME/athrill-hakoniwa"
px4bench-venv/bin/python athrill-target-stm32/examples/px4bench/nsh.py 'param set SER_TEL1_BAUD 921600' 'param set MAV_0_RATE 0' 'param save'
```

The new baud rate takes effect at the next start: stop PX4 with Ctrl+C in the first terminal and run its block
again. Then, in the second terminal, px4bench's suite without its SIH flight (it would switch the board to the SIH
airframe):

```bash
cd "$HOME/athrill-hakoniwa"
px4bench-venv/bin/python px4bench/Tools/bench_test/run_bench_suite.py tcp:127.0.0.1:5760 --any-firmware --skip flight_mission --report-dir px4bench-reports
```

### The flight on the Hakoniwa Drone

[`examples/px4bench/flight_mission_physics.py`](../examples/px4bench/flight_mission_physics.py) runs px4bench's own
flight and checks (`fly()` and `download_flight_log()` of `sih/flight_mission.py`) on the x500. Three things
differ from `flight_mission`:

- no switch to the SIH airframe and no reboot: the vehicle is the Hakoniwa Drone;
- the square starts at the vehicle's position, not at SIH's home;
- the log directory on the SD card is emptied first. px4bench takes the log whose name sorts last, and Athrill
  starts every boot at the same date and time, so a log of an earlier boot could sort after this flight's.

```bash
cd "$HOME/athrill-hakoniwa"
px4bench-venv/bin/python athrill-target-stm32/examples/px4bench/flight_mission_physics.py --report-dir px4bench-reports
```

Stop PX4 with Ctrl+C in the first terminal.

## Measured

Apple M2 Pro, release v1.0.0 (`athrill3` and `px4_fmu-v5_default.elf`, PX4 v1.17.0), px4bench `d587638`, the fast
link, 2026-12-11. The current SIH launcher handles the parameter setup.

| px4bench test | SIH | Hakoniwa in process |
| --- | --- | --- |
| `boot_health` | PASS, 4.7 s | PASS, 2.4 s |
| `param_stress` | FAIL, 1 of 4 checks (`persistence_save`, see below) | the same |
| `mission_stress` | PASS, 11.9 s | PASS, 5.9 s |
| `storage_stress` | SKIP (no `sd_bench` / `sd_stress`) | SKIP |
| `log_transfer` | PASS, 0.80 MB at 37.6 KB/s | PASS, 1.20 MB at 77.0 KB/s |
| `reboot_loop` | PASS, 10 reboots in 53.8 s | PASS, 46.9 s |
| `flight_mission` | PASS, 15 checks, 282.7 s | (skipped: SIH only) |
| `flight_mission_physics.py` | | PASS 3 of 3, 12 checks each, 102 to 105 s |

The flight on the Hakoniwa Drone, 3 runs, each from a fresh start: airborne in 6.7 / 6.9 / 8.1 s, landed 24.1 /
25.8 / 24.6 s after the last waypoint, disarmed 1.1 / 1.3 / 1.4 s after touchdown, the flight's 4.3 MB log
downloaded in 59.3 / 59.1 / 58.4 s. The navigator's stack after the flight: 1740 of 2144 bytes.

On WSL2 (Ubuntu 24.04, another PC, 2026-12-11) the same tests give the same results: SIH 5 PASS, `param_stress`
FAIL, `storage_stress` SKIP; in process 4 PASS, the same FAIL and SKIP, and `flight_mission_physics.py` PASS 3 of 3
(173 to 181 s; take-off in 13.5 to 14.3 s; the 4.3 MB log in 81 to 85 s). `mission_stress` took 222 s there
against 6 to 12 s on the Mac; the cause is not checked.

**`param_stress` fails on PX4 v1.17.0, with a board too.** px4bench reads `param show` lines with three flags
(`x + l SDLOG_UTC_OFFSET ...`, `l` = locked), the format of PX4's main branch. PX4 v1.17.0 prints two
(`x + SDLOG_UTC_OFFSET ...`), so px4bench finds no line and reports the marker as not saved. The marker is saved:
`nsh.py 'param show SDLOG_UTC_OFFSET'` shows it with `+`. The other three checks of the test pass.

PX4's messages at start, explained:

- `px4io` (`IO refused to reboot`, `check CRC failed`, `error updating PX4IO`): the board's IO co-processor is not
  emulated.
- `bsondump: open '/fs/mtd_caldata' failed`: the board has no factory calibration partition.
- `ist8310: no instance started`: no external magnetometer on this board's Devicetree (Hakoniwa only).
- `MAG #0 failed: STALE!` (twice, Hakoniwa only): the magnetometer's first samples while the sensors settle; it
  arms and flies after it.
- `Arming denied: Resolve system health failures first` (once per start): the estimator settles after boot; the
  flights arm after it.
- `First waypoint far away from home` (during `mission_stress`): px4bench's 220-item test mission lies far from the
  vehicle; it is uploaded and cleared, never flown.
- `verify: 'SDLOG_UTC_OFFSET' invalid BSON value` and `verify: failed` (seen once in 3 suites, WSL2): after a save
  PX4 reads the file back and compares it with the parameters in memory; `param_stress` sets that parameter over
  MAVLink, so a set that lands during a save makes the comparison differ. PX4's behaviour under the test, not
  Athrill's.
- `WARNING: invalid sea-level atmosphere; keeping previous values` (once, Hakoniwa only): printed by the Hakoniwa
  Drone barometer model at start, not by Athrill or PX4 (athrill-device lists it the same way in its regression
  checks).

## What it shows, and what it does not

- The 2026-12-11 runs used the stock PX4 v1.17.0 ELF. The `param_stress` failure comes from the
  `param show` format. `storage_stress` skips because the firmware lacks both storage commands.
  The SIH mission uses the upstream script. The Hakoniwa mission uses `flight_mission_physics.py`.
- With Hakoniwa Drone the flight exercises the sensor drivers, SPI, DMA and PWM outputs. The flight report
  includes the navigator's stack use from `top`.
- The setup covers one link. USB replug and link forwarding need other connections. Storage timing would
  measure the emulated card.
- Under a long run of mission uploads (`mission_stress` with many iterations), PX4 v1.17 sometimes prints
  `dataman_client: timeout after 5000 ms!` and rejects the mission being checked. PX4 SITL does the same, so it is
  PX4's behaviour, not Athrill's; px4bench's default 10 iterations still pass.
