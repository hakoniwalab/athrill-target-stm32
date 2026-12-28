# Fly PX4 on Athrill with Hakoniwa Drone

## 1. What you get

The v1.2.0 bundle contains `athrill3`, the PX4 firmware ELF for the Pixhawk 4, and the Hakoniwa Drone x500 simulator.
Athrill runs the PX4 ELF on an emulated Pixhawk 4 and simulates the x500 in the same process. The launcher
configures the board to send MAVLink telemetry to your viewer. You can run it without the Business Pack.

## 2. Requirements

- **macOS arm64 (Apple silicon).** The bundled Hakoniwa Drone v5.5.0 libraries require macOS 27.2
  or later.
- **Linux x86-64.** Ubuntu 24.04, including Ubuntu 24.04 in WSL2.
- **Windows 11 x64.** The Windows archive runs natively, without WSL2. `mujoco.dll` needs the
  [Microsoft Visual C++ Redistributable (x64)](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist).
- **Python 3.12 or later**, and about 1 GiB of free disk space for the SD card image (not with `--no-sd-card`).
- **Viewer.** Install [PX4 Hawkeye](https://github.com/PX4/Hawkeye/releases). You can also use
  [QGroundControl](https://docs.qgroundcontrol.com/Stable_V5.1/en/qgc-user-guide/getting_started/download_and_install.html).

## 3. Download and verify

Open the [Athrill STM32 v1.2.0 release](https://github.com/hakoniwalab/athrill-target-stm32/releases/tag/v1.2.0).
Under **Assets**, download the archive for your OS and the matching file with `.sha256` appended to the archive
name. Save both files in the same folder.

Open a terminal in the download folder. On WSL2, put the files in your Ubuntu home directory and use the Ubuntu
terminal.

**macOS**

```sh
shasum -a 256 -c 'athrill-px4-hakoniwa-v1.2.0-macos-arm64.tar.xz.sha256'
```

**Linux and WSL2**

```sh
sha256sum -c 'athrill-px4-hakoniwa-v1.2.0-linux-x86_64.tar.xz.sha256'
```

On macOS and Linux, continue when the check prints `OK`.

**Windows**, in PowerShell

```powershell
$zip = 'athrill-px4-hakoniwa-v1.2.0-windows-x64.zip'
(Get-FileHash $zip).Hash -eq (Get-Content "$zip.sha256").Split()[0]
```

Continue when it prints `True`.

## 4. Unpack and run

**macOS**

```sh
tar -xf 'athrill-px4-hakoniwa-v1.2.0-macos-arm64.tar.xz'
```

```sh
cd 'athrill-px4-hakoniwa-v1.2.0-macos-arm64'
```

**Linux and WSL2**

```sh
tar -xf 'athrill-px4-hakoniwa-v1.2.0-linux-x86_64.tar.xz'
```

```sh
cd 'athrill-px4-hakoniwa-v1.2.0-linux-x86_64'
```

**Windows.** Use a folder whose path has ASCII letters only and no spaces.

```powershell
tar -xf athrill-px4-hakoniwa-v1.2.0-windows-x64.zip
cd athrill-px4-hakoniwa-v1.2.0-windows-x64
```

On macOS, Linux, and WSL2, start the launcher from the unpacked folder.

```sh
python3 run.py
```

On Windows, start it without the emulated SD card. `py -3` stands for `python3` in the commands below too.

```powershell
py -3 run.py --no-sd-card
```

Without that option the launcher makes `sd.img`, a sparse 1 GB file, and renames it, which security software can report.
With it, PX4 reports the missing card at each start and keeps no flight log; the flight is the same.

The first launch creates `sd.img` (not with `--no-sd-card`) and saves the x500 parameters in `fram.bin`. Allow a few minutes for the first
boot. The launcher prints these lines as it sets up and starts PX4.

```text
first boot: SYS_AUTOSTART 4019 (x500) into fram.bin (a few minutes) ...
PX4 on Athrill with the Hakoniwa x500 in process; MAVLink UDP to 127.0.0.1:19410 (Hawkeye), 127.0.0.1:14550 (QGroundControl)
```

Wait for the PX4 `nsh>` prompt in the same terminal. Later launches reuse the saved settings.

## 5. Open a viewer

The launcher sends telemetry to Hawkeye and QGroundControl at the same time, so there is nothing to configure. You can
start the viewer before or after PX4.

**Hawkeye** (v0.5.0 or later). On macOS, install it with Homebrew:

```sh
brew install PX4/px4/hawkeye
```

For Linux and Windows, see [Hawkeye's installation guide](https://px4.github.io/Hawkeye/installation). Then start it
in another terminal:

```sh
hawkeye -origin 47.641468 -122.140165 121.3
```

`-origin` is where the x500 starts (latitude, longitude, altitude). Hawkeye draws in single precision around its
origin, and with its default origin, far from this place, the flight track moves in steps of about a metre.

It listens on UDP `19410` and connects by itself. If the desktop app shows a start screen, choose **Connect to a
vehicle**.

**QGroundControl.** Start the app and leave its UDP listener on `14550`. MAVProxy is unnecessary.

[Hawkeye live telemetry guide](https://px4.github.io/Hawkeye/sitl#single-vehicle)

On WSL2, the Linux Hawkeye inside Ubuntu receives the default loopback traffic, but WSLg may draw it in software
(llvmpipe). In our check this slowed the simulation to about 0.4 of real time; the flight still completed.

To use a viewer on the Windows host, send telemetry to the Windows address. WSL2's default (NAT) network does not
carry `127.0.0.1` to Windows:

```sh
W=$(ip route show default | awk '{print $3}')
python3 run.py --udp "$W@19410" --udp "$W@14550"
```

Look the address up each time, because it can change when Windows restarts. If nothing arrives, allow the viewer
through Windows Defender Firewall. On WSL2 we checked this addressing with the Business Pack Recipe, up to MAVLink
packets arriving on Windows at `19410`; we have not checked it there with this archive or with the viewers
themselves.

## 6. Take off and land

At the PX4 `nsh>` prompt, type the takeoff command and watch the x500 climb in the viewer.

```text
commander takeoff
```

When you're ready to land, type the following at the same prompt.

```text
commander land
```

To have the launcher request takeoff and retry if PX4 denies it, start the simulation with `--takeoff`.

```sh
python3 run.py --takeoff
```

Press **Ctrl+C** in the terminal to stop the simulation.

## 7. Expected startup messages

- **`PX4IO start failed`.** This setup omits the PX4IO board and drives the simulated motors through the FMU outputs.
- **Missing calibration data (`/fs/mtd_caldata`).** PX4 looks for factory calibration data. The launcher loads the emulated sensors' calibration parameters through the x500 setup script.
- **`Arming denied` or `Takeoff denied`.** On the first attempt, the estimator may still be settling. Wait a few seconds and retry `commander takeoff`.
- **Without the SD card (`--no-sd-card`).** PX4 prints errors about the missing card at each start: `Missing FMU SD Card`,
  `dataman start failed`, `Failed to get client ID!`, `format failed` and `Can't open log file`. The flight is the same.

## 8. Simulated GPS

With the `x500-gps` airframe, simulated GPS drift can make the ground track wander by about 1 m while the x500 is
stationary. When PX4 resets its home altitude after takeoff, the displayed relative altitude can step by about 1 m.
The launcher defaults to `EKF2_HGT_REF=0`, which uses the barometer as the height reference.

## 9. Licenses

The archive bundles Hakoniwa Drone v5.5.0 under its own non-commercial license in
`hakoniwa-drone-core/LICENSE.md`. The archive's `licenses/` directory holds the Athrill and PX4 licenses and
additional third-party notices. See the archive's `README.md` for the full list.

## 10. Troubleshooting

- **UDP port in use.** Close any other app or duplicate viewer using UDP `19410` or `14550`, then reopen your viewer.
- **Windows Defender Firewall prompt.** If Windows asks about network access for your viewer, allow access on private networks.
- **macOS blocks `athrill3`.** This can happen when you downloaded the archive with a browser. After the first launch attempt, open **System Settings > Privacy & Security** and choose **Open Anyway** for the blocked program. You can also build from source. [Apple's Gatekeeper instructions](https://support.apple.com/en-us/102445) · [Build from source](build-manual.md)
- **Linux reports a missing shared library.** Check that you're on Ubuntu 24.04 x86-64, including under WSL2, and that you extracted the entire archive. If the error names a missing system library, install the Ubuntu package that provides it.

## 11. Build from source

See [Build from source without the Business Pack](build-manual.md) for Athrill and PX4 on macOS or Linux, and
[In-process Hakoniwa setup](hakoniwa.md#in-process) for the sensor device and aircraft. See also the
[native Windows build guide](build-windows.md) for Athrill.
