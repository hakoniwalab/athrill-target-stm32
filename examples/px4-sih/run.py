"""Run PX4 SIH on the emulated Pixhawk 4."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from sd_image import make_sd_image


BAUD_RATES = (
    50, 75, 110, 134, 150, 200, 300, 600, 1200, 1800, 2400, 4800, 9600,
    19200, 38400, 57600, 115200, 230400, 460800, 500000, 921600, 1000000,
    1500000, 2000000, 3000000,
)
BOOT_LIMIT = "4000000000"


def baud_rate(value):
    try:
        rate = int(value)
    except ValueError:
        rate = None
    if rate not in BAUD_RATES:
        accepted = ", ".join(str(rate) for rate in BAUD_RATES)
        raise argparse.ArgumentTypeError(f"invalid baud rate {value!r}. Accepted rates: {accepted}")
    return rate


def tcp_port(value):
    if not re.fullmatch(r"[0-9]+", value) or not 0 <= int(value) <= 65535:
        raise argparse.ArgumentTypeError(f"expected a TCP port from 0 to 65535, got {value!r}")
    return int(value)


def board_dtb(directory):
    override = os.environ.get("DEVICE_CONFIG_DEVICE_TREE")
    if override:
        return Path(override)
    bundled = directory / "pixhawk4.dtb"
    if bundled.is_file():
        return bundled
    device_dir = os.environ.get("ATHRILL_DEVICE_DIR") or directory.parents[2] / "athrill-device"
    return Path(device_dir) / "boards" / "pixhawk4" / "pixhawk4.dtb"


def parse_args(directory):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", nargs="?", type=Path, default=directory / "px4_fmu-v5_default.elf")
    parser.add_argument("--athrill", type=Path, help="path to the athrill3 executable")
    parser.add_argument("--baud", type=baud_rate, default=921600, help="TELEM1 baud (default: 921600)")
    parser.add_argument("--port", type=tcp_port, default=os.environ.get("ATHRILL_MAVLINK_TCP_PORT") or "5760",
                        help="MAVLink TCP port (default: ATHRILL_MAVLINK_TCP_PORT or 5760)")
    args = parser.parse_args()

    if not args.elf.is_file():
        parser.error(f"PX4 ELF not found: {args.elf}. Pass its path as the positional argument.")
    if args.athrill is None:
        name = "athrill3.exe" if os.name == "nt" else "athrill3"
        args.athrill = directory / name
        if not args.athrill.is_file():
            args.athrill = directory.parents[1] / "build" / name
    if not args.athrill.is_file():
        parser.error(f"Athrill executable not found: {args.athrill}. Set --athrill PATH.")
    if not os.access(args.athrill, os.X_OK):
        parser.error(f"Athrill path is not executable: {args.athrill}")
    args.dtb = board_dtb(directory)
    if not args.dtb.is_file():
        parser.error(f"Pixhawk 4 DTB not found: {args.dtb}. Set DEVICE_CONFIG_DEVICE_TREE.")

    args.elf = str(args.elf.resolve())
    args.athrill = str(args.athrill.resolve())
    args.dtb = args.dtb.resolve().as_posix()
    return args


def write_config(template, output, args, nsh=None):
    settings = {"DEVICE_CONFIG_STM32_UART2_TCP_PORT": args.port}
    if nsh is not None:
        settings["DEVICE_CONFIG_STM32_UART_RX_FILE"] = nsh

    lines = []
    for line in Path(template).read_text(encoding="utf-8").splitlines():
        key = line.partition(" ")[0]
        if key in settings:
            line = f"{key} {settings[key]}"
        lines.append(line)
    lines.append(f"DEVICE_CONFIG_DEVICE_TREE {args.dtb}")
    Path(output).write_bytes(("\n".join(lines) + "\n").encode("utf-8"))


def command(args, config, limit):
    return [args.athrill, "-c1", "-m", "memory.txt", "-d", config, "-t", limit, args.elf]


def short_boot(args, config, log):
    # As in run.sh, the console confirms success when the cycle limit stops the boot.
    with log.open("wb") as output:
        subprocess.run(command(args, config, BOOT_LIMIT), stdout=output, stderr=subprocess.STDOUT)
    return log.read_text(encoding="utf-8", errors="replace")


def first_boot(args, fram):
    log = Path("first-boot.log")
    print("first boot: SYS_AUTOSTART 1100 (SIH quadcopter X) into fram.bin ...", flush=True)
    try:
        console = short_boot(args, "first-boot-config.run", log)
        if "SYS_AUTOSTART: curr: 0 -> new: 1100" not in console or not fram.is_file():
            raise RuntimeError("SYS_AUTOSTART confirmation or fram.bin is missing")
    except (OSError, RuntimeError, KeyboardInterrupt):
        print(f"first boot failed, see {log.resolve()}", file=sys.stderr)
        fram.unlink(missing_ok=True)
        raise


def apply_parameters(args, fram, stamp):
    params = {"SER_TEL1_BAUD": args.baud, "MAV_0_RATE": 0}
    requested = "".join(f"{name} {value}\n" for name, value in params.items())
    if stamp.exists() and stamp.read_text(encoding="ascii", errors="replace").split() == requested.split():
        return

    nsh = Path("baud-params.nsh")
    config = "baud-params-config.run"
    log = Path("baud-params.log")
    script = "sleep 4\n"
    script += "".join(f"param set {name} {value}\n" for name, value in params.items())
    script += "param save\n"
    script += "".join(f"param show {name}\n" for name in params)
    nsh.write_bytes(script.encode("ascii"))
    write_config("first-boot-config.txt", config, args, nsh.name)

    backup = fram.with_suffix(".bin.bak")
    pending_stamp = stamp.with_suffix(".params.tmp")
    shutil.copy2(fram, backup)
    try:
        console = short_boot(args, config, log)
        if "Param save failed" in console or not fram.is_file():
            raise RuntimeError("PX4 did not save the requested parameters")
        for name, value in params.items():
            # PX4 prints the parameter indices and marks unsaved values with '*'.
            shown = rf"(?m)^[ \tx+]*{name} \[-?\d+,\d+\] : {value}[ \t]*$"
            if not re.search(shown, console):
                raise RuntimeError(f"PX4 did not confirm {name} {value}")
        pending_stamp.write_bytes(requested.encode("ascii"))
        pending_stamp.replace(stamp)
    except (OSError, RuntimeError, KeyboardInterrupt):
        print(f"baud configuration failed, see {log.resolve()}", file=sys.stderr)
        backup.replace(fram)
        raise
    else:
        backup.unlink()
    finally:
        pending_stamp.unlink(missing_ok=True)


def run_foreground(argv):
    if os.name != "nt":
        os.execv(argv[0], argv)
    with subprocess.Popen(argv) as process:
        try:
            # Use a bounded wait so Python can handle Ctrl+C while the child runs.
            while True:
                try:
                    return process.wait(timeout=0.25)
                except subprocess.TimeoutExpired:
                    continue
        except KeyboardInterrupt:
            # The child shares the console and receives Ctrl+C as well.
            if process.poll() is None:
                process.terminate()
            return process.wait()


def main():
    directory = Path(__file__).resolve().parent
    args = parse_args(directory)
    os.chdir(directory)
    make_sd_image("sd.img")

    fram = Path("fram.bin")
    stamp = Path("fram.params")
    write_config("first-boot-config.txt", "first-boot-config.run", args)
    if not fram.exists():
        # Any stamp from a previous F-RAM image no longer applies.
        stamp.unlink(missing_ok=True)
        first_boot(args, fram)
    apply_parameters(args, fram, stamp)
    write_config("device_config.txt", "device_config.run", args)

    print(f"PX4 on Athrill; connect QGroundControl to TCP 127.0.0.1:{args.port}", flush=True)
    return run_foreground(command(args, "device_config.run", "-1"))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError) as error:
        sys.exit(f"run.py: {error}")
    except KeyboardInterrupt:
        sys.exit(130)
