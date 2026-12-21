#!/bin/sh
# RTF of ArduCopter on Athrill STM32, no physics, the same workload as renode/bench-renode.sh: two runs per
# measurement, one to virtual 20 s and one to 80 s (run-full.sh); the RTF is 60 s over the difference of their wall
# times. Athrill is deterministic, so both runs execute the same instructions up to 20 s; the script prints the
# instruction count of each run.
# Usage: bench-athrill.sh <arducopter.elf> <athrill3> [extra-config] [runs]
#   extra-config: for example a file with DEVICE_CONFIG_STM32_JIT 1 and DEVICE_CONFIG_DEVICE_TICK_SKIP 1
set -e
if [ $# -lt 2 ]; then
	echo "usage: $0 <arducopter.elf> <athrill3> [extra-config] [runs]" >&2
	exit 1
fi
HERE=$(cd "$(dirname "$0")" && pwd)
ELF=$1
ATHRILL=$2
EXTRA=${3:-}
RUNS=${4:-3}
now() { python3 -c 'import time; print("%.3f" % time.time())'; }
wall() {	# clock-limit -> wall seconds; prints the instruction count to stderr
	T0=$(now)
	# athrill3 exits with status 1 at its clock limit: check that it stopped there instead.
	if [ -n "$EXTRA" ]; then
		sh "$HERE/run-full.sh" "$ELF" "$1" "$ATHRILL" "$EXTRA" > "$HERE/bench-athrill-$1.log" 2>&1 || true
	else
		sh "$HERE/run-full.sh" "$ELF" "$1" "$ATHRILL" > "$HERE/bench-athrill-$1.log" 2>&1 || true
	fi
	T1=$(now)
	if ! grep -a -q "EXIT for timeout($1)" "$HERE/bench-athrill-$1.log"; then
		echo "athrill did not run to its clock limit $1; see $HERE/bench-athrill-$1.log" >&2
		exit 1
	fi
	echo "  $1 clocks: $(grep -a -o 'steps=[0-9]*' "$HERE/bench-athrill-$1.log" | tail -1)" >&2
	python3 -c "print('%.2f' % ($T1 - $T0))"
}
RUN=1
while [ $RUN -le "$RUNS" ]; do
	W20=$(wall 4320000000)
	W80=$(wall 17280000000)
	echo "athrill run$RUN wall 20 s: $W20 s, 80 s: $W80 s: RTF $(python3 -c "print('%.3f' % (60 / ($W80 - $W20)))")"
	RUN=$((RUN + 1))
done
