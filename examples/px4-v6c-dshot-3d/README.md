# examples/px4-v6c-dshot-3d

Trial B of [docs/px4-regression-coverage.md](../../docs/px4-regression-coverage.md#trial-b--dshot-reversible-mode-neutral-command-c4):
the DShot value PX4's own DShot driver sends to the ESC for the neutral and deadband inputs of DShot 3D (reversible)
mode, on the emulated Pixhawk 6C, headless, from open-source parts only.

- Board: athrill-device `boards/pixhawk6c/pixhawk6c-dshot.dtb`: DShot ESCs on motors 1-4, the vehicle at rest from
  Athrill's bench sensor source. No Hakoniwa, no physics engine, no plugin.
- Stimulus: `trial.nsh` (run from the SD card) holds `actuator_test` on motor 1 at each input for 1 s, a marker
  (mixer output 1500, DShot 1548) between inputs. The control is 3D off; then 3D on with the default deadband
  1000..1000 and with 950..1050: neutral, both edges and the outputs just outside.
- Oracle: `check.py` reads the ESC trace (`DEVICE_CONFIG_DSHOT_ESC_FILE`, every frame the ESC accepts) and compares
  the value of each input with PX4's documented behaviour: stop (0) inside the deadband, a throttle code outside it.
  Exit status 0 PASS, 1 FAIL, 2 no evidence (the trial did not run as planned).

## Run

The release firmware and `athrill3` as in [docs/dshot.md](../../docs/dshot.md#pixhawk-6c), with athrill-device
next to this repository (or `ATHRILL_DEVICE_DIR`):

```bash
cd "$HOME/athrill-hakoniwa"
. athrill-target-stm32/tools/versions.sh
for i in 1 2 3; do
  athrill-target-stm32/examples/px4-v6c-dshot-3d/run.sh px4_fmu-v6c_default.elf "$ATHRILL3"
done
```

Each run takes a new directory `out.XXXXXX` here (first boot, trial, `esc.txt`, logs, `check.txt`) and prints:

| input | output | expected | v1.17.0 release | v1.17.0 + PX4 #26685 |
|---|---|---|---|---|
| 3D off (control) | 1000 | 1048 | 1048 | 1048 |
| 3D on, deadband 1000..1000, neutral | 1000 | 0 | **1048** | 0 |
| 3D on, deadband 950..1050, below | 949 | 98 | 98 | 98 |
| 3D on, deadband 950..1050, low edge | 950 | 0 | **48** | 0 |
| 3D on, deadband 950..1050, neutral | 1000 | 0 | **48** | 0 |
| 3D on, deadband 950..1050, high edge | 1050 | 0 | **1098** | 0 |
| 3D on, deadband 950..1050, above | 1051 | 1099 | 1099 | 1099 |
| result | | | FAIL (exit 1) | PASS (exit 0) |

## The fixed firmware

`build-px4.sh` builds both firmwares from a PX4-Autopilot checkout at v1.17.0 in PX4's build image
`px4io/px4-dev:v1.17.0-beta1`; `fixed` applies `px4-26685-v1.17.0.patch`, the two code changes of
[PX4 #26685](https://github.com/PX4/PX4-Autopilot/pull/26685) restated for v1.17.0's `DShot.cpp`:

```bash
git clone --branch v1.17.0 --recursive https://github.com/PX4/PX4-Autopilot.git
athrill-target-stm32/examples/px4-v6c-dshot-3d/build-px4.sh PX4-Autopilot px4_fmu-v6c_fixed.elf fixed
athrill-target-stm32/examples/px4-v6c-dshot-3d/run.sh px4_fmu-v6c_fixed.elf "$ATHRILL3"
```

Both firmwares come from the same checkout, image and build path, so they differ only by the patch (and PX4's
embedded build date). PX4 embeds the source path in the firmware, so a build is byte-identical to the release
ELF (but for the build date) only when the checkout is mounted at the release's build path (`PX4_BUILD_PATH`).
