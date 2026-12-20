#!/usr/bin/env python3
"""Trial B oracle: the DShot value ESC 1 receives for each input of trial.nsh.

usage: check.py <esc-trace> <console-log>

Reads the ESC trace (DEVICE_CONFIG_DSHOT_ESC_FILE: one line per frame) and checks, for each input of trial.nsh,
the DShot value of the frames between two markers against the value PX4's DShot 3D documentation asks for:
0 (stop) inside the deadband [DSHOT_3D_DEAD_L, DSHOT_3D_DEAD_H], a throttle code outside it.
Exit status: 0 all inputs as expected, 1 a wrong value was sent (the assertion failed),
2 the trial did not run as planned (no evidence: neither PASS nor FAIL).
"""
import re
import sys

MARKER = 1548          # mixer output 1500: DShot 1500 + 48, in 3D and in normal mode
MIN_FRAMES = 100       # a held input lasts about 1 s (hundreds of frames); shorter runs are transitions
# (input, mixer output, value expected) in the order of trial.nsh
EXPECTED = [
    ("3D off (control)", 1000, 1048),
    ("3D on, deadband 1000..1000, neutral", 1000, 0),
    ("3D on, deadband 950..1050, below", 949, 98),
    ("3D on, deadband 950..1050, low edge", 950, 0),
    ("3D on, deadband 950..1050, neutral", 1000, 0),
    ("3D on, deadband 950..1050, high edge", 1050, 0),
    ("3D on, deadband 950..1050, above", 1051, 1099),
]
FRAME = re.compile(r"time=(\d+) motor=(\d+) frame=0x[0-9a-f]+ valid=(\d) action=(\d+) value=(\d+)")


def runs_of_motor(path, motor):
    """[value, frames] runs of one motor's consecutive frames, and the count of bad frames on all motors."""
    runs, bad = [], 0
    with open(path) as f:
        for line in f:
            m = FRAME.match(line)
            if not m:
                continue
            valid, action, value = int(m[3]), int(m[4]), int(m[5])
            if not valid or action != 0:
                bad += 1
                continue
            if int(m[2]) != motor:
                if value != 0:
                    bad += 1    # motors 2-4 are never tested: anything but 0 is unexpected
                continue
            if runs and runs[-1][0] == value:
                runs[-1][1] += 1
            else:
                runs.append([value, 1])
    return runs, bad


def main():
    if len(sys.argv) != 3:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    console = open(sys.argv[2], errors="replace").read()
    for needle in ("TRIAL-B start", "DSHOT_3D_ENABLE: curr: 0 -> new: 1",
                   "DSHOT_3D_DEAD_L: curr: 1000 -> new: 950", "DSHOT_3D_DEAD_H: curr: 1000 -> new: 1050",
                   "TRIAL-B done"):
        if needle not in console:
            print(f"NO EVIDENCE: the console does not show '{needle}'")
            return 2
    runs, bad = runs_of_motor(sys.argv[1], 0)
    if bad:
        print(f"NO EVIDENCE: {bad} invalid, faulted or unexpected frames")
        return 2
    held = [r for r in runs if r[1] >= MIN_FRAMES]
    while held and held[0][0] == 0:   # idle before the trial
        held.pop(0)
    while held and held[-1][0] == 0:  # idle after it
        held.pop()
    # marker, input, marker, input, ..., input
    inputs = held[1::2]
    markers = held[0::2]
    if len(inputs) != len(EXPECTED) or any(v != MARKER for v, _ in markers) or len(held) != 2 * len(EXPECTED):
        print("NO EVIDENCE: the held values do not follow trial.nsh:", [v for v, _ in held])
        return 2
    failed = 0
    print(f"{'input':40} {'output':>6} {'expected':>8} {'sent':>6}  result")
    for (name, output, want), (got, _) in zip(EXPECTED, inputs):
        ok = got == want
        failed += not ok
        print(f"{name:40} {output:6d} {want:8d} {got:6d}  {'PASS' if ok else 'FAIL'}")
    print("FAIL" if failed else "PASS", f"({len(EXPECTED) - failed}/{len(EXPECTED)} inputs as expected)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
