#!/usr/bin/env python3
"""Host-side regressions for SIH verification (#157, #158), without Athrill."""

import contextlib
import io
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
EXAMPLES = ROOT / "examples"
VERIFY = EXAMPLES / "px4-sih" / "verify"
sys.path.insert(0, str(ROOT / "test" / "sd"))
from test_get_sd_file import make_image

BASH = os.environ.get("TEST_BASH") or shutil.which("bash")


class ShellTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="verify test ")
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.env = os.environ.copy()
        self.env.pop("VIRTUAL_ENV", None)
        self.env.update(EXAMPLES=EXAMPLES.as_posix(),
                        ATHRILL_DEVICE_DIR=self.directory.as_posix(),
                        TEST_PYTHON=Path(sys.executable).as_posix(),
                        EMPTY_PATH=self.directory.as_posix())
        # Source only the production function; running verify.sh itself
        # would boot the firmware and recreate its work directory.
        source = (VERIFY / "verify.sh").read_text(encoding="utf-8")
        self.ulog = "ulog_of() {\n" + source.split(
            "\nulog_of() {\n", 1)[1].split("\n}\n", 1)[0] + "\n}\n"

    def shell(self, source, *args):
        self.assertIsNotNone(BASH, "Bash is required (set TEST_BASH to Git Bash on Windows)")
        return subprocess.run(
            [BASH, "--noprofile", "--norc", "-c", "set -e\n" + source,
             "verify-test", *map(str, args)],
            env=self.env, text=True, capture_output=True, timeout=20)

    def python_selection(self, python3_status, python_status, venv):
        if venv:
            self.env["VIRTUAL_ENV"] = self.directory.as_posix()
        self.env.update(PY3_STATUS=str(python3_status), PY_STATUS=str(python_status))
        return self.shell(r'''
. "$EXAMPLES/boards.sh"
python3() {
    if [ "$1" = -c ] && [ "$2" = "" ]; then return "$PY3_STATUS"; fi
    printf '%s\n' python3 "$@"
}
python() {
    if [ "$1" = -c ] && [ "$2" = "" ]; then return "$PY_STATUS"; fi
    printf '%s\n' python "$@"
}
py() { printf '%s\n' py "$@"; }
athrill_python -c 'import pyulog' 'argument with spaces'
''')

    def assert_python(self, result, *expected):
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(),
                         [*expected, "-c", "import pyulog", "argument with spaces"])

    def test_python3_keeps_priority_in_venv(self):
        self.assert_python(self.python_selection(0, 0, True), "python3")

    def test_windows_store_alias_falls_back_to_venv_python(self):
        self.assert_python(self.python_selection(49, 0, True), "python")

    def test_without_venv_keeps_py_launcher(self):
        self.assert_python(self.python_selection(49, 0, False), "py", "-3")

    def test_unusable_venv_python_keeps_py_launcher(self):
        self.assert_python(self.python_selection(49, 1, True), "py", "-3")

    def test_selected_python_failure_is_not_retried(self):
        result = self.shell(r'''
. "$EXAMPLES/boards.sh"
python3() { if [ "$2" = "" ]; then return 0; fi; return 7; }
python() { echo unexpected-python; }
py() { echo unexpected-py; }
athrill_python -c 'raise SystemExit(7)'
''')
        self.assertEqual(result.returncode, 7, result.stderr)
        self.assertEqual(result.stdout, "")

    def test_mtools_keeps_priority_and_path_sort(self):
        result = self.shell(self.ulog + r'''
mdir() { printf '%s\n' ::/log/z.ulg ::/log/a.ulg; }
mcopy() { printf '%s\n' mcopy "$@"; }
uname() { echo Darwin; }
hdiutil() { echo unexpected-hdiutil; return 1; }
athrill_python() { echo unexpected-python; return 1; }
ulog_of 'sd image.img' 'flight log.ulg'
''')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(),
                         ["mcopy", "-o", "-i", "sd image.img",
                          "::/log/z.ulg", "flight log.ulg"])

    def test_macos_keeps_hdiutil_and_path_sort(self):
        result = self.shell(self.ulog + r'''
# Simulate no mcopy even on a runner that has installed mtools.
command() {
    if [ "$1" = -v ] && [ "$2" = mcopy ]; then return 1; fi
    builtin command "$@"
}
uname() { echo Darwin; }
hdiutil() {
    if [ "$1" = attach ]; then
        printf '%s\n' '/dev/disk9 /Volumes/test'
    else
        [ "$1" = detach ] && [ "$2" = /dev/disk9 ]
    fi
}
find() { printf '%s\n' /Volumes/test/log/z.ulg /Volumes/test/log/a.ulg; }
cp() { printf '%s\n' cp "$@"; }
athrill_python() { echo unexpected-python; return 1; }
ulog_of 'sd image.img' 'flight log.ulg'
''')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(),
                         ["cp", "/Volumes/test/log/z.ulg", "flight log.ulg"])

    def extract(self, image, output, host="MINGW64_NT-10.0"):
        self.env["TEST_HOST"] = host
        return self.shell(self.ulog + r'''
# No mcopy or hdiutil on PATH. Use the actual stdlib FAT32 reader.
PATH="$EMPTY_PATH"
uname() { printf '%s\n' "$TEST_HOST"; }
athrill_python() { "$TEST_PYTHON" "$@"; }
ulog_of "$1" "$2"
''', image.as_posix(), output.as_posix())

    def test_python_fallback_extracts_nested_newest_ulog(self):
        image = self.directory / "sd image.img"
        make_image(image)
        for host in ("MINGW64_NT-10.0", "Linux", "Darwin"):
            with self.subTest(host=host):
                output = self.directory / (host + ".ulg")
                result = self.extract(image, output, host)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(output.read_bytes(), b"newest-z")
                self.assertIn("log/2026-11-04/z.ulg", result.stdout)

    def test_python_fallback_propagates_no_matching_ulog(self):
        from test_get_sd_file import write_cluster
        image = self.directory / "no logs.img"
        make_image(image)
        with image.open("r+b") as stream:
            write_cluster(stream, 3, b"")  # empty the log directory
        output = self.directory / "missing.ulg"
        result = self.extract(image, output)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("no file matches in image: log/*.ulg", result.stderr)
        self.assertFalse(output.exists())


