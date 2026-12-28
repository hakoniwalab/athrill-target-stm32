"""Run PX4 on the emulated Pixhawk 4 with the Hakoniwa x500 in process."""

import argparse
import importlib.util
import os
from pathlib import Path
from queue import Empty, Queue
import re
import shutil
import subprocess
import sys
from threading import Thread
import time


DIRECTORY = Path(__file__).resolve().parent
REPO = DIRECTORY.parent.parent
BUNDLED_DRONE = DIRECTORY / "hakoniwa-drone-core"
FIRST_BOOT_LIMIT = "8640000000"
BAUD_BOOT_LIMIT = "4000000000"
BAUD_RATES = (
    50, 75, 110, 134, 150, 200, 300, 600, 1200, 1800, 2400, 4800, 9600,
    19200, 38400, 57600, 115200, 230400, 460800, 500000, 921600, 1000000,
    1500000, 2000000, 3000000,
)
DEFAULT_PEERS = {"127.0.0.1@19410": "Hawkeye", "127.0.0.1@14550": "QGroundControl"}
TAKEOFF_EVENTS = re.compile(
    rb"(?P<prompt>nsh>)|(?P<denied>arming denied|takeoff denied|takeoff failed)"
    rb"|(?P<armed>armed by internal command)|(?P<detected>takeoff detected)",
    re.IGNORECASE,
)


def baud_rate(value):
    try:
        rate = int(value)
    except ValueError:
        rate = None
    if rate not in BAUD_RATES:
        accepted = ", ".join(str(rate) for rate in BAUD_RATES)
        raise argparse.ArgumentTypeError(f"invalid baud rate {value!r}. Accepted rates: {accepted}")
    return rate


def port_number(value):
    if not re.fullmatch(r"[0-9]{1,5}", value) or not 1 <= int(value) <= 65535:
        raise argparse.ArgumentTypeError(f"expected a port from 1 to 65535, got {value!r}")
    return int(value)


def udp_peer(value):
    host, _, port = value.partition("@")
    if not host or not port or any(char.isspace() for char in host):
        raise argparse.ArgumentTypeError(f"expected a UDP peer as HOST@PORT, got {value!r}")
    return f"{host}@{port_number(port)}"


def find_path(label, setting, paths, check=Path.is_file):
    candidates = [Path(path).expanduser().resolve() for path in paths]
    for path in candidates:
        if check(path):
            return path
    searched = ", ".join(path.as_posix() for path in candidates)
    raise RuntimeError(f"{label} not found. Looked in {searched}. Set {setting}.")


