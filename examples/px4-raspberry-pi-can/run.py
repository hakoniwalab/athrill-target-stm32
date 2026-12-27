#!/usr/bin/env python3
"""PX4 on a Pixhawk and Raspberry Pi OS on a Zero 2 W, on one CAN bus at 1 Mbit/s, in one athrill3.

    run.py --board pixhawk4 --px4 px4_fmu-v5_default.elf --os raspios-lite-arm64.img --build <build> --cpu <module>

PX4 sends DroneCAN frames. Linux reads them with SocketCAN and sends NodeStatus as node 50. The test passes when each side
has received the other. With --seed it runs twice from the same state, and both runs have to be equal. See README.md.
SPDX-License-Identifier: MIT
"""
import argparse
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
EXAMPLES = HERE.parent
BESIDE = EXAMPLES.parents[1]
SECONDS = 25
LISTEN = 12
PX4_NODE, LINUX_NODE, NODE_STATUS = 10, 50, 341
BOARDS = {
    "pixhawk4": dict(can="can@40006400", mhz=216, memory="px4-bench/memory.txt", config="px4-bench/device_config.txt"),
    "pixhawk6x": dict(can="can@4000a000", mhz=480, memory="px4-v6c-hakoniwa/memory.txt",
                      config="px4-v6c-hakoniwa/device_config.txt"),
}
MEMORIES = ("fram.bin", "sd.img")
OURS = "HAKO|TCP_PORT|UDP_PEER|FRAM_FILE|SDCARD_IMAGE|UART_RX|SENSOR_BENCH|DEVICE_TREE|DEVICE_PLUGIN|REAL_TIME"
FIRST_BOOT = f"""sleep 4
param set SYS_AUTOSTART 4001
param set UAVCAN_ENABLE 1
param set UAVCAN_NODE_ID {PX4_NODE}
param save
param show UAVCAN*
"""


def run(command, **options):
    return subprocess.run([str(c) for c in command], check=True, **options)


def copy(source, target):
    shutil.copyfile(source, target) if sys.platform == "win32" else run(["cp", "--sparse=always", source, target]) \
        if sys.platform == "linux" else run(["cp", "-c", source, target])


def pixhawk_tree(board, devices, output):
    """The board with the overlay of its CAN controllers, the first one on the bus."""
    folder = devices / "boards" / board
    source = run(["dtc", "-q", "-I", "dtb", "-O", "dts", folder / f"{board}.dtb"], capture_output=True, text=True).stdout
    source += (folder / f"{board}-can.overlay").read_text()
    source += '/ { soc { %s { athrill,bus = "can1"; }; }; };\n' % BOARDS[board]["can"]
    run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", output, "-"], input=source, text=True)


def pixhawk_config(work, board, console_input):
    kept = [line for line in (EXAMPLES / BOARDS[board]["config"]).read_text().splitlines() if not re.search(OURS, line)]
    (work / "input").write_text(console_input)
    (work / "config.txt").write_text("\n".join(kept + [
        "DEVICE_CONFIG_STM32_SENSOR_BENCH 1", f"DEVICE_CONFIG_DEVICE_TREE {work / 'board.dtb'}",
        f"DEVICE_CONFIG_STM32_FRAM_FILE {work / 'fram.bin'}", f"DEVICE_CONFIG_STM32_SDCARD_IMAGE {work / 'sd.img'}",
        f"DEVICE_CONFIG_STM32_UART_RX_FILE {work / 'input'}", "DEVICE_CONFIG_STM32_UART_RX_DELAY_MS 1000"]) + "\n")


def pixhawk_arguments(work, board, elf, seconds):
    b = BOARDS[board]
    return ["-c1", "-m", EXAMPLES / b["memory"], "-d", work / "config.txt", "-t", seconds * b["mhz"] * 1000000,
            "--console-log", work / "console", "--log", work / "log", elf]


