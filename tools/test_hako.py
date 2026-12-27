#!/usr/bin/env python3
from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


sys.dont_write_bytecode = True


SCRIPT = Path(__file__).with_name("hako.py")
SPEC = importlib.util.spec_from_file_location("athrill_stm32_hako", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
hako = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = hako
SPEC.loader.exec_module(hako)


class HakoConfigTest(unittest.TestCase):
    def test_partial_config_gets_documented_defaults(self) -> None:
        cfg = hako.resolve_config({"version": 1})

        self.assertEqual(cfg["build"], {"type": "Release", "dir": ".hako/build", "parallel": 0, "toolchain": "auto"})
        self.assertTrue(cfg["features"]["exdev"])
        self.assertTrue(cfg["features"]["jit"])
        self.assertTrue(cfg["features"]["tick_skip"])
        self.assertEqual(cfg["features"]["gdb_rsp"], "auto")
        self.assertFalse(cfg["features"]["hakoniwa"])
        self.assertTrue(cfg["validation"]["tests"])

    def test_gdb_auto_is_on_for_posix_and_can_be_disabled(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = root / "hakoniwa-build.yaml"
            manifest.write_text("version: 1\n", encoding="utf-8")
            with mock.patch.object(hako, "_host_platform", return_value=("macos", "arm64")):
                automatic = hako.create_context(manifest, root)
            manifest.write_text(
                "version: 1\nfeatures:\n  gdb_rsp: false\n", encoding="utf-8"
            )
            with mock.patch.object(hako, "_host_platform", return_value=("macos", "arm64")):
                disabled = hako.create_context(manifest, root)

        self.assertTrue(automatic.cfg["features"]["gdb_rsp"])
        self.assertFalse(disabled.cfg["features"]["gdb_rsp"])


class HakoMappingTest(unittest.TestCase):
    def test_features_and_paths_map_to_cmake_cache_variables(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = root / "hakoniwa-build.yaml"
            manifest.write_text("version: 1\n", encoding="utf-8")
            with mock.patch.object(hako, "_host_platform", return_value=("macos", "arm64")):
                ctx = hako.create_context(manifest, root)
            command = hako.configure_command(ctx)

        joined = "\n".join(command)
        for name in (
            "ATHRILL_SOURCE_DIR",
            "ATHRILL_ARM_COMMON_DIR",
            "ATHRILL_DEVICE_DIR",
            "ATHRILL_SLJIT_DIR",
            "ATHRILL_ENABLE_EXDEV=ON",
            "ATHRILL_ENABLE_JIT=ON",
            "ATHRILL_DEVICE_ENABLE_TICK_SKIP=ON",
            "ATHRILL_ENABLE_GDB_RSP=ON",
            "ATHRILL_ENABLE_HAKONIWA=OFF",
            "BUILD_TESTING=ON",
        ):
            self.assertIn(name, joined)

    def test_zig_builds_with_libyaml_from_source_and_without_vcpkg(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve() / "target"
            root.mkdir()
            manifest = root / "hakoniwa-build.yaml"
            manifest.write_text(
                "version: 1\nbuild:\n  toolchain: zig\npaths:\n  libyaml_root: ../libyaml\n", encoding="utf-8"
            )
            with mock.patch.object(hako, "_host_platform", return_value=("windows", "x64")), \
                    mock.patch.object(hako, "_find_vsdevcmd", side_effect=AssertionError("Visual Studio is not needed")):
                ctx = hako.create_context(manifest, root)
            command = hako.configure_command(ctx)
            with mock.patch.object(hako, "_host_platform", return_value=("linux", "x64")), \
                    self.assertRaises(hako.ConfigError):
                hako.create_context(manifest, root)

        toolchain = root.parent / "athrill-device" / "cmake" / "zig-windows.cmake"
        self.assertEqual((ctx.toolchain, ctx.cfg["features"]["gdb_rsp"]), ("zig", False))
        self.assertIn(f"-DCMAKE_TOOLCHAIN_FILE={toolchain}", command)
        self.assertIn(f"-DATHRILL_DEVICE_YAML_SOURCE_DIR={hako.os.path.join('..', 'libyaml')}", command)
        self.assertNotIn("vcpkg", "\n".join(command))

    def test_libyaml_from_source_on_other_hosts(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            manifest = root / "hakoniwa-build.yaml"
            manifest.write_text("version: 1\npaths:\n  libyaml_root: libyaml\n", encoding="utf-8")
            with mock.patch.object(hako, "_host_platform", return_value=("macos", "arm64")):
                command = hako.configure_command(hako.create_context(manifest, root))
        self.assertIn("-DATHRILL_DEVICE_YAML_SOURCE_DIR=libyaml", command)
        self.assertNotIn("CMAKE_TOOLCHAIN_FILE", "\n".join(command))

    def test_hakoniwa_uses_foundation_install_prefix(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix = root / "foundation" / "install"
            manifest = root / "hakoniwa-build.yaml"
            manifest.write_text(
                "version: 1\nfeatures:\n  hakoniwa: true\n", encoding="utf-8"
            )
            with mock.patch.object(hako, "_host_platform", return_value=("macos", "arm64")):
                ctx = hako.create_context(manifest, root, install_dir=prefix)

            self.assertIn(
                f"-DCMAKE_PREFIX_PATH={prefix.resolve()}", hako.configure_command(ctx)
            )


class HakoSmokeTest(unittest.TestCase):
    def test_smoke_requires_both_lines_and_expected_exit(self) -> None:
        output = f"{hako.SMOKE_GREETING}\n{hako.SMOKE_TIMEOUT}\n"

        self.assertTrue(hako.smoke_passed(output, 1))
        self.assertFalse(hako.smoke_passed(hako.SMOKE_GREETING, 1))
        self.assertFalse(hako.smoke_passed(hako.SMOKE_TIMEOUT, 1))
        self.assertFalse(hako.smoke_passed(output, 0))


class HakoReceiptTest(unittest.TestCase):
    def test_receipt_has_foundation_fields_capabilities_and_artifacts(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            build = root / "build"
            prefix = root / "prefix"
            (prefix / "bin").mkdir(parents=True)
            (prefix / "bin" / "athrill3").touch()
            siblings = {
                "athrill": root / "athrill",
                "athrill_arm_common": root / "athrill-arm-common",
                "athrill_device": root / "athrill-device",
                "sljit": root / "sljit",
            }
            for path in siblings.values():
                path.mkdir()
            cfg = hako.resolve_config({"version": 1})
            cfg["features"]["gdb_rsp"] = True
            ctx = hako.BuildContext(
                repo_root=root,
                manifest=root / "hakoniwa-build.yaml",
                cfg=cfg,
                build_dir=build,
                sibling_roots=siblings,
                vcpkg_root=None,
                install_dir=prefix,
                platform_name="macos",
                arch="arm64",
                vsdevcmd=None,
                dry_run=False,
            )
            runtime = Path("share/athrill-target-stm32/smoke/hello.elf")
            receipt = hako.write_receipt(ctx, prefix, [runtime])
            content = receipt.read_text(encoding="utf-8")

        for field in (
            "schema_version: 1",
            "component:",
            "platform:",
            "install:",
            "capabilities:",
            "build_limits: {}",
            "dependencies: {}",
            "artifacts:",
            "resolved_manifest:",
            "target_stm32: true",
            "usage_smoke: true",
            "athrill_commit:",
            "athrill_arm_common_commit:",
            "athrill_device_commit:",
            "sljit_commit:",
            'path: "bin/athrill3"',
            'path: "share/athrill-target-stm32/smoke/hello.elf"',
        ):
            self.assertIn(field, content)


if __name__ == "__main__":
    unittest.main()