class HeartbeatTests(unittest.TestCase):
    URL = "tcp:127.0.0.1:5792"

    def run_scenario(self, connection):
        mavutil = types.SimpleNamespace(mavlink_connection=mock.Mock(return_value=connection))
        pymavlink = types.ModuleType("pymavlink")
        pymavlink.mavutil = mavutil
        with mock.patch.dict(sys.modules, {"pymavlink": pymavlink}), \
             mock.patch.object(sys, "argv", [str(VERIFY / "fly_scenario.py"), self.URL]):
            try:
                runpy.run_path(str(VERIFY / "fly_scenario.py"), run_name="__main__")
            finally:
                mavutil.mavlink_connection.assert_called_once_with(
                    self.URL, source_system=255, source_component=190)

    def test_missing_heartbeat_exits_before_vehicle_wait(self):
        connection = mock.Mock(target_system=0)
        connection.wait_heartbeat.return_value = None
        # A regression must fail immediately, not really wait 600 seconds.
        connection.recv_match.side_effect = AssertionError("entered vehicle-time wait")
        output = io.StringIO()
        with contextlib.redirect_stdout(output), self.assertRaises(SystemExit) as error:
            self.run_scenario(connection)
        self.assertEqual(error.exception.code, 1)
        connection.wait_heartbeat.assert_called_once_with(timeout=180)
        connection.recv_match.assert_not_called()
        connection.mav.command_long_send.assert_not_called()
        self.assertEqual(output.getvalue().strip(),
                         f"no HEARTBEAT from {self.URL} within 180 s")

    def test_received_heartbeat_continues_to_vehicle_wait(self):
        class EnteredVehicleWait(Exception):
            pass

        connection = mock.Mock(target_system=1)
        connection.wait_heartbeat.return_value = object()
        connection.recv_match.side_effect = EnteredVehicleWait
        output = io.StringIO()
        with contextlib.redirect_stdout(output), self.assertRaises(EnteredVehicleWait):
            self.run_scenario(connection)
        connection.wait_heartbeat.assert_called_once_with(timeout=180)
        connection.recv_match.assert_called_once_with(blocking=True, timeout=0.5)
        self.assertEqual(output.getvalue().strip(), "connected to system 1")


if __name__ == "__main__":
    unittest.main()
