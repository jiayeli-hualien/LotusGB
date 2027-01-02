"""Select suites from a PR merge diff. Unknown paths require both suites."""
import argparse
from pathlib import PurePosixPath
import json
import subprocess


def suites(paths):
    selected = set()
    for path in paths:
        if path.startswith("docs/") or ("/" not in path and path.endswith(".md")):
            continue
        if path.startswith(("src/gba/", "src/gba_libretro/", "tests/roms/gba-")) or path == "src/unit_test/gba_bios_sqrt_test.cpp":
            selected.add("gba")
        elif path.startswith(("src/unit_test/", "src/gbit_test/")):
            selected.add("gb")
        else:
            return ["gb", "gba"]
    return sorted(selected) or ["docs"]


def sanitizer_suites(selected):
    jobs = []
    if "gb" in selected:
        jobs.extend(["gb", "gb-pair-dmg", "gb-pair-cgb", "gb-pair-long"])
    if "gba" in selected:
        jobs.append("gba")
    return jobs


def needs_platform(path):
    file = PurePosixPath(path)
    if file.name == "Makefile" or file.suffix == ".mk":
        return True
    if path.startswith((".github/workflows/", "tests/roms/gb-pong/", "tests/roms/gba-pong/")):
        return True
    if path.startswith(("src/libretro/", "src/gba_libretro/")):
        return not path.endswith(("_test.cpp", ".md"))
    if path.startswith("src/"):
        return "platform" in path or path == "src/gba/gba_cartridge_rtc.cpp"
    return path in ("tools/ci_matrix.py", "tools/generate_decode_tables.py") or (
        path.startswith("tools/") and
        ("retroarch" in file.name or ("core" in file.name and file.suffix == ".py"))
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--all", action="store_true", help="select both cores for non-PR CI")
    args = parser.parse_args()
    if args.all:
        selected = ["gb", "gba"]
        platforms = False
    else:
        diff = subprocess.check_output(["git", "diff", "--no-renames", "--name-only", "-z", "HEAD^1", "HEAD"])
        paths = diff.decode(errors="replace").split("\0")[:-1]
        selected = suites(paths)
        platforms = any(map(needs_platform, paths))
    print("suites=" + json.dumps(selected))
    print("sanitizers=" + json.dumps(sanitizer_suites(selected)))
    print("platforms=" + json.dumps(platforms))