def prepare_pixhawk(work, args, athrill3):
    """The first boot puts the parameters into the F-RAM. Then the machine starts from there."""
    pixhawk_tree(args.board, args.devices, work / "board.dtb")
    shutil.copy(EXAMPLES / "px4-bench/make-sd-image.sh", work)
    run([work / "make-sd-image.sh"], stdout=subprocess.DEVNULL)
    pixhawk_config(work, args.board, FIRST_BOOT)
    with open(work / "first-boot.log", "w") as log:
        run([athrill3, "--machine", *pixhawk_arguments(work, args.board, args.px4, 10)], stdout=log, stderr=log, timeout=600)
    if not re.search(rf"UAVCAN_NODE_ID .*: {PX4_NODE}\b", (work / "console").read_text(errors="replace")):
        sys.exit(f"the first boot of PX4 did not set the parameters: see {work}/console")
    pixhawk_config(work, args.board, "sleep 9\nuavcan status\n")
    for name in MEMORIES:
        copy(work / name, work / f"first-{name}")


def prepare_linux(work, args):
    sys.path.insert(0, str(args.armv8a / "tools/raspberry_pi_os"))
    import boot
    card = work / "card.img"
    copy(args.os, card)
    random = None if args.seed is None else boot.random_bytes(args.seed, "linux")
    with boot.card.BootPartition(card) as part:
        (work / "system.elf").write_bytes(boot.make_program(part, can=True, serial_init="/bin/sh", random=random))
    tree = boot.Devicetree((Path(boot.BOARD) / "board.dtb").read_bytes())
    boot.add_can(tree, "can1")
    (work / "board.dtb").write_bytes(tree.to_bytes())
    program = (HERE / "linux_node.py").read_text()
    (work / "input").write_text(f"modprobe mcp251x; python3 -c {shlex.quote(f'exec({program!r})')} {LISTEN}; exec sleep 60\n")
    (work / "config.txt").write_text(
        f"DEVICE_CPU_FREQ {boot.CPU_MHZ}\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_ARMV8A_JIT 1\n"
        f"DEVICE_CONFIG_DEVICE_TREE {work / 'board.dtb'}\nDEVICE_CONFIG_SDCARD_IMAGE {card}\n"
        f"DEVICE_CONFIG_PL011_RX_FILE {work / 'input'}\nDEVICE_CONFIG_PL011_RX_PROMPT #%20\n")
    return ["-c4", "-m", Path(boot.BOARD) / "memory.txt", "-d", work / "config.txt", "--console-log", work / "console",
            "--log", work / "log", "-t", SECONDS * boot.CPU_MHZ * 1000000, work / "system.elf"]


def node_status(frames):
    """The transfer IDs of PX4's NodeStatus, in the order of arrival. PX4 sends its first frame again until the MCP2515
    acknowledges: such copies count once."""
    numbers = [(int(i, 16), data) for i, data in frames]
    ids = [int(data[-2:], 16) & 31 for i, data in numbers if (i >> 8) & 0xFFFF == NODE_STATUS and i & 0x7F == PX4_NODE]
    while len(ids) > 1 and ids[0] == ids[1]:
        del ids[0]
    return ids


def check(work, errors):
    """What went wrong, as a list."""
    linux = (work / "linux/console").read_text(errors="replace")
    px4 = (work / "px4/console").read_text(errors="replace")
    frames = re.findall(r"^RX (\S+) (\S*)", linux, re.M)
    done = re.search(r"^SENT (\d+) RECEIVED (\d+)", linux, re.M)
    ids = node_status(frames)
    bus = {int(m): (int(sent), int(received), int(overflow)) for m, sent, received, overflow in re.findall(
        r"bus can1, machine (\d), .*?sent (\d+), received (\d+).*?overflow (\d+)", errors)}
    print(f"Linux: received {len(frames)} frames, {len(ids)} NodeStatus of PX4; bus: {bus}")
    wrong = []
    if not done or int(done[2]) != len(frames):
        wrong.append("Linux did not finish its listening time")
    if len(ids) < LISTEN - 1 or any((b - a) % 32 != 1 for a, b in zip(ids, ids[1:])):
        wrong.append(f"NodeStatus of PX4 missing or out of order: {ids}")
    if not re.search(rf"^\s*{LINUX_NODE} OK\s+OPERAT", px4, re.M):
        wrong.append(f"PX4 does not show node {LINUX_NODE}")
    if len(bus) != 2 or any(overflow for _, _, overflow in bus.values()) or not done or bus[0][1] != int(done[1]):
        wrong.append("the bus lost frames, or PX4 did not receive all frames of Linux")
    return wrong


