#!/bin/sh
# Builds Zephyr's hello_world, synchronization and philosophers samples for
# Zephyr's nucleo_f767zi and nucleo_h743zi boards, unchanged, in Docker:
#   examples/zephyr/build.sh [board]...
# For mimxrt1064_evk, which is only built when it is named: hello_world,
# echo_bot and Zephyr's tests of its UART drivers, also unchanged.
# Sources at the revisions of revisions.txt and the Zephyr SDK's Arm
# compiler (checked against the SDK's sha256.sum) go into work/; the ELFs
# into work/elf/<sample>-<board>.elf. Needs Docker, git and curl.
set -eu
BOARDS=${*:-nucleo_f767zi nucleo_h743zi}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$HERE/work
rev() { awk -v k="$1" '$1 == k { print $2 }' "$HERE/revisions.txt"; }
SDK=$(rev sdk)
mkdir -p "$WORK/src/modules/hal" "$WORK/sdk" "$WORK/elf"

fetch() {	# repository, directory, revision
	if [ "$(git -C "$2" rev-parse HEAD 2>/dev/null || true)" = "$3" ]; then
		return
	fi
	rm -rf "$2"
	git init -q "$2"
	git -C "$2" fetch -q --depth 1 "https://github.com/zephyrproject-rtos/$1" "$3"
	git -C "$2" checkout -q FETCH_HEAD
}
echo "sources (revisions.txt)"
fetch zephyr "$WORK/src/zephyr" "$(rev zephyr)"
fetch cmsis "$WORK/src/modules/hal/cmsis" "$(rev cmsis)"
fetch CMSIS_6 "$WORK/src/modules/hal/cmsis_6" "$(rev cmsis_6)"
MODULES='/src/modules/hal/cmsis;/src/modules/hal/cmsis_6'
case " $BOARDS " in
*" nucleo_"*)
	fetch hal_stm32 "$WORK/src/modules/hal/stm32" "$(rev hal_stm32)"
	MODULES="$MODULES;/src/modules/hal/stm32" ;;
esac
case " $BOARDS " in
*" mimxrt1064_evk "*)	# about 40 of its 780 MB
	NXP=$WORK/src/modules/hal/nxp
	if [ "$(git -C "$NXP" rev-parse HEAD 2>/dev/null || true)" != "$(rev hal_nxp)" ]; then
		rm -rf "$NXP"
		git init -q "$NXP"
		git -C "$NXP" remote add origin https://github.com/zephyrproject-rtos/hal_nxp
		git -C "$NXP" config remote.origin.promisor true
		git -C "$NXP" config remote.origin.partialclonefilter blob:none
		SDKNG=mcux/mcux-sdk-ng
		# of the middleware only the files for CMake, which reads them in every build
		git -C "$NXP" sparse-checkout set --no-cone '/*' '!/*/' '/mcux/*' '!/mcux/*/' /zephyr/ /dts/nxp/imxrt/imxrt10xx/ \
			"/$SDKNG/*" "!/$SDKNG/*/" /$SDKNG/arch/ /$SDKNG/cmake/ /$SDKNG/components/ /$SDKNG/drivers/ /$SDKNG/devices/arm/ \
			"/$SDKNG/devices/RT/*" "!/$SDKNG/devices/RT/*/" /$SDKNG/devices/RT/periph/ /$SDKNG/devices/RT/RT1060/ \
			/$SDKNG/devices/RT/RT1064/ /$SDKNG/devices/RT/RT1050/MIMXRT1052/drivers/flexram/ \
			"/$SDKNG/middleware/usb/**/CMakeLists.txt" /mcux/middleware/CMakeLists.txt
		git -C "$NXP" fetch -q --depth 1 --filter=blob:none origin "$(rev hal_nxp)"
		git -C "$NXP" checkout -q FETCH_HEAD
	fi
	du -sh "$NXP"
	# read in every build, but for chips with a secure subsystem only
	mkdir -p "$NXP/mcux/middleware/mcux-secure-subsystem/zephyr"
	: > "$NXP/mcux/middleware/mcux-secure-subsystem/zephyr/CMakeLists.txt"
	echo "licence lines of the files taken one by one:"
	(cd "$NXP/mcux" && grep -riE "licen[sc]e|copyright|SPDX" mcux-sdk-ng/devices/arm mcux-sdk-ng/devices/RT/RT1050 \
		mcux-sdk-ng/middleware middleware || true)
	MODULES="$MODULES;/src/modules/hal/nxp" ;;
