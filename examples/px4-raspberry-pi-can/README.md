# PX4 and Raspberry Pi OS on one CAN bus

PX4 on an emulated Pixhawk 4 or Pixhawk 6X and Raspberry Pi OS on an emulated Raspberry Pi Zero 2 W with an MCP2515, on one
CAN bus at 1 Mbit/s, in one `athrill3` process. PX4 sends its DroneCAN frames. Linux reads them with SocketCAN and sends
NodeStatus as node 50.

You need `dtc` and Python 3, and:

- libyaml, for the build of athrill-device: `brew install libyaml` on macOS, `apt install libyaml-dev` on Ubuntu
- the ELF of PX4 for the board, from [the releases](https://github.com/hakoniwalab/athrill-target-stm32/releases) of this
  repository: `px4_fmu-v5_default.elf` (v1.1.1) or `px4_fmu-v6x_default.elf` (px4-v1.17.0-fmu-v6x)
- the image of [Raspberry Pi OS Lite, 64 bit](https://www.raspberrypi.com/software/operating-systems/), unpacked with
  `xz -dk`. The test works on a copy, which takes 3 GB at most.

Build `athrill3` with its bus module, and the CPU module of the Raspberry Pi. In an empty directory:

```sh
git clone https://github.com/toppers/athrill.git
git clone https://github.com/hakoniwalab/athrill-arm-common.git
git clone https://github.com/hakoniwalab/athrill-device.git
git clone https://github.com/hakoniwalab/athrill-target-stm32.git
git clone https://github.com/hakoniwalab/athrill-target-armv8a.git
git clone https://github.com/zherczeg/sljit.git
git -C sljit checkout 23d64b7
cmake -S athrill-target-armv8a -B athrill-target-armv8a/build -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON \
  -DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_BUILD_CPU_MODULE=ON
cmake --build athrill-target-armv8a/build -j4
cd athrill-target-stm32
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON \
  -DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_DEVICE_BUILD_BUS=ON
cmake --build build -j4
```

Athrill-device needs CAN on the bus: `main`, as above, and the commit in `versions.txt` have it.

Tried with PX4 v1.17.0 and `2026-12-24-raspios-trixie-arm64-lite.img` on x86-64 Linux. A run takes two to three minutes.

```sh
examples/px4-raspberry-pi-can/run.py --board pixhawk4 --px4 px4_fmu-v5_default.elf --os raspios-lite-arm64.img \
  --build build --cpu ../athrill-target-armv8a/build/athrill-cpu-armv8a.so
```

It prints `passed` when Linux received every NodeStatus of PX4 in order, PX4 lists node 50 as OK and operational, and the bus
lost no frame. The consoles are in `work/px4/console` and `work/linux/console`.

Two runs are not equal: the start of Linux gets new random numbers each time. With `--seed 1` they come from that number.
The test then runs both machines twice from the same state, and it also fails when a console or a count of the bus differs.
