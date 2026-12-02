# Build Athrill STM32 on Windows

This guide builds `athrill3.exe`, the Athrill STM32 emulator, natively on Windows (no WSL2) with the
[Hakoniwa Business Pack](https://github.com/hakoniwalab/hakoniwa-business-pack). The Business Pack Recipe
`athrill-stm32-build` fetches every source at the revision the Recipe pins, builds `athrill3.exe` with MSVC, the JIT
and tick skip, runs a bare-metal smoke test, and installs the result into a workspace folder with a record of what
was built. Nothing is installed outside that folder and the vcpkg folder you create.

The first build takes about 5 to 10 minutes, most of it vcpkg building libyaml and the build itself.

All commands are for PowerShell. Administrator rights are not needed. PowerShell 7 is recommended: Windows PowerShell
5.1 shows warnings and git's progress lines in red, as if they were errors; they are harmless.

## 1. What you need

- Windows 11 on x64
- Visual Studio 2022 (or its Build Tools) with the **Desktop development with C++** workload, for the MSVC compiler
- Python 3.12 or later (3.14 recommended), Ruby 3, CMake, Ninja and Git
- vcpkg, cloned by you (below). vcpkg builds libyaml and pkgconf for Athrill.

Install the workload with the Visual Studio Installer. Install the rest with winget (skip the ones you already have):

```powershell
winget install --id Python.Python.3.14 -e
winget install --id RubyInstallerTeam.Ruby.3.3 -e
winget install --id Kitware.CMake -e
winget install --id Ninja-build.Ninja -e
winget install --id Git.Git -e
```

**Open a new PowerShell** so the new `PATH` takes effect, then check them. `py -3` must report 3.12 or later and
`ruby` 3.0 or later (the Business Pack reads Recipes with it):

```powershell
py -3 --version
ruby --version
cmake --version
ninja --version
git --version
```

## 2. Get vcpkg and the Business Pack

Everything goes into one folder. This guide uses `$HOME\athrill-stm32`. The Recipe clones the Athrill sources next to
the Business Pack checkout, in the same folder; vcpkg goes there too.

Use your own vcpkg clone. The vcpkg that comes with Visual Studio (under `C:\Program Files`) has no port definitions
and does not work here.

```powershell
New-Item -ItemType Directory -Force $HOME\athrill-stm32 | Out-Null
Set-Location $HOME\athrill-stm32
git clone https://github.com/microsoft/vcpkg.git
.\vcpkg\bootstrap-vcpkg.bat -disableMetrics
git clone https://github.com/hakoniwalab/hakoniwa-business-pack.git
Set-Location hakoniwa-business-pack
```

The commands below run from `$HOME\athrill-stm32\hakoniwa-business-pack`.

## 3. Register vcpkg with the Business Pack

Tell the Business Pack which vcpkg to use. It writes the location into `work\foundation\config\toolchain.json` and
passes it to the build; it does not change your `VCPKG_ROOT`.

```powershell
py -3 tools\foundation.py toolchain --recipe-id athrill-stm32-build --vcpkg-root $HOME\athrill-stm32\vcpkg
```

## 4. Check, plan and build

`tools\workspace.py run --` runs each command inside the Business Pack workspace, with its paths. The first
`configure` creates the workspace's own Python; until then `py -3` is the one you installed.

`doctor` compares what the Recipe needs with what is there. On a new folder the items are `MISSING` (the vcpkg
registration of step 3 already shows `SATISFIED`) and it exits with status 1:

```powershell
py -3 tools\workspace.py run -- py -3 tools\recipe.py doctor --recipe recipes\examples\athrill-stm32-build.yaml
```

`plan` lists what `configure` will do: the repositories it clones, each at a pinned commit, and the build steps. It
changes nothing:

```powershell
py -3 tools\workspace.py run -- py -3 tools\recipe.py plan --recipe recipes\examples\athrill-stm32-build.yaml
```

`configure` does it: it clones `athrill-target-stm32`, `athrill`, `athrill-arm-common`, `athrill-device` and `sljit`
into `$HOME\athrill-stm32`, opens the Visual Studio build environment, lets vcpkg build libyaml and pkgconf, then
builds, runs the smoke test and installs:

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

## 5. What was installed

Everything is under the workspace's install folder, `work\foundation\install`:

| Path | What it is |
| --- | --- |
| `bin\athrill3.exe` | the emulator, linked statically against libyaml and the C runtime: it needs no Visual C++ Redistributable |
| `share\athrill-target-stm32\smoke\` | the smoke test: `hello.elf`, its memory map, the Pixhawk 4 Devicetree and the configuration |
| `share\hakoniwa\receipts\athrill-target-stm32.yaml` | the Receipt: the commit of each source, the platform and the enabled features |

The Receipt records exactly what was built:

```powershell
Get-Content work\foundation\install\share\hakoniwa\receipts\athrill-target-stm32.yaml
```

Look for `os: windows` and `toolchain: msvc` under `platform`, `jit: true` and `tick_skip: true` under
`capabilities`, and the `*_commit` lines for the sources.

## 6. Run it by hand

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

## 7. Turn on the JIT and tick skip

The installed `athrill3.exe` is built with the block JIT and tick skip, but a run uses them only when its device
configuration asks for them. Make a copy of the smoke configuration with the two lines added, still in
`work\foundation\install`:

```powershell
Copy-Item share\athrill-target-stm32\smoke\test-hello-config.txt hello-fast.txt
Add-Content hello-fast.txt "DEVICE_CONFIG_STM32_JIT 1", "DEVICE_CONFIG_DEVICE_TICK_SKIP 1"
.\bin\athrill3.exe -c1 -m share\athrill-target-stm32\smoke\memory.txt -d hello-fast.txt `
  -t 100000 share\athrill-target-stm32\smoke\hello.elf 2>&1 | Select-String "Hello|EXIT|JIT on|tick skipping"
```

The same two lines, after `INFO: device tick skipping on ...` and `INFO: STM32 JIT on (experiment)`. Add the same two lines to the configuration of your own
runs (PX4, Zephyr) to make them faster; the results stay the same
([Bit-identical, and checked](../README.md#bit-identical-and-checked)).

## 8. Build again

`configure` does not rebuild what its Receipt already satisfies, and it never changes a checkout that already
exists. To rebuild `athrill3.exe` from the checkouts as they are now (for example after you changed a source):

```powershell
Set-Location $HOME\athrill-stm32\hakoniwa-business-pack
py -3 tools\workspace.py run -- py -3 tools\foundation.py build --recipe recipes\examples\athrill-stm32-build.yaml --force athrill-target-stm32
```

## If something fails

- **`configure` says the vcpkg toolchain must be registered**: run step 3, then `configure` again.
- **`configure` says Visual Studio was not found**: install the **Desktop development with C++** workload with the
  Visual Studio Installer, then open a new PowerShell.
- **`py -3` is older than 3.12, or `ruby` is missing**: install them (step 1) and open a new PowerShell.
- **`configure` stops at the smoke test**: the build worked but `athrill3.exe` did not print the hello line. The lines
  before `FAIL` show what it printed. Report them with the Receipt.

The GDB remote debugger is not available on Windows yet; use macOS or Linux for it
([Debugging with GDB or LLDB](../README.md#debugging-with-gdb-or-lldb)).

To build without the Business Pack, for development and CI, see [Build from source](build-manual.md).