def locate_files(args):
    device_dir = Path(os.environ.get("ATHRILL_DEVICE_DIR") or REPO.parent / "athrill-device")
    athrill = "athrill3.exe" if os.name == "nt" else "athrill3"
    suffix = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
    device = f"libhako_sensor_device_inproc{suffix}"
    platform_dir = {"win32": "win", "darwin": "mac"}.get(sys.platform, "lnx")

    args.elf = find_path("PX4 ELF", "the positional ELF argument", [args.elf])
    athrill_paths = [args.athrill] if args.athrill else [DIRECTORY / athrill, REPO / "build" / athrill]
    args.athrill = find_path("Athrill executable", "--athrill", athrill_paths)
    if not os.access(args.athrill, os.X_OK):
        raise RuntimeError(f"Athrill path is not executable: {args.athrill.as_posix()}. Set --athrill.")

    device_paths = [args.device] if args.device else [
        DIRECTORY / device, BUNDLED_DRONE / platform_dir / device, device_dir / "build-stm32-inproc" / device,
    ]
    args.device = find_path("In-process Hakoniwa sensor device",
                            "--device (or ATHRILL_DEVICE_DIR for its build)", device_paths)
    drone = args.drone or os.environ.get("HAKO_DRONE_ROOT")
    drone_paths = [drone] if drone else [BUNDLED_DRONE, REPO.parent / "hakoniwa-drone-core"]
    args.drone = find_path("Hakoniwa Drone release", "--drone or HAKO_DRONE_ROOT", drone_paths, Path.is_dir)
    airframe = args.airframe or os.environ.get("HAKO_AIRCRAFT_CONFIG_PATH") or DIRECTORY / "x500-gps"
    args.airframe = find_path("Hakoniwa airframe", "--airframe or HAKO_AIRCRAFT_CONFIG_PATH", [airframe], Path.exists)
    dtb = os.environ.get("DEVICE_CONFIG_DEVICE_TREE")
    dtb_name = "pixhawk4-hakoniwa.dtb"
    dtb_paths = [dtb] if dtb else [DIRECTORY / dtb_name, device_dir / "boards" / "pixhawk4" / dtb_name]
    args.dtb = find_path("Pixhawk 4 Hakoniwa DTB",
                         "DEVICE_CONFIG_DEVICE_TREE (or ATHRILL_DEVICE_DIR for the board)", dtb_paths)
    if args.config is not None:
        args.config = find_path("Extra configuration file", "--config", [args.config])


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", nargs="?", type=Path, default=DIRECTORY / "px4_fmu-v5_default.elf",
                        help="PX4 ELF (default: px4_fmu-v5_default.elf next to run.py)")
    parser.add_argument("--athrill", type=Path, help="path to the athrill3 executable")
    parser.add_argument("--device", type=Path, help="path to the in-process Hakoniwa sensor library")
    parser.add_argument("--drone", type=Path, help="Hakoniwa Drone release directory (or HAKO_DRONE_ROOT)")
    parser.add_argument("--airframe", type=Path, help="Hakoniwa airframe (or HAKO_AIRCRAFT_CONFIG_PATH)")
    parser.add_argument("--baud", type=baud_rate, default=921600, help="TELEM1 baud (default: 921600)")
    link = parser.add_mutually_exclusive_group()
    link.add_argument("--udp", metavar="HOST@PORT", type=udp_peer, action="append",
                      help="replace the default Hawkeye and QGroundControl peers (up to 8)")
    link.add_argument("--tcp", metavar="PORT", type=port_number, help="serve MAVLink on TCP 127.0.0.1")
    parser.add_argument("--no-real-time", action="store_true", help="disable real-time pacing")
    parser.add_argument("--config", type=Path, help="append extra device configuration from this file")
    parser.add_argument("--no-sd-card", action="store_true",
                        help="run without the emulated SD card: no 1 GB sd.img, and no PX4 flight log")
    parser.add_argument("--takeoff", action="store_true", help="request takeoff from the PX4 console")
    args = parser.parse_args()
    if args.udp is not None and len(args.udp) > 8:
        parser.error("--udp accepts up to 8 peers")
    locate_files(args)
    return args


def x500_parameters():
    params = DIRECTORY / "x500-hakoniwa-params.sh"
    return params if params.is_file() else REPO / "docs" / "px4" / "x500-hakoniwa-params.sh"


def make_x500_sd_image(image):
    if image.exists():
        return
    helper = DIRECTORY / "sd_image.py"
    params = x500_parameters()
    if not helper.is_file():
        helper = DIRECTORY.parent / "px4-sih" / "sd_image.py"
    spec = importlib.util.spec_from_file_location("sd_image", helper)
    sd_image = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(sd_image)

    blank = image.with_suffix(".img.blank")
    blank.unlink(missing_ok=True)
    try:
        sd_image.make_sd_image(blank)
        result = subprocess.run([
            Path(sys.executable).as_posix(), (DIRECTORY / "put-sd-file.py").as_posix(), blank.as_posix(),
            params.as_posix(), "X500.SH",
        ])
        if result.returncode:
            raise RuntimeError(f"could not install X500.SH in {blank.as_posix()}")
        blank.replace(image)
    finally:
        blank.unlink(missing_ok=True)


def write_config(template, output, settings, extra=None):
    lines = (DIRECTORY / template).read_text(encoding="utf-8").splitlines()
    lines = [line for line in lines if line.partition(" ")[0] not in settings]
    lines.extend(f"{key} {value}" for key, value in settings.items() if value is not None)
    config = ("\n".join(lines) + "\n").encode("utf-8")
    if extra is not None:
        config += extra.read_bytes()
    output.write_bytes(config)


def config_path(path, cwd):
    # Athrill tokenizes configuration values at spaces, commas and colons.
    # Paths within the archive can be relative to the emulator's working directory.
    if cwd in (DIRECTORY, BUNDLED_DRONE) and DIRECTORY in path.parents:
        # The './' also makes dlopen resolve plugin paths from the working directory.
        return "./" + Path(os.path.relpath(path, cwd)).as_posix()
    return path.as_posix()


