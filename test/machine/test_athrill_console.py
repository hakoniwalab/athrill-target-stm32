import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import pty
import signal
import socket
import subprocess
import sys
import tempfile
import termios
import time

from machine_test_helpers import config_text


parser = argparse.ArgumentParser()
parser.add_argument("case", choices=("F1", "F2", "F3", "F4", "F5", "F6",
                                     "F-arguments", "F-no-such-machine", "F-pipe"))
parser.add_argument("cli", type=Path)
parser.add_argument("client", type=Path)
parser.add_argument("hello", type=Path)
parser.add_argument("dtb", type=Path)
parser.add_argument("--jit", type=int, default=1)
args = parser.parse_args()

TIME_SCALE = float(os.environ.get("ATHRILL_TEST_TIME_SCALE", "1"))
READY = b"READY\n"
DISCONNECTED = b"athrill-console: disconnected, waiting\n"
QUIT = b"\x1dq"


def attached(machine):
    return f"athrill-console: attached to machine {machine} (Ctrl-] q to quit)\n".encode()


def contents(path):
    return path.read_bytes() if path.exists() else b""


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def wait_for(process, predicate, description, timeout=20):
    deadline = time.monotonic() + timeout * TIME_SCALE
    while time.monotonic() < deadline:
        if predicate():
            return
        assert process.poll() is None, f"process exited waiting for {description}"
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for {description}")


def echo(data):
    return b"".join(b"<" + bytes([byte]) + b">" for byte in data)


def terminate(process):
    if process.poll() is None:
        process.kill()
    process.wait(timeout=10 * TIME_SCALE)


@contextmanager
def server(work, port, machines=2):
    work.mkdir()
    options = ["--console-port", str(port)]
    config = work / "device.txt"
    config.write_text(config_text(args.dtb, args.jit))
    guest = args.hello.parent / "console" / "console.elf"
    for machine in range(machines):
        options += ["--machine", "-c1", "-m", str(args.hello / "memory.txt"), "-d", str(config),
                    "--console", "tcp", "--console-log", str(work / f"console{machine}"),
                    "--log", str(work / f"log{machine}"), str(guest)]
    with (work / "stdout").open("wb") as stdout, (work / "stderr").open("wb") as stderr:
        process = subprocess.Popen([str(args.cli), *options], cwd=work, stdin=subprocess.DEVNULL,
                                   stdout=stdout, stderr=stderr)
        try:
            wait_for(process, lambda: all(contents(work / f"console{i}") == READY
                                         for i in range(machines)), "guest READY")
            yield process
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
            assert process.wait(timeout=10 * TIME_SCALE) == 0, contents(work / "stderr")
        finally:
            terminate(process)


class Client:
    def __init__(self, work, port, machine, terminal, host):
        self.work = work
        self.work.mkdir()
        self.master = self.slave = None
        self.received = bytearray()
        if terminal:
            self.master, self.slave = pty.openpty()
            self.original = termios.tcgetattr(self.slave)
            os.set_blocking(self.master, False)
        options = [str(args.client), "--port", str(port), "--machine-id", str(machine)]
        if host is not None:
            options += ["--host", host]
        try:
            with (work / "stdout").open("wb") as stdout, (work / "stderr").open("wb") as stderr:
                self.process = subprocess.Popen(options, cwd=work, stderr=stderr,
                                                stdin=self.slave if terminal else subprocess.PIPE,
                                                stdout=self.slave if terminal else stdout)
        except BaseException:
            self.close_terminal()
            raise

    def close_terminal(self):
        if self.master is not None:
            os.close(self.master)
            os.close(self.slave)

    def close(self):
        try:
            terminate(self.process)
            if self.process.stdin is not None:
                self.process.stdin.close()
        finally:
            self.close_terminal()

    def status(self):
        return contents(self.work / "stderr")

    def output(self):
        if self.master is None:
            return contents(self.work / "stdout")
        while True:
            try:
                data = os.read(self.master, 4096)
            except BlockingIOError:
                break
            if not data:
                break
            self.received.extend(data)
        return bytes(self.received)

    def wait_status(self, message, count=1):
        wait_for(self.process, lambda: self.status().count(message) >= count, message)
        assert self.status().count(message) == count, self.status()

    def wait_output(self, expected):
        wait_for(self.process, lambda: len(self.output()) >= len(expected), expected)
        assert self.output() == expected, self.output()

    def send(self, data):
        if self.master is None:
            self.process.stdin.write(data)
            self.process.stdin.flush()
        else:
            assert os.write(self.master, data) == len(data)

    def assert_raw(self):
        attributes = termios.tcgetattr(self.slave)
        assert not attributes[0] & (termios.ICRNL | termios.IXON), attributes
        assert not attributes[1] & termios.OPOST, attributes
        assert not attributes[3] & (termios.ICANON | termios.ECHO | termios.ISIG), attributes

    def assert_restored(self):
        actual = termios.tcgetattr(self.slave)
        expected = self.original[:]
        # macOS may set PENDIN when canonical mode is restored.
        if sys.platform == "darwin":
            pendin = getattr(termios, "PENDIN", 0x20000000)
            actual[3] &= ~pendin
            expected[3] &= ~pendin
        assert actual == expected, (expected, actual)

    def wait_exit(self, code):
        assert self.process.wait(timeout=10 * TIME_SCALE) == code, self.status()
        if self.slave is not None:
            self.assert_restored()


@contextmanager
def client(work, port, machine=1, terminal=True, host=None):
    instance = Client(work, port, machine, terminal, host)
    try:
        yield instance
    finally:
        instance.close()


