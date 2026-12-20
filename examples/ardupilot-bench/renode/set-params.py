#!/usr/bin/env python3
"""Writes a parameter file to ArduPilot over MAVLink, one parameter at a time, and checks each echo.

Usage: set-params.py <connection> <file>   (for example tcp:127.0.0.1:5762 copter-physics.parm)
Lines starting with # are comments. Exits with status 1 if a parameter was not set.
"""
import sys
import time

from pymavlink import mavutil


def main():
    link = None
    for _ in range(300):
        try:
            link = mavutil.mavlink_connection(sys.argv[1], source_system=255)
            break
        except OSError:
            time.sleep(1)
    if link is None:
        sys.exit("no MAVLink connection")
    link.wait_heartbeat(timeout=300)
    time.sleep(5)
    params = [line.split() for line in open(sys.argv[2]) if line.strip() and not line.startswith("#")]
    done = 0
    for name, value in params:
        value = float(value)
        for _ in range(5):
            link.mav.param_set_send(link.target_system, link.target_component, name.encode(), value,
                                    mavutil.mavlink.MAV_PARAM_TYPE_REAL32)
            reply = link.recv_match(type="PARAM_VALUE", blocking=True, timeout=3)
            while reply and reply.param_id != name:
                reply = link.recv_match(type="PARAM_VALUE", blocking=True, timeout=3)
            if reply and abs(reply.param_value - value) < 1e-4 * max(1.0, abs(value)):
                done += 1
                break
        else:
            print("not set", name)
    print("set %d of %d" % (done, len(params)))
    time.sleep(3)
    sys.exit(0 if done == len(params) else 1)


if __name__ == "__main__":
    main()
