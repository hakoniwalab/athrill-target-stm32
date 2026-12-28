#!/usr/bin/env python3
"""Package a PX4-on-Athrill quickstart from already-built inputs."""

import argparse
import hashlib
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import tarfile
import tempfile
from urllib.parse import unquote, urlsplit
from urllib.request import urlopen
import zipfile


ROOT = Path(__file__).resolve().parents[1]
EXAMPLE = ROOT / "examples" / "px4-hakoniwa"
DRONE_VERSION = next(line.split()[1] for line in (ROOT / "versions.txt").read_text().splitlines()
                     if line.startswith("hakoniwa-drone-core "))
PLATFORMS = {
    "macos-arm64": ("mac", "athrill3", ".dylib", "libhako_service_c.dylib"),
    "linux-x86_64": ("lnx", "athrill3", ".so", "libhako_service_c.so"),
    "windows-x64": ("win", "athrill3.exe", ".dll", "hako_service_c.dll"),
}
# What is compiled into athrill3, the sensor device and PX4
LICENSES = ("PX4-parts", "arm-aarchmrs", "athrill-arm-common", "athrill-device", "elf", "glm", "hakoniwa-core-pro", "libfdt", "libyaml",
            "nlohmann-json", "sljit", "st-svd")
LINUX_CORE_LIBS = ("libassets.so.1", "libconductor.so.1", "libshakoc.so.1")
SHA256 = re.compile(r"[0-9a-fA-F]{64}")


def download(url, destination):
    with urlopen(url, timeout=60) as response, destination.open("wb") as output:
        shutil.copyfileobj(response, output)


def published_digest(value, filename, scratch):
    if SHA256.fullmatch(value):
        return value.lower()
    source = Path(value)
    if value.startswith("https://"):
        source = scratch / "checksum"
        download(value, source)
    lines = source.read_text(encoding="utf-8").splitlines()
    if len(lines) == 1 and SHA256.fullmatch(lines[0].strip()):
        return lines[0].strip().lower()
    for line in lines:
        fields = line.split(maxsplit=1)
        if len(fields) == 2 and fields[1].lstrip("*") == filename and SHA256.fullmatch(fields[0]):
            return fields[0].lower()
    raise ValueError(f"no SHA-256 for {filename} in {value}")


