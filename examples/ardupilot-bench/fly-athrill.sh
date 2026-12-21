#!/bin/sh
# ArduCopter on Athrill STM32 with the Hakoniwa Drone x500 in process (examples/ardupilot-hakoniwa/run.sh): fly.py
# takes off to 2.5 m, holds 40 s and prints the RTF of the hold. The board serves the same sensors as Renode's
# platform in renode/bench-renode.sh. The first run of a new work directory also writes the x500 parameters
# (run.sh's first boot); fly.py connects only once run.sh reports the flight is up.
# Usage: fly-athrill.sh <arducopter.elf> <athrill3> <libhako_sensor_device_inproc> [extra-config] [runs] [work-dir]
# Set HAKO_DRONE_ROOT to the unpacked Hakoniwa Drone release. Needs python3 with pymavlink.
set -e
if [ $# -lt 3 ]; then
	echo "usage: $0 <arducopter.elf> <athrill3> <libhako_sensor_device_inproc> [extra-config] [runs] [work-dir]" >&2
	exit 1
fi
if [ -z "${HAKO_DRONE_ROOT:-}" ]; then
	echo "set HAKO_DRONE_ROOT to the unpacked Hakoniwa Drone release" >&2
	exit 1
fi
HERE=$(cd "$(dirname "$0")" && pwd)
EX=$(cd "$HERE/../ardupilot-hakoniwa" && pwd)
ATHRILL=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
EXTRA=${4:-}
RUNS=${5:-3}
export ATHRILL_WORK_DIR=${6:-$HERE/work-fly}
export HAKO_AIRCRAFT_CONFIG_PATH=${HAKO_AIRCRAFT_CONFIG_PATH:-$EX/x500-athrill-ardupilot}
mkdir -p "$ATHRILL_WORK_DIR"
if lsof -nP -iTCP:5760 -sTCP:LISTEN > /dev/null 2>&1; then
	echo "TCP 5760 is in use: stop the other emulator first" >&2
	exit 1
fi
RUN=1
while [ $RUN -le "$RUNS" ]; do
	LOG=$ATHRILL_WORK_DIR/fly-$RUN
	sh "$EX/run.sh" "$1" "$ATHRILL" "$3" $EXTRA > "$LOG-athrill.log" 2>&1 &
	RUN_PID=$!
	T=0
	until grep -q 'aircraft in process' "$LOG-athrill.log" 2>/dev/null; do
		T=$((T + 1))
		if [ $T -gt 400 ] || ! kill -0 $RUN_PID 2>/dev/null; then
			echo "run.sh did not start the flight; see $LOG-athrill.log" >&2
			pkill -f "$ATHRILL" || true
			exit 1
		fi
		sleep 1
	done
	python3 "$EX/fly.py" > "$LOG.log" 2>&1 || true
	kill $RUN_PID 2>/dev/null || true
	pkill -f "$ATHRILL" || true
	T=0
	while pgrep -f "$ATHRILL" > /dev/null; do
		T=$((T + 1))
		[ $T -gt 30 ] && { echo "athrill3 did not stop" >&2; exit 1; }
		sleep 1
	done
	echo "athrill fly run$RUN: $(grep -h -E 'RTF|last 10 s|PASS|FAIL' "$LOG.log" | tr '\n' ' ')"
	RUN=$((RUN + 1))
done
