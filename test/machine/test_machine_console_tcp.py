import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

from machine_test_helpers import config_text, state_lines


parser = argparse.ArgumentParser()
parser.add_argument("case", choices=("B1", "B6", "B7", "C2", "C3", "C4", "C5",
                                     "D1", "D2", "D3", "D4", "D5", "E1", "E2", "E3",
                                     "E4", "E5", "E6", "E7", "E8", "G1", "G2", "H1", "H2",
                                     "H3", "H4", "H5", "I1", "I2"))
parser.add_argument("cli", type=Path)
parser.add_argument("hello", type=Path)
parser.add_argument("dtb", type=Path)
parser.add_argument("--jit", type=int, default=1)
parser.add_argument("--compiler", type=Path)
args = parser.parse_args()

READY = b"READY\n"
HELLO = b"Hello, Athrill STM32!\n"
BURST = bytes(range(256)) * 320 + READY
TIME_SCALE = float(os.environ.get("ATHRILL_TEST_TIME_SCALE", "1"))


def group(work, index, mode=None, clocks=None, guest=None, real_time=False, frequency=216):
    config = work / f"device{index}.txt"
    config.write_text(config_text(args.dtb, args.jit).replace("DEVICE_CPU_FREQ 216", f"DEVICE_CPU_FREQ {frequency}") +
                      ("DEBUG_FUNC_REAL_TIME 1\n" if real_time else ""))
    if guest is None:
        guest = args.hello.parent / "console" / "console.elf"
    return ["--machine", "-c1", "-m", str(args.hello / "memory.txt"), "-d", str(config),
            "--console-log", str(work / f"console{index}"), "--log", str(work / f"log{index}"),
            *([] if mode is None else ["--console", mode]),
            *([] if clocks is None else ["-t", str(clocks)]), str(guest)]


def contents(path):
    return path.read_bytes() if path.exists() else b""


def wait_for(process, predicate, description, timeout=20):
    deadline = time.monotonic() + timeout * TIME_SCALE
    while time.monotonic() < deadline:
        if predicate():
            return
        assert process.poll() is None, f"process exited waiting for {description}"
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for {description}")


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def run(work, options):
    return subprocess.run([str(args.cli), *options], cwd=work, stdin=subprocess.DEVNULL,
                          capture_output=True, timeout=30 * TIME_SCALE)


@contextmanager
def running(work, options):
    work.mkdir(exist_ok=True)
    with (work / "stdout").open("wb") as stdout, (work / "stderr").open("wb") as stderr:
        for attempt in range(2):
            port = free_port()
            proc = subprocess.Popen([str(args.cli), "--console-port", str(port), *options],
                                    cwd=work, stdin=subprocess.PIPE, stdout=stdout, stderr=stderr)
            try:
                wait_for(proc, lambda: b"READY\n" in contents(work / "console0") or
                         b"Hello, " in contents(work / "console0"), "initial guest output")
                break
            except AssertionError:
                if proc.poll() is None:
                    proc.kill()
                proc.wait()
                proc.stdin.close()
                if attempt == 0 and b"Address already in use" in contents(work / "stderr"):
                    continue
                raise AssertionError(contents(work / "stderr"))
        try:
            yield proc, port
            if proc.poll() is None:
                proc.send_signal(signal.SIGTERM)
            assert proc.wait(timeout=10 * TIME_SCALE) == 0, contents(work / "stderr")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            proc.stdin.close()


def connect(port):
    sock = socket.create_connection(("127.0.0.1", port), timeout=10 * TIME_SCALE)
    sock.settimeout(10 * TIME_SCALE)
    return sock


def line(sock):
    data = bytearray()
    while not data.endswith(b"\n"):
        chunk = sock.recv(1)
        assert chunk, data
        data += chunk
        assert len(data) <= 128, data
    return bytes(data)


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        assert chunk, f"EOF after {len(data)} of {size} bytes"
        data += chunk
    return bytes(data)