def board_config(args, cwd):
    device = config_path(args.device, cwd)
    return {
        "DEVICE_CONFIG_STM32_FRAM_FILE": config_path(DIRECTORY / "fram.bin", cwd),
        "DEVICE_CONFIG_STM32_SDCARD_IMAGE": None if args.no_sd_card else config_path(DIRECTORY / "sd.img", cwd),
        "DEVICE_CONFIG_DEVICE_TREE": config_path(args.dtb, cwd),
        "DEVICE_CONFIG_DEVICE_PLUGIN_0": f"hakoniwa%2Csensor-device={device}",
    }


def write_flight_config(args, config, nsh):
    settings = {
        **board_config(args, args.drone),
        "DEVICE_CONFIG_STM32_UART2_TCP_PORT": args.tcp,
        "HAKO_AIRCRAFT_CONFIG_PATH": config_path(args.airframe, args.drone),
        "HAKO_AIRCRAFT_WORKER": 1,
        "DEVICE_CONFIG_STM32_JIT": 1,
        "DEVICE_CONFIG_DEVICE_TICK_SKIP": 1,
        "DEBUG_FUNC_REAL_TIME": None if args.no_real_time else 1,
    }
    if args.tcp is None:
        for index, peer in enumerate(args.udp or DEFAULT_PEERS, start=1):
            settings[f"DEVICE_CONFIG_STM32_UART2_UDP_PEER_{index}"] = peer
    if nsh is not None:
        settings["DEVICE_CONFIG_STM32_UART_RX_FILE"] = config_path(nsh, args.drone)
    write_config("device_config.txt", config, settings, args.config)


def child_environment(args):
    env = os.environ.copy()
    # On macOS the sensor device finds libhako_service_c via @loader_path.
    if sys.platform.startswith("linux") and args.device.parent == BUNDLED_DRONE / "lnx":
        paths = [args.device.parent.as_posix()]
        if env.get("LD_LIBRARY_PATH"):
            paths.append(env["LD_LIBRARY_PATH"])
        env["LD_LIBRARY_PATH"] = os.pathsep.join(paths)
    elif os.name == "nt":
        # The Windows ZIP puts DLLs under win/. Some installs collect them under lib/.
        paths = [args.device.parent.as_posix()]
        for name in ("win", "lib"):
            library_dir = args.drone / name
            if library_dir.is_dir():
                paths.append(library_dir.as_posix())
        if env.get("PATH"):
            paths.append(env["PATH"])
        env["PATH"] = os.pathsep.join(paths)
    return env


def command(args, config, limit):
    memory = DIRECTORY / "memory.txt"
    return [args.athrill.as_posix(), "-c1", "-m", memory.as_posix(), "-d", config.as_posix(),
            "-t", limit, args.elf.as_posix()]


def short_boot(args, config, log, limit, env):
    # The console confirms success when the cycle limit stops the boot.
    with log.open("wb") as output:
        subprocess.run(command(args, config, limit), cwd=DIRECTORY.as_posix(), env=env,
                       stdout=output, stderr=subprocess.STDOUT)
    return log.read_text(encoding="utf-8", errors="replace")


def write_typed_parameters(nsh):
    """The x500's parameters as console input, for a boot without the SD card that holds them as a script."""
    # The console has a 600-byte receive buffer and no flow control. The zero bytes after a command are its time to
    # run: about 0.1 s at 57600 baud, and NSH ignores them. Some commands take longer (SYS_AUTOSTART, the first) and
    # the ones after them are lost, so the list goes twice; first_boot checks that each command arrived.
    lines = x500_parameters().read_text(encoding="utf-8").splitlines()
    commands = [line for line in lines if line.strip() and not line.startswith("#")]
    nsh.write_bytes(b"".join(command.encode("ascii") + b"\n" + bytes(600) for command in commands * 2))
    return commands


