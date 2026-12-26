# Two PX4 in one athrill3

One `athrill3` process can run several boards at once. Each board is a **machine**: its own CPU, memory, devices and
JIT. This page flies two PX4, each on its own emulated Pixhawk 4, as two x500 in one Hakoniwa Drone world, and watches
both in QGroundControl and Hawkeye.

- The firmware is the same `px4_fmu-v5_default.elf` for both machines; nothing is rebuilt for it.
- The two aircraft share one physics world. Physics advances once every machine has given its motor commands for the
  step, and the commands are applied in aircraft order.
- With fixed sensor-noise seeds a run repeats exactly: the same sensor values, motor commands, and final F-RAM and SD
  card contents on every run. The example sets the seeds.

## What it needs

Everything of [In process](hakoniwa.md#in-process) (the Hakoniwa Drone release and the in-process sensor device,
`libhako_sensor_device_inproc`), and an `athrill3` built with the multi-instance option. **The released `athrill3` is
built without it**: build by hand ([docs/build-manual.md](build-manual.md), with the checkouts side by side) and
add `-DATHRILL_ENABLE_MULTI_INSTANCE=ON`:

```bash
cd "$HOME/athrill-hakoniwa"
cmake -S athrill-target-stm32 -B athrill-target-stm32/build-multi -DCMAKE_BUILD_TYPE=Release \
  -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON -DATHRILL_ENABLE_MULTI_INSTANCE=ON
cmake --build athrill-target-stm32/build-multi --parallel
```

A build without the option answers `--machine` with one line that names the option, and is otherwise unchanged.

## Run it

```bash
cd "$HOME/athrill-hakoniwa"
HAKO_DRONE_ROOT="$PWD/hakoniwa-drone-core" \
  athrill-target-stm32/examples/px4-two-machines/run.sh \
  px4_fmu-v5_default.elf athrill-target-stm32/build-multi/athrill3 \
  athrill-device/build-stm32-inproc/libhako_sensor_device_inproc.dylib
```

The first run takes a few minutes: it boots each machine once to store the x500 parameters in that machine's F-RAM.
When it prints `two PX4 on Athrill, two x500 in one world`, both are running at real time. Stop with Ctrl+C: both
machines stop and `athrill3` exits with status 0.

**Watch and fly:**

```bash
hawkeye -n 2 -origin 47.641468 -122.140165 121.3
```

- Hawkeye shows both aircraft. `-origin` is where the x500 stands; without it Hawkeye draws around a far default
  origin and the paths come out in steps.
- QGroundControl finds both on UDP 14550 without any setting, as Vehicle 1 and Vehicle 2. Choose the vehicle at the
  top of the window, then take off as usual.
- Open each machine's NuttX console in its own terminal with `athrill-console --port <port> --machine-id <n>`.
  Use the `athrill-console` built next to `athrill3`. Both consoles share port 4560 by default. Set
  `ATHRILL_CONSOLE_PORT` when running the example to use another port.

```bash
athrill-target-stm32/build-multi/athrill-console --port 4560 --machine-id 0
```

```bash
athrill-target-stm32/build-multi/athrill-console --port 4560 --machine-id 1
```

Every key goes to the machine as typed, Ctrl-C, Ctrl-Z and arrow keys included, so Ctrl-C does not quit the console.
Press Ctrl-] then q to leave it. Press Ctrl-] twice to send one Ctrl-] to the machine. Close and open either console
again while the machines run. The last 64 KiB of output while nobody is connected is kept and shown on connect.
`--console-log` keeps a full copy in a file.

## How it is set up

The command line names each machine after `--machine`, with the same options as a single run:

```text
athrill3 --console-port 4560 --machine -c1 -m memory.txt -d m0/device_config.txt --console-log m0/console.txt --log m0/log.txt px4_fmu-v5_default.elf \
         --machine -c1 -m memory.txt -d m1/device_config.txt --console-log m1/console.txt --log m1/log.txt px4_fmu-v5_default.elf
```

- The machines are numbered in the order given, from 0. That number is the **machine index**.
- `-m`, `-d`, `-c`, `-t`, `-b` mean what they mean in a single run. Without `-t` a machine runs until it is stopped.
- `--console-log <file>` copies that machine's console output to a file. `--log <file>` redirects its diagnostic messages.
- `--console-port <port>` is process-wide and comes before the first `--machine`. It listens on 127.0.0.1 only.
- Each machine can select `--console stdio` or `--console tcp`. The default with a console port is `tcp`. At most one
  machine can use `stdio`. Its console uses the terminal until a client attaches and returns to the terminal on detach.
  While the client is attached, keys from the terminal are dropped. Without a console port, all machines write to
  standard output by default, and none receives keyboard input unless `--console stdio` is given.
- `nc 127.0.0.1 4560` also works. Send `machine <n>` followed by a newline first. The terminal is not in raw mode.
- The interactive debugger (`-i`, `-r`, `-g`), `-p` and the Hakoniwa asset options are for a single run and are
  refused after `--machine`.
- If one machine cannot be created, none runs, and the message names the machine.
- The exit status is the first non-zero status of the machines, in order.

Each machine has its own configuration file, F-RAM and SD card. What tells the two apart:

| | Machine 0 | Machine 1 | Where |
| --- | --- | --- | --- |
| MAVLink system id | 1 | 2 | PX4 parameter `MAV_SYS_ID`, stored in each F-RAM by the first run |
| MAVLink to Hawkeye | UDP 19410 | UDP 19411 | `DEVICE_CONFIG_STM32_UART2_UDP_PEER_1 127.0.0.1@<port>` |
| MAVLink to QGroundControl | UDP 14550 | UDP 14550 | `DEVICE_CONFIG_STM32_UART2_UDP_PEER_2 127.0.0.1@14550` |
| Console | TCP 4560, machine 0 | TCP 4560, machine 1 | `--console-port 4560` (one port, machine selected by index) |
| Aircraft | 0 | 1 | the machine index |
| Start position | origin | 5 m east | `work/airframe/drone_config_<i>.json` |

- **Ports a machine listens on** (`..._TCP_PORT`) are the configured number plus the machine index, so the same line
  can stay in both files. **Peers a machine sends to** are used as written.
- **The airframe** is a directory, `HAKO_AIRCRAFT_CONFIG_PATH`, with one `drone_config_<i>.json` per aircraft and one
  model that holds them all. `airframes.py` makes it from the release's single x500 and gives each aircraft a fixed
  `simulation.randomSeed`.
- **Real time**: `DEBUG_FUNC_REAL_TIME 1` in both files paces the run for the ground stations. Without it the two
  machines run as fast as the host allows.

## Beside another CPU

This needs an Athrill core with [toppers/athrill#121](https://github.com/toppers/athrill/pull/121), which is newer than
the one in `versions.txt`.

`-DATHRILL_BUILD_CPU_MODULE=ON` with the multi-instance option also builds `athrill-cpu-stm32.so`. With
`--machine --cpu athrill-cpu-stm32.so`, the `athrill3` of another target runs these boards beside its own machines, in
one process. In the same way this `athrill3` takes the CPU module of another target, such as an Armv8-A computer with
Linux ([docs/multi-instance.md](https://github.com/toppers/athrill/blob/master/docs/multi-instance.md) in the core).

## Limits

- The machines share the aircraft world and nothing else.
- The aircraft meet only at their centre box and landing-gear feet in the model: arms and propellers pass through
  each other.
- The Hakoniwa link with a separate aircraft service, the debugger, and the external device mechanism are for a
  single machine.
- Checked on macOS and Linux. Not checked on Windows.
