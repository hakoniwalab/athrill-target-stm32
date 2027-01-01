"""Compare every file after a fresh restore with the uninterrupted run."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
CYCLES = 100
HITS = {"lazy FP", "nested", "masked", "IT", "WFI", "exclusive", "divided", "direct"}


def run(exe, work, guest, delay, end, saves, restore=None):
    args = [str(exe), "--max-delay-usec", str(delay)]
    if restore:
        args += ["--restore", str(restore)]
    for time, path in saves:
        args += ["--save", f"{time}us:{path}"]
    args += ["--machine", "-c1", "-m", str(HERE / "memory.txt"), "-d", str(work / "device.txt"),
             "-t", str(end * CYCLES), "--log", str(work / "log"), str(HERE / guest)]
    return subprocess.run(args, cwd=work, capture_output=True, timeout=50)


def files(path):
    return {p.relative_to(path): p.read_bytes() for p in path.rglob("*") if p.is_file()}


def word(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def inspect(path, hits):
    manifest = json.loads((path / "snapshot.json").read_text())
    part = next(p for p in manifest["machines"][0]["parts"] if p["kind"] == "cpu")
    assert (part["type"], part["version"]) == ("stm32", 2)
    cpu = (path / part["file"]).read_bytes()
    # Rows 1–5 occupy 255 bytes. Row 6 has four bytes per exception.
    # Version 2 adds MMFAR, CTRL, RNR and eight RBAR/RASR pairs.
    mpu_bytes = 12 + 8 * 8
    assert len(cpu) == 255 + 4 * 512 + 98 + mpu_bytes
    scb = 255 + 4 * 512
    if word(cpu, scb + 32) & 1:
        hits.add("lazy FP")
    if sum(cpu[255:scb:4]) > 1:
        hits.add("nested")
    if (word(cpu, 230) or word(cpu, 238)) and any(cpu[256:scb:4]):
        hits.add("masked")
    if word(cpu, 68):
        hits.add("IT")
    if cpu[204] and not cpu[212]:
        hits.add("WFI")
    if cpu[207]:
        hits.add("exclusive")
    csr = word(cpu, scb + 45 + mpu_bytes)
    if csr & 1:
        hits.add("direct" if csr & 4 else "divided")
    ram = (path / "0/20000000.mem").read_bytes()
    assert word(ram, 8) == 0
    failure, rounds, checksum = struct.unpack_from("<III", ram, 16)
    if failure or not rounds or not checksum:
        raise AssertionError(f"{path}: failure={failure} rounds={rounds} checksum={checksum}")


def compare(a, b):
    left, right = files(a), files(b)
    for path in sorted(left.keys() | right.keys()):
        if left.get(path) != right.get(path):
            offset = next((i for i, (x, y) in enumerate(zip(left.get(path, b""), right.get(path, b"")))
                           if x != y), -1)
            return f"{path} at byte {offset}"
    return None


def sweep(exe, work, guest, jit, spin, skip, delay, count):
    settings = f"""DEVICE_CPU_FREQ {CYCLES}
DEVICE_CONFIG_CONSOLE_STDIN 0
DEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}
DEVICE_CONFIG_SPIN_HALT {spin}
DEVICE_CONFIG_STM32_JIT {int(jit != 'off')}
"""
    if jit == "0":
        settings += "DEVICE_CONFIG_STM32_JIT_THRESHOLD 0\n"
    config = work / "device.txt"
    config.write_text(settings)
    start = (500 // delay) * delay
    times = [start + i * delay for i in range(count + 1)]
    saves = [(t, work / f"at-{t}") for t in times]
    end = times[-1] + delay
    original = run(exe, work, guest, delay, end, saves)
    if original.returncode:
        raise AssertionError(original.stderr.decode())
    if jit != "off" and "JIT block runs from C=" not in (work / "log").read_text():
        raise AssertionError("JIT did not run")
    hits = set()
    differences = []
    for (t, source), (next_time, expected) in zip(saves, saves[1:]):
        inspect(source, hits)
        output = work / f"restored-{t}"
        result = run(exe, work, guest, delay, next_time + delay, [(next_time, output)], source)
        if result.returncode:
            raise AssertionError(f"{source}: {result.stderr.decode()}")
        diff = compare(expected, output)
        if diff:
            differences.append((t, diff))
    inspect(saves[-1][1], hits)
    print(f"{guest} jit={jit} spin={spin} skip={skip} delay={delay} restores={count} "
          f"differences={len(differences)} hits={sorted(hits)}", flush=True)
    if differences:
        print(differences[:10], flush=True)
    if delay == 1 and hits != HITS:
        raise AssertionError(f"Missing {HITS - hits}")
    if jit != "off" and delay == 1:
        config.write_text(settings.replace("STM32_JIT 1", "STM32_JIT 0"))
        result = run(exe, work, guest, delay, end, [], saves[0][1])
        if result.returncode == 0 or b"setting" not in result.stderr.lower():
            raise AssertionError(f"JIT change: {result.stderr!r}")
        print("JIT off on restore refused:", result.stderr.decode().splitlines()[-1], flush=True)
    return len(differences)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("guest", choices=["guest.elf", "guest-m7.elf"])
    parser.add_argument("jit", choices=["off", "0", "default"])
    parser.add_argument("spin", choices=[0, 1], type=int)
    parser.add_argument("skip", choices=[0, 1], type=int)
    args = parser.parse_args()
    differences = 0
    for delay, count in [(1, 100), (3, 24), (7, 24)]:
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
            differences += sweep(args.exe.resolve(), Path(directory), args.guest, args.jit,
                                 args.spin, args.skip, delay, count)
    if differences:
        raise SystemExit(f"{differences} mismatched restores")


if __name__ == "__main__":
    main()
