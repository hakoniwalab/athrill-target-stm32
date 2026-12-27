#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Mapping


COMPONENT_ID = "athrill-target-stm32"
COMPONENT_VERSION = "1.0.0"
# auto: the host's compiler, and MSVC on Windows. zig: Windows without Visual Studio.
VALID_TOOLCHAINS = {"auto", "zig"}
VALID_BUILD_TYPES = {"Debug", "Release", "RelWithDebInfo", "MinSizeRel"}
SMOKE_GREETING = "Hello, Athrill STM32!"
SMOKE_TIMEOUT = "EXIT for timeout(100000)."
DEFAULT_CONFIG: dict[str, Any] = {
    "version": 1,
    "build": {"type": "Release", "dir": ".hako/build", "parallel": 0, "toolchain": "auto"},
    "features": {
        "exdev": True,
        "jit": True,
        "tick_skip": True,
        "gdb_rsp": "auto",
        "hakoniwa": False,
    },
    "validation": {"tests": True},
    "paths": {
        "athrill_root": "../athrill",
        "athrill_arm_common_root": "../athrill-arm-common",
        "athrill_device_root": "../athrill-device",
        "sljit_root": "../sljit",
        "libyaml_root": "",
        "vcpkg_root": "",
    },
}
VERSION_KEYS = {
    "athrill": "athrill",
    "athrill-arm-common": "athrill_arm_common",
    "athrill-device": "athrill_device",
    "sljit": "sljit",
}


class ConfigError(RuntimeError):
    pass


def _strip_comment(text: str) -> str:
    quote: str | None = None
    escaped = False
    out: list[str] = []
    for ch in text:
        if escaped:
            out.append(ch)
            escaped = False
        elif ch == "\\" and quote:
            out.append(ch)
            escaped = True
        elif ch in {"'", '"'}:
            quote = None if quote == ch else ch if quote is None else quote
            out.append(ch)
        elif ch == "#" and quote is None:
            break
        else:
            out.append(ch)
    return "".join(out).rstrip()


def _parse_scalar(text: str) -> Any:
    value = text.strip()
    if not value:
        return {}
    lowered = value.lower()
    if lowered == "true":
        return True
    if lowered == "false":
        return False
    if lowered in {"null", "~"}:
        return None
    if value.startswith(("'", '"')):
        if len(value) < 2 or value[-1] != value[0]:
            raise ConfigError(f"unterminated quoted scalar: {value}")
        if value[0] == '"':
            try:
                return json.loads(value)
            except json.JSONDecodeError as exc:
                raise ConfigError(f"invalid quoted scalar: {value}") from exc
        return value[1:-1].replace("''", "'")
    try:
        return int(value)
    except ValueError:
        return value


def load_simple_yaml(path: Path) -> dict[str, Any]:
    root: dict[str, Any] = {}
    stack: list[tuple[int, dict[str, Any]]] = [(-1, root)]
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as exc:
        raise ConfigError(f"cannot read build manifest: {path}: {exc}") from exc
    for lineno, raw in enumerate(lines, 1):
        if "\t" in raw:
            raise ConfigError(f"{path}:{lineno}: tabs are not allowed")
        line = _strip_comment(raw)
        if not line.strip():
            continue
        stripped = line.lstrip(" ")
        indent = len(line) - len(stripped)
        if stripped.startswith("-"):
            raise ConfigError(f"{path}:{lineno}: sequences are not supported")
        if ":" not in stripped:
            raise ConfigError(f"{path}:{lineno}: expected 'key: value'")
        key, raw_value = stripped.split(":", 1)
        key = key.strip()
        while stack and indent <= stack[-1][0]:
            stack.pop()
        if not key or not stack:
            raise ConfigError(f"{path}:{lineno}: invalid mapping")
        parent = stack[-1][1]
        if key in parent:
            raise ConfigError(f"{path}:{lineno}: duplicate key: {key}")
        value = _parse_scalar(raw_value)
        parent[key] = value
        if isinstance(value, dict):
            stack.append((indent, value))
    return root


