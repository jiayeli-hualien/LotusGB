"""Select suites from a PR merge diff. Unknown paths require both suites."""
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


if __name__ == "__main__":
    diff = subprocess.check_output(["git", "diff", "--no-renames", "--name-only", "-z", "HEAD^1", "HEAD"])
    print(json.dumps(suites(diff.decode(errors="replace").split("\0")[:-1])))
