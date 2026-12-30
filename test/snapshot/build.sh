#!/bin/sh
set -eu
cd "$(dirname "$0")"
build() {
    output=$1
    shift
    arm-none-eabi-gcc -mthumb -mfloat-abi=hard -nostdlib -Wl,--build-id=none \
        -Wl,-Ttext=0x08000100,--section-start=.vectors=0x08000000,-e,reset \
        "$@" guest.S -o "$output"
}
build guest.elf -mcpu=cortex-m4 -mfpu=fpv4-sp-d16
build guest-m7.elf -mcpu=cortex-m7 -mfpu=fpv5-d16 -DDOUBLE
