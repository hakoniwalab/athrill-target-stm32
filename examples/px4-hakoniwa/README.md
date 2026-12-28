# examples/px4-hakoniwa

## `run.py`

Run `python3 run.py` from this directory to start PX4 with the Hakoniwa Drone x500 in process. It uses the
`x500-gps` airframe with realistic GPS and runs at real time. MAVLink goes over UDP to Hawkeye at
`127.0.0.1:19410` and QGroundControl at `127.0.0.1:14550`. Stop with Ctrl+C.

| Option | Purpose |
| --- | --- |
| `[ELF]`, `--athrill PATH`, `--device PATH` | Override the firmware, emulator, or in-process sensor library. |
| `--drone DIR`, `--airframe PATH` | Select the unpacked Drone release or airframe. Defaults can be set with `HAKO_DRONE_ROOT` and `HAKO_AIRCRAFT_CONFIG_PATH`. |
| `--udp HOST@PORT`, `--tcp PORT` | Replace the default UDP peers with up to eight `--udp` options, or serve TCP on localhost. Use `--tcp 5760` with `fly.py`. |
| `--baud RATE` | Set TELEM1 baud. The default is `921600`. |
| `--no-sd-card` | Run without the emulated SD card: no 1 GB `sd.img` is made. PX4 then keeps no flight log, and reports the missing card at each start. |
| `--takeoff` | Request takeoff from the PX4 console and retry on denial. |
| `--no-real-time`, `--config FILE` | Disable real-time pacing or append extra device configuration. |

Use `DEVICE_CONFIG_DEVICE_TREE` to select a DTB and `ATHRILL_DEVICE_DIR` to point to an `athrill-device`
checkout. The first launch creates `sd.img` and saves the x500 parameters in `fram.bin`. It then sets `SER_TEL1_BAUD`, `MAV_0_RATE 0` and `EKF2_HGT_REF 0` (the barometer as the height reference, because the GPS drifts) and keeps them in `fram.params`. Remove both files
to rebuild them with the current tune. Use `run.sh` for aircraft-service mode.

For a pass/fail hover check with `fly.py`, use `--tcp 5760 --no-real-time` and give `--airframe` Hakoniwa Drone's `config/drone/x500-athrill-px4`. The GPS
drift of the default `x500-gps` moves the home altitude, and the height can then miss `fly.py`'s 0.3 m band.

## SD card logs

List the PX4 files with `python3 get-sd-file.py sd.img --list`; copy the latest flight log without mounting the
image with `python3 get-sd-file.py sd.img --newest '*.ulg' flight.ulg`.
