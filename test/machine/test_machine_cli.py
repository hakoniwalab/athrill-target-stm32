import argparse
from pathlib import Path
import signal
import subprocess
import tempfile
import time

from machine_test_helpers import config_text, state_lines

parser = argparse.ArgumentParser()
parser.add_argument("case", choices="ABCDEF")
parser.add_argument("cli", type=Path)
parser.add_argument("hello", type=Path)
parser.add_argument("dtb", type=Path)
parser.add_argument("--program", type=Path)
parser.add_argument("--compiler", type=Path)
parser.add_argument("--jit", type=int, choices=(0, 1), default=1)
args = parser.parse_args()


def run(command, work, expected=0):
    result = subprocess.run(command, cwd=work, capture_output=True, timeout=60)
    if expected is None:
        assert result.returncode != 0, result
    else:
        assert result.returncode == expected, result
    return result


def fixture(work, prefix, index, elf):
    config = work / f"{prefix}-{index}.txt"
    console = work / f"{prefix}-{index}.console"
    log = work / f"{prefix}-{index}.log"
    fram = work / f"{prefix}-{index}.fram"
    sd = work / f"{prefix}-{index}.sd"
    # Distinct contents expose accidental reuse of another group's configuration.
    fram.write_bytes(bytes([index + 1]) * 1024)
    sd.write_bytes(bytes([index + 2]) * (512 * 1024))
    config.write_text(config_text(args.dtb, args.jit) +
                      f"DEVICE_CONFIG_STM32_FRAM_FILE {fram}\n"
                      f"DEVICE_CONFIG_STM32_SDCARD_IMAGE {sd}\n")
    return [str(path) for path in (args.hello / "memory.txt", config, elf, console, log, fram, sd)]


def group(files, clocks=None, output=True):
    memory, config, elf, console, log, _, _ = files
    return ["--machine", "-c1", "-m", memory, "-d", config] + (
        ["-t", str(clocks)] if clocks is not None else []) + (
        ["--console", console, "--log", log] if output else []) + [elf]


def compare(work, elfs, clocks):
    reference = [fixture(work, "reference", i, elf) for i, elf in enumerate(elfs)]
    actual = [fixture(work, "cli", i, elf) for i, elf in enumerate(elfs)]
    run([str(args.program), "--run", *reference[0][:5], *reference[1][:5],
         *map(str, clocks)], work)
    result = run([str(args.cli), *group(actual[0], clocks[0]),
                  *group(actual[1], clocks[1])], work)
    assert b"Hello, " not in result.stdout and not state_lines(result.stderr), result
    for i, (expected, observed) in enumerate(zip(reference, actual)):
        assert Path(expected[3]).read_bytes() == Path(observed[3]).read_bytes()
        assert b"Hello, " in Path(observed[3]).read_bytes()
        expected_state = state_lines(Path(expected[4]).read_bytes())
        actual_state = state_lines(Path(observed[4]).read_bytes())
        assert len(expected_state) >= 5 and actual_state == expected_state, (expected_state, actual_state)
        assert any(line.startswith(f"STATE clock={clocks[i]} ".encode()) for line in actual_state)
        assert len(Path(observed[5]).read_bytes()) == 32768
        for j in (5, 6):
            assert Path(expected[j]).read_bytes() == Path(observed[j]).read_bytes()
        print(f"machine {i}: clock={clocks[i]}, console, state hash, F-RAM and SD match")


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    elf = args.hello / "hello.elf"
    if args.case == "F":
        result = run([str(args.cli), "--machine", str(elf)], work, None)
        assert len(result.stderr.splitlines()) == 1 and not result.stdout, result
        assert b"ATHRILL_ENABLE_MULTI_INSTANCE=ON" in result.stderr, result
        assert b"ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE" in result.stderr, result
        assert b"--machine" not in run([str(args.cli)], work).stdout
    elif args.case in ("A", "B"):
        second = elf
        if args.compiler:
            second = work / "second.elf"
            run([str(args.compiler), "-mcpu=cortex-m7", "-mthumb", "-nostdlib",
                 "-DATHRILL_TEST_ALTERNATE_HELLO", "-T", str(args.hello / "link.ld"),
                 "-o", str(second), str(args.hello / "start.S")], work)
        compare(work, (elf, second), (100000, 100000 if args.case == "A" else 10000000))
        assert b"--machine" in run([str(args.cli)], work).stdout
        if args.case == "B":
            single = fixture(work, "single", 0, elf)
            result = run([str(args.cli), *group(single, 100000, output=False)], work)
            assert b"Hello, " in result.stdout and state_lines(result.stderr), result
    else:
        first = fixture(work, "cli", 0, elf)
        second = fixture(work, "cli", 1, elf)
        if args.case == "C":
            second[0] = str(work / "missing-memory.txt")
            result = run([str(args.cli), *group(first, 100000, output=False),
                          *group(second, 100000, output=False)], work, None)
            assert b"group 1" in result.stderr and b"missing-memory.txt" in result.stderr, result
            assert b"Hello, " not in result.stdout and not state_lines(result.stderr), result
            assert len(Path(first[5]).read_bytes()) == 1024, "first machine was initialized"
        elif args.case == "D":
            for option in ("-i", "-r", "-g1234", "-pfile", "--hakoniwa=asset", "--pdudef=file",
                           "--delta-usec=1", "--max-delay-usec=1", "--disable-conductor", "--real-sleep-msec=1"):
                result = run([str(args.cli), *group(first, 100000), "--machine", option, *group(second, 100000)[1:]], work, None)
                name = option[:2] if not option.startswith("--") else option.split("=")[0]
                assert any(b"group 1" in line and name.encode() in line for line in result.stderr.splitlines()), result
                assert not Path(first[3]).read_bytes(), result
        elif args.case == "E":
            for stop in (signal.SIGTERM, signal.SIGINT):
                with subprocess.Popen([str(args.cli), *group(first), *group(second)], cwd=work,
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
                    try:
                        deadline = time.monotonic() + 15
                        while time.monotonic() < deadline:
                            if all(Path(f[3]).exists() and b"Hello, " in Path(f[3]).read_bytes()
                                   for f in (first, second)):
                                break
                            assert process.poll() is None, process.communicate()
                            time.sleep(0.01)
                        else:
                            raise AssertionError("machines did not reach the console")
                        process.send_signal(stop)
                        stdout, stderr = process.communicate(timeout=5)
                        assert process.returncode == 0, (stdout, stderr)
                        for f in (first, second):
                            assert state_lines(Path(f[4]).read_bytes()), f
                            Path(f[3]).unlink()
                    finally:
                        if process.poll() is None:
                            process.kill()
                            process.wait()
    print(f"PASS: machine CLI {args.case}")