def first_boot(args, fram, board, env):
    config = DIRECTORY / "first-boot-config-run.txt"
    log = DIRECTORY / "first-boot.log"
    settings = dict(board)
    commands = []
    if args.no_sd_card:
        nsh = DIRECTORY / "first-boot-params.nsh"
        commands = write_typed_parameters(nsh)
        settings["DEVICE_CONFIG_STM32_UART_RX_DELAY_MS"] = 6000  # NSH is ready
    else:
        nsh = DIRECTORY / "first-boot.nsh"
    settings["DEVICE_CONFIG_STM32_UART_RX_FILE"] = config_path(nsh, DIRECTORY)
    write_config("first-boot-config.txt", config, settings)
    report(args, "first boot: SYS_AUTOSTART 4019 (x500) into fram.bin (a few minutes) ...")
    try:
        console = short_boot(args, config, log, FIRST_BOOT_LIMIT, env)
        missing = re.search(r"Parameter .* not found", console)
        if missing:
            raise RuntimeError(missing.group())
        # The console echoes what it receives: a command that is not there was lost.
        lost = [command for command in commands if command not in console]
        if lost:
            raise RuntimeError(f"the PX4 console did not receive: {', '.join(lost)}")
        if "SYS_AUTOSTART: curr: 0 -> new: 4019" not in console or not fram.is_file():
            raise RuntimeError("SYS_AUTOSTART confirmation or fram.bin is missing")
    except (OSError, RuntimeError) as error:
        fram.unlink(missing_ok=True)
        raise RuntimeError(f"first boot failed ({error}). See {log.as_posix()}") from error
    except KeyboardInterrupt:
        fram.unlink(missing_ok=True)
        raise


def apply_parameters(args, fram, stamp, board, env):
    # EKF2_HGT_REF 0: the barometer is the height reference. With the GPS (the shared x500 tune's 1), the realistic
    # GPS drift of x500-gps pulls the estimated height, and the x500 lands about 0.9 m above the ground.
    params = {"SER_TEL1_BAUD": args.baud, "MAV_0_RATE": 0, "EKF2_HGT_REF": 0}
    requested = "".join(f"{name} {value}\n" for name, value in params.items())
    if stamp.exists() and stamp.read_text(encoding="ascii", errors="replace").split() == requested.split():
        return

    nsh = DIRECTORY / "baud-params.nsh"
    config = DIRECTORY / "baud-params-config.run"
    log = DIRECTORY / "baud-params.log"
    script = "sleep 4\n"
    script += "".join(f"param set {name} {value}\n" for name, value in params.items())
    script += "param save\n"
    script += "".join(f"param show {name}\n" for name in params)
    nsh.write_bytes(script.encode("ascii"))
    write_config("first-boot-config.txt", config,
                 {**board, "DEVICE_CONFIG_STM32_UART_RX_FILE": config_path(nsh, DIRECTORY)})

    backup = fram.with_suffix(".bin.bak")
    pending_stamp = stamp.with_suffix(".params.tmp")
    shutil.copy2(fram, backup)
    try:
        console = short_boot(args, config, log, BAUD_BOOT_LIMIT, env)
        if "Param save failed" in console or not fram.is_file():
            raise RuntimeError("PX4 did not save the requested parameters")
        for name, value in params.items():
            # PX4 prints the parameter indices and marks unsaved values with '*'.
            shown = rf"(?m)^[ \tx+]*{name} \[-?\d+,\d+\] : {value}[ \t]*$"
            if not re.search(shown, console):
                raise RuntimeError(f"PX4 did not confirm {name} {value}")
        pending_stamp.write_bytes(requested.encode("ascii"))
        pending_stamp.replace(stamp)
    except (OSError, RuntimeError) as error:
        backup.replace(fram)
        raise RuntimeError(f"parameter configuration failed ({error}). See {log.as_posix()}") from error
    except KeyboardInterrupt:
        backup.replace(fram)
        raise
    else:
        backup.unlink()
    finally:
        pending_stamp.unlink(missing_ok=True)


def report(args, text):
    print(f"run.py: {text}" if args.takeoff else text, flush=True)


def link_description(args):
    if args.tcp is not None:
        return f"connect to MAVLink TCP 127.0.0.1:{args.tcp}"
    if args.udp is not None:
        peers = [peer.replace("@", ":") for peer in args.udp]
    else:
        peers = [f"{peer.replace('@', ':')} ({name})" for peer, name in DEFAULT_PEERS.items()]
    return f"MAVLink UDP to {', '.join(peers)}"


