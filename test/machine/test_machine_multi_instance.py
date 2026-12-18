import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("program", type=Path)
parser.add_argument("cli", type=Path)
parser.add_argument("hello", type=Path)
parser.add_argument("dtb", type=Path)
parser.add_argument("--second-elf", type=Path)
parser.add_argument("--second-dtb", type=Path)
parser.add_argument("--compiler", type=Path)
parser.add_argument("--rounds", type=int, default=50)
parser.add_argument("--survivor", action="store_true")
parser.add_argument("--tcp-port", type=int)
args = parser.parse_args()

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    memory = args.hello / "memory.txt"
    second_elf = args.second_elf or args.hello / "hello.elf"
    if args.compiler:
        second_elf = work / "second.elf"
        subprocess.run([
            str(args.compiler), "-mcpu=cortex-m7", "-mthumb", "-nostdlib",
            "-DATHRILL_TEST_ALTERNATE_HELLO", "-T", str(args.hello / "link.ld"),
            "-o", str(second_elf), str(args.hello / "start.S")
        ], check=True)

    def reference(name, elf, clocks, dtb):
        config = work / (name + ".txt")
        config.write_text(
            f"DEVICE_CPU_FREQ 216\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 0\n"
            f"DEVICE_CONFIG_STATE_HASH 1\nDEVICE_CONFIG_CONSOLE_STDIN 0\n"
            f"DEVICE_CONFIG_DEVICE_TREE {dtb.resolve()}\n"
            f"DEVICE_CONFIG_STM32_JIT 0\n"
            + (f"DEVICE_CONFIG_STM32_UART2_TCP_PORT {args.tcp_port}\n" if args.tcp_port else "")
        )
        result = subprocess.run(
            [str(args.cli), "-c1", "-m", str(memory), "-d", str(config),
             "-t", str(clocks), str(elf)],
            cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60
        )
        assert result.returncode == 1, result.stderr
        console = re.findall(rb"^Hello, [^\r\n]*\n", result.stdout, re.M)
        assert len(console) == 1, result.stdout
        state = re.findall(rb"^(?:SAMPLES?|FINAL|STATE) [^\n]*\n", result.stderr, re.M)
        assert len(state) >= 5, result.stderr
        output = work / (name + ".console")
        diagnostics = work / (name + ".state")
        output.write_bytes(b"".join(console))
        diagnostics.write_bytes(b"".join(state))
        return [str(path) for path in (memory, config, elf, output, diagnostics)]

    clock1 = 100000
    clock2 = 10000000 if args.survivor else clock1
    one = reference("one", args.hello / "hello.elf", clock1, args.dtb)
    two = reference("two", second_elf, clock2, args.second_dtb or args.dtb)
    # Request JIT only for the concurrent run; it must still interpret.
    for fixture in (one, two):
        config = Path(fixture[1])
        config.write_text(config.read_text().replace("DEVICE_CONFIG_STM32_JIT 0", "DEVICE_CONFIG_STM32_JIT 1"))
    result = subprocess.run(
        [str(args.program), *one, *two, str(clock1), str(clock2), str(args.rounds)],
        cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300
    )
    if result.returncode != 0:
        print(result.stdout.decode(errors="replace"))
        print(result.stderr.decode(errors="replace"))
    assert result.returncode == 0
    assert result.stderr.count(b"JIT (DEVICE_CONFIG_STM32_JIT) is disabled") == 1
    assert b"STM32 JIT on" not in result.stderr
    if args.tcp_port:
        ports = re.findall(rb"^UART2 TCP: listening on 127\.0\.0\.1:(\d+)$", result.stdout, re.M)
        assert sorted(map(int, ports)) == list(range(args.tcp_port, args.tcp_port + 2 * args.rounds)), result.stdout
        for port in ports:
            print("UART2 TCP: listening on 127.0.0.1:" + port.decode())
    print(result.stdout.decode(errors="replace").splitlines()[-1])
