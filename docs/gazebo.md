# PX4 on the emulated Pixhawk 4 with Gazebo physics

The stock PX4 firmware for the Pixhawk 4 (`px4_fmu-v5_default.elf`, PX4 v1.17.0, the same ELF as this repository's
release) runs on this target's emulated STM32F765, and its vehicle is PX4's own Gazebo x500. Gazebo (gz-sim 10) runs
inside the Athrill process: Athrill steps it one physics step at a time in its virtual time, so the firmware, the
emulated chips and the physics advance together and nothing waits on a wall clock or a network message.

```text
athrill3 process (one thread)
  PX4 v1.17.0 px4_fmu-v5 (unchanged ELF)
    | SPI / I2C / UART / PWM registers
  Pixhawk 4 board models of this target and athrill-device
    (BMI055, MS5611, IST8310, u-blox GNSS, timers)
    | chip values                     ^ motor commands (PWM 1000-2000 us -> 0..1)
  athrill-device sensor host: per-chip mount, noise and random stream
    ^ the x500's true motion          | rotor speeds
  athrill-device Gazebo link: gz::sim::Server, RunOnce(false) per 500 us step
    (the x500's Actuators component in, its base link's state from the ECM out; no gz-transport, no ROS)
```

## What it shows

- **Unchanged firmware, Gazebo's vehicle.** PX4's own drivers read the emulated chips, as on the board; PX4's
  `MulticopterMotorModel` turns the PWM outputs into the x500's rotor speeds, as in PX4's Gazebo SITL
  (`150 + 850 u` rad/s, `SIM_GZ_EC_MIN/MAX` of `4001_gz_x500`).
- **One clock.** Each sample of the sensor device is one Gazebo step. The flight does not depend on how fast the
  host is: a slower host takes longer in wall time and flies the same flight.
- **Faster than real time.** On an Apple M2 Pro the hover runs at about 1.7 to 2.2 times real time with this
  repository's JIT and tick skip (Gazebo's step is about 60 us of the 500 us it simulates).

The board is a light Pixhawk 4: the ICM-20689 is left out (PX4 probes it and finds nothing), so the BMI055 at the
2 kHz PX4 programs is the only IMU and a 500 us physics step serves every chip. Its Devicetree is made by `dtc` from
athrill-device's `pixhawk4-hakoniwa.dtb` and an overlay.

## Run it

Two ways:

- **With QGroundControl and a 3D view in the browser** (below): a
  [Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack) Recipe,
  `athrill-pixhawk-px4-gazebo-x500-viewer`. This is the way to start.
