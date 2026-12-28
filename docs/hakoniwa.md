# PX4 on the emulated Pixhawk 4 with Hakoniwa Drone

The stock PX4 firmware for the Pixhawk 4 (`px4_fmu-v5_default.elf`, PX4 v1.17.0, the same ELF as this repository's
release) runs on this target's emulated STM32F765, and its vehicle is the
[Hakoniwa Drone](https://github.com/toppers/hakoniwa-drone-core) x500 in MuJoCo. With the aircraft in process, it
runs inside the Athrill process: the firmware, the emulated chips and the physics advance together on Athrill's
virtual time. It is the other physics choice next to PX4's Gazebo x500 ([gazebo.md](gazebo.md)): the same ELF, the
same board, the same way to fly and watch it.

```text
athrill3 process
  PX4 v1.17.0 px4_fmu-v5 (unchanged ELF)
    | SPI / I2C / UART / PWM registers
  Pixhawk 4 board models of this target and athrill-device
    (ICM-20689, BMI055, MS5611, IST8310, u-blox GNSS, timers)
    | chip values                     ^ motor commands (PWM 1000-2000 us -> 0..1)
  athrill-device Hakoniwa sensor device, in process
    ^ sensor samples                  | motor commands
  Hakoniwa Drone x500 (MuJoCo), the airframe config/drone/x500-athrill-px4
```

## Run it with the Business Pack

The way to start: a [Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack) Recipe,
`athrill-pixhawk-px4-hakoniwa-x500-viewer`. QGroundControl flies it over TCP `127.0.0.1:5760` and a browser shows the
x500 in 3D, as with Gazebo. The Recipe fetches and builds everything inside the Business Pack workspace, at pinned
releases and commits (athrill-device, Athrill, the free edition of Hakoniwa Drone v5.2.0, the pacer, the web
bridge's configuration and the viewer; the Hakoniwa core as the workspace's Foundation), with no `sudo` and nothing
installed outside the workspace. It builds its own `athrill3`, with Hakoniwa, JIT and tick skip.

| | Needed |
| --- | --- |
| Computer | Apple silicon Mac with **macOS 27.2 or later** (Hakoniwa Drone v5.2.0's Mac library needs it), or Windows 11 with WSL2 (Ubuntu 24.04, x86_64) |
| Tools | Python 3.12 or later, CMake, a C/C++ compiler (Xcode Command Line Tools on the Mac, `build-essential` on Ubuntu), git, curl, a browser |
| To fly | [QGroundControl](https://qgroundcontrol.com) |
| License | Hakoniwa Drone's free edition is for non-commercial use ([its license](https://github.com/toppers/hakoniwa-drone-core/blob/v5.2.0/LICENSE.md)); Hakoniwa Drone PRO for commercial use |

In an empty directory:

```bash
git clone https://github.com/hakoniwalab/hakoniwa-business-pack.git
cd hakoniwa-business-pack
python3 tools/recipe/athrill_pixhawk.py configure px4-hakoniwa-viewer
python3 tools/recipe/athrill_pixhawk.py fetch px4-hakoniwa-viewer
python3 tools/recipe/athrill_pixhawk.py build px4-hakoniwa-viewer
python3 tools/recipe/athrill_pixhawk.py prepare px4-hakoniwa-viewer
python3 tools/recipe/athrill_pixhawk.py start px4-hakoniwa-viewer
```

Open the viewer address that `start` prints and press **Connect**; in QGroundControl add a TCP link to `127.0.0.1`
port `5760`, arm and take off. Stop with `python3 tools/recipe/athrill_pixhawk.py stop px4-hakoniwa-viewer`.

From an empty directory (2026-12-15): on an Apple M2 Pro (macOS 27.2.1) `configure` 363 s, most of it the first
Foundation build, `fetch` 9 s, `build` 12 s, `prepare` 28 s, 1.3 GB of disk; the pacer held real time (RTF 1.00, idle
100%) and `fly.py` passed (2.48 to 2.49 m in the last 10 s). On WSL2 (Ubuntu 24.04, x86_64) `configure` 493 s,
`fetch` 7 s, `build` 17 s, `prepare` 30 s, 1.3 GB; that PC ran just below real time (RTF 0.90 to 0.94, idle 0 to 1%)
and `fly.py` passed (2.49 to 2.50 m). A QGroundControl flight was not part of these runs.

The step-by-step guide, with what each step does, the logs and the checked results, is in Japanese:
[Athrill 上の PX4 で箱庭ドローンの x500 を飛ばし、ブラウザで見る](https://github.com/hakoniwalab/hakoniwa-business-pack/blob/main/docs/athrill-px4-hakoniwa-guide-ja.md).
To fly without building anything, use the [PX4 and Hakoniwa quickstart](px4-hakoniwa-quickstart.md).

### Watch in Hawkeye, next to the browser

[Hawkeye](https://github.com/PX4/Hawkeye) (v0.5.0 or later; on macOS `brew install PX4/px4/hawkeye`, otherwise
[its installation guide](https://px4.github.io/Hawkeye/installation)) shows the vehicle from PX4's MAVLink. If the
flight is running, stop it, then start it with `--udp`:

```bash
python3 tools/recipe/athrill_pixhawk.py stop px4-hakoniwa-viewer
python3 tools/recipe/athrill_pixhawk.py start px4-hakoniwa-viewer --udp
hawkeye -origin 47.641468 -122.140165 121.3
```

`-origin` is where the vehicle starts (latitude, longitude, altitude). With Hawkeye's default origin, far from this
place, the flight track moves in steps of about a metre.

With `--udp`, PX4's MAVLink goes to Hawkeye (UDP `19410`) and QGroundControl (UDP `14550`) instead of TCP `5760`.
Both connect by themselves, and the browser view keeps working. Hawkeye and QGroundControl show the state that the
firmware **estimates** from its sensors; the browser shows the **true** vehicle in the physics. When the two differ,
you are looking at the firmware's estimation error.

To send to a viewer on Windows from WSL2, see the
[Japanese guide](https://github.com/hakoniwalab/hakoniwa-business-pack/blob/main/docs/athrill-px4-hakoniwa-guide-ja.md#wsl2-から-windows-側の-hawkeye--qgc-に送る).

## How it connects

- **Hakoniwa Drone** computes the vehicle and gives its sensor samples to the sensor device (through Hakoniwa,
  `hil_sensor` and `hil_gps`, with the Hakoniwa link; by call, in process).
- **The emulated chips** of the board (ICM-20689, MS5611, IST8310, u-blox M8) give them to PX4's own drivers.
- **The PWM pulses** of the FMU outputs go back to Hakoniwa Drone as motor commands (`hil_actuator` with the
  Hakoniwa link).

Both sides move in lockstep on the data: Athrill runs the CPU up to the time of each sensor sample.

Below: running it by hand, without the Business Pack, with the Hakoniwa link (two Hakoniwa assets) or in process.

What you need, all public:
- [Hakoniwa Drone](https://github.com/toppers/hakoniwa-drone-core), the release named in
  [versions.txt](../versions.txt) (`hakoniwa-drone-core`): the free edition, or Hakoniwa Drone PRO. It provides the aircraft service, the airframe `config/drone/x500-athrill-px4` and the PDU
  definition `config/pdudef/drone-pdudef-athrill-px4.json`.
- [athrill-device](https://github.com/hakoniwalab/athrill-device): the board's Devicetree
  (`boards/pixhawk4/pixhawk4-hakoniwa.dtb`) and the Hakoniwa sensor device (`board/common`), which Athrill loads
  as the board's plugin.
- This repository's `athrill3` and the PX4 ELF.

## What the board adds

- **Motor commands**: the ESCs on the FMU outputs AUX1 to AUX8 (TIM1 CH4 to
  CH1, TIM4 CH2, CH3, TIM12 CH1, CH2, as PX4's `timer_config.cpp`). A pulse
  of 1000 us is 0, 2000 us is 1 (`PWM_AUX_MIN/MAX` defaults); the commands
  go to the sensor device whenever one changes, and the device writes the
  latest ones with each sensor sample. Without the PX4IO co-processor (not
  modelled) the motors are on AUX1 to AUX4 (`PWM_AUX_FUNC1..4`).
- **MS5611 noise**: the ADC noise of the datasheet (RMS 0.012 mbar at
  OSR 4096). Hakoniwa Drone's barometer noise is below the chip's resolution, so
  without it the readings at rest never change and PX4 takes the barometer
  as stale ("BARO #0 failed: STALE!", arming denied).

## Motor failure in Athrill Studio

Another [Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack) Recipe,
`athrill-studio-px4-motor-fault`. It fetches and builds everything inside the Business Pack workspace, at pinned
releases and commits (this repository's release, athrill-device, the free edition of Hakoniwa Drone, the Hakoniwa
core as the workspace's Foundation), with no `sudo` and nothing installed outside the workspace. Then
[Athrill Studio](https://github.com/hakoniwalab/athrill-studio) shows two flights in the browser, with the aircraft
in process (below) and the DShot ESCs ([dshot.md](dshot.md)):
- PX4 takes off, holds 2.5 m and lands;
- the emulated ESC stops motor 3 at 40 s: PX4 reports `Motor failure detected` from the ESC telemetry and the x500
  comes down.

What it does, what it does not do yet, which computers run it (Apple silicon Mac, Windows 11 with WSL2), and the
commands are in Athrill Studio's README:
[Try the PX4 motor-failure demo on your PC](https://github.com/hakoniwalab/athrill-studio#try-the-px4-motor-failure-demo-on-your-pc).

## Run it by hand (Hakoniwa link)

These steps run Athrill and Hakoniwa Drone's aircraft service as two Hakoniwa assets. They install the Hakoniwa
core system-wide (`sudo`), unlike the Recipes above. The Business Pack Recipe `athrill-pixhawk-px4-hakoniwa-x500`
runs the same two assets inside its workspace.

The commands are for macOS on Apple silicon. On Linux x86_64, see [On Linux](#on-linux) for the few differences.

You need git, CMake, a C/C++ compiler, python3 with `pymavlink` (for the take-off check), and GLFW for Hakoniwa
Drone (`brew install glfw`). Everything goes into one workspace:

```bash
mkdir -p "$HOME/athrill-hakoniwa"
cd "$HOME/athrill-hakoniwa"
git clone https://github.com/hakoniwalab/athrill-target-stm32.git
. athrill-target-stm32/tools/versions.sh
git -C athrill-target-stm32 checkout -q "$ATHRILL_RELEASE"
```

The release and the commits come from [versions.txt](../versions.txt). Each command block below starts in the
workspace and sources `tools/versions.sh`, which reads it.

### 1. Hakoniwa core

Hakoniwa Drone's binaries carry the core's libraries, but the sensor device is built against the core, and
`hako-cmd` starts the simulation. Install the same revision of
[hakoniwa-core-pro](https://github.com/hakoniwalab/hakoniwa-core-pro) as the Hakoniwa Drone release of versions.txt
was built with:

```bash
cd "$HOME/athrill-hakoniwa"
git clone https://github.com/hakoniwalab/hakoniwa-core-pro.git
git -C hakoniwa-core-pro checkout "$(cat athrill-target-stm32/examples/px4-hakoniwa/hakoniwa-core-pro-revision.txt)"
git -C hakoniwa-core-pro submodule update --init --recursive
(cd hakoniwa-core-pro && ./install.bash)
```

`install.bash` builds the core and installs it in `/usr/local/hakoniwa`, with its configuration in `/etc/hakoniwa`
(it asks for your password for `sudo`).

### 2. Hakoniwa Drone

The free edition, [hakoniwa-drone-core](https://github.com/toppers/hakoniwa-drone-core), at the release of
versions.txt: its repository for the airframe and the PDU definition, and the binaries of its release (`mac.zip`,
or `lnx.zip` on Linux).

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
git clone --branch "$HAKONIWA_DRONE_RELEASE" https://github.com/toppers/hakoniwa-drone-core.git
curl -L -o "hakoniwa-drone-core/$HAKONIWA_DRONE_ZIP" "$HAKONIWA_DRONE_RELEASE_URL/$HAKONIWA_DRONE_ZIP"
(cd hakoniwa-drone-core && unzip -q "$HAKONIWA_DRONE_ZIP")
```

### 3. The sensor device

The Hakoniwa sensor device of [athrill-device](https://github.com/hakoniwalab/athrill-device), built for this
board (32-bit), against the core of step 1, with the PDU types of the same core. `run.sh` takes the board's
Devicetree from this athrill-device checkout, next to `athrill-target-stm32`:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
git clone https://github.com/toppers/athrill.git
git -C athrill checkout -q "$ATHRILL_COMMIT"
git clone https://github.com/hakoniwalab/athrill-device.git
git -C athrill-device checkout -q "$ATHRILL_DEVICE_COMMIT"
cmake -S athrill-device/board/common -B athrill-device/build-stm32 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/usr/local/hakoniwa -DATHRILL_ADDRESS_WIDTH=32 \
  -DHAKO_PDU_REGISTRY_DIR="$PWD/hakoniwa-core-pro/hakoniwa-pdu-registry"
cmake --build athrill-device/build-stm32 -j
```

The result is `athrill-device/build-stm32/libhako_sensor_device.dylib`.

### 4. athrill3 and PX4

From this repository's release (versions.txt):

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
curl -LO "$ATHRILL_RELEASE_URL/$ATHRILL3_DIR.tar.gz"
curl -LO "$ATHRILL_RELEASE_URL/px4_fmu-v5_default.elf"
curl -LO "$ATHRILL_RELEASE_URL/SHA256SUMS"
athrill_sha256 -c --ignore-missing SHA256SUMS
tar xzf "$ATHRILL3_DIR.tar.gz"
```

### 5. Fly

If a Hakoniwa core of another version ran on this machine before, its runtime files are still in
`/var/lib/hakoniwa/mmap`. Clear them once, with no Hakoniwa process running:

```bash
/usr/local/hakoniwa/bin/hako-cmd recover
```

Otherwise the aircraft service stops at start with `HAKONIWA_FAIL_STOP ... (legacy flock.bin)`.


Three terminals. In the first, Hakoniwa Drone's aircraft service: the only conductor, with the MuJoCo viewer
at real time.

```bash
cd "$HOME/athrill-hakoniwa/hakoniwa-drone-core"
mac/mac-main_hako_aircraft_service_px4 127.0.0.1 4560 \
  config/drone/x500-athrill-px4 config/pdudef/drone-pdudef-athrill-px4.json --mujoco-viewer --real-sleep-msec 1
```

In the second, PX4 on Athrill:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
DYLD_LIBRARY_PATH=/usr/local/hakoniwa/lib athrill-target-stm32/examples/px4-hakoniwa/run.sh \
  px4_fmu-v5_default.elf "$ATHRILL3" athrill-device/build-stm32/libhako_sensor_device.dylib
```

The first run makes the emulated SD card with the x500 parameters (`docs/px4/x500-hakoniwa-params.sh`) and runs
them once, without Hakoniwa: a few minutes, then the parameters are in the emulated F-RAM (`fram.bin`). Wait for
`PX4 on Athrill with Hakoniwa`. Later runs start at once. To start again from scratch, delete `fram.bin` and
`sd.img` in `examples/px4-hakoniwa`.
List its files with `python3 examples/px4-hakoniwa/get-sd-file.py examples/px4-hakoniwa/sd.img --list`, or replace
`--list` with `--newest '*.ulg' flight.ulg` to copy the newest PX4 log without mounting the image.

In the third, start the simulation, then take off to 2.5 m and check the hover:

```bash
cd "$HOME/athrill-hakoniwa"
/usr/local/hakoniwa/bin/hako-cmd start
python3 athrill-target-stm32/examples/px4-hakoniwa/fly.py
```

`fly.py` prints `PASS` when the x500 holds 2.5 m (within 0.3 m) for the last 10 s of a 40 s hover. You can also
connect QGroundControl to TCP `127.0.0.1:5760` instead, and arm and take off from there.

To stop, press Ctrl+C in the first two terminals, then run `/usr/local/hakoniwa/bin/hako-cmd recover`.

### On Linux

- Hakoniwa Drone: `lnx.zip` in place of `mac.zip`, and `lnx/linux-main_hako_aircraft_service_px4`. `lnx.zip`
  does not carry the core's libraries: put `/usr/local/hakoniwa/lib` on `LD_LIBRARY_PATH` for it too. It needs
  `libglfw3` and `libopengl0`.
- The sensor device is `libhako_sensor_device.so`.
- `tools/versions.sh` picks the Linux files (`lnx.zip`, the `linux-x86_64` athrill3, `sha256sum`) by itself.
- `LD_LIBRARY_PATH` in place of `DYLD_LIBRARY_PATH` for `run.sh`.

## ArduPilot

The official ArduCopter firmware for the Pixhawk 4 (`Pixhawk4`, V4.7.2, from firmware.ardupilot.org) flies the same
x500 on the same board and the same sensor device. ArduPilot reads the emulated chips with its own drivers. Do
steps 1 to 4 above first, in the same workspace.

### A1. The firmware

```bash
cd "$HOME/athrill-hakoniwa"
curl -LO https://firmware.ardupilot.org/Copter/stable-4.7.2/Pixhawk4/arducopter.elf
shasum -a 256 arducopter.elf
```

The SHA-256 of V4.7.2 is `cfa1b3f04f326ab91760c53b93503b669d4d62e2d43dd1ffc4d09cb15198eb2c`. ArduPilot is GPL-3.0, so
this project does not redistribute it. `stable-4.7.2` keeps this version; `stable` moves with each release, and with
another version the parameter names may differ (4.7 renamed many of 4.6's).

### A2. Fly

In the first terminal, Hakoniwa Drone's aircraft service with the ArduPilot airframe of the example. It is the
x500 of `x500-athrill-px4` without the 4 ms soft delay of the IMU (PX4 SITL's) and with the GPS accuracy ArduPilot
SITL reports.

```bash
cd "$HOME/athrill-hakoniwa/hakoniwa-drone-core"
mac/mac-main_hako_aircraft_service_px4 127.0.0.1 4560 \
  "$HOME/athrill-hakoniwa/athrill-target-stm32/examples/ardupilot-hakoniwa/x500-athrill-ardupilot" \
  config/pdudef/drone-pdudef-athrill-px4.json --mujoco-viewer --real-sleep-msec 1
```

In the second, ArduCopter on Athrill:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
DYLD_LIBRARY_PATH=/usr/local/hakoniwa/lib athrill-target-stm32/examples/ardupilot-hakoniwa/run.sh \
  arducopter.elf "$ATHRILL3" athrill-device/build-stm32/libhako_sensor_device.dylib
```

The first run boots ArduCopter on the test vehicle and writes the x500 parameters over MAVLink
(`load-params.py`): it prints `set ... of ...` and keeps them in `fram.bin`. Wait for
`ArduCopter on Athrill with Hakoniwa`.

In the third, start the simulation, then take off to 2.5 m and check the hover:

```bash
cd "$HOME/athrill-hakoniwa"
/usr/local/hakoniwa/bin/hako-cmd start
python3 athrill-target-stm32/examples/ardupilot-hakoniwa/fly.py
```

`fly.py` waits for the EKF (about 100 s with the viewer, once the GPS is used), sets GUIDED, arms, takes off and
prints `PASS` when the x500 holds 2.5 m (within 0.3 m) for the last 10 s of a 40 s hover, counted in the vehicle's
time. Mission Planner or QGroundControl can connect to TCP `127.0.0.1:5760` instead.

What the example sets (`x500-hakoniwa-ardupilot.parm`):
- the x500's PID tuning result for ArduPilot from Hakoniwa Drone PRO (sensor model v2), as flown in ArduPilot SITL
  4.6.3, converted to 4.7 names and units;
- `BRD_IO_ENABLE 0` (no IO co-processor: the FMU outputs are SERVO1 to 8, the motors on SERVO1 to 4 = AUX1 to 4);
- `COMPASS_DEC` for the x500's place with `COMPASS_AUTODEC 0`;
- the checks as in ArduPilot SITL (`ARMING_SKIPCHK -1`, the 4.7 form of SITL's `ARMING_CHECK 0`), no safety switch
  (`BRD_SAFETY_DEFLT 0`) and no RC failsafe (`FS_THR_ENABLE 0`), as the simulation has no RC and no switch.

The board configuration (`device_config.txt`) lets a branch to itself wait like `WFI` (`DEVICE_CONFIG_SPIN_HALT`,
[ardupilot.md](ardupilot.md)): ArduCopter's idle loop is `b .`, and the virtual clock then skips it.

### Pixhawk 6C

The official ArduCopter firmware for the Pixhawk 6C (`Pixhawk6C`, V4.7.2) flies the same x500 on the emulated
Pixhawk 6C (STM32H743), example [examples/ardupilot-v6c-hakoniwa](../examples/ardupilot-v6c-hakoniwa). It uses the
parameters, the F-RAM seed, `load-params.py`, `fly.py` and the airframe of `examples/ardupilot-hakoniwa`. Two things
differ from the Pixhawk 4:
- the CPU runs at 400 MHz (`DEVICE_CPU_FREQ 400`), the clock of ArduPilot's Pixhawk6C build; at 480 MHz its DShot
  frames come out wrong;
- MAVLink is on TELEM1 (UART7), still TCP `127.0.0.1:5760`.

It needs athrill-device `367619f` or later (the SD card's data path started by DCTRL, as ArduPilot's driver does):
the release's `athrill3` and the sensor device of step 3 have it. The firmware:

```bash
cd "$HOME/athrill-hakoniwa"
mkdir -p ardupilot-6c
curl -L -o ardupilot-6c/arducopter.elf https://firmware.ardupilot.org/Copter/stable-4.7.2/Pixhawk6C/arducopter.elf
shasum -a 256 ardupilot-6c/arducopter.elf
```

The SHA-256 of V4.7.2 is `f26a571715c151a7a2edebe722b93a752f0d5ba2b170f58958421955668071fd`.

In the first terminal, the aircraft service as in [A2](#a2-fly). In the second:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
DYLD_LIBRARY_PATH=/usr/local/hakoniwa/lib athrill-target-stm32/examples/ardupilot-v6c-hakoniwa/run.sh \
  ardupilot-6c/arducopter.elf "$ATHRILL3" athrill-device/build-stm32/libhako_sensor_device.dylib
```

The first run writes the x500 parameters as on the Pixhawk 4, on the test vehicle at rest where the x500 starts.
Wait for `ArduCopter on Athrill with Hakoniwa`. In the third:

```bash
cd "$HOME/athrill-hakoniwa"
/usr/local/hakoniwa/bin/hako-cmd start
python3 athrill-target-stm32/examples/ardupilot-hakoniwa/fly.py
```

**Measured** (2026-11-14, Apple M2 Pro, no viewer, interpreter, athrill-device `a25171f` with the SD card change
of its #124):
- Public Hakoniwa Drone v5.0.0, aircraft service: `fly.py` 3/3 PASS, 2.48 to 2.51 m in the last 10 s, RTF 0.46 to
  0.47.
- Drone PRO experimental build, in process: `fly.py` PASS, 2.48 to 2.51 m, RTF 0.55.

The interpreter's RTF is below the Pixhawk 4's: the 6C runs about twice the instructions per second of flight. With
the JIT and tick skip it flies at 0.96 to 1.00 in process ([In process](#in-process)).

## In process

The aircraft can also run inside Athrill: no aircraft service, no `hako-cmd`, one process
([in-process aircraft](https://github.com/hakoniwalab/athrill-device/blob/main/docs/in-process-aircraft.md)). The
firmware, the board and `fly.py` are the same. It is the faster way for one vehicle; no other Hakoniwa asset is the
aircraft. Athrill can still join Hakoniwa as an asset that publishes the pose to a viewer: that is how the Business Pack
Recipe [above](#run-it-with-the-business-pack) draws the x500 in the browser.

Two PX4 on two boards in one `athrill3`, flying two x500 in one world: [docs/two-machines.md](two-machines.md).

**What it needs:**
- the in-process sensor device, `libhako_sensor_device_inproc.dylib` (`.so` on Linux), built from athrill-device
  against the Hakoniwa Drone release of step 2
  ([athrill-device's README](https://github.com/hakoniwalab/athrill-device#build-the-device)):

```bash
cd "$HOME/athrill-hakoniwa"
git -C hakoniwa-drone-core submodule update --init thirdparty/glm
cmake -S athrill-device/board/common -B athrill-device/build-stm32-inproc -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/usr/local/hakoniwa -DATHRILL_ADDRESS_WIDTH=32 -DATHRILL_SOURCE_DIR="$PWD/athrill" \
  -DHAKO_SENSOR_DEVICE_BUILD_INPROC=ON -DHAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
  -DHAKO_PDU_REGISTRY_DIR="$PWD/hakoniwa-core-pro/hakoniwa-pdu-registry"
cmake --build athrill-device/build-stm32-inproc -j
```

- `HAKO_DRONE_ROOT`: the unpacked release (`hakoniwa-drone-core`, with `mac.zip`, or `lnx.zip` on Linux).
- `HAKO_AIRCRAFT_CONFIG_PATH`: the airframe. PX4 flies Hakoniwa Drone's `config/drone/x500-athrill-px4`; ArduPilot
  flies the example's `x500-athrill-ardupilot`.

The first run writes the parameters as with the Hakoniwa link (the test vehicle, no aircraft). `run.sh` then runs
Athrill in the release directory, where the airframe names its model, and keeps MAVLink on TCP `127.0.0.1:5760`.
`ATHRILL_OPTIONS` goes to `athrill3` before the ELF, as in the ArduPilot and DShot examples: the Recipe gives
`--hakoniwa athrill --pdudef ...` there to make Athrill the Hakoniwa asset that publishes the pose.

PX4, in one terminal:

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
HAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
HAKO_AIRCRAFT_CONFIG_PATH="$PWD/hakoniwa-drone-core/config/drone/x500-athrill-px4" \
  athrill-target-stm32/examples/px4-hakoniwa/run.sh \
  px4_fmu-v5_default.elf "$ATHRILL3" athrill-device/build-stm32-inproc/libhako_sensor_device_inproc.dylib
```

In a second, once it prints `PX4 on Athrill with the aircraft in process`:

```bash
cd "$HOME/athrill-hakoniwa"
python3 athrill-target-stm32/examples/px4-hakoniwa/fly.py
```

ArduCopter is the same with `examples/ardupilot-hakoniwa/run.sh`, `arducopter.elf`, the airframe
`athrill-target-stm32/examples/ardupilot-hakoniwa/x500-athrill-ardupilot` and its `fly.py`.

**With the JIT and tick skip:**
- The release's `athrill3` has both built in.
- Give `run.sh` a file with the two lines as a fourth argument, for example `fast.txt`:

```text
DEVICE_CONFIG_STM32_JIT 1
DEVICE_CONFIG_DEVICE_TICK_SKIP 1
```

**Measured** (Apple M2 Pro, no viewer, 2026-11-14, athrill-device 701fd49). The RTF is the one `fly.py` prints:
over the 40 s of vehicle time after the take-off command, climb and hover. Every run held 2.5 m.

| In process | Interpreter (3 runs) | JIT and tick skip (3 runs) |
| --- | ---: | ---: |
| PX4, Pixhawk 4 | 1.80, 1.67, 1.78 | 2.84, 2.76, 2.79 |
| ArduCopter, Pixhawk 4 | 1.18, 1.18, 1.19 | 2.00, 1.99, 1.98 |
| PX4, Pixhawk 6C (`px4-v6c-hakoniwa-dshot`, no stop) | 1.13, 1.12, 1.11 | 1.52, 1.51, 1.47 |
| ArduCopter, Pixhawk 6C | 0.60, 0.61, 0.61 | 0.96, 1.00, 0.97 |

The Pixhawk 4 rows were measured with one IMU. Since 2026-11-15 the Pixhawk 4 board also serves the BMI055, as the
real board does, and the firmware does more work per second of flight. ArduCopter on the Pixhawk 4 with both IMUs
flies at 1.31 with the JIT and tick skip ([ardupilot.md](ardupilot.md#results)); the other rows were not measured
again.

### On Windows

`athrill3.exe` and Hakoniwa Drone's `win.zip` (v5.5.0 or later) run natively on Windows 11, with the aircraft in
process; no WSL2 is needed. The Hakoniwa link is not checked on Windows.

What it needs, side by side in one folder whose path has ASCII letters only and no spaces, commas or colons after
the drive letter:
- `athrill-target-stm32`, and `athrill-device`, `athrill` and `hakoniwa-core-pro` at the revisions of steps 1 and 3;
- `athrill3.exe`: the release's, or your own ([Build Athrill STM32 on Windows](build-windows.md));
- `hakoniwa-drone-core` at the release of versions.txt, with its `win.zip` unpacked into it and its
  `thirdparty/glm` submodule. `mujoco.dll` needs the Microsoft Visual C++ Redistributable (x64);
- `libhako_sensor_device_inproc.dll` in `athrill-device/build-stm32-inproc`, built with Zig as in
  [athrill-device's README](https://github.com/hakoniwalab/athrill-device#in-process-device-on-windows-zig);
- Python 3.12 or later. The checks with `fly.py`, and ArduCopter's first run, need `pymavlink`:
  `py -3 -m pip install pymavlink`. If you install it in a virtual environment, activate that and write `python` for
  `py -3` below: `py -3` can start another Python.

**The SD card image.** By default the launchers write `sd.img`, a sparse 1 GB file, with Python and rename it.
Security software can report that. The options below run without the card. The firmware then reports the missing
card at each start and keeps no flight log; the flight is the same.

PX4, in PowerShell from the folder. `run.py` finds the device, the Drone and the board there:

```powershell
py -3 athrill-target-stm32\examples\px4-hakoniwa\run.py px4_fmu-v5_default.elf `
  --athrill athrill3.exe --no-sd-card --takeoff
```

It takes off by itself. `Arming denied` a few times before that is normal: PX4's estimator is still settling, and
`run.py` asks again. Then type `commander land` in the same window to land, and press Ctrl+C to stop. MAVLink goes to
Hawkeye and QGroundControl over UDP ([its options](../examples/px4-hakoniwa/README.md)).

To check the hover instead, start it like this, and run `fly.py` in a second PowerShell once it prints
`connect to MAVLink TCP`. It prints `PASS` when the x500 holds 2.5 m (within 0.3 m):

```powershell
py -3 athrill-target-stm32\examples\px4-hakoniwa\run.py px4_fmu-v5_default.elf `
  --athrill athrill3.exe --no-sd-card --tcp 5760 --no-real-time `
  --airframe hakoniwa-drone-core\config\drone\x500-athrill-px4
```

```powershell
py -3 athrill-target-stm32\examples\px4-hakoniwa\fly.py
```

ArduCopter, in Git Bash from the folder:

```bash
printf 'DEVICE_CONFIG_STM32_JIT 1\nDEVICE_CONFIG_DEVICE_TICK_SKIP 1\n' > fast.txt
ATHRILL_NO_SD_CARD=1 HAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
HAKO_AIRCRAFT_CONFIG_PATH="$PWD/athrill-target-stm32/examples/ardupilot-hakoniwa/x500-athrill-ardupilot" \
  athrill-target-stm32/examples/ardupilot-hakoniwa/run.sh \
  arducopter.elf athrill3.exe athrill-device/build-stm32-inproc/libhako_sensor_device_inproc.dll fast.txt
```

Once it prints `ArduCopter on Athrill with the aircraft in process`, in a second Git Bash:

```bash
py -3 athrill-target-stm32/examples/ardupilot-hakoniwa/fly.py
```

**Checked** on Windows 11 (2026-12-28, Hakoniwa Drone v5.5.0, JIT and tick skip), following this
section: `fly.py` 3/3 PASS for each. PX4 held 2.49 to 2.70 m at RTF 1.24 to 1.27, ArduCopter 2.48 to 2.51 m at RTF
0.76 to 0.83, slower than real time.

## How it is set up

- **Memory**: ROM 0x08000000 2048 KB, RAM 0x20000000 512 KB (`memory.txt`).
- **Board**: athrill-device's `boards/pixhawk4/pixhawk4-hakoniwa.dtb`. It is the Pixhawk 4 with the sensor device
  as the source of the chips' samples and the sink of the PWM outputs. `run.sh` adds `DEVICE_CONFIG_DEVICE_TREE`
  and the sensor device you give (`DEVICE_CONFIG_DEVICE_PLUGIN_0`) to the configuration of each run.
- **Device configuration**: [examples/px4-hakoniwa/device_config.txt](../examples/px4-hakoniwa/device_config.txt).
  `HAKO_SENSOR_DEVICE_IRQ 1000` keeps the device's own data-ready interrupt away from the STM32's NVIC: the
  chips raise their own. The F-RAM and SD card files are their own, not the SIH ones (the SD card keeps a
  parameter backup that PX4 loads when the F-RAM is empty).
- **First boot**: [first-boot-config.txt](../examples/px4-hakoniwa/first-boot-config.txt) gives a vehicle at
  rest every 4 ms (`HAKO_SENSOR_DEVICE_TEST_PERIOD 4000`), without Hakoniwa, and NSH runs the parameter script
  from the SD card. The test vehicle (`HAKO_SENSOR_DEVICE_TEST_*`) is where the Hakoniwa Drone x500 starts:
  the position of its airframe (`simulation.location`, plus the 0.21 m of the vehicle's origin above the
  ground), and the pressure, temperature and magnetic field Hakoniwa Drone gives there. PX4 stores a barometer
  offset and the magnetic declination at this boot. With another place, the first flight in Hakoniwa held
  2.72 m instead of 2.5 m. For another airframe or place, change these lines. It runs as a script: pasted into the console, more than its 600-byte receive buffer arrives
  while NSH is still busy with the first commands, and the rest is lost (no flow control on the console, as on
  the board). `put-sd-file.py` writes the script into the blank SD card image, the same byte for byte on every
  host.
- **Parameters**: the airframe x500 v2 with the parameters of Hakoniwa Drone's x500, the motors on AUX1 to AUX4,
  and the calibration IDs of the emulated chips (`listener sensor_accel` etc.): ICM-20689 on SPI1 3932170, BMI055 on SPI1 4259850 (accelerometer) and 4325386 (gyroscope),
  IST8310 on I2C3 396825.

**Take-off over MAVLink:** the altitude of `MAV_CMD_NAV_TAKEOFF` is above mean
sea level. Give the home altitude plus the height to climb: 2.5 alone makes PX4
answer "Already higher than takeoff altitude" and stay on the ground.
QGroundControl does this for you.

**At rest, "MAG #0 failed: STALE!"** can appear: the magnetometer noise of the
airframe is below the IST8310's resolution, so the readings of a vehicle at rest
do not change. It does not stop the arming or the take-off.

## Results

2026-11-08, after the boards moved to their Devicetree (`run.sh` loads `pixhawk4-hakoniwa.dtb` and the sensor
device as its plugin), macOS (Apple M2 Pro), Hakoniwa Drone v5.0.0, athrill3 from main with athrill-device main,
no viewer, from no `fram.bin` and `sd.img`:
- **PX4** (the ELF of release v0.1.1): first boot 18 s, then `fly.py` 3/3 PASS, 2.49 to 2.52 m in the last 10 s,
  RTF 1.61 to 1.65.
- **ArduPilot** (V4.7.2): the parameter write 63 s, then `fly.py` 3/3 PASS, 2.48 to 2.52 m in the last 10 s,
  RTF 0.99 to 1.09.

2026-11-05, **ArduPilot** (the steps of [ArduPilot](#ardupilot)), macOS (Apple M2 Pro), released Hakoniwa Drone
v5.0.0 `mac.zip`, athrill3 from main, the sensor device from athrill-device main: from no `fram.bin` and `sd.img`,
the parameter write took 96 s (97 of 97 set and read back). Then `fly.py` passed three times in a row with the MuJoCo
viewer at real time: EKF ready, GUIDED take-off, 2.48 to 2.52 m in the last 10 s. Without the viewer: PASS, **RTF
1.15**.

2026-11-05, after the sensor device reports Athrill's own time to Hakoniwa (athrill-device #3: before, it reported
the HIL time, so the lockstep was paced by the data exchange only), macOS (Apple M2 Pro), released Hakoniwa Drone
v5.0.0 `mac.zip` and this release's `athrill3` and ELF: `fly.py` 3/3 PASS, 2.48 to 2.50 m with the MuJoCo viewer at
real time, the first boot (15 s) included. Without the viewer the whole system runs at **RTF 1.85 to 1.86** while
hovering (`fly.py` prints it, in the vehicle's time over the wall time of the hold).

2026-11-05, macOS (Apple M2 Pro), the steps above with:
- athrill3 built from this branch with Athrill v3.0.0, the PX4 ELF of release v0.1.1 (the same PX4 v1.17.0 build);
- the sensor device built as in step 3, against the core of step 1 (`ed26571`);
- in place of `mac.zip` (Hakoniwa Drone v5.0.0 was not released yet), Hakoniwa Drone PRO built from the same
  v5.0.0 code, run with the libraries of that core.

Starting from no `fram.bin` and `sd.img`, the first boot took 17 s. Then `fly.py` passed three times in a row,
with the MuJoCo viewer at real time: 2.48 to 2.50 m in the last 10 s, the first flight included. The parameters
read over MAVLink at the 2nd and 3rd boots were identical. Ctrl+C stops Athrill and the aircraft service.

2026-11-05, Linux (WSL2, Ubuntu 24.04), the steps above with the released Hakoniwa Drone v5.0.0 `lnx.zip` and this
release's `athrill3` and ELF: first boot 52 s; `fly.py` 3/3 PASS, 2.35 to 2.48 m in the last 10 s, MuJoCo viewer at
real time. Ctrl+C stops Athrill and the aircraft service.

2026-11-04, Hakoniwa Drone PRO (no viewer): RTF 1.48 for the whole system while hovering (Athrill 91 % of a
core, Hakoniwa Drone 111 %); PX4 SIH alone runs at 1.94 (`docs/sih.md`): here the chips' drivers run (IMU data
ready at 8 kHz with SPI DMA) and the lockstep waits for Hakoniwa Drone's physics. The first flight on a
parameter set just written then held 2.31 m: the test vehicle of the first boot was elsewhere (fixed in
athrill-device since, and given by `first-boot-config.txt`).
