# PX4's bench tests on Athrill (px4bench)

[px4bench](https://docs.px4.io/main/en/test_and_ci/bench_testing.html) is PX4's own bench-test suite
(`Tools/bench_test` of PX4-Autopilot). It qualifies a firmware build on a real board on a bench: the board boots,
the work queues run, parameters, missions and logs survive repetition and reboots, and a mission flies. It talks
MAVLink with pymavlink and drives the board's NSH shell.

This page runs the suite on Athrill instead of a board: the stock `px4_fmu-v5_default` firmware on the emulated
Pixhawk 4. px4bench connects over TCP (`tcp:127.0.0.1:5760`), where it would use the board's USB port. Nothing in
px4bench is changed.

Two ways to give the firmware a vehicle:

| | The vehicle | Sensors reach PX4 through | Page |
| --- | --- | --- | --- |
| [SIH](#1-with-sih) | PX4's SIH model on the board (`SYS_HITL=2`) | `simulator_sih`; the sensor drivers do not start | [sih.md](sih.md) |
| [Hakoniwa, in process](#2-with-the-hakoniwa-drone-in-process) | the Hakoniwa Drone x500 in MuJoCo, inside the Athrill process | the board's emulated chips and PX4's own drivers | [hakoniwa.md](hakoniwa.md#in-process) |

## What runs

| px4bench test | What it checks | SIH | Hakoniwa in process |
| --- | --- | --- | --- |
| `boot_health` | no task in ERROR, the work queues, the uORB topics | yes | yes |
| `param_stress` | 50 parameter set/readback, `param save`, persistence across a reboot | yes | yes |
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
- python3 with `pymavlink` 2.4.42 or later (px4bench's MAVFTP needs it): `python3 -m pip install 'pymavlink>=2.4.42'`.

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
```

This repository stays on `main`: `examples/px4bench` came after the release. The binaries are the release's.
`fetch.sh` takes only `Tools/bench_test` of PX4-Autopilot, at the commit of [versions.txt](../versions.txt)
(`px4bench`), into `px4bench/`.

## A faster serial link

PX4 talks MAVLink on TELEM1 (USART2). Athrill sends its bytes at the baud rate PX4 sets, as the board does, and the
examples keep PX4's default of 57600 bit/s: about 5.7 KB/s. A flight log of a few MB then takes longer than
px4bench's 300 s for a download. On a real board px4bench uses USB, which has no baud rate. Set TELEM1 to 921600
bit/s and let MAVLink use it (`MAV_0_RATE` 0 is the baud rate / 20), once per example: the parameters stay in the
example's emulated F-RAM (`fram.bin`). The steps are in each section below; measured on the Hakoniwa example, a log
download went from 5.6 KB/s to 60 KB/s.

## 1. With SIH

In a first terminal, PX4 SIH on Athrill ([sih.md](sih.md)). Its first run selects the SIH airframe:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
athrill-target-stm32/examples/px4-sih/run.sh px4_fmu-v5_default.elf "$ATHRILL3"
```

In a second terminal, once it prints `PX4 on Athrill`, set the fast link (once) and reboot PX4 on it:

```bash
cd "$HOME/athrill-hakoniwa"
python3 athrill-target-stm32/examples/px4bench/nsh.py 'param set SER_TEL1_BAUD 921600' 'param set MAV_0_RATE 0' 'param save'
python3 athrill-target-stm32/examples/px4bench/nsh.py 'reboot'
```

Then px4bench's default suite. `--any-firmware` tests the firmware on the board as it is (px4bench would otherwise
offer to flash one), and `--allow-arming` lets the last test arm the simulated vehicle:

```bash
cd "$HOME/athrill-hakoniwa"
python3 px4bench/Tools/bench_test/run_bench_suite.py tcp:127.0.0.1:5760 --any-firmware --allow-arming --report-dir px4bench-reports
```

It prints `[PASS]` or `[FAIL]` for every check and a summary at the end, and writes each test's evidence (shell
outputs, the downloaded logs) under `px4bench-reports/`. `flight_mission` switches the board to the SIH quadcopter
(`SYS_AUTOSTART=1100`, the airframe it already has), reboots, flies and restores the configuration.

Stop PX4 with Ctrl+C in the first terminal.

## 2. With the Hakoniwa Drone, in process

The firmware's own drivers read the emulated IMU, barometer, magnetometer and GPS; the Hakoniwa Drone x500 in
MuJoCo moves with the motor commands. Set it up as [hakoniwa.md, In process](hakoniwa.md#in-process): the Hakoniwa
core (step 1), Hakoniwa Drone (step 2), the athrill checkout (step 3) and the in-process sensor device.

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
python3 athrill-target-stm32/examples/px4bench/nsh.py 'param set SER_TEL1_BAUD 921600' 'param set MAV_0_RATE 0' 'param save'
```

The new baud rate takes effect at the next start: stop PX4 with Ctrl+C in the first terminal and run its block
again. Then, in the second terminal, px4bench's suite without its SIH flight (it would switch the board to the SIH
airframe):

```bash
cd "$HOME/athrill-hakoniwa"
python3 px4bench/Tools/bench_test/run_bench_suite.py tcp:127.0.0.1:5760 --any-firmware --skip flight_mission --report-dir px4bench-reports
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
python3 athrill-target-stm32/examples/px4bench/flight_mission_physics.py --report-dir px4bench-reports
```

Stop PX4 with Ctrl+C in the first terminal.

## Measured

RESULTS

## What it shows, and what it does not

- The suite passes on the stock firmware with no board, and repeats: the same tests a board on a bench would run,
  on every commit, in CI or on a laptop.
- With the Hakoniwa Drone, the flight goes through the firmware's sensor drivers, the SPI and DMA of the board and
  the PWM outputs; SIH skips the drivers. The firmware's stack use is the board's: `top` shows it (for example the
  navigator's stack after the flight, in the flight's report directory).
- Not covered: USB (`usb_replug`), a second link (`link_forwarding`), and the hardware itself (soldering, parts,
  the SD card's speed). Athrill's devices are models: px4bench's timing thresholds (for example `storage_stress`
  throughput) would measure the model, not a card.
- Under a long run of mission uploads (`mission_stress` with many iterations), PX4 v1.17 sometimes prints
  `dataman_client: timeout after 5000 ms!` and rejects the mission being checked. PX4 SITL does the same, so it is
  PX4's behaviour, not Athrill's; px4bench's default 10 iterations still pass.
