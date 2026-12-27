#!/usr/bin/env python3
"""python3 test/test_files.py <athrill3> <file> <runs>"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys


def run(number):
    name = f"{test.stem}-{number}"
    record = Path(name + ".txt")
    result = subprocess.run([athrill, "--test", test, "--record", record, "--junit", name + ".xml"],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        sys.exit(f"{name} exited with {result.returncode}\n{result.stdout.decode(errors='replace')}")
    return record


if __name__ == "__main__":
    if len(sys.argv) != 4 or int(sys.argv[3]) < 1:
        sys.exit(__doc__)
    athrill, test = map(Path, sys.argv[1:3])
    runs = int(sys.argv[3])
    with ThreadPoolExecutor(max_workers=3) as pool:
        records = list(pool.map(run, range(1, runs + 1)))
    first = records[0].read_bytes()
    for record in records[1:]:
        if record.read_bytes() != first:
            sys.exit(f"{record} differs from {records[0]}")
    print(f"{test.name}: {runs} runs, identical records")
