# Build Athrill STM32 on Linux

This guide builds `athrill3`, the Athrill STM32 emulator, on Ubuntu 24.04 with the
[Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack). The Business Pack Recipe
`athrill-stm32-build` builds `athrill3` with the JIT and tick skip,
runs a bare-metal smoke test and installs the result in the workspace. Check the plan for the Recipe's revisions
and the installed receipt for the commits built. For the target's release pins, see [versions.txt](../versions.txt).
Nothing is installed outside that folder.

It takes about 5 minutes, most of it the build.

## 1. What you need

- Ubuntu 24.04 on x86_64 or arm64, also in WSL2. On WSL2, work in the Linux file system (for example `~`), not
  under `/mnt/c`.
- Python 3.12 or later (Ubuntu 24.04 has 3.12), Ruby, CMake, Git, a C/C++ compiler, libyaml and pkg-config

Install them with apt:

```sh
sudo apt-get update
sudo apt-get install -y git cmake build-essential python3 python3-venv ruby libyaml-dev pkg-config
```

Check them. `python3` must report 3.12 or later, `ruby` 3.0 or later (the Business Pack reads Recipes with it), and `pkg-config` must find libyaml:

```sh
python3 --version
ruby --version
cmake --version
pkg-config --modversion yaml-0.1
```

## 2. Get the Business Pack

Everything goes into one folder. This guide uses `~/athrill-stm32`. The Recipe clones the Athrill sources next to the
Business Pack checkout, in the same folder.

```sh
mkdir -p ~/athrill-stm32
cd ~/athrill-stm32
git clone https://github.com/hakoniwalab/hakoniwa-business-pack.git
cd hakoniwa-business-pack
```

The commands below run from `~/athrill-stm32/hakoniwa-business-pack`. `tools/workspace.py run --` runs each one
inside the Business Pack workspace, with its paths. The first `configure` creates the workspace's own Python;
until then `python3` is the one you installed.

## 3. Check, plan and build

`doctor` compares what the Recipe needs with what is there. On a new folder the items are `MISSING` and it exits
with status 1:

```sh
python3 tools/workspace.py run -- python3 tools/recipe.py doctor --recipe recipes/examples/athrill-stm32-build.yaml
```

Use `plan` to check the repositories, revisions and build steps before running `configure`.

```sh
python3 tools/workspace.py run -- python3 tools/recipe.py plan --recipe recipes/examples/athrill-stm32-build.yaml
```

Run `configure` to build, run the smoke test and install:

```sh
python3 tools/workspace.py run -- python3 tools/recipe.py configure --recipe recipes/examples/athrill-stm32-build.yaml
```

It ends with these lines:

```text
Hello, Athrill STM32!
EXIT for timeout(100000).
...
PASS behavioral smoke
Foundation: SATISFIED
```

`Hello, Athrill STM32!` is printed by a small bare-metal program running in `athrill3` on the emulated STM32F7. The
run stops at its clock limit (`EXIT for timeout(100000).`) on purpose.

Run `doctor` again. Every item is now `SATISFIED`:

```sh
python3 tools/workspace.py run -- python3 tools/recipe.py doctor --recipe recipes/examples/athrill-stm32-build.yaml
```

## 4. What was installed

Everything is under the workspace's install folder, `work/foundation/install`:

| Path | What it is |
| --- | --- |
| `bin/athrill3` | the emulator |
| `share/athrill-target-stm32/smoke/` | the smoke test: `hello.elf`, its memory map, the Pixhawk 4 Devicetree and the configuration |
| `share/hakoniwa/receipts/athrill-target-stm32.yaml` | the receipt with dependency commits, platform and enabled features |

Read the receipt and follow its `resolved_manifest` path for the build settings. The component version
reports `1.0.0`. Use the commit fields to identify the source revisions. The smoke configuration
`test-hello-config.txt` contains the path to the installed Pixhawk 4 DTB.

```sh
cat work/foundation/install/share/hakoniwa/receipts/athrill-target-stm32.yaml
```

Look for `jit: true` and `tick_skip: true` under `capabilities`, and the `*_commit` lines for the sources.

## 5. Run it by hand

Run the smoke test again yourself:

```sh
cd work/foundation/install
./bin/athrill3 -c1 -m share/athrill-target-stm32/smoke/memory.txt \
  -d share/athrill-target-stm32/smoke/test-hello-config.txt \
  -t 100000 share/athrill-target-stm32/smoke/hello.elf 2>&1 | grep -E "Hello|EXIT"
```

It prints `Hello, Athrill STM32!` and `EXIT for timeout(100000).`; `athrill3` itself exits with status 1 (the clock
limit). Without the `grep`, `athrill3` also prints how it loaded the ELF and the board's device and tick tables
(about 160 lines, most on the error output): they are expected.

`-m` is the memory map, `-d` the device configuration (it names the board's Devicetree), `-t` the clock limit, and the
last argument the firmware ELF.

## 6. Turn on the JIT and tick skip

The installed `athrill3` is built with the block JIT and tick skip, but a run uses them only when its device
configuration asks for them. Make a copy of the smoke configuration with the two lines added, still in
`work/foundation/install`:

```sh
cp share/athrill-target-stm32/smoke/test-hello-config.txt hello-fast.txt
printf 'DEVICE_CONFIG_STM32_JIT 1\nDEVICE_CONFIG_DEVICE_TICK_SKIP 1\n' >> hello-fast.txt
./bin/athrill3 -c1 -m share/athrill-target-stm32/smoke/memory.txt -d hello-fast.txt \
  -t 100000 share/athrill-target-stm32/smoke/hello.elf 2>&1 | grep -E "Hello|EXIT|JIT on|tick skipping"
```

Look for `INFO: device tick skipping on ...` and `INFO: STM32 JIT on (experiment)` with the greeting and timeout.
For the November 2026 measurements see [JIT and tick skip](../README.md#faster-a-block-jit-and-tick-skip).
[Verification](verification.md) describes the workloads and outputs compared.

## 7. Build again

`configure` does not rebuild what its Receipt already satisfies, and it never changes a checkout that already
exists. To rebuild `athrill3` from the checkouts as they are now (for example after you changed a source):

```sh
cd ~/athrill-stm32/hakoniwa-business-pack
python3 tools/workspace.py run -- python3 tools/foundation.py build --recipe recipes/examples/athrill-stm32-build.yaml --force athrill-target-stm32
```

## If something fails

- **`doctor` or `configure` says `pkg-config` or `yaml-0.1` is missing**: install them (`sudo apt-get install -y
  libyaml-dev pkg-config`) and run `configure` again.
- **Python is older than 3.12**: `python3 --version` shows the one first on your `PATH`. Ubuntu 22.04 and older ship an older
  one; use Ubuntu 24.04, or install Python 3.12 or later and put it first on your `PATH`.
- **`configure` stops at the smoke test**: the build worked but `athrill3` did not print the hello line. The lines
  before `FAIL` show what it printed. Report them with the Receipt.

To build without the Business Pack, for development and CI, see [Build from source](build-manual.md).