def _merge_known(
    defaults: Mapping[str, Any], overrides: Mapping[str, Any], prefix: str = ""
) -> dict[str, Any]:
    unknown = sorted(set(overrides) - set(defaults))
    if unknown:
        raise ConfigError(
            f"unknown key(s) under {prefix or 'root'}: {', '.join(unknown)}"
        )
    result: dict[str, Any] = {}
    for key, default in defaults.items():
        value = overrides.get(key, default)
        path = f"{prefix}.{key}" if prefix else key
        if isinstance(default, Mapping):
            if not isinstance(value, Mapping):
                raise ConfigError(f"{path} must be a mapping")
            result[key] = _merge_known(default, value, path)
        else:
            result[key] = value
    return result


def resolve_config(raw: Mapping[str, Any]) -> dict[str, Any]:
    cfg = _merge_known(DEFAULT_CONFIG, raw)
    if cfg["version"] != 1:
        raise ConfigError("version must be 1")
    if cfg["build"]["type"] not in VALID_BUILD_TYPES:
        raise ConfigError(
            "build.type must be Debug, Release, RelWithDebInfo, or MinSizeRel"
        )
    if cfg["build"]["toolchain"] not in VALID_TOOLCHAINS:
        raise ConfigError("build.toolchain must be auto or zig")
    if not isinstance(cfg["build"]["dir"], str) or not cfg["build"]["dir"].strip():
        raise ConfigError("build.dir must be a non-empty string")
    parallel = cfg["build"]["parallel"]
    if not isinstance(parallel, int) or isinstance(parallel, bool) or parallel < 0:
        raise ConfigError("build.parallel must be a non-negative integer")
    for key in ("exdev", "jit", "tick_skip", "hakoniwa"):
        if not isinstance(cfg["features"][key], bool):
            raise ConfigError(f"features.{key} must be true or false")
    if cfg["features"]["gdb_rsp"] not in {True, False, "auto"}:
        raise ConfigError("features.gdb_rsp must be auto, true, or false")
    if not isinstance(cfg["validation"]["tests"], bool):
        raise ConfigError("validation.tests must be true or false")
    for key in DEFAULT_CONFIG["paths"]:
        if not isinstance(cfg["paths"][key], str):
            raise ConfigError(f"paths.{key} must be a string")
    return cfg


def _host_platform() -> tuple[str, str]:
    os_name = (
        "windows"
        if sys.platform == "win32"
        else "macos"
        if sys.platform == "darwin"
        else "linux"
    )
    machine = platform.machine().lower()
    arch = {
        "amd64": "x64",
        "x86_64": "x64",
        "arm64": "arm64",
        "aarch64": "arm64",
    }.get(machine, machine or "unknown")
    return os_name, arch


def _resolve_path(value: str, repo_root: Path) -> Path:
    path = Path(value).expanduser()
    return (repo_root / path).resolve() if not path.is_absolute() else path.resolve()


def _find_vcpkg_root(cfg: Mapping[str, Any], repo_root: Path) -> Path | None:
    candidates = [cfg["paths"]["vcpkg_root"], os.environ.get("VCPKG_ROOT", "")]
    if sys.platform == "win32":
        candidates.append(str(repo_root.parent / "vcpkg"))
    for value in candidates:
        if not value:
            continue
        path = _resolve_path(value, repo_root)
        if (path / "scripts" / "buildsystems" / "vcpkg.cmake").is_file():
            return path
    return None


