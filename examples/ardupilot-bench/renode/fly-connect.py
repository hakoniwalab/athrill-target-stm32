#!/usr/bin/env python3
"""Runs examples/ardupilot-hakoniwa/fly.py, retrying the first MAVLink TCP connection until Renode listens.

Usage: fly-connect.py <fly.py> <connection>
"""
import runpy
import sys
import time

from pymavlink import mavutil

_connect = mavutil.mavlink_connection


def _retry(*args, **kwargs):
    for _ in range(600):
        try:
            return _connect(*args, **kwargs)
        except OSError:
            time.sleep(1)
    raise SystemExit("FAIL: no MAVLink connection")


mavutil.mavlink_connection = _retry
fly = sys.argv[1]
sys.argv = [fly] + sys.argv[2:]
runpy.run_path(fly, run_name="__main__")
