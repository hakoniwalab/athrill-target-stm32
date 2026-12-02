# Board Devicetrees for the examples, sourced (POSIX sh).
#
# The boards are described only by their Devicetree, kept in athrill-device
# (boards/<board>/<name>.dtb); there is no board code in this target.
# athrill-device is found through ATHRILL_DEVICE_DIR, else the checkout next
# to this repository. EXAMPLES is this examples directory; set it before
# sourcing when the script is not directly in examples/<example>/.

# resolved once, absolute: the scripts cd into their work directories
BOARDS_ATHRILL_DEVICE_DIR="${ATHRILL_DEVICE_DIR:-$(cd "${EXAMPLES:-$(dirname "$0")/..}/../.." && pwd)/athrill-device}"
if [ -d "$BOARDS_ATHRILL_DEVICE_DIR" ]; then
	BOARDS_ATHRILL_DEVICE_DIR=$(cd "$BOARDS_ATHRILL_DEVICE_DIR" && pwd)
fi
athrill_device_dir() {
	echo "$BOARDS_ATHRILL_DEVICE_DIR"
}

# Python 3 for the examples: python3, else the py launcher of python.org Python
# on Windows, which installs python and py but no python3.
athrill_python() {
	if python3 -c '' > /dev/null 2>&1; then
		python3 "$@"
	else
		py -3 "$@"
	fi
}

board_dtb() {	# board, name -> path of the DTB
	# Git Bash on Windows: the native athrill3 reads C:/... paths, not /c/...
	if command -v cygpath > /dev/null 2>&1; then
		cygpath -m "$(athrill_device_dir)/boards/$1/$2.dtb"
	else
		echo "$(athrill_device_dir)/boards/$1/$2.dtb"
	fi
}