def run_both(args, athrill3):
    """Both machines from the state after PX4's first boot. What they showed and the bus counted, and what went wrong"""
    for name in MEMORIES:
        copy(args.work / f"px4/first-{name}", args.work / "px4" / name)
    linux = prepare_linux(args.work / "linux", args)
    config = args.work / "buses.json"
    config.write_text(json.dumps({"buses": [{"name": "can1", "type": "can", "cycle_us": 1000, "delay_us": 1000}]}))
    print(f"both machines, {SECONDS} s of virtual time ...", flush=True)
    with open(args.work / "out", "w") as out, open(args.work / "err", "w") as err:
        run([athrill3, "--device-bus", args.build / "athrill-device/athrill_device_bus.so", "--bus-config", config,
             "--max-delay-usec", 1000, "--machine", *pixhawk_arguments(args.work / "px4", args.board, args.px4, SECONDS),
             "--machine", "--cpu", args.cpu, *linux], stdout=out, stderr=err, timeout=1200)
    errors = (args.work / "err").read_text(errors="replace")
    shown = []
    for name in ("px4", "linux"):
        console = args.work / name / "console"
        number = 2 if (args.work / name / "console-1").exists() else 1
        shown.append(console.read_bytes())
        shutil.copyfile(console, args.work / name / f"console-{number}")
    return [*shown, re.findall(r"device bus: bus can1.*", errors)], "\n".join(check(args.work, errors))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    path = lambda text: Path(text).resolve()
    p.add_argument("--board", choices=BOARDS, required=True)
    p.add_argument("--px4", type=path, required=True, help="the ELF of PX4 for the board")
    p.add_argument("--os", type=path, required=True, help="the unpacked image of Raspberry Pi OS Lite (64 bit); not changed")
    p.add_argument("--build", type=path, required=True, help="build directory of this repository, with athrill3")
    p.add_argument("--cpu", type=path, required=True, help="the CPU module of athrill-target-armv8a")
    p.add_argument("--devices", type=path, default=BESIDE / "athrill-device")
    p.add_argument("--armv8a", type=path, default=BESIDE / "athrill-target-armv8a")
    p.add_argument("--work", type=path, default=HERE / "work", help="new directory for this run")
    p.add_argument("--seed", type=int, help="start Linux's random numbers from this number, run twice and compare")
    args = p.parse_args()
    for name in ("px4", "os", "build", "cpu", "devices", "armv8a"):
        if not getattr(args, name).exists():
            sys.exit(f"--{name}: {getattr(args, name)} does not exist")
    if args.work.exists():
        sys.exit(f"{args.work} exists: remove it, or give another --work")
    for name in ("px4", "linux"):
        (args.work / name).mkdir(parents=True)
    athrill3 = args.build / "athrill3"
    print("first boot of PX4 ...", flush=True)
    prepare_pixhawk(args.work / "px4", args, athrill3)
    results = [run_both(args, athrill3) for _ in range(1 if args.seed is None else 2)]
    wrong = [text for _, text in results if text]
    if len(results) == 2 and results[0][0] != results[1][0]:
        wrong.append(f"the two runs are not equal: compare {args.work}/*/console-1 and console-2")
    print("\n".join(wrong) if wrong else "passed")
    sys.exit(1 if wrong else 0)


if __name__ == "__main__":
    main()