def _find_vsdevcmd() -> Path | None:
    install = os.environ.get("VSINSTALLDIR")
    if install:
        candidate = Path(install) / "Common7" / "Tools" / "VsDevCmd.bat"
        if candidate.is_file():
            return candidate
    roots = [
        os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
        os.environ.get("ProgramFiles", r"C:\Program Files"),
    ]
    for root in roots:
        vswhere = Path(root) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if vswhere.is_file():
            result = subprocess.run(
                [
                    str(vswhere),
                    "-latest",
                    "-products",
                    "*",
                    "-requires",
                    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                    "-property",
                    "installationPath",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            if result.returncode == 0 and result.stdout.strip():
                candidate = (
                    Path(result.stdout.strip()) / "Common7" / "Tools" / "VsDevCmd.bat"
                )
                if candidate.is_file():
                    return candidate
    return None


@dataclass
class BuildContext:
    repo_root: Path
    manifest: Path
    cfg: dict[str, Any]
    build_dir: Path
    sibling_roots: dict[str, Path]
    vcpkg_root: Path | None
    install_dir: Path | None
    platform_name: str
    arch: str
    vsdevcmd: Path | None
    dry_run: bool
    toolchain: str = "host"
    libyaml_root: Path | None = None


def create_context(
    manifest: Path,
    repo_root: Path,
    dry_run: bool = False,
    install_dir: Path | None = None,
) -> BuildContext:
    cfg = resolve_config(load_simple_yaml(manifest))
    platform_name, arch = _host_platform()
    if cfg["features"]["gdb_rsp"] == "auto":
        cfg["features"]["gdb_rsp"] = platform_name != "windows"
    if platform_name == "windows" and cfg["features"]["gdb_rsp"]:
        raise ConfigError("Windows currently requires features.gdb_rsp=false")
    toolchain = "msvc" if platform_name == "windows" else "host"
    if cfg["build"]["toolchain"] == "zig":
        if platform_name != "windows":
            raise ConfigError("build.toolchain=zig is for Windows")
        if not cfg["paths"]["libyaml_root"]:
            raise ConfigError("build.toolchain=zig requires paths.libyaml_root")
        toolchain = "zig"
    sibling_roots = {
        "athrill": _resolve_path(cfg["paths"]["athrill_root"], repo_root),
        "athrill_arm_common": _resolve_path(
            cfg["paths"]["athrill_arm_common_root"], repo_root
        ),
        "athrill_device": _resolve_path(
            cfg["paths"]["athrill_device_root"], repo_root
        ),
        "sljit": _resolve_path(cfg["paths"]["sljit_root"], repo_root),
    }
    return BuildContext(
        repo_root=repo_root,
        manifest=manifest,
        cfg=cfg,
        build_dir=_resolve_path(cfg["build"]["dir"], repo_root),
        sibling_roots=sibling_roots,
        vcpkg_root=_find_vcpkg_root(cfg, repo_root),
        install_dir=install_dir.resolve() if install_dir else None,
        platform_name=platform_name,
        arch=arch,
        vsdevcmd=_find_vsdevcmd() if toolchain == "msvc" else None,
        dry_run=dry_run,
        toolchain=toolchain,
        libyaml_root=_resolve_path(cfg["paths"]["libyaml_root"], repo_root)
        if cfg["paths"]["libyaml_root"]
        else None,
    )


def _command_path(path: Path, repo_root: Path) -> str:
    try:
        return os.path.relpath(path, repo_root)
    except ValueError:
        return str(path)


def _run(ctx: BuildContext, command: list[str]) -> None:
    print(
        "+",
        subprocess.list2cmdline(command)
        if ctx.platform_name == "windows"
        else " ".join(command),
    )
    if ctx.dry_run:
        return
    if ctx.toolchain != "msvc":
        subprocess.run(command, cwd=ctx.repo_root, check=True)
        return
    if not ctx.vsdevcmd:
        raise ConfigError("Visual Studio C++ developer environment was not found")
    if not ctx.vcpkg_root:
        raise ConfigError("vcpkg was not found; set paths.vcpkg_root or VCPKG_ROOT")
    native = subprocess.list2cmdline(command)
    script = (
        f'call "{ctx.vsdevcmd}" -arch=x64 -host_arch=x64'
        f' && pushd "{ctx.repo_root}"'
        f' && set "VCPKG_ROOT={ctx.vcpkg_root}"'
        f" && {native}"
    )
    subprocess.run(
        "cmd.exe /d /c " + script,
        cwd=os.environ.get("SystemDrive", "C:") + "\\",
        check=True,
    )


def _cmake_bool(value: bool) -> str:
    return "ON" if value else "OFF"


def configure_command(ctx: BuildContext) -> list[str]:
    paths = ctx.sibling_roots
    features = ctx.cfg["features"]
    command = [
        "cmake",
        "--fresh",
        "-S",
        ".",
        "-B",
        _command_path(ctx.build_dir, ctx.repo_root),
        f'-DCMAKE_BUILD_TYPE={ctx.cfg["build"]["type"]}',
        f'-DATHRILL_SOURCE_DIR={_command_path(paths["athrill"], ctx.repo_root)}',
        f'-DATHRILL_ARM_COMMON_DIR={_command_path(paths["athrill_arm_common"], ctx.repo_root)}',
        f'-DATHRILL_DEVICE_DIR={_command_path(paths["athrill_device"], ctx.repo_root)}',
        f'-DATHRILL_SLJIT_DIR={_command_path(paths["sljit"], ctx.repo_root)}',
        f'-DATHRILL_ENABLE_EXDEV={_cmake_bool(features["exdev"])}',
        f'-DATHRILL_ENABLE_JIT={_cmake_bool(features["jit"])}',
        f'-DATHRILL_DEVICE_ENABLE_TICK_SKIP={_cmake_bool(features["tick_skip"])}',
        f'-DATHRILL_ENABLE_GDB_RSP={_cmake_bool(features["gdb_rsp"])}',
        f'-DATHRILL_ENABLE_HAKONIWA={_cmake_bool(features["hakoniwa"])}',
        f'-DBUILD_TESTING={_cmake_bool(ctx.cfg["validation"]["tests"])}',
    ]
    if features["hakoniwa"]:
        if ctx.install_dir is None:
            raise ConfigError(
                "features.hakoniwa=true requires --install-dir for CMAKE_PREFIX_PATH"
            )
        command.append(f"-DCMAKE_PREFIX_PATH={ctx.install_dir}")
    if ctx.libyaml_root:
        command.append(
            f"-DATHRILL_DEVICE_YAML_SOURCE_DIR={_command_path(ctx.libyaml_root, ctx.repo_root)}"
        )
    if ctx.toolchain == "zig":
        toolchain_file = ctx.sibling_roots["athrill_device"] / "cmake" / "zig-windows.cmake"
        command += [
            "-G",
            "Ninja",
            f"-DCMAKE_TOOLCHAIN_FILE={toolchain_file}",
            "-DATHRILL_ENABLE_LTO=OFF",
        ]
    if ctx.toolchain == "msvc":
        if not ctx.vcpkg_root:
            raise ConfigError("vcpkg was not found; set paths.vcpkg_root or VCPKG_ROOT")
        command += [
            "-G",
            "Ninja",
            f'-DCMAKE_TOOLCHAIN_FILE={ctx.vcpkg_root / "scripts" / "buildsystems" / "vcpkg.cmake"}',
            "-DVCPKG_TARGET_TRIPLET=x64-windows-static",
        ]
    return command


def configure(ctx: BuildContext) -> None:
    _run(ctx, configure_command(ctx))
    write_resolved(ctx)


def _build_command(ctx: BuildContext) -> list[str]:
    return [
        "cmake",
        "--build",
        _command_path(ctx.build_dir, ctx.repo_root),
        "--config",
        ctx.cfg["build"]["type"],
        "--parallel",
        str(ctx.cfg["build"]["parallel"] or os.cpu_count() or 2),
    ]


def build(ctx: BuildContext) -> None:
    configure(ctx)
    # Only what is installed; `test` builds the test programs.
    _run(ctx, [*_build_command(ctx), "--target", "athrill3"])


def test(ctx: BuildContext) -> None:
    if not ctx.cfg["validation"]["tests"]:
        print("SKIP validation.tests=false")
        return
    _run(ctx, _build_command(ctx))
    _run(
        ctx,
        [
            "ctest",
            "--test-dir",
            _command_path(ctx.build_dir, ctx.repo_root),
            "-C",
            ctx.cfg["build"]["type"],
            "--output-on-failure",
        ],
    )


def _built_executable(ctx: BuildContext) -> Path:
    name = "athrill3.exe" if ctx.platform_name == "windows" else "athrill3"
    candidates = [ctx.build_dir / name, ctx.build_dir / ctx.cfg["build"]["type"] / name]
    return next((candidate for candidate in candidates if candidate.is_file()), candidates[0])


def smoke_passed(output: str, returncode: int) -> bool:
    return (
        returncode == 1
        and SMOKE_GREETING in output
        and SMOKE_TIMEOUT in output
    )


def smoke(ctx: BuildContext) -> None:
    executable = _built_executable(ctx)
    command = [
        str(executable),
        "-c1",
        "-m",
        str(ctx.repo_root / "test" / "hello" / "memory.txt"),
        "-d",
        str(ctx.build_dir / "test-hello-config.txt"),
        "-t",
        "100000",
        str(ctx.repo_root / "test" / "hello" / "hello.elf"),
    ]
    print("+", " ".join(command))
    if ctx.dry_run:
        return
    if not executable.is_file():
        raise ConfigError(f"built executable not found: {executable}")
    result = subprocess.run(
        command,
        cwd=ctx.build_dir,
        capture_output=True,
        text=True,
        check=False,
        timeout=60,
    )
    output = result.stdout + result.stderr
    print(output, end="" if output.endswith("\n") or not output else "\n")
    if not smoke_passed(output, result.returncode):
        raise ConfigError(
            "behavioral smoke failed: expected greeting, timeout line, and exit status 1; "
            f"got exit status {result.returncode}"
        )
    print("PASS behavioral smoke")


def _yaml_scalar(value: Any) -> str:
    if isinstance(value, bool):
        return str(value).lower()
    if isinstance(value, int):
        return str(value)
    if value is None:
        return "null"
    return json.dumps(str(value), ensure_ascii=False)


def _dump_yaml(data: Mapping[str, Any], indent: int = 0) -> str:
    lines: list[str] = []
    prefix = " " * indent
    for key, value in data.items():
        if isinstance(value, Mapping):
            lines.append(f"{prefix}{key}:")
            lines.append(_dump_yaml(value, indent + 2).rstrip())
        else:
            lines.append(f"{prefix}{key}: {_yaml_scalar(value)}")
    return "\n".join(lines) + "\n"


def _git_revision(repo: Path) -> str:
    result = subprocess.run(
        ["git", "-c", f"safe.directory={repo}", "-C", str(repo), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=False,
    )
    return result.stdout.strip() if result.returncode == 0 else "unknown"


def _sibling_revisions(ctx: BuildContext) -> dict[str, str]:
    return {key: _git_revision(path) for key, path in ctx.sibling_roots.items()}


def _resolved_record(ctx: BuildContext) -> dict[str, Any]:
    return {
        "version": 1,
        "component": COMPONENT_ID,
        "source_manifest": str(ctx.manifest),
        "platform": {"os": ctx.platform_name, "architecture": ctx.arch},
        "build": {**ctx.cfg["build"], "dir": str(ctx.build_dir)},
        "features": ctx.cfg["features"],
        "validation": ctx.cfg["validation"],
        "paths": {
            "athrill_root": str(ctx.sibling_roots["athrill"]),
            "athrill_arm_common_root": str(ctx.sibling_roots["athrill_arm_common"]),
            "athrill_device_root": str(ctx.sibling_roots["athrill_device"]),
            "sljit_root": str(ctx.sibling_roots["sljit"]),
            "libyaml_root": str(ctx.libyaml_root or ""),
            "vcpkg_root": str(ctx.vcpkg_root or ""),
        },
        "source_revisions": _sibling_revisions(ctx),
    }


def write_resolved(ctx: BuildContext) -> Path:
    path = ctx.build_dir / "resolved-build.yaml"
    if not ctx.dry_run:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(_dump_yaml(_resolved_record(ctx)), encoding="utf-8")
    return path


def _install_runtime(ctx: BuildContext, install_dir: Path) -> list[Path]:
    relative_root = Path("share") / COMPONENT_ID / "smoke"
    destination = install_dir / relative_root
    sources = {
        "memory.txt": ctx.repo_root / "test" / "hello" / "memory.txt",
        "hello.elf": ctx.repo_root / "test" / "hello" / "hello.elf",
        "pixhawk4.dtb": ctx.sibling_roots["athrill_device"]
        / "boards"
        / "pixhawk4"
        / "pixhawk4.dtb",
    }
    missing = [str(path) for path in sources.values() if not path.is_file()]
    config_source = ctx.repo_root / "test" / "hello" / "device_config.txt"
    if not config_source.is_file():
        missing.append(str(config_source))
    if missing:
        raise ConfigError("runtime fixture missing: " + ", ".join(missing))
    installed = [relative_root / name for name in sources]
    config_relative = relative_root / "test-hello-config.txt"
    installed.append(config_relative)
    if not ctx.dry_run:
        destination.mkdir(parents=True, exist_ok=True)
        for name, source in sources.items():
            shutil.copy2(source, destination / name)
        config = config_source.read_text(encoding="utf-8")
        config += f"DEVICE_CONFIG_DEVICE_TREE {install_dir / relative_root / 'pixhawk4.dtb'}\n"
        (install_dir / config_relative).write_text(config, encoding="utf-8")
    return installed


def write_receipt(
    ctx: BuildContext, install_dir: Path, runtime_artifacts: list[Path]
) -> Path:
    executable = Path("bin") / (
        "athrill3.exe" if ctx.platform_name == "windows" else "athrill3"
    )
    if not ctx.dry_run and not (install_dir / executable).is_file():
        raise ConfigError(f"installed executable not found: {install_dir / executable}")
    receipt_root = install_dir / "share" / "hakoniwa" / "receipts"
    resolved_relative = Path("share/hakoniwa/receipts/resolved") / f"{COMPONENT_ID}.yaml"
    receipt = receipt_root / f"{COMPONENT_ID}.yaml"
    revisions = _sibling_revisions(ctx)
    capabilities: dict[str, Any] = {
        "target_stm32": True,
        "usage_smoke": ctx.cfg["validation"]["tests"],
        **ctx.cfg["features"],
        "libyaml_source": ctx.libyaml_root is not None,
        "athrill_commit": revisions["athrill"],
        "athrill_arm_common_commit": revisions["athrill_arm_common"],
        "athrill_device_commit": revisions["athrill_device"],
        "sljit_commit": revisions["sljit"],
        **({"libyaml_commit": _git_revision(ctx.libyaml_root)} if ctx.libyaml_root else {}),
    }
    lines = [
        "schema_version: 1",
        "component:",
        f"  id: {COMPONENT_ID}",
        f"  version: {COMPONENT_VERSION}",
        f"  source_revision: {_yaml_scalar(_git_revision(ctx.repo_root))}",
        "platform:",
        f"  os: {ctx.platform_name}",
        f"  architecture: {ctx.arch}",
        f"  toolchain: {'host-default' if ctx.toolchain == 'host' else ctx.toolchain}",
        "install:",
        f"  prefix: {_yaml_scalar(install_dir)}",
        "capabilities:",
    ]
    for key, value in capabilities.items():
        lines.append(f"  {key}: {_yaml_scalar(value)}")
    lines += ["build_limits: {}", "dependencies: {}", "artifacts:"]
    for artifact, kind in [(executable, "executable"), *[(path, "runtime") for path in runtime_artifacts]]:
        lines += [
            f"  - path: {_yaml_scalar(artifact.as_posix())}",
            f"    kind: {kind}",
        ]
    lines.append(f"resolved_manifest: {_yaml_scalar(resolved_relative.as_posix())}")
    if not ctx.dry_run:
        receipt_root.mkdir(parents=True, exist_ok=True)
        stored = install_dir / resolved_relative
        stored.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(write_resolved(ctx), stored)
        receipt.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return receipt


def install(ctx: BuildContext, install_dir: Path) -> None:
    source = _built_executable(ctx)
    executable = "athrill3.exe" if ctx.platform_name == "windows" else "athrill3"
    destination = install_dir / "bin" / executable
    print(f"+ install {source} {destination}")
    if not ctx.dry_run:
        if not source.is_file():
            raise ConfigError(f"built executable not found: {source}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
    runtime_artifacts = _install_runtime(ctx, install_dir)
    print(f"Receipt: {write_receipt(ctx, install_dir, runtime_artifacts)}")


def _expected_revisions(repo_root: Path) -> dict[str, str]:
    expected: dict[str, str] = {}
    try:
        lines = (repo_root / "versions.txt").read_text(encoding="utf-8").splitlines()
    except OSError:
        return expected
    for raw in lines:
        fields = raw.strip().split()
        if len(fields) == 2 and fields[0] in VERSION_KEYS and len(fields[1]) == 40:
            expected[VERSION_KEYS[fields[0]]] = fields[1]
    return expected


def doctor(ctx: BuildContext) -> bool:
    if ctx.toolchain == "msvc":
        c_compiler = cxx_compiler = ctx.vsdevcmd is not None
    elif ctx.toolchain == "zig":
        c_compiler = cxx_compiler = shutil.which("zig") is not None
    else:
        c_compiler = any(shutil.which(name) for name in ("cc", "clang", "gcc"))
        cxx_compiler = any(shutil.which(name) for name in ("c++", "clang++", "g++"))
    checks = {
        "cmake": shutil.which("cmake") is not None,
        "C compiler": c_compiler,
        "C++ compiler": cxx_compiler,
        "athrill checkout": ctx.sibling_roots["athrill"].is_dir(),
        "athrill-arm-common checkout": ctx.sibling_roots["athrill_arm_common"].is_dir(),
        "athrill-device checkout": ctx.sibling_roots["athrill_device"].is_dir(),
        "sljit checkout": ctx.sibling_roots["sljit"].is_dir(),
    }
    if ctx.libyaml_root:
        checks["libyaml checkout"] = (ctx.libyaml_root / "include" / "yaml.h").is_file()
    elif ctx.platform_name != "windows":
        # athrill-device finds libyaml with pkg-config (yaml-0.1).
        pkg_config = shutil.which("pkg-config") or shutil.which("pkgconf")
        checks["pkg-config"] = pkg_config is not None
        checks["libyaml (pkg-config yaml-0.1)"] = pkg_config is not None and (
            subprocess.run(
                [pkg_config, "--exists", "yaml-0.1"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            ).returncode
            == 0
        )
    if ctx.platform_name == "windows":
        checks["ninja"] = shutil.which("ninja") is not None
    if ctx.toolchain == "msvc":
        checks["Visual Studio C++"] = ctx.vsdevcmd is not None
        checks["vcpkg"] = ctx.vcpkg_root is not None
    for name, ok in checks.items():
        print(f"{'OK' if ok else 'NG'} {name}")
    expected = _expected_revisions(ctx.repo_root)
    for key, root in ctx.sibling_roots.items():
        actual = _git_revision(root) if root.is_dir() else "missing"
        wanted = expected.get(key)
        label = key.replace("_", "-")
        if wanted and actual != wanted:
            print(f"WARN {label} revision expected={wanted} actual={actual}")
        elif wanted:
            print(f"OK {label} revision {actual}")
    print(f"INFO platform={ctx.platform_name}/{ctx.arch}")
    print(f"INFO build_dir={ctx.build_dir}")
    for key, root in ctx.sibling_roots.items():
        print(f"INFO {key}_root={root}")
    if ctx.vcpkg_root:
        print(f"INFO vcpkg_root={ctx.vcpkg_root}")
    if ctx.platform_name == "windows" and str(ctx.repo_root).startswith("\\\\"):
        print("INFO UNC workspace detected; hako.py will map it with cmd pushd")
    return all(checks.values())


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Business Pack build entry point for Athrill STM32"
    )
    parser.add_argument(
        "--config", help="build manifest (default: repository root/hakoniwa-build.yaml)"
    )
    parser.add_argument("--install-dir", help="install prefix (required for install)")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument(
        "operation", choices=("doctor", "configure", "build", "test", "install", "smoke")
    )
    args = parser.parse_args(argv)
    repo_root = Path(__file__).resolve().parents[1]
    manifest = Path(args.config).resolve() if args.config else repo_root / "hakoniwa-build.yaml"
    install_dir = Path(args.install_dir).resolve() if args.install_dir else None
    try:
        ctx = create_context(manifest, repo_root, args.dry_run, install_dir)
        if args.operation == "doctor":
            return 0 if doctor(ctx) else 1
        if args.operation == "configure":
            configure(ctx)
        elif args.operation == "build":
            build(ctx)
        elif args.operation == "test":
            test(ctx)
        elif args.operation == "smoke":
            smoke(ctx)
        elif args.operation == "install":
            if install_dir is None:
                raise ConfigError("install requires --install-dir")
            install(ctx, install_dir)
        return 0
    except (ConfigError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
