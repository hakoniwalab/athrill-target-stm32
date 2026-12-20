#!/bin/sh
# Trial B of docs/px4-regression-coverage.md: the DShot value PX4 sends for the neutral and deadband inputs of
# DShot 3D (reversible) mode, from PX4's own DShot driver on the emulated Pixhawk 6C, headless:
#   examples/px4-v6c-dshot-3d/run.sh <px4_fmu-v6c_default.elf> <athrill3> [extra-config]
# The board is athrill-device boards/pixhawk6c/pixhawk6c-dshot.dtb: DShot ESCs on motors 1-4 and the vehicle at
# rest from Athrill's bench sensor source; no Hakoniwa, no physics, no plugin. Each run starts from a clean state
# in a new directory out.XXXXXX here:
# - first boot: the x500 parameters, the 6C sensor IDs and dshot-params.sh into a new fram.bin;
# - trial: the console runs trial.nsh from the SD card (one console line; typing the trial into the console would
#   overflow the 180-byte receive buffer of PX4's console while it sleeps), the ESC writes every frame to esc.txt;
# - check.py prints the value sent for each input and gives the exit status: 0 PASS, 1 FAIL, 2 no evidence.
# extra-config: lines appended to the configuration of both boots, e.g. DEVICE_CONFIG_STM32_JIT 1.
set -eu
if [ $# -lt 2 ]; then
	echo "usage: $0 <px4_fmu-v6c_default.elf> <athrill3> [extra-config]" >&2
	exit 2
fi
abs() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
ELF=$(abs "$1")
ATHRILL=$(abs "$2")
EXTRA=
if [ $# -ge 3 ]; then
	EXTRA=$(abs "$3")
fi
DIR=$(cd "$(dirname "$0")" && pwd)
EXAMPLES=$(cd "$DIR/.." && pwd)
V6C=$EXAMPLES/px4-v6c-hakoniwa
. "$EXAMPLES/boards.sh"
DTB=$(board_dtb pixhawk6c pixhawk6c-dshot)
if [ ! -f "$DTB" ]; then
	echo "no $DTB: use athrill-device with the 6C DShot bench board or set ATHRILL_DEVICE_DIR" >&2
	exit 2
fi
RUN=$(mktemp -d "$DIR/out.XXXXXX")
cd "$RUN"
echo "run directory: $RUN"
config() {	# console input -> configuration on stdout
	cat "$DIR/device_config.txt"
	echo "DEVICE_CONFIG_STM32_UART_RX_FILE $1"
	echo "DEVICE_CONFIG_STM32_FRAM_FILE $RUN/fram.bin"
	echo "DEVICE_CONFIG_STM32_SDCARD_IMAGE $RUN/sd.img"
	echo "DEVICE_CONFIG_DEVICE_TREE $DTB"
	if [ -n "$EXTRA" ]; then
		cat "$EXTRA"
	fi
}
# first boot: parameters into fram.bin (each parameter file ends with "param save")
"$EXAMPLES/px4-sih/make-sd-image.sh" "$RUN/sd.img" > /dev/null
cat "$EXAMPLES/../docs/px4/x500-hakoniwa-params.sh" "$V6C/x500-v6c-params.sh" "$DIR/dshot-params.sh" > x500.sh
athrill_python "$EXAMPLES/px4-hakoniwa/put-sd-file.py" sd.img x500.sh X500.SH > /dev/null
config "$DIR/first-boot.nsh" > first-boot-config.txt
"$ATHRILL" -c1 -m "$V6C/memory.txt" -d first-boot-config.txt -t 100000000000 "$ELF" > first-boot.log 2>&1 || true
if ! grep -aq "PWM_AUX_TIM0: curr: .* -> new: -3" first-boot.log \
	|| ! grep -aq "DSHOT_MIN: curr: .* -> new: 0.0000" first-boot.log \
	|| grep -aq "Parameter .* not found" first-boot.log; then
	echo "first boot failed, see $RUN/first-boot.log" >&2
	exit 2
fi
# trial: a new SD card with only the trial script (the parameters stay in fram.bin)
rm -f sd.img
"$EXAMPLES/px4-sih/make-sd-image.sh" "$RUN/sd.img" > /dev/null
athrill_python "$EXAMPLES/px4-hakoniwa/put-sd-file.py" sd.img "$DIR/trial.nsh" T.SH > /dev/null
{ config "$DIR/console.nsh"; echo "DEVICE_CONFIG_DSHOT_ESC_FILE $RUN/esc.txt"; } > trial-config.txt
"$ATHRILL" -c1 -m "$V6C/memory.txt" -d trial-config.txt -t 90000000000 "$ELF" > trial.log 2>&1 || true
status=0
athrill_python "$DIR/check.py" esc.txt trial.log > check.txt || status=$?
cat check.txt
exit "$status"
