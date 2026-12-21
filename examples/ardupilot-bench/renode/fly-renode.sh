#!/bin/sh
# ArduCopter under Renode with ArduPilot's SITL quad as physics (renode-physics, in lockstep over TCP): the same
# fly.py as on Athrill (examples/ardupilot-hakoniwa) takes off to 2.5 m, holds 40 s and prints the RTF of the hold.
# The sensors are those of bench-renode.sh. The first call writes copter-physics.parm into a copy of this example's
# F-RAM seed (BRD_IO_ENABLE=0); every run then starts from a copy of that state.
# Usage: fly-renode.sh <ardupilot-checkout> <renode> <arducopter.elf> [runs] [state-dir]
#   ardupilot-checkout: Tools/renode, with build/sitl/tool/renode-physics built, and Tools/renode/gen_board.py
#     sending the FMU's motor outputs to physics channels 1 to 4 (docs/ardupilot.md, "Renode with physics")
# Needs python3 with pymavlink. Stops every Renode and renode-physics process when a run ends.
set -e
if [ $# -lt 3 ]; then
	echo "usage: $0 <ardupilot-checkout> <renode> <arducopter.elf> [runs] [state-dir]" >&2
	exit 1
fi
HERE=$(cd "$(dirname "$0")" && pwd)
FLY=$(cd "$HERE/../../ardupilot-hakoniwa" && pwd)/fly.py
AP=$(cd "$1" && pwd)
RENODE=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
ELF=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
RUNS=${4:-3}
STATE=${5:-$HERE/state-fly}
mkdir -p "$STATE"
STATE=$(cd "$STATE" && pwd)
PHYSICS=$AP/build/sitl/tool/renode-physics
if [ ! -x "$PHYSICS" ]; then
	echo "no $PHYSICS: ./waf configure --board sitl && ./waf renode-physics in $AP" >&2
	exit 1
fi

start() {	# state-dir log-prefix
	"$PHYSICS" --physics-port 9002 --model quad > "$2-physics.log" 2>&1 &
	PHYSICS_PID=$!
	sleep 2
	rm -f "$1/stdin"
	mkfifo "$1/stdin"
	exec 3<>"$1/stdin"
	(cd "$AP" && python3 Tools/renode/run.py Pixhawk4 --elf "$ELF" \
		--renode "$RENODE" --unthrottled --no-xterm --state-dir "$1" \
		--imu icm20689 --imu bmi055_a --imu bmi055_g \
		--device '{"device":"ublox-gps","port":"SERIAL3"}' --device '{"device":"ist8310-compass","port":"I2C1"}' \
		--exec "cpu PerformanceInMips 462" \
		--exec 'sysbus.physics Connect 9002 "quad" -35.3632610 149.1652300 584.0 353.0 400' \
		<&3 > "$2-renode.log" 2>&1) &
	sleep 3
}
stop() {
	pkill -f 'Tools/renode/run.py' || true
	pkill -f 'Renode.dll' || true
	kill "$PHYSICS_PID" 2>/dev/null || true
	exec 3>&-
	sleep 2
}

if [ ! -f "$STATE/base/fram.img" ]; then
	rm -rf "$STATE/base.new"
	mkdir -p "$STATE/base.new"
	cp "$HERE/../fram-brd-io-disabled.bin" "$STATE/base.new/fram.img"
	start "$STATE/base.new" "$STATE/params"
	if python3 "$HERE/set-params.py" tcp:127.0.0.1:5762 "$HERE/copter-physics.parm"; then
		stop
		rm -f "$STATE/base.new/stdin"
		mv "$STATE/base.new" "$STATE/base"
	else
		stop
		echo "the parameters were not written; see $STATE/params-renode.log" >&2
		exit 1
	fi
fi

RUN=1
while [ $RUN -le "$RUNS" ]; do
	rm -rf "$STATE/run"
	cp -R "$STATE/base" "$STATE/run"
	start "$STATE/run" "$STATE/fly-$RUN"
	python3 "$HERE/fly-connect.py" "$FLY" tcp:127.0.0.1:5762 > "$STATE/fly-$RUN.log" 2>&1 || true
	stop
	echo "renode fly run$RUN: $(grep -h -E 'RTF|last 10 s|PASS|FAIL' "$STATE/fly-$RUN.log" | tr '\n' ' ')"
	RUN=$((RUN + 1))
done
