"""Run a freshly assembled MPU guest and check the console or a restored run."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
exe, compiler, board, mode = sys.argv[1:]


def run(work, *options):
    args = [exe, *options, "-c1", "-m", str(HERE / "../snapshot/memory.txt"),
            "-d", "device.txt", "-t", "100000", "mpu.elf"]
    result = subprocess.run(args, cwd=work, capture_output=True, timeout=20)
    if result.returncode and (result.returncode != 1 or b"EXIT for timeout(100000)." not in result.stdout):
        raise AssertionError(result.stderr.decode() + result.stdout.decode()[-1000:])
    return result.stdout


with tempfile.TemporaryDirectory(dir=Path.cwd()) as path:
    work = Path(path)
    args = [compiler, "-mcpu=cortex-m7", "-mthumb", "-nostdlib", "-T", str(HERE / "link.ld"),
            str(HERE / "mpu.S"), "-o", "mpu.elf"]
    config = "DEVICE_CPU_FREQ 100\nDEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CONFIG_STM32_JIT_THRESHOLD 0\n"
    if mode == "snapshot":
        args.append("-DSNAPSHOT")
    else:
        config += f"DEVICE_CONFIG_DEVICE_TREE {board}\nDEVICE_CONFIG_ARM_EXEC_MODE {mode}\n"
    (work / "device.txt").write_text(config)
    subprocess.run(args, cwd=work, check=True)
    if mode != "snapshot":
        output = run(work)
        if b"MPU PASS" not in output or b"MPU FAIL" in output:
            raise AssertionError(output.decode()[-1200:])
    else:
        run(work, "--max-delay-usec", "1", "--save", "5us:mid", "--save", "50us:end", "--machine")
        run(work, "--max-delay-usec", "1", "--restore", "mid", "--save", "50us:again", "--machine")
        for file in (work / "end").rglob("*"):
            if file.is_file():
                assert file.read_bytes() == (work / "again" / file.relative_to(work / "end")).read_bytes(), file
        cpu = (work / "mid/0/cpu.bin").read_bytes()
        assert int.from_bytes(cpu[255 + 4 * 512 + 48:255 + 4 * 512 + 52], "little") == 1
        assert (work / "end/0/20000000.mem").read_bytes()[16:20] == b"MPU!"
        print("MPU snapshot matches")
