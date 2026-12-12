#!/bin/sh
# Makes sd.img, the emulated microSD card: 1 GB, FAT32 without a partition
# table (the PX4 logs, the mission data and a parameter backup go there).
#
# The image is the same, byte for byte, on every host: the FAT32 layout of
# macOS newfs_msdos (-F 32 -v PX4SD) for 1 GB, written by python3 with a
# fixed volume serial and label date. Host formatters do not agree
# (mkfs.vfat chooses another size of the FAT), and PX4 then runs
# differently: a run on another host could not be identical. The file is
# sparse; it is made under another name and renamed only when complete.
# Usage: make-sd-image.sh [image]  (default: sd.img next to this script;
# a relative path is taken from this script's directory)
set -e
cd "$(dirname "$0")"
OUT=${1:-sd.img}
# Python 3: python3, else the py launcher (python.org Python on Windows has no
# python3). verify.sh copies this script and sd_image.py together.
if python3 -c '' > /dev/null 2>&1; then
	exec python3 sd_image.py -- "$OUT"
fi
exec py -3 sd_image.py -- "$OUT"