def sha256(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def verified_input(source, checksum, scratch):
    path = Path(source)
    if source.startswith("https://"):
        if not checksum:
            raise ValueError(f"an expected SHA-256 is required for {source}")
        filename = PurePosixPath(unquote(urlsplit(source).path)).name
        path = scratch / "download"
        expected = published_digest(checksum, filename, scratch)
        download(source, path)
    else:
        expected = published_digest(checksum, path.name, scratch) if checksum else None
    if expected is not None and sha256(path) != expected:
        raise ValueError(f"SHA-256 mismatch for {source} (expected {expected})")
    return path


def unused_drone_file(name):
    """The launcher loads only the Drone shared libraries; leave out its programs and link-time files."""
    if len(name.parts) != 2:
        return False
    file = name.name
    return (file.startswith(("mac-", "linux-", "win-")) or file.endswith((".a", ".lib", ".exp", ".pdb")))


def extract_drone(archive, root, platform_dir):
    with zipfile.ZipFile(archive) as source:
        for entry in source.infolist():
            name = PurePosixPath(entry.filename)
            mode = entry.external_attr >> 16
            if (not name.parts or name.parts[0] != platform_dir or ".." in name.parts
                    or "\\" in entry.filename or ":" in entry.filename or stat.S_ISLNK(mode)):
                raise ValueError(f"unexpected entry in the Drone ZIP: {entry.filename}")
            if not entry.is_dir() and unused_drone_file(name):
                continue
            path = Path(source.extract(entry, root))
            if not entry.is_dir() and mode & 0o111:
                path.chmod(0o755)


def copy_drone(args, root, platform_dir, service, scratch):
    source = args.drone_source
    if (source / "VERSION.txt").read_text().strip() != DRONE_VERSION.removeprefix("v"):
        raise ValueError(f"--drone-source must be a checkout of Hakoniwa Drone {DRONE_VERSION}")
    archive = verified_input(args.drone_zip, args.drone_sha256, scratch)
    extract_drone(archive, root, platform_dir)
    shutil.copytree(source / "config", root / "config",
                    ignore=shutil.ignore_patterns("drone_log*", "MUJOCO_LOG.TXT", ".DS_Store", "__pycache__"))
    for name in ("VERSION.txt", "LICENSE.md", "LICENSE-ja.md"):
        shutil.copyfile(source / name, root / name)

    runtime = root / platform_dir
    mujoco_version = (source / "MUJOCO_VERSION.txt").read_text().strip()
    mujoco = {"mac": f"libmujoco.{mujoco_version}.dylib",
              "lnx": f"libmujoco.so.{mujoco_version}", "win": "mujoco.dll"}[platform_dir]
    for name in (service, mujoco, "licenses/MuJoCo-LICENSE.txt", "licenses/MuJoCo-THIRD_PARTY_NOTICES.txt"):
        if not (runtime / name).is_file():
            raise ValueError(f"Drone ZIP is missing {platform_dir}/{name}")
    if platform_dir == "lnx":
        for name in LINUX_CORE_LIBS:
            if not (runtime / name).is_file():
                if args.drone_runtime_dir is None:
                    raise ValueError(f"supply --drone-runtime-dir containing {name} from Hakoniwa Core")
                shutil.copyfile(args.drone_runtime_dir / name, runtime / name)
    return runtime


def write_readme(root, platform, runtime, toppers_license):
    command = "python3 run.py"
    drone = "hakoniwa-drone-core"
    first_start = """The first start creates the SD card image and configures PX4.
   Allow a few minutes for this and about 1 GiB of disk space for the image."""
    if platform == "windows-x64":
        command = "py -3 run.py --no-sd-card"
        first_start = """The first start configures PX4; allow a few minutes.
   PX4 reports the missing SD card at each start and keeps no flight log. Without
   `--no-sd-card` the launcher makes a 1 GB card image, which security software can
   report. `mujoco.dll` needs the Microsoft Visual C++ Redistributable (x64)."""
    macos_requirement = "\n   The bundled Drone library targets macOS 27.2 or later." if platform == "macos-arm64" else ""
    (root / "README.md").write_text(f"""# PX4 on Athrill with Hakoniwa Drone

1. Unpack this archive for `{platform}`. Open a terminal in the unpacked folder.
   You need Python 3.12 or later and Hawkeye or QGroundControl installed.{macos_requirement}
2. Run `{command}`. {first_start}
3. Start Hawkeye with `hawkeye -origin 47.641468 -122.140165 121.3` (it listens on UDP port
   `19410`; the origin is where the x500 starts, and without it the track moves in
   steps of about a metre), or open QGroundControl on UDP port `14550` on this computer. When PX4 is ready, type `commander takeoff` in the PX4 console
   or use the takeoff control in QGroundControl.

Hawkeye shows the x500's position, altitude and flight track. On the ground,
simulated GPS drift can make the track wander slightly. A step in displayed
altitude during early flight can occur when PX4 resets its home altitude.

Press Ctrl+C in the terminal to stop the simulation.

## Licenses

- [Athrill core (TOPPERS)](licenses/{toppers_license})
- [Athrill STM32 and launcher (MIT)](licenses/athrill-target-stm32.txt)
- [PX4 (BSD 3-Clause)](licenses/PX4.txt)
- Hakoniwa Drone {DRONE_VERSION} binary distribution terms for non-commercial use
  ([English]({drone}/LICENSE.md), [日本語]({drone}/LICENSE-ja.md))
- [MuJoCo (Apache 2.0)]({drone}/{runtime}/licenses/MuJoCo-LICENSE.txt) and
  [MuJoCo third-party notices]({drone}/{runtime}/licenses/MuJoCo-THIRD_PARTY_NOTICES.txt)
- [Additional dependency licenses](licenses/)
""", encoding="utf-8")


def stage(args, root, scratch):
    platform_dir, executable, suffix, service = PLATFORMS[args.os]
    root.mkdir()
    runtime = copy_drone(args, root / "hakoniwa-drone-core", platform_dir, service, scratch)
    for name, destination in (
        ("athrill", root / executable),
        ("device", runtime / f"libhako_sensor_device_inproc{suffix}"),
        ("elf", root / "px4_fmu-v5_default.elf"),
        ("dtb", root / "pixhawk4-hakoniwa.dtb"),
    ):
        source = verified_input(getattr(args, name), getattr(args, f"{name}_sha256"), scratch)
        shutil.copyfile(source, destination)
    (root / executable).chmod(0o755)
    shutil.copytree(args.bindings, root / "bindings")
    for name in ("run.py", "put-sd-file.py", "memory.txt", "first-boot.nsh", "first-boot-config.txt", "device_config.txt"):
        shutil.copyfile(EXAMPLE / name, root / name)
    (root / "x500-gps").mkdir()
    shutil.copyfile(EXAMPLE / "x500-gps" / "drone_config_0.json", root / "x500-gps" / "drone_config_0.json")
    shutil.copyfile(EXAMPLE.parent / "px4-sih" / "sd_image.py", root / "sd_image.py")
    shutil.copyfile(ROOT / "docs" / "px4" / "x500-hakoniwa-params.sh", root / "x500-hakoniwa-params.sh")

    licenses = root / "licenses"
    missing = [name for name in LICENSES if not (args.license_dir / f"{name}.txt").is_file()]
    if missing:
        raise ValueError(f"{args.license_dir}: no license of {', '.join(missing)}")
    shutil.copytree(args.license_dir, licenses)
    toppers_license = "TOPPERS.html" if args.athrill_license.suffix.lower() == ".html" else "TOPPERS.txt"
    shutil.copyfile(args.athrill_license, licenses / toppers_license)
    shutil.copyfile(args.px4_license, licenses / "PX4.txt")
    shutil.copyfile(ROOT / "LICENSE", licenses / "athrill-target-stm32.txt")
    write_readme(root, args.os, platform_dir, toppers_license)


def package(args):
    name = f"athrill-px4-hakoniwa-{args.version}-{args.os}"
    args.output_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output_dir) as directory:
        scratch = Path(directory)
        root = scratch / name
        stage(args, root, scratch)
        if args.os == "windows-x64":
            archive = scratch / f"{name}.zip"
            with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as output:
                for path in sorted(root.rglob("*")):
                    output.write(path, path.relative_to(scratch))
        else:
            archive = scratch / f"{name}.tar.xz"
            with tarfile.open(archive, "w:xz") as output:
                output.add(root, arcname=name)
        checksum = scratch / f"{archive.name}.sha256"
        checksum.write_text(f"{sha256(archive)}  {archive.name}\n", encoding="ascii", newline="\n")
        for path in (archive, checksum):
            destination = args.output_dir / path.name
            path.replace(destination)
            print(destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--os", required=True, choices=PLATFORMS)
    parser.add_argument("--version", required=True, help="version to include in the archive filename")
    parser.add_argument("--output-dir", type=Path, default=Path("dist"))
    for name, help_text in (
        ("athrill", "athrill3 executable"), ("device", "in-process sensor library"),
        ("elf", "PX4 FMU-v5 ELF"), ("dtb", "Pixhawk 4 Hakoniwa DTB"), ("drone-zip", "platform Drone ZIP"),
    ):
        parser.add_argument(f"--{name}", required=True, help=f"{help_text} (path or HTTPS URL)")
        parser.add_argument(f"--{name.removesuffix('-zip')}-sha256", required=name == "drone-zip",
                            help="SHA-256 hex digest, checksum file path, or HTTPS URL to the checksum file")
    parser.add_argument("--drone-source", required=True, type=Path,
                        help=f"Hakoniwa Drone {DRONE_VERSION} checkout, for config and licenses")
    parser.add_argument("--drone-runtime-dir", type=Path, help="directory containing supplemental Hakoniwa Core .so files")
    parser.add_argument("--bindings", required=True, type=Path, help="athrill-device/spec/bindings directory")
    parser.add_argument("--athrill-license", required=True, type=Path, help="TOPPERS License Agreement, text or HTML")
    parser.add_argument("--px4-license", required=True, type=Path, help="PX4's LICENSE from the firmware release")
    parser.add_argument("--license-dir", required=True, type=Path, help="the license files of the other parts, <part>.txt")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", args.version):
        parser.error("--version must start with an ASCII letter or digit and contain only letters, digits, '.', '_' or '-'")
    try:
        package(args)
    except (OSError, ValueError, zipfile.BadZipFile, tarfile.TarError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
