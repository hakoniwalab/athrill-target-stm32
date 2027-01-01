# Save a board and go on from there

`athrill3` can save a whole running board: the CPU, its memory, every device and chip, the changes to the SD card and,
with an aircraft in the same process, the aircraft. Any number of runs can then start at that moment, instead of
booting and climbing again.

The STM32 CPU part version 2 includes the MPU registers and MMFAR. Version
1 snapshots require the earlier target. Restoring drops the cached windows.

**It works for Pixhawk 4 and Pixhawk 6C, and the file format can change.** The options, the rules and what a snapshot
contains are in Athrill's [Snapshots](https://github.com/toppers/athrill/blob/master/docs/snapshot.md).

## Try it with PX4

The released `athrill3` is built without it. Build with `-DATHRILL_ENABLE_MULTI_INSTANCE=ON`, as for
[several boards](two-machines.md#what-it-needs), then from the directory with the checkouts and `px4_fmu-v5_default.elf`:

```sh
athrill3=$PWD/athrill-target-stm32/build-multi/athrill3
bench=$PWD/athrill-target-stm32/examples/px4-bench
mkdir snapshot-work && cd snapshot-work
cp "$bench"/make-sd-image.sh "$bench"/memory.txt "$bench"/first-boot.nsh .
./make-sd-image.sh
grep -v UART2_TCP "$bench/first-boot-config.txt" > config.txt
echo "DEVICE_CONFIG_DEVICE_TREE $PWD/../athrill-device/boards/pixhawk4/pixhawk4.dtb" >> config.txt
```

Save at 3 s, while PX4 boots, and at 6 s to compare. Then go on from 3 s, save at 6 s again and compare:

```sh
$athrill3 --save 3s:booting --save 6s:first \
  --machine -c1 -m memory.txt -d config.txt -t 1300000000 ../px4_fmu-v5_default.elf
$athrill3 --restore booting --save 6s:second \
  --machine -c1 -m memory.txt -d config.txt -t 1300000000 ../px4_fmu-v5_default.elf
diff -r first second && echo same
```

The last command prints `same`. A snapshot of this board has about 3 MB.

## In flight

With an [in-process aircraft](https://github.com/hakoniwalab/athrill-device/blob/main/docs/in-process-aircraft.md) the
snapshot also has the aircraft, if its library supports it. From one moment of a flight you can go on with
[another wind](https://github.com/hakoniwalab/athrill-device/blob/main/docs/in-process-aircraft.md#wind-over-time) or
[other sensor noise](https://github.com/toppers/athrill/blob/master/docs/snapshot.md#from-one-moment-in-different-ways).

## Good to know

- **Compare with a run that also has `--save`.** `--save` and `--restore` stop the CPU at every `--max-delay-usec`, 1 ms
  by default. This can change when the firmware sees an event, so a run without them can differ.
- The JIT has to be on or off as in the run that saved.
- A snapshot holds the memory and the changes to the SD card. Look at what is in it before you give it away.
- A board with a device that cannot be saved is refused, with the names of all of them.