def read_console(pipe, chunks):
    try:
        for chunk in iter(lambda: pipe.read(4096), b""):
            chunks.put(chunk)
        chunks.put(b"")
    except OSError as error:
        chunks.put(error)


def console_events(pipe):
    # A reader thread works with subprocess pipes on Windows as well as POSIX.
    chunks = Queue()
    Thread(target=read_console, args=(pipe, chunks), daemon=True).start()
    partial = b""
    while True:
        try:
            chunk = chunks.get(timeout=0.25)
        except Empty:
            yield ()
            continue
        if isinstance(chunk, OSError):
            raise chunk
        if not chunk:
            return

        sys.stdout.buffer.write(chunk)
        sys.stdout.buffer.flush()
        *lines, partial = (partial + chunk).split(b"\n")
        events = [match.lastgroup for line in lines for match in TAKEOFF_EVENTS.finditer(line)]
        # NSH prints its prompt without a newline. Consume matches in the
        # unfinished line so a later chunk cannot report them twice.
        end = 0
        for match in TAKEOFF_EVENTS.finditer(partial):
            events.append(match.lastgroup)
            end = match.end()
        partial = partial[end:]
        yield events


def watch_takeoff(pipe, nsh):
    attempts = 0
    retry_at = None
    retry_enabled = True
    detected = False
    for events in console_events(pipe):
        for event in events:
            if event == "detected" and not detected:
                detected = True
                retry_enabled = False
                print("\nrun.py: takeoff detected", flush=True)
            elif event == "armed":
                retry_enabled = False
            elif retry_enabled and retry_at is None:
                if event == "prompt" and attempts == 0:
                    retry_at = time.monotonic()
                elif event == "denied" and attempts == 30:
                    retry_enabled = False
                    print("\nrun.py: takeoff attempts exhausted. Type `commander takeoff` in the PX4 console.", flush=True)
                elif event == "denied" and attempts:
                    retry_at = time.monotonic() + 5

        if retry_enabled and retry_at is not None and time.monotonic() >= retry_at:
            with nsh.open("ab") as script:
                script.write(b"commander takeoff\n")
            attempts += 1
            retry_at = None
            print(f"\nrun.py: takeoff attempt {attempts}", flush=True)


def run_foreground(argv, drone, env, nsh):
    if nsh is None and os.name != "nt":
        os.chdir(drone.as_posix())
        os.execve(argv[0], argv, env)
    options = {} if nsh is None else {"stdout": subprocess.PIPE, "stderr": subprocess.STDOUT, "bufsize": 0}
    with subprocess.Popen(argv, cwd=drone.as_posix(), env=env, **options) as process:
        try:
            if nsh is not None:
                watch_takeoff(process.stdout, nsh)
            # A bounded wait lets Python handle Ctrl+C while the child runs.
            while True:
                try:
                    return process.wait(timeout=0.25)
                except subprocess.TimeoutExpired:
                    continue
        except KeyboardInterrupt:
            if process.poll() is None:
                process.terminate()
            return process.wait()
        except OSError:
            if nsh is not None and process.poll() is None:
                process.terminate()
            raise


def main():
    args = parse_args()
    env = child_environment(args)
    fram = DIRECTORY / "fram.bin"
    stamp = DIRECTORY / "fram.params"
    image = DIRECTORY / "sd.img"
    board = board_config(args, DIRECTORY)
    if not args.no_sd_card:
        make_x500_sd_image(image)
    if not fram.exists():
        # A stamp from a previous F-RAM image no longer applies.
        stamp.unlink(missing_ok=True)
        first_boot(args, fram, board, env)
    apply_parameters(args, fram, stamp, board, env)

    nsh = DIRECTORY / "takeoff.nsh" if args.takeoff else None
    if nsh is not None:
        nsh.write_bytes(b"")
    config = DIRECTORY / "device_config-run.txt"
    write_flight_config(args, config, nsh)

    report(args, f"PX4 on Athrill with the Hakoniwa x500 in process; {link_description(args)}")
    return run_foreground(command(args, config, "-1"), args.drone, env, nsh)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError) as error:
        sys.exit(f"run.py: {error}")
    except KeyboardInterrupt:
        sys.exit(130)
