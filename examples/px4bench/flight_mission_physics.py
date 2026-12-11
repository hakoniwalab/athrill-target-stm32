#!/usr/bin/env python3
"""px4bench's SIH flight test, flown on the Hakoniwa Drone physics instead of SIH.

    flight_mission_physics.py [--bench px4bench/Tools/bench_test] [--connection tcp:127.0.0.1:5760]
                              [--alt 20] [--report-dir px4bench-reports]

It runs px4bench's own flight and checks (sih/flight_mission.py, fly() and
download_flight_log()): the mission (take-off, a square of three ~55 m legs,
Return), arming in AUTO.MISSION, take-off, the three waypoints, landing and
the auto-disarm, then the flight's ULog over MAVFTP. Three things differ:

- The board is not switched to the SIH airframe and not rebooted: the
  vehicle is the Hakoniwa Drone aircraft (examples/px4-hakoniwa).
- The square starts at the vehicle's own position, not at SIH's home.
- The log directory on the SD card is emptied first. px4bench takes the log
  whose name sorts last; Athrill starts every boot at the same date and time,
  so an older boot's log could sort after this flight's.

Exits 0 if every check passes. Needs pymavlink.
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
    parser.add_argument('--alt', type=float, default=20.0,
                        help='mission altitude above home, m (default: %(default)s)')
    parser.add_argument('--report-dir', default='px4bench-reports')
    args = parser.parse_args()
    bench = os.path.abspath(args.bench)
    sys.path.insert(0, bench)
    sys.path.insert(0, os.path.join(bench, 'sih'))
    import px4bench
    import flight_mission as fm

    report = px4bench.Reporter('flight_mission_physics')
    report_dir = px4bench.make_report_dir(args.report_dir, 'flight_mission_physics')
    report.info('report dir: {}'.format(report_dir))
    try:
        mav = px4bench.connect(args.connection)
    except (TimeoutError, OSError) as e:
        report.fail('connect', str(e))
        return report.finish()
    report.check('connect', True, 'heartbeat from {}'.format(args.connection))

    position = mav.recv_match(type='GLOBAL_POSITION_INT', blocking=True,
                              timeout=fm.EKF_CONVERGE_TIMEOUT_S)
    report.check('home_position', position is not None,
                 'lat {:.7f} lon {:.7f}'.format(position.lat / 1e7, position.lon / 1e7)
                 if position is not None else 'no GLOBAL_POSITION_INT')
    if position is None:
        return report.finish()
    fm.BASE_LAT = position.lat / 1e7
    fm.BASE_LON = position.lon / 1e7

    shell = px4bench.MavlinkShell(mav)
    if not shell.open():
        report.fail('shell', 'NSH did not answer')
        return report.finish()
    try:
        shell.run('rm -r {}'.format(fm.LOG_ROOT), timeout=30)
        out, _ = shell.run('mkdir {}'.format(fm.LOG_ROOT), timeout=10)
        listing, _ = shell.run('ls {}'.format(fm.LOG_ROOT), timeout=10)
        report.check('log_dir_emptied', fm.LOG_ROOT in listing and '.ulg' not in listing,
                     '{} is empty'.format(fm.LOG_ROOT))
        ok = fm.fly(report, mav, shell, args.alt, report_dir)
        if not ok:
            shell.run('commander disarm -f', timeout=5)
        top, _ = shell.run('top once', timeout=10)
        with open(os.path.join(report_dir, 'top_after_flight.txt'), 'w') as f:
            f.write(top)
        for line in top.splitlines():
            if ' navigator ' in line:
                report.info('navigator after the flight (stack used/size): ' + line.replace('\x1b[K', '').strip())
    finally:
        shell.close()
    fm.download_flight_log(report, mav, report_dir)
    mav.close()
    return report.finish()


if __name__ == '__main__':
    sys.exit(main())