def argument_tests(work):
    valid = ["--port", "4570", "--machine-id", "0"]
    bad = [[], ["--port", "4570"], ["--machine-id", "0"], ["--host"],
           ["--port"], ["--machine-id"], valid + ["--host", ""], valid + ["--bogus"],
           valid + ["--port", "1"], valid + ["--machine-id", "1"],
           valid + ["--host", "localhost", "--host", "localhost"]]
    for value in ("0", "65536", "70000", "-1", "abc", "1x", "", " 123", "+123"):
        bad.append(["--port", value, "--machine-id", "0"])
    for value in ("-1", "abc", "1x", "", " 1", "+1", "9" * 24):
        bad.append(["--port", "1", "--machine-id", value])
    for options in bad:
        result = subprocess.run([str(args.client), *options], cwd=work, capture_output=True,
                                timeout=10 * TIME_SCALE)
        lines = result.stderr.splitlines()
        assert result.returncode == 2 and not result.stdout, (options, result)
        assert len(lines) == 2 and lines[0].startswith(b"athrill-console: "), (options, result)
        assert lines[1].startswith(b"Usage: athrill-console "), (options, result)
    result = subprocess.run([str(args.client), "--help"], cwd=work, capture_output=True,
                            timeout=10 * TIME_SCALE)
    assert result.returncode == 0 and not result.stderr, result
    assert result.stdout.startswith(b"Usage: athrill-console "), result


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    case = args.case
    if case == "F-arguments":
        argument_tests(work)
    else:
        port = free_port()
        waiting = f"athrill-console: waiting for 127.0.0.1:{port}\n".encode()
        if case == "F1":
            with client(work / "client", port) as console:
                console.wait_status(waiting)
                console.assert_raw()
                console.send(b"dropped\x1dx")
                time.sleep(1.2 * TIME_SCALE)
                assert console.status() == waiting and not console.output()
                with server(work / "server", port):
                    console.wait_status(attached(1))
                    console.wait_output(READY)
                    console.send(b"A")
                    console.wait_output(READY + echo(b"A"))
                    assert contents(work / "server" / "console1") == READY + echo(b"A")
        elif case in ("F2", "F3"):
            with client(work / "client", port, host="localhost") as console:
                with server(work / "first", port):
                    console.wait_status(attached(1))
                    console.wait_output(READY)
                    console.send(b"A")
                    console.wait_output(READY + echo(b"A"))
                console.wait_status(DISCONNECTED)
                time.sleep(1.2 * TIME_SCALE)
                assert console.process.poll() is None and console.status().count(DISCONNECTED) == 1
                if case == "F3":
                    with server(work / "second", port):
                        console.wait_status(attached(1), 2)
                        console.wait_output(READY + echo(b"A") + READY)
                        console.send(b"B")
                        console.wait_output(READY + echo(b"A") + READY + echo(b"B"))
                        assert contents(work / "second" / "console0") == READY
                        assert contents(work / "second" / "console1") == READY + echo(b"B")
        elif case == "F4":
            with client(work / "waiting", port) as console:
                console.wait_status(waiting)
                console.assert_raw()
                console.send(QUIT)
                console.wait_exit(0)
            with server(work / "server", port):
                for index, signum in enumerate((None, signal.SIGTERM, signal.SIGHUP)):
                    with client(work / f"client{index}", port) as console:
                        console.wait_status(attached(1))
                        console.assert_raw()
                        if signum is None:
                            console.send(QUIT)
                            console.wait_exit(0)
                        else:
                            console.process.send_signal(signum)
                            console.wait_exit(128 + signum)
        elif case == "F5":
            with server(work / "server", port):
                with client(work / "client", port) as console:
                    console.wait_status(attached(1))
                    console.wait_output(READY)
                    console.assert_raw()
                    controls = b"\x1b[A\t\x03\x1a\x1c\r\n"
                    console.send(controls + b"\x1d\x1d\x1dx")
                    expected = READY + echo(controls + b"\x1dx")
                    console.wait_output(expected)
                    assert console.process.poll() is None
                    assert contents(work / "server" / "console1") == expected
        elif case == "F6":
            with server(work / "server", port):
                with client(work / "client0", port, 0) as first, client(work / "client1", port, 1) as second:
                    first.wait_status(attached(0))
                    second.wait_status(attached(1))
                    first.wait_output(READY)
                    second.wait_output(READY)
                    first.send(b"A0")
                    second.send(b"B1")
                    first.wait_output(READY + echo(b"A0"))
                    second.wait_output(READY + echo(b"B1"))
                    assert contents(work / "server" / "console0") == first.output() == READY + echo(b"A0")
                    assert contents(work / "server" / "console1") == second.output() == READY + echo(b"B1")
        elif case == "F-no-such-machine":
            with server(work / "server", port):
                with client(work / "client", port, 5) as console:
                    console.wait_exit(1)
                    assert console.status().splitlines() == [waiting.rstrip(b"\n"),
                                                            b"athrill-console: error: no such machine 5"]
                    assert not console.output()
        elif case == "F-pipe":
            with server(work / "server", port) as process:
                with client(work / "client", port, terminal=False) as console:
                    console.wait_status(attached(1))
                    console.wait_output(READY)
                    console.send(b"A\x03\r\n")
                    expected = READY + echo(b"A\x03\r\n")
                    console.wait_output(expected)
                    console.send(b"Z")
                    console.process.stdin.close()
                    console.wait_exit(0)
                    wait_for(process, lambda: contents(work / "server" / "console1") == expected + echo(b"Z"),
                             "last pipe byte sent before EOF")
    print(f"PASS: console {case}")
