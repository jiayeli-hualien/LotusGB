#!/usr/bin/env python3
"""Exercise interactive snapshot/restore slots in the libretro ROM runner.

A search driver (for example BFS over input branches) snapshots a node,
tries one branch, restores, and tries the next in the same process. The
replayed branch must reach byte-identical guest memory and framebuffer.
"""

import argparse
from pathlib import Path
import subprocess
import tempfile


def run_session(runner: Path, core: Path, rom: Path, commands: list[str],
                net_worker: bool = False) -> subprocess.CompletedProcess:
    args = [str(runner), "--net-worker" if net_worker else "--interactive",
            str(core), str(rom)]
    if net_worker:
        args.append("0")
    return subprocess.run(args, input="\n".join(commands) + "\n",
                          capture_output=True, text=True, timeout=60)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--core", type=Path, required=True)
    parser.add_argument(
        "--rom", type=Path,
        default=Path(__file__).resolve().parent.parent
        / "tests/roms/gb-pong/gb-pong.gb")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        first = root / "branch-first.ppm"
        replay = root / "branch-replay.ppm"
        at_snapshot = root / "at-snapshot.ppm"
        after_restore = root / "after-restore.ppm"
        result = run_session(args.runner, args.core, args.rom, [
            "step 120",
            "snapshot root",
            f'capture "{at_snapshot}"',
            "press START 2",
            "step 60",
            "READ_CORE_MEMORY C000 64",
            f'capture "{first}"',
            "list-snapshots",
            "restore root",
            # Runner-side framebuffer state is part of the slot: capture
            # right after restore, before any step, shows the snapshot
            # frame rather than the abandoned branch.
            f'capture "{after_restore}"',
            "press START 2",
            "step 60",
            "READ_CORE_MEMORY C000 64",
            f'capture "{replay}"',
            "drop-snapshot root",
            "list-snapshots",
            "quit",
        ])
        if result.returncode != 0:
            raise AssertionError(result.stdout + result.stderr)
        lines = result.stdout.splitlines()
        if "ready frame=0" not in lines:
            raise AssertionError(result.stdout)
        snapshot_lines = [line for line in lines if line.startswith("snapshot root ")]
        if not (len(snapshot_lines) == 1 and "frame=120" in snapshot_lines[0]):
            raise AssertionError(result.stdout)
        if "restored root frame=120" not in lines:
            raise AssertionError(result.stdout)
        # Frame counter rewinds with the state, so both branches report the
        # same cumulative frame after the same number of steps.
        if lines.count("frame=182") != 2:
            raise AssertionError(result.stdout)
        memory = [line for line in lines if line.startswith("READ_CORE_MEMORY C000 ")]
        if not (len(memory) == 2 and memory[0] == memory[1]):
            raise AssertionError(result.stdout)
        if first.read_bytes() != replay.read_bytes():
            raise AssertionError("replayed branch framebuffer differs from the first branch")
        if at_snapshot.read_bytes() != after_restore.read_bytes():
            raise AssertionError("framebuffer right after restore differs from snapshot time")
        if not any(line.startswith("snapshots count=1 ") and line.endswith("names=root")
                   for line in lines):
            raise AssertionError(result.stdout)
        if "dropped root slots=0" not in lines:
            raise AssertionError(result.stdout)
        if not any(line.startswith("snapshots count=0 ") for line in lines):
            raise AssertionError(result.stdout)

        # A different branch from the same snapshot is independent: it must
        # not disturb the stored slot, which restores again afterwards.
        result = run_session(args.runner, args.core, args.rom, [
            "step 120",
            "snapshot root",
            "press A 30",
            "step 30",
            "restore root",
            "restore root",
            "step 1",
            "quit",
        ])
        if result.returncode != 0:
            raise AssertionError(result.stdout + result.stderr)
        if result.stdout.count("restored root frame=120") != 2:
            raise AssertionError(result.stdout)
        if "frame=121" not in result.stdout.splitlines():
            raise AssertionError(result.stdout)

        # Overwriting a slot replaces it instead of accumulating slots.
        result = run_session(args.runner, args.core, args.rom, [
            "step 10",
            "snapshot node",
            "step 10",
            "snapshot node",
            "list-snapshots",
            "restore node",
            "quit",
        ])
        if result.returncode != 0:
            raise AssertionError(result.stdout + result.stderr)
        if "restored node frame=20" not in result.stdout.splitlines():
            raise AssertionError(result.stdout)
        if not any(line.startswith("snapshots count=1 ")
                   for line in result.stdout.splitlines()):
            raise AssertionError(result.stdout)

        for commands, message in [
            (["restore missing", "quit"], "unknown snapshot: missing"),
            (["snapshot root", "drop-snapshot root", "restore root", "quit"],
             "unknown snapshot: root"),
            (["snapshot bad/name", "quit"], "snapshot name must be"),
            (["snapshot", "quit"], "usage: snapshot NAME"),
        ]:
            result = run_session(args.runner, args.core, args.rom, commands)
            if result.returncode == 0:
                raise AssertionError(result.stdout + result.stderr)
            if message not in result.stderr:
                raise AssertionError(result.stdout + result.stderr)

        # One side of a netpacket session cannot rewind without
        # desynchronizing the peer, so workers reject snapshot commands.
        result = run_session(args.runner, args.core, args.rom,
                             ["snapshot root", "quit"], net_worker=True)
        if result.returncode == 0:
            raise AssertionError(result.stdout + result.stderr)
        if "not available in --net-worker mode" not in result.stderr:
            raise AssertionError(result.stdout + result.stderr)

    print("rom runner snapshot test passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
