#!/bin/sh
# PX4 SIH on the emulated Pixhawk 4:
#   examples/px4-sih/run.sh <px4_fmu-v5_default.elf> [athrill3]
# The first run makes the SD card image and selects the SIH airframe
# (stored in the emulated F-RAM, fram.bin); every run then boots PX4 with
# MAVLink on TCP 127.0.0.1:5760 for QGroundControl. Stop with Ctrl+C.
# ATHRILL_MAVLINK_TCP_PORT=<port> listens on another port (for example when
# mavlink-router, whose own TCP server defaults to 5760, runs in front).
# Start again from scratch: rm fram.bin sd.img
set -e
if [ $# -lt 1 ]; then
	echo "usage: $0 <px4_fmu-v5_default.elf> [athrill3]" >&2
	exit 1
fi
ELF=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
DIR=$(cd "$(dirname "$0")" && pwd)
ATHRILL=${2:-$DIR/../../build/athrill3}
ATHRILL=$(cd "$(dirname "$ATHRILL")" && pwd)/$(basename "$ATHRILL")
. "$DIR/../boards.sh"
DTB=${DEVICE_CONFIG_DEVICE_TREE:-$(board_dtb pixhawk4 pixhawk4)}
PORT=${ATHRILL_MAVLINK_TCP_PORT:-5760}
case $PORT in
''|*[!0-9]*) echo "ATHRILL_MAVLINK_TCP_PORT must be a port number, not '$PORT'" >&2; exit 1 ;;
esac
cd "$DIR"
for c in first-boot-config device_config; do
	{
		sed "s/^DEVICE_CONFIG_STM32_UART2_TCP_PORT .*/DEVICE_CONFIG_STM32_UART2_TCP_PORT $PORT/" $c.txt
		printf 'DEVICE_CONFIG_DEVICE_TREE %s\n' "$DTB"
	} >$c.run
done
./make-sd-image.sh
if [ ! -e fram.bin ]; then
	echo "first boot: SYS_AUTOSTART 1100 (SIH quadcopter X) into fram.bin ..."
	"$ATHRILL" -c1 -m memory.txt -d first-boot-config.run -t 4000000000 "$ELF" > first-boot.log 2>&1 || true
	if ! grep -q "SYS_AUTOSTART: curr: 0 -> new: 1100" first-boot.log; then
		echo "first boot failed, see $DIR/first-boot.log" >&2
		rm -f fram.bin
		exit 1
	fi
fi
echo "PX4 on Athrill; connect QGroundControl to TCP 127.0.0.1:$PORT"
exec "$ATHRILL" -c1 -m memory.txt -d device_config.run -t -1 "$ELF"
