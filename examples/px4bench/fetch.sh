#!/bin/sh
# Fetches PX4's bench-test suite (Tools/bench_test of PX4-Autopilot, "px4bench")
# at the commit pinned in versions.txt, and nothing else of PX4:
#   athrill-target-stm32/examples/px4bench/fetch.sh [directory]
# Run it from the directory that holds athrill-target-stm32. The default
# directory is px4bench; the suite is then px4bench/Tools/bench_test.
set -e
OUT=${1:-px4bench}
COMMIT=$(awk '$1 == "px4bench" { print $2 }' athrill-target-stm32/versions.txt)
if [ -z "$COMMIT" ]; then
	echo "no px4bench line in athrill-target-stm32/versions.txt (run from the directory that holds it)" >&2
	exit 1
fi
if [ -e "$OUT" ]; then
	echo "$OUT exists"
	exit 0
fi
git init -q "$OUT"
git -C "$OUT" remote add origin https://github.com/PX4/PX4-Autopilot.git
git -C "$OUT" sparse-checkout set --no-cone /Tools/bench_test/
git -C "$OUT" fetch -q --depth 1 --filter=blob:none origin "$COMMIT"
git -C "$OUT" checkout -q FETCH_HEAD
echo "px4bench at $(git -C "$OUT" rev-parse --short HEAD): $OUT/Tools/bench_test"
