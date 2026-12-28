#!/usr/bin/env python3
"""Collect the licences and notices that must go with an athrill3 binary.

  notices.py <workspace> <output directory> <file name pattern> <part>=<file> ...

<workspace> holds athrill, athrill-arm-common, athrill-device, athrill-target-stm32 and sljit side by side, at the
commits of the binary. The pattern has {} for the part: LICENSE.{} or {}.txt. Parts from outside the workspace are
given as <part>=<file>: libyaml always, and what else a package holds (a compiler's runtime, a header-only library). A
directory stands for each different copyright comment in the C sources below it.

The texts come from the sources. If one is missing or not what is expected, nothing is written and the exit code is 1.
"""
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
TARGET = "athrill-target-stm32"
# part: files that are a licence as a whole, and words that each must have
WHOLE = {
    "athrill-core": (HERE / "licenses/athrill-core.txt", ("Copyright (C)", "(b) How the software is to be redistributed", "DISCLAIM ANY EXPRESS")),
    "st-svd": (HERE / "licenses/st-svd.txt", ("Copyright (c) 2024 STMicroelectronics", "9. Accepting Warranty")),
    "athrill-arm-common": ("athrill-arm-common/LICENSE", ("MIT License", "Copyright")),
    "athrill-device": ("athrill-device/LICENSE", ("MIT License", "Copyright")),
    "libfdt": ("athrill-device/LICENSES/BSD-2-Clause-libfdt.txt", ("Copyright", "Redistributions in binary form")),
    "sljit": ("sljit/LICENSE", ("Copyright", "Redistributions in binary form")),
}
# part: sources whose first comment has the notice, and words that each must have
IN_SOURCES = {
    "arm-aarchmrs": ([f"{TARGET}/src/cpu/decoder/t32_decode{name}" for name in ("16.c", "16.h", "32.c", "32.h")],
                     ("Arm Limited or its affiliates", "Neither the name of the copyright holder")),
    "elf": (["athrill/src/lib/loader/elf_common.h", "athrill/src/lib/loader/elf.h"],
            ("John D. Polstra", "Redistributions in binary form")),
}


def read(path, words):
    text = Path(path).read_text(encoding="utf-8")
    missing = [word for word in words if word not in text]
    if missing:
        raise ValueError(f"{path}: not found: {', '.join(missing)}")
    if re.search(r"<(Year|Copyright Holder|Name of)", text):
        raise ValueError(f"{path}: the copyright lines are not filled in")
    return text


def first_comment(path, words):
    """The notice in the first comment of a C source, from its first copyright line on, without the stars."""
    comment = re.match(r"/\*-?\n(.*?)\*/", read(path, words), re.DOTALL)
    if not comment or any(word not in comment[1] for word in words):
        raise ValueError(f"{path}: its first comment has no notice")
    text = re.sub(r"(?m)^ \* ?", "", comment[1])
    return text[text.index("Copyright"):].replace("$FreeBSD$", "").strip() + "\n"


def in_directory(directory):
    """Each different comment with a copyright line in the C sources below a directory."""
    notices = {}
    for path in sorted(directory.rglob("*")):
        if path.suffix.lower() in (".c", ".h", ".s"):
            text = path.read_text(encoding="utf-8", errors="replace")
            for comment in re.findall(r"(?ms)/\*.*?\*/|(?:^[ \t]*//[^\n]*\n)+", text):
                if "copyright" in comment.lower():
                    notices.setdefault(comment.strip(), path.relative_to(directory).as_posix())
    if not notices:
        raise ValueError(f"{directory}: no notices in its sources")
    return "\n".join(f"{name}:\n\n{comment}\n" for comment, name in notices.items())


def collect(workspace, given):
    texts = {part: read(workspace / path, words) for part, (path, words) in WHOLE.items()}
    for part, (sources, words) in IN_SOURCES.items():
        by_notice = {}
        for source in sources:
            by_notice.setdefault(first_comment(workspace / source, words), []).append(source)
        texts[part] = "\n".join(f"{', '.join(names)}:\n\n{notice}" for notice, names in by_notice.items())
    for part, path in given.items():
        texts[part] = in_directory(Path(path)) if Path(path).is_dir() else read(path, ("opyright",))
    if "libyaml" not in texts:
        raise ValueError("libyaml=<file> is missing")
    return texts


def main():
    if len(sys.argv) < 4 or "{}" not in sys.argv[3] or not all("=" in item for item in sys.argv[4:]):
        sys.exit(__doc__)
    try:
        texts = collect(Path(sys.argv[1]).resolve(), dict(item.split("=", 1) for item in sys.argv[4:]))
    except (OSError, ValueError) as error:
        sys.exit(f"notices.py: {error}")
    output = Path(sys.argv[2])
    output.mkdir(parents=True, exist_ok=True)
    for part, text in sorted(texts.items()):
        name = sys.argv[3].format(part)
        (output / name).write_text(text, encoding="utf-8", newline="\n")
        print(name)


if __name__ == "__main__":
    main()
