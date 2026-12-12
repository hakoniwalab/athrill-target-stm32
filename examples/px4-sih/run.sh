#!/bin/sh
# PX4 SIH on the emulated Pixhawk 4:
#   examples/px4-sih/run.sh <px4_fmu-v5_default.elf> [athrill3]
# Compatibility wrapper for run.py, which prepares the SD card, SIH
# airframe and TELEM1 settings, then runs PX4 with MAVLink over TCP.
set -e
if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
	echo "usage: $0 <px4_fmu-v5_default.elf> [athrill3]" >&2
	exit 1
fi
DIR=$(cd "$(dirname "$0")" && pwd)
if [ -n "${2:-}" ]; then
	set -- "$1" --athrill "$2"
else
	set -- -- "$1"
fi
if python3 -c '' > /dev/null 2>&1; then
	exec python3 "$DIR/run.py" "$@"
fi
exec py -3 "$DIR/run.py" "$@"