esac

# The SDK for the Docker host's architecture (Linux aarch64 or x86_64).
case $(docker info --format '{{.Architecture}}') in
aarch64|arm64) HOST=linux-aarch64 ;;
*) HOST=linux-x86_64 ;;
esac
DIR=$WORK/sdk/zephyr-sdk-$SDK-$HOST
if [ ! -x "$DIR/arm-zephyr-eabi/bin/arm-zephyr-eabi-gcc" ]; then
	echo "Zephyr SDK $SDK ($HOST, minimal + arm-zephyr-eabi)"
	URL=https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$SDK
	# a file already here is kept (its hash is checked below)
	get() { [ -s "$1" ] || curl -fsSLO --retry 5 --retry-all-errors "$URL/$1"; }
	cd "$WORK/sdk"
	MIN=zephyr-sdk-${SDK}_${HOST}_minimal.tar.xz
	ARM=toolchain_gnu_${HOST}_arm-zephyr-eabi.tar.xz
	get sha256.sum
	get $MIN
	get $ARM
	grep -E " ($MIN|$ARM)\$" sha256.sum | sha256sum -c - 2>/dev/null || grep -E " ($MIN|$ARM)\$" sha256.sum | shasum -a 256 -c -
	rm -rf "$DIR" "zephyr-sdk-$SDK"
	tar -xf "$MIN"
	mkdir -p "zephyr-sdk-$SDK/gnu"
	(cd "zephyr-sdk-$SDK/gnu" && tar -xf "../../$ARM")
	(cd "zephyr-sdk-$SDK" && ln -sf gnu/* .)
	mv "zephyr-sdk-$SDK" "$DIR"
	rm -f "$MIN" "$ARM"
	cd "$HERE"
fi

docker build -q -t athrill-zephyr-build "$HERE" > /dev/null
build() {	# board, name of the ELF, application in Zephyr, more for CMake
	board=$1 name=$2 app=$3
	shift 3
	echo "build $name for $board"
	docker run --rm -v "$WORK/src:/src" -v "$DIR:/sdk:ro" -v "$HERE:/examples:ro" athrill-zephyr-build sh -c '
		set -e
		git config --global --add safe.directory "*"
		export ZEPHYR_BASE=/src/zephyr ZEPHYR_SDK_INSTALL_DIR=/sdk ZEPHYR_TOOLCHAIN_VARIANT=zephyr
		out=/src/build/$1 app=$2
		shift 2
		rm -rf "$out"
		{ cmake -S "/src/zephyr/$app" -B "$out" -GNinja "$@" && ninja -C "$out"; } > "$out.log" 2>&1 || {
			tail -n 60 "$out.log"
			exit 1
		}' sh "$name-$board" "$app" "-DBOARD=$board" "-DZEPHYR_MODULES=$MODULES" "$@"
	cp "$WORK/src/build/$name-$board/zephyr/zephyr.elf" "$WORK/elf/$name-$board.elf"
}
mkdir -p "$WORK/src/build"
for board in $BOARDS; do
	case $board in
	mimxrt1064_evk)
		build $board hello_world samples/hello_world
		build $board echo_bot samples/drivers/uart/echo_bot
		# The tests are built with assertions. One of them finds that Athrill has no memory protection unit.
		UART=tests/drivers/uart MPU=-DCONFIG_ARM_MPU=n
		build $board uart_basic_api $UART/uart_basic_api $MPU
		build $board uart_basic_api_poll $UART/uart_basic_api $MPU -DCONF_FILE=prj_poll.conf
		build $board uart_basic_api_shell $UART/uart_basic_api $MPU -DCONF_FILE=prj_shell.conf
		build $board uart_interrupt_api $UART/uart_interrupt_api $MPU
		build $board uart_elementary $UART/uart_elementary $MPU \
			-DEXTRA_DTC_OVERLAY_FILE=/examples/mimxrt1064_evk-loopback.overlay ;;
	*)
		for sample in hello_world synchronization philosophers; do
			build $board $sample samples/$sample
		done ;;
	esac
done
ls -l "$WORK/elf"
