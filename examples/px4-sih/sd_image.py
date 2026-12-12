"""Create the deterministic, sparse FAT32 image used by PX4 SIH."""

import argparse
from pathlib import Path
from tempfile import NamedTemporaryFile


SECTOR = 512
TOTAL = 2097152          # sectors: 1 GiB
RESERVED = 32
FAT_SECTORS = 2044
SECTORS_PER_CLUSTER = 8
SERIAL = 0x20261104
DATA = RESERVED + 2 * FAT_SECTORS
CLUSTERS = (TOTAL - DATA) // SECTORS_PER_CLUSTER


def sector(content=b"", signature=False):
    s = bytearray(SECTOR)
    s[:len(content)] = content
    if signature:
        s[510:512] = b"\x55\xaa"
    return bytes(s)


def write_image(f):
    boot = bytearray(bytes.fromhex(
        "eb58904253442020342e3400020820000200000000f000002000ff00000000000000"
        "2000fc070000000000000200000001000600000000000000000000000000000029"
        "0000000050583453442020202020204641543332202020"))
    boot[67:71] = SERIAL.to_bytes(4, "little")
    boot += bytes.fromhex(
        "fa31c08ed0bc007cfb8ed8e800005e83c619bb0700fcac84c07406b40ecd10ebf5"
        "30e4cd16cd190d0a4e6f6e2d73797374656d206469736b0d0a5072657373"
        "20616e79206b657920746f207265626f6f740d0a")
    boot = sector(bytes(boot), True)

    fsinfo = bytearray(SECTOR)
    fsinfo[0:4] = b"RRaA"
    fsinfo[484:488] = b"rrAa"
    fsinfo[488:492] = (CLUSTERS - 1).to_bytes(4, "little")  # free: all but the root directory
    fsinfo[492:496] = (3).to_bytes(4, "little")             # next free cluster
    fsinfo[510:512] = b"\x55\xaa"
    fsinfo = bytes(fsinfo)

    fat = sector(bytes.fromhex("f0ffff0fffffff0fffffff0f"))
    # The root directory holds the volume label with a fixed date (2026-11-04).
    date = ((2026 - 1980) << 9) | (11 << 5) | 4
    root = sector(b"PX4SD      \x28" + bytes(12) + date.to_bytes(2, "little") + bytes(6))

    f.truncate(TOTAL * SECTOR)
    for number, content in ((0, boot), (1, fsinfo), (6, boot), (7, fsinfo),
                            (RESERVED, fat), (RESERVED + FAT_SECTORS, fat), (DATA, root)):
        f.seek(number * SECTOR)
        f.write(content)


def make_sd_image(path):
    path = Path(path)
    if path.exists():
        print(f"{path} exists")
        return

    # Close the temporary image before renaming it so this works on Windows.
    image = NamedTemporaryFile(dir=path.parent, prefix=f"{path.name}.", suffix=".new", delete=False)
    temporary = Path(image.name)
    try:
        with image:
            write_image(image)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)
    print(f"{path}: 1 GB FAT32")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    make_sd_image(parser.parse_args().image)
