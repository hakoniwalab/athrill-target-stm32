"""Check that removing a CPU or timer field fails the coverage check."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


if not shutil.which("clang"):
    sys.exit(77)

args = sys.argv[1:]
source = next(Path(arg) for arg in args if arg.endswith("/stm32_state.c"))
original = source.read_text()
with tempfile.TemporaryDirectory() as tmp:
    copy = Path(tmp) / source.name
    args[args.index(str(source))] = str(copy)
    for line, member in (("ATHRILL_STATE_U32(io, m, fpcar, UINT32_MAX);", "ArmMStateType.fpcar"),
                         ("ATHRILL_STATE_U64(io, device, dwt_last_clock);", "Stm32DeviceState.dwt_last_clock")):
        copy.write_text(original.replace(line, ""))
        result = subprocess.run([sys.executable, "-B", *args], capture_output=True, text=True)
        expected = f"{source.name}: {member} is missing"
        if result.returncode != 1 or expected not in result.stderr.splitlines():
            raise AssertionError(f"Expected {expected!r}, got {result.stderr!r}")
        print(expected)
