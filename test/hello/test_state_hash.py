import hashlib
from pathlib import Path
import re
import subprocess
import sys
import tempfile


HELLO = Path(__file__).resolve().parent


def run_hello(executable, config, clocks, workdir):
    result = subprocess.run(
        [executable, "-c1", "-m", str(HELLO / "memory.txt"), "-d", str(config),
         "-t", str(clocks), str(HELLO / "hello.elf")],
        cwd=workdir, capture_output=True, text=True, timeout=5,
    )
    if result.returncode != 1 or f"EXIT for timeout({clocks})." not in result.stdout.splitlines():
        raise AssertionError(f"hello exited with {result.returncode}\n{result.stdout}\n{result.stderr}")
    if any(line.startswith("STATE ") for line in result.stdout.splitlines()):
        raise AssertionError("state hashes belong on stderr")
    return [line for line in result.stderr.splitlines() if line.startswith("STATE ")]


def main():
    executable, base_config = sys.argv[1:]
    with tempfile.TemporaryDirectory() as workdir:
        config = Path(workdir) / "state-hash-config.txt"
        config.write_text(Path(base_config).read_text().rstrip("\n") + "\nDEVICE_CONFIG_STATE_HASH 1\n")

        first = run_hello(executable, config, 100000, workdir)
        second = run_hello(executable, config, 100000, workdir)
        shorter = run_hello(executable, config, 10, workdir)
        disabled = run_hello(executable, base_config, 100000, workdir)

    zero_ram_hash = hashlib.sha256(bytes(0x80000)).hexdigest()
    expected = (
        r"STATE clock=\d+ registers=[0-9a-f]{64}",
        r"STATE memory start=0x8000000 size=0x200000 sha256=[0-9a-f]{64}",
        rf"STATE memory start=0x20000000 size=0x80000 sha256={zero_ram_hash}",
    )
    for lines in (first, second, shorter):
        if len(lines) != len(expected) or any(
            not re.fullmatch(pattern, line) for pattern, line in zip(expected, lines)
        ):
            raise AssertionError(f"unexpected state lines: {lines}")
    if first != second:
        raise AssertionError(f"same run produced different states: {first} vs {second}")
    if first[0] == shorter[0]:
        raise AssertionError(f"different limits produced the same final clock and registers: {first[0]}")
    if disabled:
        raise AssertionError(f"state hash defaults to off: {disabled}")


if __name__ == "__main__":
    main()
