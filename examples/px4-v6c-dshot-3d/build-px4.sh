#!/bin/sh
# The two firmwares of Trial B, built from PX4 v1.17.0 in PX4's own build image:
#   examples/px4-v6c-dshot-3d/build-px4.sh <PX4-Autopilot checkout at v1.17.0> <output.elf> [fixed]
# Without "fixed" the firmware is v1.17.0 as released; with it, px4-26685-v1.17.0.patch is applied for the build
# and reverted afterwards. Both use px4io/px4-dev:v1.17.0-beta1 and the same build path, so they differ only by the
# patch (and the build date PX4 embeds). PX4 embeds the source path in the firmware: the checkout is mounted at
# PX4_BUILD_PATH (default /px4) inside the container. The checkout must be clean, at v1.17.0, with its submodules.
# NuttX keeps generated files with the path of the last build in its source tree: the untracked files of the NuttX
# and NuttX apps submodules are removed before each build (git clean -fdx in those two submodules).
set -eu
if [ $# -lt 2 ]; then
	echo "usage: $0 <PX4-Autopilot at v1.17.0> <output.elf> [fixed]" >&2
	exit 2
fi
PX4=$(cd "$1" && pwd)
OUT=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
FIXED=${3:-}
DIR=$(cd "$(dirname "$0")" && pwd)
IMAGE=px4io/px4-dev:v1.17.0-beta1
INSIDE=${PX4_BUILD_PATH:-/px4}
test "$(git -C "$PX4" rev-parse HEAD)" = d6f12ad1c4f70ad3230afd7d86e971421e02fef4 || { echo "$PX4 is not at v1.17.0" >&2; exit 2; }
test -z "$(git -C "$PX4" status --porcelain --untracked-files=no)" || { echo "$PX4 has local changes" >&2; exit 2; }
if [ "$FIXED" = fixed ]; then
	git -C "$PX4" apply "$DIR/px4-26685-v1.17.0.patch"
fi
status=0
docker run --rm -v "$PX4:$INSIDE" -w "$INSIDE" "$IMAGE" sh -c \
	'git config --global --add safe.directory "*" && git -C platforms/nuttx/NuttX/nuttx clean -fdxq && git -C platforms/nuttx/NuttX/apps clean -fdxq && rm -rf build/px4_fmu-v6c_default && make px4_fmu-v6c_default' \
	|| status=$?
if [ "$FIXED" = fixed ]; then
	git -C "$PX4" apply -R "$DIR/px4-26685-v1.17.0.patch"
fi
if [ "$status" -ne 0 ]; then
	echo "build failed" >&2
	exit "$status"
fi
cp "$PX4/build/px4_fmu-v6c_default/px4_fmu-v6c_default.elf" "$OUT"
shasum -a 256 "$OUT" 2>/dev/null || sha256sum "$OUT"