def attach(port, index=0, greeting=b"ok\n"):
    sock = connect(port)
    try:
        sock.sendall(f"machine {index}\n".encode())
        assert line(sock) == greeting
        return sock
    except BaseException:
        sock.close()
        raise


def refused(port, request, expected):
    with connect(port) as sock:
        sock.sendall(request)
        reply = line(sock)
        assert reply.startswith(b"error: ") and expected in reply, reply
        assert sock.recv(1) == b""


def disconnect(sock):
    # Waiting for EOF confirms the server has released the endpoint.
    sock.shutdown(socket.SHUT_WR)
    assert sock.recv(1) == b""


def keyboard(proc, data):
    proc.stdin.write(data)
    proc.stdin.flush()


def detached(proc, port, index=0):
    # Observe that the previous attachment has been released before using stdin.
    deadline = time.monotonic() + 10 * TIME_SCALE
    while time.monotonic() < deadline:
        with connect(port) as sock:
            sock.sendall(f"machine {index}\n".encode())
            reply = line(sock)
            if reply == b"ok\n":
                disconnect(sock)
                break
            assert b"busy" in reply, reply
        time.sleep(0.01)
    else:
        raise AssertionError("previous client did not detach")
    assert proc.poll() is None


def burst_guest(work):
    if args.compiler is None:
        print("arm-none-eabi-gcc is required for the console burst fixture")
        raise SystemExit(77)
    source = args.hello.parent / "console"
    elf = work / "burst.elf"
    subprocess.run([str(args.compiler), "-mcpu=cortex-m7", "-mthumb", "-nostdlib",
                    "-DATHRILL_TEST_CONSOLE_BURST", "-T", str(source / "link.ld"),
                    "-o", str(elf), str(source / "start.S")], check=True, capture_output=True)
    return elf


def stdio_test(work, case):
    expected = READY
    with running(work, group(work, 0, "stdio")) as (proc, port):
        wait_for(proc, lambda: READY in contents(work / "stdout"), "stdout READY")
        count = 20 if case in ("C5", "H5") else 1
        for i in range(count):
            byte = bytes([65 + i])
            echo = b"<" + byte + b">"
            other = b"<" + byte.lower() + b">"
            with attach(port) as sock:
                if case in ("C3", "G1", "C5", "H5"):
                    keyboard(proc, b"!")
                    time.sleep(0.05)
                sock.sendall(byte)
                assert read_exact(sock, len(echo)) == echo
                expected += echo
                assert contents(work / "console0") == expected
                assert echo not in contents(work / "stdout")
                if case in ("C3", "G1", "C5", "H5"):
                    time.sleep(0.05)
                    assert contents(work / "console0") == expected
                if case == "H2":
                    # An abortive close exercises a client killed with unread data.
                    sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
                else:
                    disconnect(sock)
            if case == "H2":
                detached(proc, port)
            if case in ("C4", "C5", "G1", "H2", "H5"):
                keyboard(proc, byte.lower())
                expected += other
                wait_for(proc, lambda: contents(work / "console0") == expected, "keyboard echo")
                wait_for(proc, lambda: other in contents(work / "stdout"), "stdout echo")
                assert contents(work / "stdout").count(other) == 1
        if case == "H2":
            child_code = """import socket, sys, time
time_scale = float(sys.argv[2])
sock = socket.create_connection(('127.0.0.1', int(sys.argv[1])), timeout=10 * time_scale)
sock.sendall(b'machine 0\\n')
assert sock.makefile('rb').readline() == b'ok\\n'
sock.sendall(b'K')
time.sleep(60 * time_scale)
"""
            child = subprocess.Popen([sys.executable, "-c", child_code, str(port), str(TIME_SCALE)])
            try:
                expected += b"<K>"
                wait_for(proc, lambda: contents(work / "console0") == expected, "child client echo")
                assert child.poll() is None
            finally:
                child.kill()
                child.wait(timeout=5 * TIME_SCALE)
            detached(proc, port)
            keyboard(proc, b"k")
            expected += b"<k>"
            wait_for(proc, lambda: contents(work / "console0") == expected, "keyboard after client kill")
            wait_for(proc, lambda: b"<k>" in contents(work / "stdout"), "stdout after client kill")
            assert b"<K>" not in contents(work / "stdout")
        assert contents(work / "console0") == expected
        assert b"<!>" not in contents(work / "stdout")
    assert contents(work / "console0") == expected


