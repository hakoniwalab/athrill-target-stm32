#!/bin/sh
# The Renode comparison of docs/ardupilot.md, interleaved: each round runs, one emulator at a time,
#   1. Renode, no physics           (renode/bench-renode.sh)
#   2. Athrill, no physics          (bench-athrill.sh)
#   3. Renode, with physics, fly.py (renode/fly-renode.sh)
#   4. Athrill, with physics, fly.py (fly-athrill.sh)
# and logs the date, the power source and the load average before each step.
# Usage: compare.sh <ardupilot-checkout> <renode> <arducopter.elf> <athrill3> <libhako_sensor_device_inproc> [rounds]
# Set HAKO_DRONE_ROOT as for fly-athrill.sh, and ATHRILL_DEVICE_DIR unless athrill-device is cloned next to this
# repository (the board files come from there). Athrill runs with the JIT and tick skip.
set -e
if [ $# -lt 5 ]; then
	echo "usage: $0 <ardupilot-checkout> <renode> <arducopter.elf> <athrill3> <libhako_sensor_device_inproc> [rounds]" >&2
	exit 1
fi
HERE=$(cd "$(dirname "$0")" && pwd)
ROUNDS=${6:-3}
FAST=$HERE/fast.txt
printf 'DEVICE_CONFIG_STM32_JIT 1\nDEVICE_CONFIG_DEVICE_TICK_SKIP 1\n' > "$FAST"
host() {
	echo "# $(date '+%Y-%m-%d %H:%M:%S') $(pmset -g batt 2>/dev/null | sed -n 1p | sed "s/Now drawing from //") load$(uptime | sed 's/.*load average[s]*://')"
}
R=1
while [ $R -le "$ROUNDS" ]; do
	echo "## round $R"
	host; sh "$HERE/renode/bench-renode.sh" "$1" "$2" "$3" 1
	host; sh "$HERE/bench-athrill.sh" "$3" "$4" "$FAST" 1
	host; sh "$HERE/renode/fly-renode.sh" "$1" "$2" "$3" 1
	host; sh "$HERE/fly-athrill.sh" "$3" "$4" "$5" "$FAST" 1
	R=$((R + 1))
done
host
