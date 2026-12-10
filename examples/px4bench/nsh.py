#!/usr/bin/env python3
"""Runs NSH commands on PX4 over MAVLink (SERIAL_CONTROL), with px4bench's shell.

    nsh.py [--bench px4bench/Tools/bench_test] [--connection tcp:127.0.0.1:5760] COMMAND...

Each command's output is printed after a '### command' line. 'reboot' is sent last
without waiting for an answer (PX4 restarts and the link drops). Needs pymavlink.
"""
import argparse
import os
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--bench', default='px4bench/Tools/bench_test',
                        help="px4bench's Tools/bench_test (default: %(default)s)")
    parser.add_argument('--connection', default='tcp:127.0.0.1:5760')
    parser.add_argument('commands', nargs='+')
    args = parser.parse_args()
    sys.path.insert(0, os.path.abspath(args.bench))
    import px4bench

    mav = px4bench.connect(args.connection)
    shell = px4bench.MavlinkShell(mav)
    if not shell.open():
        print('NSH did not answer', file=sys.stderr)
        return 1
    try:
        for command in args.commands:
            print('### ' + command)
            if command.split()[0] == 'reboot':
                # PX4 restarts at once and never answers; the link drops.
                shell.run(command, timeout=2)
                return 0
            out, _ = shell.run(command, timeout=60)
            print(out.replace('\x1b[K', '').rstrip())
    finally:
        try:
            shell.close(drain=0.2)
        except Exception:
            pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
