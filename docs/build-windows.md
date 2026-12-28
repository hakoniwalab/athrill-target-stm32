# Build Athrill STM32 on Windows

This guide builds `athrill3.exe`, the Athrill STM32 emulator, natively on Windows (no WSL2) with the
[Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack). The Business Pack Recipe
`athrill-stm32-build` uses [Zig](https://ziglang.org) and Ninja to build `athrill3.exe` with JIT and tick skip,
runs a bare-metal smoke test and installs the result in the workspace. Check the plan for the Recipe's revisions
and the installed receipt for the commits built. For the target's release pins, see [versions.txt](../versions.txt).
Everything goes into the folder you create; only the cache of Zig is elsewhere (`%LOCALAPPDATA%\zig`).

All commands are for PowerShell. Administrator rights are not needed. PowerShell 7 is recommended: Windows PowerShell
5.1 shows warnings and git's progress lines in red, as if they were errors; they are harmless.

## 1. What you need

- Windows 11 on x64
- Zig 0.17.1 (the version tried), Python 3.12 or later (3.14 recommended), Ruby 3, CMake, Ninja and Git

Install them with winget (skip the ones you already have):

```powershell
winget install --id zig.zig -e
winget install --id Python.Python.3.14 -e
winget install --id RubyInstallerTeam.Ruby.3.3 -e
winget install --id Kitware.CMake -e
winget install --id Ninja-build.Ninja -e
winget install --id Git.Git -e
```

**Open a new PowerShell** so the new `PATH` takes effect, then check them. `py -3` must report 3.12 or later and
`ruby` 3.0 or later (the Business Pack reads Recipes with it):

```powershell
zig version
py -3 --version
ruby --version
cmake --version
ninja --version
git --version
```

## 2. Get the Business Pack

Everything goes into one folder. This guide uses `$HOME\athrill-stm32`. The Recipe clones the Athrill sources next to
the Business Pack checkout, in the same folder. Use a folder whose path has ASCII letters only.

```powershell
New-Item -ItemType Directory -Force $HOME\athrill-stm32 | Out-Null
Set-Location $HOME\athrill-stm32
git clone https://github.com/hakoniwalab/hakoniwa-business-pack.git
Set-Location hakoniwa-business-pack
```

The commands below run from `$HOME\athrill-stm32\hakoniwa-business-pack`.

## 3. Check, plan and build

`tools\workspace.py run --` runs each command inside the Business Pack workspace, with its paths. The first
`configure` creates the workspace's own Python; until then `py -3` is the one you installed.

`doctor` compares what the Recipe needs with what is there. On a new folder the items are `MISSING` and it exits
with status 1:

```powershell
py -3 tools\workspace.py run -- py -3 tools\recipe.py doctor --recipe recipes\examples\athrill-stm32-build.yaml
```

Use `plan` to check the repositories, revisions and build steps before running `configure`. Check that the plan
selects Zig and a libyaml source checkout.

```powershell
py -3 tools\workspace.py run -- py -3 tools\recipe.py plan --recipe recipes\examples\athrill-stm32-build.yaml
```

Run `configure` to build, run the smoke test and install:

```powershell
py -3 tools\workspace.py run -- py -3 tools\recipe.py configure --recipe recipes\examples\athrill-stm32-build.yaml
```

It ends with these lines:

```text
Hello, Athrill STM32!
EXIT for timeout(100000).
...
PASS behavioral smoke
Foundation: SATISFIED
```

`Hello, Athrill STM32!` is printed by a small bare-metal program running in `athrill3.exe` on the emulated STM32F7.
The run stops at its clock limit (`EXIT for timeout(100000).`) on purpose.

Run `doctor` again. Every item is now `SATISFIED`:

```powershell
py -3 tools\workspace.py run -- py -3 tools\recipe.py doctor --recipe recipes\examples\athrill-stm32-build.yaml
```

## 4. What was installed

Everything is under the workspace's install folder, `work\foundation\install`:

| Path | What it is |
| --- | --- |
| `bin\athrill3.exe` | the emulator, with static libyaml and the Windows Universal C Runtime (UCRT). No separate Visual C++ runtime is needed. |
| `share\athrill-target-stm32\smoke\` | the smoke test: `hello.elf`, its memory map, the Pixhawk 4 Devicetree and the configuration |
| `share\hakoniwa\receipts\athrill-target-stm32.yaml` | the receipt with dependency commits, platform and enabled features |

Read the receipt and follow its `resolved_manifest` path for the build settings. The component version
reports `1.0.0`. Use the commit fields to identify the source revisions. The smoke configuration
`test-hello-config.txt` contains the path to the installed Pixhawk 4 DTB.

```powershell
Get-Content work\foundation\install\share\hakoniwa\receipts\athrill-target-stm32.yaml
```

Look for `os: windows` and `toolchain: zig` under `platform`, `jit: true` and `tick_skip: true` under
`capabilities`, and the `*_commit` lines for the sources.

## 5. Run it by hand

Run the smoke test again yourself:

```powershell
Set-Location work\foundation\install
.\bin\athrill3.exe -c1 -m share\athrill-target-stm32\smoke\memory.txt `
  -d share\athrill-target-stm32\smoke\test-hello-config.txt `
  -t 100000 share\athrill-target-stm32\smoke\hello.elf 2>&1 | Select-String "Hello|EXIT"
```

It prints `Hello, Athrill STM32!` and `EXIT for timeout(100000).`. `$LASTEXITCODE` is 1 (the clock limit). Without
`Select-String`, `athrill3.exe` also prints how it loaded the ELF and the board's device and tick tables (about 160
lines, most on the error output): they are expected.

`-m` is the memory map, `-d` the device configuration (it names the board's Devicetree), `-t` the clock limit, and the
last argument the firmware ELF. Paths in a device configuration may be Windows paths (`C:\...` or `C:/...`).

## 6. Turn on the JIT and tick skip

The installed `athrill3.exe` is built with the block JIT and tick skip, but a run uses them only when its device
configuration asks for them. Make a copy of the smoke configuration with the two lines added, still in
`work\foundation\install`:

```powershell
Copy-Item share\athrill-target-stm32\smoke\test-hello-config.txt hello-fast.txt
Add-Content hello-fast.txt "DEVICE_CONFIG_STM32_JIT 1", "DEVICE_CONFIG_DEVICE_TICK_SKIP 1"
.\bin\athrill3.exe -c1 -m share\athrill-target-stm32\smoke\memory.txt -d hello-fast.txt `
  -t 100000 share\athrill-target-stm32\smoke\hello.elf 2>&1 | Select-String "Hello|EXIT|JIT on|tick skipping"
```

Look for `INFO: device tick skipping on ...` and `INFO: STM32 JIT on (experiment)` with the greeting and timeout.
For the November 2026 measurements see [JIT and tick skip](../README.md#faster-a-block-jit-and-tick-skip).
[Verification](verification.md) describes the workloads and outputs compared.

## 7. Build again

`configure` does not rebuild what its Receipt already satisfies, and it never changes a checkout that already
exists. To rebuild `athrill3.exe` from the checkouts as they are now (for example after you changed a source):

```powershell
Set-Location $HOME\athrill-stm32\hakoniwa-business-pack
py -3 tools\workspace.py run -- py -3 tools\foundation.py build --recipe recipes\examples\athrill-stm32-build.yaml --force athrill-target-stm32
```

## If something fails

- **`configure` says `NG C compiler`**: `zig` is not on `PATH`. Install it (step 1) and open a new PowerShell.
- **`py -3` is older than 3.12, or `ruby` is missing**: install them (step 1) and open a new PowerShell.
- **`configure` stops at the smoke test**: the build worked but `athrill3.exe` did not print the hello line. The lines
  before `FAIL` show what it printed. Report them with the Receipt.

The GDB remote debugger is not available on Windows yet; use macOS or Linux for it
([Debugging with GDB or LLDB](../README.md#debugging-with-gdb-or-lldb)).

## Use Zig directly

[Build from source](build-manual.md) covers macOS and Linux. On Windows, the checked-in manifest uses
`auto`, which selects MSVC and vcpkg. For Zig, use Ninja and keep the libyaml checkout next to the target.
Keep `athrill`, `athrill-arm-common`, `athrill-device` and `sljit` beside the target as well.
See [versions.txt](../versions.txt) for the pins.
From the target root, supply a manifest such as `zig-build.yaml` with these settings:

```yaml
version: 1
build:
  toolchain: zig
paths:
  libyaml_root: ../libyaml
```

```powershell
py -3 tools\hako.py --config zig-build.yaml doctor
py -3 tools\hako.py --config zig-build.yaml build
py -3 tools\hako.py --config zig-build.yaml smoke
py -3 tools\hako.py --config zig-build.yaml --install-dir ..\install install
```

The release script and the Windows quickstart CI job use Zig and Ninja too. To fly PX4 or ArduPilot with the
`athrill3.exe` you built, see [On Windows](hakoniwa.md#on-windows).
