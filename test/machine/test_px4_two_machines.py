import os
from pathlib import Path
import shutil
import subprocess
import tempfile


examples = Path(__file__).resolve().parents[2] / "examples"
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory).resolve()
    copied = root / "examples"
    two = copied / "px4-two-machines"
    one = copied / "px4-hakoniwa"
    two.mkdir(parents=True)
    one.mkdir()
    shutil.copyfile(examples / "boards.sh", copied / "boards.sh")
    shutil.copyfile(examples / "px4-two-machines/run.sh", two / "run.sh")
    shutil.copyfile(examples / "px4-hakoniwa/device_config.txt", one / "device_config.txt")
    shutil.copyfile(examples / "px4-hakoniwa/memory.txt", one / "memory.txt")

    # Reuse the already prepared machine files, without booting the firmware.
    work = two / "work"
    (work / "airframe").mkdir(parents=True)
    for index in range(2):
        machine = work / f"m{index}"
        machine.mkdir()
        (machine / "fram.bin").touch()
        (machine / "sd.img").touch()

    dtb = root / "device/boards/pixhawk4/pixhawk4-hakoniwa.dtb"
    dtb.parent.mkdir(parents=True)
    dtb.touch()
    elf = root / "px4.elf"
    device = root / "sensor-device"
    elf.touch()
    device.touch()
    athrill = root / "athrill3"
    console = root / "athrill-console"
    athrill.write_text("#!/bin/sh\nprintf '%s\\n' \"$@\"\n")
    athrill.chmod(0o755)

    env = dict(os.environ, HAKO_DRONE_ROOT=str(root), ATHRILL_DEVICE_DIR=str(root / "device"))
    env.pop("ATHRILL_CONSOLE_PORT", None)
    for port in ("4560", "5678"):
        if port != "4560":
            env["ATHRILL_CONSOLE_PORT"] = port
            console.write_text("#!/bin/sh\nexit 0\n")
            console.chmod(0o755)
        result = subprocess.run(["sh", str(two / "run.sh"), str(elf), str(athrill), str(device)],
                                env=env, capture_output=True, text=True, timeout=15, check=True)
        assert f"  consoles: {console} --port {port} --machine-id 0" in result.stdout, result
        assert f"{console} --port {port} --machine-id 1" in result.stdout, result
        assert "Ctrl-] then q leaves the console" in result.stdout, result
        assert ("ATHRILL_ENABLE_MULTI_INSTANCE=ON" in result.stdout) == (not console.exists()), result

        expected = ["--console-port", port]
        for index in range(2):
            machine = work / f"m{index}"
            config = machine / "device_config.txt"
            contents = config.read_text()
            assert "DEVICE_CONFIG_STM32_UART7_TCP_PORT" not in contents, contents
            assert "DEVICE_CONFIG_CONSOLE_STDIN" not in contents, contents
            assert "DEVICE_CONFIG_STM32_CONSOLE_UART 7\n" in contents, contents
            assert f"DEVICE_CONFIG_STM32_UART2_UDP_PEER_1 127.0.0.1@{19410 + index}\n" in contents, contents
            assert "DEVICE_CONFIG_STM32_UART2_UDP_PEER_2 127.0.0.1@14550\n" in contents, contents
            expected += ["--machine", "-c1", "-m", str(one / "memory.txt"), "-d", str(config),
                         "--console-log", str(machine / "console.txt"), "--log", str(machine / "log.txt"), str(elf)]
        assert result.stdout.splitlines()[-len(expected):] == expected, result
        print(result.stdout.split("--console-port\n", 1)[0], end="")
