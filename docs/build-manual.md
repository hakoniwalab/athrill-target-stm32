# Build from source, without the Business Pack

For the Business Pack Recipe, see [macOS](build-macos.md), [Linux](build-linux.md) or [Windows](build-windows.md).
These CMake and CTest steps are for macOS and Linux. Install Git, CMake, a C/C++ compiler, Python 3,
`pkg-config` and the libyaml development files (`yaml-0.1`).

The default build uses this target and three sibling checkouts. Use the pins in [versions.txt](../versions.txt).
CI uses system libyaml. The release build also checks out sljit and libyaml.

```sh
git clone https://github.com/hakoniwalab/athrill-target-stm32.git
. athrill-target-stm32/tools/versions.sh
git clone https://github.com/toppers/athrill.git
git -C athrill checkout -q "$ATHRILL_COMMIT"
git clone https://github.com/hakoniwalab/athrill-arm-common.git
git -C athrill-arm-common checkout -q "$ATHRILL_ARM_COMMON_COMMIT"
git clone https://github.com/hakoniwalab/athrill-device.git
git -C athrill-device checkout -q "$ATHRILL_DEVICE_COMMIT"
cd athrill-target-stm32

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build -N
ctest --test-dir build --output-on-failure
```

A bare-metal smoke test, with the configuration the build writes (`test/hello/device_config.txt` and the
Pixhawk 4 Devicetree, for its USART3):

```sh
./build/athrill3 -c1 -m test/hello/memory.txt -d build/test-hello-config.txt -t 100000 test/hello/hello.elf
```

It prints `Hello, Athrill STM32!` and stops at its clock limit (`EXIT for timeout(100000).`, exit status 1).

## Console tests and multiple machines

Build a separate directory for the [multi-instance tests](verification.md#console-tests-and-final-state):

```sh
cmake -S . -B build-multi -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_MULTI_INSTANCE=ON
cmake --build build-multi --parallel
ctest --test-dir build-multi -R '^test-file-' --output-on-failure
```

CTest sets `STM32_DEVICE_CONFIG` to the Pixhawk 4 configuration. `test-file-console` runs
`test/console/console.test` three times and compares the records. The firmware prints `READY` and
echoes `AB` as `<A><B>` on USART3.

`test-file-copies` (macOS and Linux) runs `test/console/copies.test`, whose two tests continue from one start. Each has
to give the record it gives alone, and killing one of them must not disturb the other.

For [two PX4 boards](two-machines.md), use the multi-instance option with the features needed by the example.
Add `-DATHRILL_BUILD_CPU_MODULE=ON` to build `athrill-cpu-stm32.so` for another host. Use `--machine --cpu`
to load a CPU module built with the same core.

For [PX4 and Raspberry Pi OS on CAN](../examples/px4-raspberry-pi-can), add `-DATHRILL_DEVICE_BUILD_BUS=ON`
to the multi-instance STM32 host. Build the Armv8-A CPU module with the same core and both multi-instance
and CPU module options. The example needs `dtc`, the PX4 ELF and an unpacked 64-bit Raspberry Pi OS image.
Use `--seed 1` to compare two runs.

## JIT and tick skip

The JIT needs the sibling sljit checkout. Enable device tick skipping separately.
From `athrill-target-stm32` in the same shell:

```sh
git clone https://github.com/zherczeg/sljit.git ../sljit
git -C ../sljit checkout -q "$SLJIT_COMMIT"
```

```sh
cmake -S . -B build-fast -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON
cmake --build build-fast --parallel
```

To link libyaml statically as in the release, also check out the pinned source and add
`-DATHRILL_DEVICE_YAML_SOURCE_DIR=../libyaml` to the CMake configure command:

```sh
git clone https://github.com/yaml/libyaml.git ../libyaml
git -C ../libyaml checkout -q "$(awk '$1 == "libyaml" { print $2 }' versions.txt)"
```

`build-fast/athrill3`, like the release's `athrill3`, then runs with both when the run's device configuration has these
two lines:

```text
DEVICE_CONFIG_STM32_JIT 1
DEVICE_CONFIG_DEVICE_TICK_SKIP 1
```

## Build PX4

Build the stock Pixhawk 4 target with PX4's build image:

```sh
cd ..
git clone --branch v1.17.0 --depth 1 https://github.com/PX4/PX4-Autopilot.git PX4
docker run --rm -v "$PWD/PX4:/src" -w /src px4io/px4-dev:v1.17.0-beta1 make px4_fmu-v5_default
```

Athrill loads the **ELF** (it needs the symbols), not the `.px4` upload file, and starts PX4 at `0x08008000`, past
the bootloader. See [Verification](verification.md) for the tested firmware revisions.