- **Headless, with this repository's release `athrill3`**: athrill-device's
  [`board/gazebo/README.md`](https://github.com/hakoniwalab/athrill-device/blob/main/board/gazebo/README.md). It
  builds only the sensor device, takes this repository's v0.5.0 release `athrill3` and PX4 ELF, and checks a take-off
  to 2.5 m and a hover with `examples/px4-hakoniwa/fly.py`. QGroundControl can fly it too (a TCP link to
  `127.0.0.1:5760`), but nothing draws the vehicle.

### With QGroundControl and a 3D view

The Recipe fetches and builds everything inside the Business Pack workspace and installs nothing outside it. The
parts of this flight are at pinned commits (this repository, athrill-device, Athrill, PX4's Gazebo models, the
sensor adapters, the pacer, the web bridge's configuration and the viewer). The Hakoniwa core, the PDU tools and the
web bridge program are the workspace's Foundation, built from their repositories' default branches. It builds its own `athrill3`, with Hakoniwa, JIT and tick skip: the
release `athrill3` has no Hakoniwa link.

| | Needed |
| --- | --- |
| Computer | Apple silicon Mac (macOS 14 or later), or Windows 11 with WSL2 (Ubuntu 24.04, x86_64) |
| Tools | Python 3.12 or later (3.14 recommended), CMake, a C/C++ compiler (Xcode Command Line Tools on the Mac, `build-essential` on Ubuntu), git, curl, [pixi](https://pixi.sh) (it installs gz-sim 10 and its libraries into the workspace), a browser |
| To fly | [QGroundControl](https://qgroundcontrol.com) |

Not needed: a flight controller, a GPU, `sudo`, a Gazebo installation, Docker or ROS.

If you do not have pixi yet, install it (it goes into `~/.pixi/bin`, without `sudo`) and put it on the `PATH` of the
terminal you use:

```bash
curl -fsSL https://pixi.sh/install.sh | sh
export PATH="$HOME/.pixi/bin:$PATH"
pixi --version
```

The installer also adds `~/.pixi/bin` to your shell's start-up file, so new terminals find it.

**Set up**, in an empty directory:

```bash
git clone https://github.com/hakoniwalab/hakoniwa-business-pack.git
cd hakoniwa-business-pack
python3 tools/recipe/athrill_pixhawk.py configure px4-gazebo
python3 tools/recipe/athrill_pixhawk.py fetch px4-gazebo
python3 tools/recipe/athrill_pixhawk.py build px4-gazebo
python3 tools/recipe/athrill_pixhawk.py prepare px4-gazebo
```

- `configure` builds the Business Pack Foundation (the Hakoniwa core) and clones the parts next to
  `hakoniwa-business-pack`.
- `fetch` downloads this repository's PX4 ELF (v0.5.0 release) and checks its SHA-256.
- `build` makes the pixi environment with gz-sim, then builds `athrill3` and the Gazebo sensor device.
- `prepare` boots PX4 once to store the x500's parameters (a minute or two).

From an empty directory this took about 9 minutes on an Apple M2 Pro (`configure` 6.7 minutes, most of it the first
Foundation build; `fetch` 10 s; `build` 33 s; `prepare` 72 s) and 3.2 GB of disk. On WSL2 (Ubuntu 24.04 on an
x86_64 PC) it took 10 to 15 minutes (`configure` 535 to 793 s, the Foundation build varies; `build` 45 to 103 s;
`prepare` 34 s) and 3.9 GB.

**Fly.** Three terminals, all in `hakoniwa-business-pack`:

1. Start it. Athrill, PX4, Gazebo, the pacer, the web bridge and the viewer start in the background, and the command
   prints where to look:

   ```bash
   python3 tools/recipe/athrill_pixhawk.py start px4-gazebo
   ```

2. Follow PX4's console and the x500's state: a `GZ` line every 0.1 s of simulation time with the time, position
   (x north, y west, z up, m), velocity, attitude and rotor speeds:

   ```bash
   tail -f work/recipes/athrill-pixhawk-px4-gazebo-x500-viewer/logs/athrill.out
   ```

3. Follow the speed (below):

   ```bash
   tail -f work/recipes/athrill-pixhawk-px4-gazebo-x500-viewer/logs/pacer.out
   ```

Then:

- **Browser:** open the viewer address that `start` printed
  (`http://127.0.0.1:8000/index.html?viewerConfigPath=/config/viewer-config-disturb-x500.json`) and press
  **Connect**. The x500 stands on the ground.
- **QGroundControl:** in Application Settings, Comm Links, add a TCP link to `127.0.0.1` port `5760` and connect.
  When PX4 is ready, take off, then send it to points on the map. The browser and the `GZ` lines follow the flight.
- **Hawkeye, next to the browser (optional):** start with `start px4-gazebo --udp`, then run `hawkeye -origin 47.641468 -122.140165 121.3`. Hawkeye and
  QGroundControl connect by themselves over UDP, so the TCP link is not used. See
  [Watch in Hawkeye, next to the browser](hakoniwa.md#watch-in-hawkeye-next-to-the-browser).

Stop everything with:

```bash
python3 tools/recipe/athrill_pixhawk.py stop px4-gazebo
```

The run's files stay in `work/recipes/athrill-pixhawk-px4-gazebo-x500-viewer`: `logs/`, the PX4 parameters and SD
card, and Gazebo's own log of the world (`gz-log/`, for playback in Gazebo).

`logs/web_bridge.err` shows `[monitor][error] runtime init failed: mux open error=8`: the web bridge's on-demand
monitor has no configuration in this Recipe. The 3D view does not use it.

**On WSL2**, run every command in the Ubuntu terminal. The WSL2 doc test checked the viewer address with `curl` and
flew with athrill-target-stm32's `fly.py` inside Ubuntu; a browser and QGroundControl on the Windows side, reaching
`127.0.0.1:8000` and `127.0.0.1:5760` through WSL2, are not yet checked.

### How fast it runs

The pacer prints a line every 2 s of wall time:

```text
[pacer] wall=58.2s sim=58.3s rtf=1.001 idle=100%
```

- `rtf` is the simulation time over the wall time since the start, so `1.000` is real time.
- `idle` is the share of the last 2 s the pacer spent waiting for the wall clock. A high `idle` means the simulation
  could run faster and the pacer holds it back to real time; near `0%` with `rtf` below 1 means the simulation is the
  limit.

Measured on an Apple M2 Pro, with PX4 waiting on the ground (simulation time over 20 s of wall time, three runs
each):

| Run | Times real time |
| --- | --- |
| Headless (athrill-device's procedure, no Hakoniwa) | 1.7 to 2.2 |
| This Recipe | 1.00 (the pacer's limit; `idle` about 100%) |
| This Recipe without the pacer | 1.70 to 1.80 |
| This Recipe with the web bridge sleeping on the wall clock (without `--disable-real-sleep`) | 0.80 to 0.81 |

So Hakoniwa costs about a tenth of the speed, and the Recipe keeps the flight at real time for QGroundControl. A
take-off and hover in the Recipe flew at 1.00 times real time and held 2.47 to 2.49 m for 2.5 m.

On the WSL2 PC of the doc test (take-off and hover with `fly.py`, one run each), the headless run went 0.93 times
real time and the Recipe 0.64, with the pacer's `idle` at 0 to 1%: that PC flies the Recipe below real time, and
the flight still holds 2.49 to 2.51 m. Where the Recipe's extra third goes on WSL2 is not yet known (on the Mac it
is a tenth).

### How the Recipe keeps time

Athrill owns the Hakoniwa conductor with a 10 ms step (`--delta-usec 10000`) and a 100 ms max_delay
(`--max-delay-usec 100000`), and every asset steps 10 ms: Athrill (it synchronises each time it reaches the world
time), the real-time pacer (hakoniwa-urban-mobility's, which keeps the run at most real time) and the web bridge
(`--delta-time-step-usec 10000 --disable-real-sleep`). Each asset runs on its own time: Athrill on its virtual
clock, with Gazebo inside it stepping 500 us at a time on that clock; the pacer on the wall clock; the bridge in its
10 ms steps. The conductor only keeps every asset within max_delay of the world time, so these steps set how often
the processes meet, not the physics: Athrill merely pauses its CPU at a world-time boundary, between two samples,
and the flight is the same with any step.

Only the pacer sleeps on the wall clock. The web bridge sleeps 10 ms of real time after each of its steps unless it
is started with `--disable-real-sleep`; that sleep alone held the run to 0.8 times real time.

### The run kit

The run kit, `board/gazebo/examples/px4-x500/run.sh` of athrill-device, takes these settings:

| Setting | Meaning |
| --- | --- |
| `MAVLINK_TCP_PORT` | PX4's TELEM1 MAVLink on this TCP port (default 5760), for QGroundControl or a script |
| `MAVLINK_TCP_PORT2` | also TELEM2 on this TCP port, for a second client at the same time (an Athrill UART takes one client); not yet working: a client gets the heartbeat but no home position |
| `HAKO_GZ_STATE_LOG` | a text line of the x500's state (time, position, velocity, attitude, rotor speeds) every 0.1 s of simulation time, to this file or `-` for standard output; `tail -f` follows the flight |
| `HAKO_GZ_LOG_RECORD_PATH` | Gazebo's own log of the world (gz-sim LogRecord), for playback in Gazebo |
| `ATHRILL_OPTIONS` | options for `athrill3`, e.g. `--hakoniwa athrill --pdudef ...` for a Hakoniwa viewer |

## Limits

- **Sensor noise.** The chips' noise comes from the sensor host's `airsim` adapters with data-sheet values, not yet
  from Gazebo's own noise models (gz-sensors).
- **No rotor vibration.** Gazebo has no rotor vibration model, so the IMU sees none.
- **No Gazebo sensors, rendering or scene broadcaster in the loop.** Gazebo's sensor systems publish over
  gz-transport and its scene broadcaster runs in every step (it makes a 500 us step about five times slower), so
  neither is used; the viewer is the Hakoniwa one.
- **Platforms.** Flown on macOS arm64 and on WSL2 (Ubuntu 24.04, x86_64); Linux outside WSL2 and Windows without
  WSL2 are not tried.
- **Repeatability** of whole runs (the same ULog bit for bit, as PX4 SIH gives, [verification.md](verification.md))
  is not yet checked with Gazebo.
