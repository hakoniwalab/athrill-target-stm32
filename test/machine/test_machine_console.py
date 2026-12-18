import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time


parser = argparse.ArgumentParser()
parser.add_argument("case", choices=("A1", "A2", "A3", "B2", "B3", "B4", "B5", "B8", "C1"))
parser.add_argument("cli", type=Path)
parser.add_argument("hello", type=Path)
parser.add_argument("dtb", type=Path)
parser.add_argument("--jit", type=int, choices=(0, 1), default=1)
args = parser.parse_args()


def command(config, firmware, *options, machine=True):
    return (["--machine"] if machine else []) + [
        "-c1", "-m", str(firmware / "memory.txt"), "-d", str(config),
        *options, str(firmware / (firmware.name + ".elf"))]


def run(work, *options, expected=0):
    result = subprocess.run([str(args.cli), *options], cwd=work, stdin=subprocess.DEVNULL,
                            capture_output=True, timeout=30)
    if expected is None:
        assert result.returncode != 0, result
    else:
        assert result.returncode == expected, result
    return result


def wait_for(process, predicate, description):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if predicate():
            return
        assert process.poll() is None, f"process exited waiting for {description}"
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for {description}")


@contextmanager
def running(work, options, stdin):
    with (work / "stdout").open("wb") as output, (work / "stderr").open("wb") as diagnostics:
        process = subprocess.Popen([str(args.cli), *options], cwd=work, stdin=stdin,
                                   stdout=output, stderr=diagnostics)
        try:
            yield process
            process.send_signal(signal.SIGTERM)
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()


def terminal_test(work, options):
    import pty
    import termios

    master, slave = pty.openpty()
    try:
        original = termios.tcgetattr(slave)
        with running(work, options, slave) as process:
            wait_for(process, lambda: b"READY\n" in (work / "stdout").read_bytes(), "READY")
            assert not termios.tcgetattr(slave)[3] & termios.ICANON
            os.write(master, b"AB")
            wait_for(process, lambda: b"<A><B>" in (work / "stdout").read_bytes(), "echo")
        # A read lets the kernel reprocess pending input after canonical mode is restored.
        os.set_blocking(slave, False)
        try:
            os.read(slave, 1)
        except BlockingIOError:
            pass
        assert termios.tcgetattr(slave) == original, "terminal mode was not restored"
    finally:
        os.close(master)
        os.close(slave)


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    config = work / "device.txt"
    config.write_text("DEVICE_CPU_FREQ 216\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 0\n"
                      f"DEVICE_CONFIG_DEVICE_TREE {args.dtb.resolve()}\n"
                      f"DEVICE_CONFIG_STM32_JIT {args.jit}\n")
    echo = args.hello.parent / "console"
    hello = command(config, args.hello, "-t", "100000")
    first_log = work / "first.console"
    second_log = work / "second.console"
    if args.case == "A1":
        terminal_test(work, command(config, echo, "-t", "2000000000", machine=False))
    elif args.case == "A2":
        with running(work, command(config, echo) * 2, subprocess.PIPE) as process:
            # UART bytes from the two CPUs can interleave on the shared stream.
            expected = sorted(b"READY\n" * 2)
            wait_for(process, lambda: sorted((work / "stdout").read_bytes()[-12:]) == expected,
                     "both READY messages")
            process.stdin.write(b"AB")
            process.stdin.flush()
            time.sleep(0.25)
        assert b"<A>" not in (work / "stdout").read_bytes()
        assert b"<B>" not in (work / "stdout").read_bytes()
    elif args.case == "A3":
        first = command(config, args.hello, "-t", "100000", "--console-log", str(first_log))
        second = command(config, args.hello, "-t", "200000", "--console-log", str(second_log))
        result = run(work, *first, *second)
        expected = b"Hello, Athrill STM32!\n"
        assert first_log.read_bytes() == second_log.read_bytes() == expected
        assert sorted(result.stdout[-2 * len(expected):]) == sorted(expected * 2), result
    elif args.case == "B2":
        for port in (["--console-port", "12345"], ["--console-port=12345"]):
            result = run(work, "--machine", *port, *hello[1:], expected=None)
            assert b"--console-port" in result.stderr and b"precede" in result.stderr, result
    elif args.case in ("B3", "B4"):
        value = "foo" if args.case == "B3" else "m0.txt"
        result = run(work, *hello, "--machine", "--console", value, *hello[1:], expected=None)
        assert b"group 1" in result.stderr, result
        assert b"stdio or tcp" in result.stderr and b"--console-log" in result.stderr, result
        assert not result.stdout and not (work / "m0.txt").exists(), result
    elif args.case == "B5":
        group = command(config, args.hello, "--console", "stdio", "-t", "100000")
        result = run(work, *group, *group, expected=None)
        assert b"group 1" in result.stderr and b"only one machine" in result.stderr, result
        assert not result.stdout, result
    elif args.case == "B8":
        for options in (["--console-port", "12345"], ["--console-port=12345", *hello]):
            result = run(work, *options, expected=None)
            assert len(result.stderr.splitlines()) == 1 and not result.stdout, result
            assert b"--console-port" in result.stderr and b"ATHRILL_ENABLE_MULTI_INSTANCE=ON" in result.stderr, result
    elif args.case == "C1":
        # The keyboard belongs to group 1; both guests have an active UART receiver.
        first = command(config, echo, "--console-log", str(first_log))
        second = command(config, echo, "--console-log", str(second_log), "--console", "stdio")
        with running(work, first + second, subprocess.PIPE) as process:
            wait_for(process, lambda: all(p.exists() and b"READY\n" in p.read_bytes()
                                         for p in (first_log, second_log)), "both UARTs READY")
            process.stdin.write(b"AB")
            process.stdin.flush()
            wait_for(process, lambda: b"<A><B>" in second_log.read_bytes(), "group 1 echo")
            assert first_log.read_bytes() == b"READY\n"
        assert first_log.read_bytes() == b"READY\n"
        assert second_log.read_bytes() == b"READY\n<A><B>"
        assert b"<A><B>" in (work / "stdout").read_bytes()
        # Also cover terminal mode and shutdown with a blocked keyboard reader.
        terminal_test(work, command(config, echo, "--console", "stdio"))
    print(f"PASS: console {args.case}")
