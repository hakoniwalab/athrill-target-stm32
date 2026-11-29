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

Two ways, both from [athrill-device](https://github.com/hakoniwalab/athrill-device):

- **Headless, with this repository's release `athrill3`.** athrill-device's
  [`board/gazebo/README.md`](https://github.com/hakoniwalab/athrill-device/blob/main/board/gazebo/README.md)
  is the procedure on macOS arm64: the pinned sources, the Gazebo libraries with pixi, the sensor device, this
  repository's v0.5.0 release `athrill3` and PX4 ELF, then a take-off to 2.5 m and a hover checked by
  `examples/px4-hakoniwa/fly.py`. QGroundControl can fly it instead: add a TCP link to `127.0.0.1:5760`.
- **With QGroundControl and a 3D view in the browser.** The
  [Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack) Recipe
  `athrill-pixhawk-px4-gazebo-x500-viewer` builds `athrill3` with Hakoniwa (this repository's main, JIT and tick
  skip, against the Business Pack's Hakoniwa core) and the sensor device, then runs Athrill as the Hakoniwa asset:
  the sensor device publishes the x500's pose, the Hakoniwa web bridge streams it, and hakoniwa-threejs-drone draws
  it, while QGroundControl flies PX4 over TCP. The release `athrill3` has no Hakoniwa link, so this way builds its own.

In the Recipe, Athrill owns the Hakoniwa conductor with a 10 ms step (`--delta-usec 10000`) and a 100 ms max_delay
(`--max-delay-usec 100000`), and every asset steps 10 ms: Athrill (it synchronises each time it reaches the world
time), the real-time pacer (hakoniwa-urban-mobility's, which keeps the run at most real time) and the web bridge
(`--delta-time-step-usec 10000 --disable-real-sleep`). Each asset runs on its own time: Athrill on its virtual clock, with Gazebo inside
it stepping 500 us at a time on that clock; the pacer on the wall clock; the bridge in its 10 ms steps. The conductor
only keeps every asset within max_delay of the world time, so these steps set how often the processes meet, not the
physics: Athrill merely pauses its CPU at a world-time boundary, between two samples, and the flight is the same
with any step.

Only the pacer sleeps on the wall clock. The web bridge sleeps 10 ms of real time after each of its steps unless it
is started with `--disable-real-sleep`, and that sleep alone held the run to 0.80 to 0.81 times real time. Without
it the Recipe runs at real time (1.00, the pacer's limit); without the pacer as well, at 1.70 to 1.80 times real
time, against 1.7 to 2.2 headless, so Hakoniwa costs about a tenth (Apple M2 Pro, PX4 waiting on the ground, three
runs each). A take-off and hover in the Recipe with these settings flew at 1.00 times real time and held 2.47 to
2.49 m for 2.5 m.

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
- **macOS arm64** is the only platform flown so far.
- **Repeatability** of whole runs (the same ULog bit for bit, as PX4 SIH gives, [verification.md](verification.md))
  is not yet checked with Gazebo.
