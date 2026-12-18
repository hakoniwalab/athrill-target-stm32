#!/bin/sh
# Two PX4 on two emulated Pixhawk 4 in one athrill3 process, flying two x500 in one Hakoniwa Drone
# world (docs/two-machines.md):
#   HAKO_DRONE_ROOT=<unpacked Hakoniwa Drone release> \
#     examples/px4-two-machines/run.sh <px4_fmu-v5_default.elf> <athrill3> <libhako_sensor_device_inproc> [extra-config]
# athrill3 must be built with ATHRILL_ENABLE_MULTI_INSTANCE=ON.
# extra-config: lines appended to the configuration of both machines.
# The first run makes work/m0 and work/m1 (F-RAM and SD card of each machine, with the x500 parameters and
# MAVLink system id 1 and 2) and work/airframe (two x500, 5 m apart). Every run then starts both machines.
# Machine i: MAVLink to UDP 127.0.0.1:19410+i and 127.0.0.1:14550.
# Both consoles share TCP 127.0.0.1:${ATHRILL_CONSOLE_PORT:-4560}. Open with athrill-console --port <port> --machine-id i.
# Stop with Ctrl+C. Start again from scratch: rm -r work
set -e
if [ $# -lt 3 ] || [ -z "${HAKO_DRONE_ROOT:-}" ]; then
	echo "usage: HAKO_DRONE_ROOT=<release> $0 <px4_fmu-v5_default.elf> <athrill3> <libhako_sensor_device_inproc> [extra-config]" >&2
	exit 1
fi
abs() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
ELF=$(abs "$1")
ATHRILL=$(abs "$2")
CONSOLE=$(dirname "$ATHRILL")/athrill-console
CONSOLE_PORT=${ATHRILL_CONSOLE_PORT:-4560}
DEVICE=$(abs "$3")
EXTRA=
if [ $# -ge 4 ]; then
	EXTRA=$(abs "$4")
fi
DRONE_ROOT=$(cd "$HAKO_DRONE_ROOT" && pwd)
DIR=$(cd "$(dirname "$0")" && pwd)
EXAMPLES=$(cd "$DIR/.." && pwd)
. "$EXAMPLES/boards.sh"
DTB=$(board_dtb pixhawk4 pixhawk4-hakoniwa)
if [ ! -f "$DTB" ]; then
	echo "no $DTB: clone hakoniwalab/athrill-device next to this repository or set ATHRILL_DEVICE_DIR" >&2
	exit 1
fi
ONE=$EXAMPLES/px4-hakoniwa
WORK=$DIR/work
MACHINES="0 1"
mkdir -p "$WORK"
if [ ! -d "$WORK/airframe" ]; then
	athrill_python "$DIR/airframes.py" "$DRONE_ROOT" "$WORK/airframe" 2
fi
board_config() {	# configuration, machine directory -> the board of this machine on stdout
	grep -v -e '^DEVICE_CONFIG_DEVICE_TREE ' -e '^DEVICE_CONFIG_DEVICE_PLUGIN_0 ' \
		-e '^DEVICE_CONFIG_STM32_FRAM_FILE ' -e '^DEVICE_CONFIG_STM32_SDCARD_IMAGE ' \
		-e '^DEVICE_CONFIG_STM32_UART_RX_FILE ' -e '^DEVICE_CONFIG_STM32_UART2_TCP_PORT ' "$1"
	echo "DEVICE_CONFIG_DEVICE_TREE $DTB"
	echo "DEVICE_CONFIG_DEVICE_PLUGIN_0 hakoniwa%2Csensor-device=$DEVICE"
	echo "DEVICE_CONFIG_STM32_FRAM_FILE $2/fram.bin"
	echo "DEVICE_CONFIG_STM32_SDCARD_IMAGE $2/sd.img"
}
ARGS=
for i in $MACHINES; do
	M=$WORK/m$i
	mkdir -p "$M"
	if [ ! -e "$M/fram.bin" ]; then
		echo "machine $i, first boot: the x500 parameters into its F-RAM (a few minutes) ..."
		rm -f "$M/sd.img" "$M/sd.img.blank"
		"$EXAMPLES/px4-sih/make-sd-image.sh" "$M/sd.img.blank"
		athrill_python "$ONE/put-sd-file.py" "$M/sd.img.blank" "$EXAMPLES/../docs/px4/x500-hakoniwa-params.sh" X500.SH
		mv "$M/sd.img.blank" "$M/sd.img"
		# the system id tells the vehicles apart; the telemetry port sends at full rate
		printf 'sleep 6\nsh /fs/microsd/x500.sh\nparam set MAV_SYS_ID %d\nparam set SER_TEL1_BAUD 921600\nparam set MAV_0_RATE 0\nparam save\nparam show MAV_SYS_ID\n' \
			$((i + 1)) > "$M/first-boot.nsh"
		{ board_config "$ONE/first-boot-config.txt" "$M"
		  echo "DEVICE_CONFIG_STM32_UART_RX_FILE $M/first-boot.nsh"; } > "$M/first-boot-config.txt"
		"$ATHRILL" -c1 -m "$ONE/memory.txt" -d "$M/first-boot-config.txt" -t 10800000000 "$ELF" > "$M/first-boot.log" 2>&1 || true
		if ! grep -q "SYS_AUTOSTART: curr: 0 -> new: 4019" "$M/first-boot.log" \
			|| ! grep -aq "MAV_SYS_ID .*: $((i + 1))" "$M/first-boot.log" \
			|| grep -aq "Parameter .* not found" "$M/first-boot.log"; then
			echo "first boot of machine $i failed, see $M/first-boot.log" >&2
			rm -f "$M/fram.bin"
			exit 1
		fi
	fi
	{ board_config "$ONE/device_config.txt" "$M"
	  echo "HAKO_AIRCRAFT_CONFIG_PATH $WORK/airframe"
	  echo "HAKO_AIRCRAFT_WORKER 1"
	  echo "DEVICE_CONFIG_STM32_JIT 1"
	  echo "DEVICE_CONFIG_DEVICE_TICK_SKIP 1"
	  echo "DEBUG_FUNC_REAL_TIME 1"
	  echo "DEVICE_CONFIG_STM32_UART2_UDP_PEER_1 127.0.0.1@$((19410 + i))"
	  echo "DEVICE_CONFIG_STM32_UART2_UDP_PEER_2 127.0.0.1@14550"
	  if [ -n "$EXTRA" ]; then cat "$EXTRA"; fi; } > "$M/device_config.txt"
	ARGS="$ARGS --machine -c1 -m $ONE/memory.txt -d $M/device_config.txt --console-log $M/console.txt --log $M/log.txt $ELF"
done
echo "two PX4 on Athrill, two x500 in one world"
echo "  MAVLink: UDP 127.0.0.1:19410 and 19411 (hawkeye -n 2), and 127.0.0.1:14550 (QGroundControl)"
echo "  consoles: $CONSOLE --port $CONSOLE_PORT --machine-id 0"
echo "            $CONSOLE --port $CONSOLE_PORT --machine-id 1"
echo "  Ctrl-] then q leaves the console."
if [ ! -x "$CONSOLE" ]; then
	echo "  To build athrill-console, use ATHRILL_ENABLE_MULTI_INSTANCE=ON."
fi
cd "$DRONE_ROOT"
# shellcheck disable=SC2086
exec "$ATHRILL" --console-port "$CONSOLE_PORT" $ARGS
