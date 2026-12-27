# Build from source, without the Business Pack

The supported way to build `athrill3` is the Business Pack Recipe: [macOS](build-macos.md), [Linux](build-linux.md),
[Windows](build-windows.md). This page is for development and CI on macOS and Linux: it builds straight from five
checkouts with CMake and runs the whole test suite (`ctest`), which the Recipe does not.

Place five repositories side by side, at the commits of [versions.txt](../versions.txt) (the ones the release and the
CI build from):

```sh
git clone https://github.com/hakoniwalab/athrill-target-stm32.git
. athrill-target-stm32/tools/versions.sh
git clone https://github.com/toppers/athrill.git
git -C athrill checkout -q "$ATHRILL_COMMIT"
git clone https://github.com/hakoniwalab/athrill-arm-common.git
git -C athrill-arm-common checkout -q "$ATHRILL_ARM_COMMON_COMMIT"
git clone https://github.com/hakoniwalab/athrill-device.git
git -C athrill-device checkout -q "$ATHRILL_DEVICE_COMMIT"
git clone https://github.com/zherczeg/sljit.git
git -C sljit checkout -q "$SLJIT_COMMIT"
cd athrill-target-stm32

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
(cd build && ctest --output-on-failure)
```

A bare-metal smoke test, with the configuration the build writes (`test/hello/device_config.txt` and the
Pixhawk 4 Devicetree, for its USART3):

```sh
./build/athrill3 -c1 -m test/hello/memory.txt -d build/test-hello-config.txt -t 100000 test/hello/hello.elf
```

It prints `Hello, Athrill STM32!` and stops at its clock limit (`EXIT for timeout(100000).`, exit status 1).

With `ATHRILL_ENABLE_MULTI_INSTANCE=ON`, `test-file-console` runs `test/console/console.test`
three times and compares the records in the build directory. The firmware prints `READY`,
then echoes `AB` as `<A><B>` on USART3. ctest gives the
test its device file, with the Pixhawk 4 board, in the environment variable `STM32_DEVICE_CONFIG`.

```sh
ctest --test-dir build -R '^test-file-console$' --output-on-failure
```

`test-file-copies` (macOS and Linux) runs `test/console/copies.test`, whose two tests continue from one start. Each has
to give the record it gives alone, and killing one of them must not disturb the other.

The JIT and tick skip ([above](../README.md#faster-a-block-jit-and-tick-skip)) use the `sljit` checkout next to `athrill`. Still in
`athrill-target-stm32`:

```sh
cmake -S . -B build-fast -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON
cmake --build build-fast --parallel
```

`build-fast/athrill3`, like the release's `athrill3`, then runs with both when the run's device configuration has these
two lines:

```text
DEVICE_CONFIG_STM32_JIT 1
DEVICE_CONFIG_DEVICE_TICK_SKIP 1
```

PX4 itself, the stock target, with PX4's build image (about 6 minutes):

```sh
cd ..
git clone --branch v1.17.0 --depth 1 https://github.com/PX4/PX4-Autopilot.git PX4
docker run --rm -v "$PWD/PX4:/src" -w /src px4io/px4-dev:v1.17.0-beta1 make px4_fmu-v5_default
```

Athrill loads the **ELF** (it needs the symbols), not the `.px4` upload file, and starts PX4 at `0x08008000`, past
the bootloader. PX4 `main` works too ([docs/verification.md](verification.md)). The steps were run as written
on an Apple Silicon Mac and on Windows 11 / WSL2 Ubuntu.
