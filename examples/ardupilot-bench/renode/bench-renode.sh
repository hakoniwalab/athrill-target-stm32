#!/bin/sh
# RTF of ArduCopter under Renode, no physics, with the Pixhawk 4's sensors as on the Athrill board: the ICM-20689
# and the BMI055 (accelerometer and gyro), the u-blox GPS on SERIAL3 and the IST8310 compass on I2C1, at
# ArduPilot's default 462 MIPS. Every run starts from this example's F-RAM seed (BRD_IO_ENABLE=0) and is measured
# over virtual 20 to 80 s by measure-rtf.py.
# Usage: bench-renode.sh <ardupilot-checkout> <renode> <arducopter.elf> [runs] [state-dir]
#   ardupilot-checkout: ArduPilot with Tools/renode (run.py)
#   renode: the renode launcher of ArduPilot's performance branch
# Needs python3 with pymavlink, and what Tools/renode/run.py needs. Run one emulator at a time: the script stops
# every Renode process when a run ends.
set -e
if [ $# -lt 3 ]; then
	echo "usage: $0 <ardupilot-checkout> <renode> <arducopter.elf> [runs] [state-dir]" >&2
	exit 1
fi
HERE=$(cd "$(dirname "$0")" && pwd)
AP=$(cd "$1" && pwd)
RENODE=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
ELF=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
RUNS=${4:-3}
STATE=${5:-$HERE/state}
mkdir -p "$STATE"
STATE=$(cd "$STATE" && pwd)

# Renode's monitor quits at the end of its input: keep stdin open with a FIFO.
rm -f "$STATE/stdin"
mkfifo "$STATE/stdin"
exec 3<>"$STATE/stdin"

RUN=1
while [ $RUN -le "$RUNS" ]; do
	cp "$HERE/../fram-brd-io-disabled.bin" "$STATE/fram.img"
	(cd "$AP" && python3 Tools/renode/run.py Pixhawk4 --elf "$ELF" \
		--renode "$RENODE" --unthrottled --no-xterm --state-dir "$STATE" \
		--imu icm20689 --imu bmi055_a --imu bmi055_g \
		--device '{"device":"ublox-gps","port":"SERIAL3"}' --device '{"device":"ist8310-compass","port":"I2C1"}' \
		--exec "cpu PerformanceInMips 462" <&3 > "$STATE/renode-bench-$RUN.log" 2>&1) &
	python3 "$HERE/measure-rtf.py" "renode run$RUN" || true
	pkill -f 'Tools/renode/run.py' || true
	pkill -f 'Renode.dll' || true
	sleep 2
	RUN=$((RUN + 1))
done
exec 3>&-
rm -f "$STATE/stdin"