def determinism(work, repeat):
    reference = None
    for index in range(repeat + 1):
        directory = work / str(index)
        directory.mkdir()
        options = []
        # Pace a small number of clocks so several attaches fit in the run.
        for machine in range(2):
            options += group(directory, machine, clocks=2000000,
                             guest=args.hello / "hello.elf", real_time=True, frequency=1)
        with running(directory, options) as (proc, port):
            if index:
                for _ in range(4):
                    for machine in range(2):
                        with attach(port, machine) as sock:
                            # A TCP endpoint may have kept the hello output.
                            # Close only after consuming everything it retained.
                            if _ == 0:
                                assert read_exact(sock, len(HELLO)) == HELLO
                            disconnect(sock)
                    time.sleep(0.05)
            assert proc.wait(timeout=25 * TIME_SCALE) == 0
        result = [(contents(directory / f"console{i}"), state_lines(contents(directory / f"log{i}")))
                  for i in range(2)]
        assert all(console == HELLO and any(s.startswith(b"STATE clock=2000000 ") for s in state)
                   for console, state in result), result
        if reference is None:
            reference = result
        else:
            assert result == reference, (reference, result)


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    case = args.case
    if case == "B1":
        for value in ("0", "70000", "abc", "-1", "65536", "", "1x"):
            result = run(work, ["--console-port", value, *group(work, 0)])
            assert result.returncode != 0 and b"1-65535" in result.stderr, result
        result = run(work, ["--console-port=0", *group(work, 0)])
        assert result.returncode != 0 and b"1-65535" in result.stderr, result
        result = run(work, ["--console-port", "12345"])
        assert result.returncode != 0 and b"requires --machine" in result.stderr, result
    elif case == "B6":
        result = run(work, group(work, 0, "tcp"))
        assert result.returncode != 0 and b"--console tcp requires --console-port" in result.stderr, result
    elif case == "B7":
        with socket.socket() as occupied:
            occupied.bind(("127.0.0.1", 0))
            occupied.listen()
            port = occupied.getsockname()[1]
            result = run(work, ["--console-port", str(port), *group(work, 0), *group(work, 1)])
            assert result.returncode != 0 and str(port).encode() in result.stderr, result
            assert b"Address already in use" in result.stderr, result
            assert not contents(work / "console0") and not contents(work / "console1")
    elif case in ("C2", "C3", "C4", "C5", "G1", "H2", "H5"):
        stdio_test(work, case)
    elif case == "E8":
        expected = READY
        with running(work, group(work, 0, "stdio")) as (proc, port):
            wait_for(proc, lambda: READY in contents(work / "stdout"), "stdout READY")
            for index in range(20):
                data = f"a{index:02d}".encode()
                deadline = time.monotonic() + 10 * TIME_SCALE
                while time.monotonic() < deadline:
                    with connect(port) as sock:
                        sock.sendall(b"machine 0\n")
                        reply = line(sock)
                        if reply == b"ok\n":
                            sock.sendall(data)
                            break
                        assert b"busy" in reply, reply
                    time.sleep(0.01)
                else:
                    raise AssertionError("previous client did not detach")
                expected += b"".join(b"<" + bytes([byte]) + b">" for byte in data)
                wait_for(proc, lambda: contents(work / "console0") == expected,
                         f"echo after immediate close {index + 1}")
    elif case in ("I1", "I2"):
        determinism(work, 1 if case == "I1" else 3)
    elif case in ("D3", "D5", "H1"):
        guest = burst_guest(work)
        with running(work, group(work, 0, "tcp", guest=guest, real_time=True)) as (proc, port):
            wait_for(proc, lambda: contents(work / "console0") == BURST, "initial burst")
            time.sleep(0.05)
            with attach(port) as sock:
                assert read_exact(sock, 65536) == BURST[-65536:]
                if case == "D5":
                    sock.sendall(b"!")
                    assert read_exact(sock, 1) == b"!"
                    disconnect(sock)
                elif case == "H1":
                    start = time.monotonic()
                    sock.sendall(b"!")
                    assert read_exact(sock, 1 + len(BURST)) == b"!" + BURST
                    reading_time = time.monotonic() - start
                    sock.sendall(b"!")
                    assert read_exact(sock, 1) == b"!"
                    start = time.monotonic()
                    wait_for(proc, lambda: contents(work / "console0") == BURST + (b"!" + BURST) * 2,
                             "burst with client not reading")
                    assert time.monotonic() - start < 2 * reading_time + 2
            if case == "D5":
                wait_for(proc, lambda: contents(work / "console0") == BURST + b"!" + BURST, "detached burst")
                time.sleep(0.05)
                with attach(port) as sock:
                    assert read_exact(sock, 65536) == BURST[-65536:]
            assert READY not in contents(work / "stdout")
    elif case in ("D1", "D2", "D4", "G2", "E1", "E2", "E3", "E4", "E6", "E7", "H3"):
        options = group(work, 0, "tcp") + group(work, 1)
        with running(work, options) as (proc, port):
            wait_for(proc, lambda: contents(work / "console1") == READY, "second guest READY")
            assert READY not in contents(work / "stdout")
            if case == "D2":
                time.sleep(10)
            if case in ("D2", "D4", "E1", "E4", "E6", "E7", "H3"):
                with attach(port, 1) as sock:
                    assert read_exact(sock, len(READY)) == READY
                    if case == "E4":
                        refused(port, b"machine 1\n", b"busy")
                    if case == "E6":
                        with connect(port) as silent:
                            start = time.monotonic()
                            sock.sendall(b"A")
                            assert read_exact(sock, 3) == b"<A>"
                            assert b"timeout" in line(silent)
                            assert silent.recv(1) == b""
                            assert 4.5 <= time.monotonic() - start < 8
                            sock.sendall(b"C")
                            assert read_exact(sock, 3) == b"<C>"
                    elif case == "H3":
                        with attach(port, 0) as first:
                            assert read_exact(first, len(READY)) == READY
                            proc.send_signal(signal.SIGINT)
                            assert proc.wait(timeout=10 * TIME_SCALE) == 0
                            assert first.recv(1) == sock.recv(1) == b""
                    else:
                        sock.sendall(b"B")
                        assert read_exact(sock, 3) == b"<B>"
                        assert contents(work / "console0") == READY
                        assert contents(work / "console1") == READY + b"<B>"
            elif case == "E2":
                refused(port, b"machine 5\n", b"no such machine")
                refused(port, b"machine 99999999999999999999999\n", b"no such machine")
            elif case == "E3":
                for request in (b"hello\n", b"\n", b"machine -1\n", b"machine 0 x\n", b"x" * 32 + b"\n"):
                    refused(port, request, b"")
                refused(port, b"x" * 4096, b"attach line too long")
                with connect(port) as sock:
                    sock.sendall(b"machine 0\nA")
                    assert line(sock) == b"ok\n"
                    assert read_exact(sock, len(READY) + 3) == READY + b"<A>"
            assert READY not in contents(work / "stdout")
        if case == "G2":
            assert contents(work / "console0") == contents(work / "console1") == READY
    elif case in ("E5", "H4"):
        options = group(work, 0, clocks=2000000, guest=args.hello / "hello.elf", real_time=True, frequency=1)
        options += group(work, 1)
        with running(work, options) as (proc, port):
            with attach(port, 0) as first, attach(port, 1) as second:
                assert read_exact(first, len(HELLO)) == HELLO
                assert read_exact(second, len(READY)) == READY
                assert first.recv(1) == b""
                refused(port, b"machine 0\n", b"machine 0 has stopped")
                second.sendall(b"Z")
                assert read_exact(second, 3) == b"<Z>"
    print(f"PASS: console {case}")
