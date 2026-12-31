#!/usr/bin/env python3
"""Exercise the original Netpacket probe ROMs through the libretro core."""

import argparse
import re
from pathlib import Path
import subprocess
import sys
import tempfile


def run_probe(runner: Path, core: Path, rom: Path, frames: int,
              output_dir: Path, name: str, input_script: Path | None = None,
              restore_sram: Path | None = None) -> bytes:
    image = output_dir / f"{name}.rgb"
    save = output_dir / f"{name}.srm"
    command = [str(runner), str(core), str(rom), str(frames),
               str(image), str(save)]
    if input_script is not None:
        command.append(str(input_script))
    if restore_sram is not None:
        if input_script is None:
            raise ValueError("an input script is required before a restore SRAM")
        command.append(str(restore_sram))
    subprocess.run(command, check=True, capture_output=True, text=True)
    return save.read_bytes()


def run_link_probe(runner: Path, core: Path, rom_dir: Path, root: Path,
                   delay_ms: int) -> int:
    save_paths = [root / f"link-{delay_ms}-{player}.srm" for player in (0, 1)]
    commands = ["step 240", "read-memory 0 C000 4", "read-memory 1 C000 4",
                "read-memory 0 BFFF 2", *(f'save {player} "{path.as_posix()}"'
                              for player, path in enumerate(save_paths)), "quit"]
    result = subprocess.run(
        [sys.executable, str(Path(__file__).with_name("run_headless_link.py")),
         "--runner", str(runner), "--core", str(core),
         "--rom", str(rom_dir / "host.gb"), str(rom_dir / "client.gb"),
         "--one-way-ms", str(delay_ms), "--trace"],
        input="\n".join(commands) + "\n", capture_output=True, text=True, timeout=60,
    )
    if result.returncode != 0:
        raise AssertionError(result.stdout + result.stderr)
    # 32 serial packets plus a party block hello and its ack from each side.
    if "frame=240 sent=36 delivered=36" not in result.stdout:
        raise AssertionError(result.stdout)
    for player in (0, 1):
        if f"player={player} READ_CORE_MEMORY C000 00 00 00 00" not in result.stdout:
            raise AssertionError(result.stdout)
    if "player=0 READ_CORE_MEMORY BFFF -1" not in result.stdout:
        raise AssertionError(result.stdout)
    for path, first, increment in zip(save_paths, (0x3C, 0xA5), (7, 11)):
        save = path.read_bytes()
        if save[0x13] != 0x44:
            raise AssertionError(f"{path.name} did not reach the final checkpoint")
        expected = bytes((first + index * increment) & 0xFF for index in range(16))
        if save[0x20:0x30] != expected:
            raise AssertionError(f"{path.name} did not receive all peer bytes in order")
    if delay_ms == 0:
        restored_paths = [root / f"restored-{player}.srm" for player in (0, 1)]
        restored = subprocess.run(
            [sys.executable, str(Path(__file__).with_name("run_headless_link.py")),
             "--runner", str(runner), "--core", str(core),
             "--rom", str(rom_dir / "host.gb"), str(rom_dir / "client.gb"),
             "--restore", *map(str, save_paths)],
            input="\n".join([*(f'save {player} "{path.as_posix()}"'
                               for player, path in enumerate(restored_paths)), "quit"]) + "\n",
            capture_output=True, text=True, timeout=60,
        )
        if restored.returncode != 0:
            raise AssertionError(restored.stdout + restored.stderr)
        for original, reloaded in zip(save_paths, restored_paths):
            if reloaded.read_bytes() != original.read_bytes():
                raise AssertionError(f"{reloaded.name} differs from {original.name} after a fresh launch")
    expected_delay = 3 if delay_ms == 50 else 0
    if f"ready delay_frames={expected_delay}" not in result.stdout:
        raise AssertionError(result.stdout)
    last_delivery = 0
    for player in (0, 1):
        queued = re.findall(
            rf"^queued source={1 - player} frame=(\d+) due=\d+$",
            result.stdout, re.MULTILINE,
        )
        delivered = re.findall(
            rf"^delivered destination={player} frame=(\d+)$",
            result.stdout, re.MULTILINE,
        )
        queued_frames = list(map(int, queued))
        delivered_frames = list(map(int, delivered))
        # Drop the party block hello and its ack, the first two packets
        # each side sends; the rest are the 16 serial transfers.
        del queued_frames[:2]
        del delivered_frames[:2]
        if not (len(queued_frames) == len(delivered_frames) == 16):
            raise AssertionError(result.stdout)
        if delivered_frames != [
            frame + max(1, expected_delay) for frame in queued_frames
        ]:
            raise AssertionError(result.stdout)
        last_delivery = max(last_delivery, int(delivered[-1]))
    return last_delivery


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generator", type=Path, required=True)
    parser.add_argument("--core", type=Path, required=True)
    parser.add_argument("--runner", type=Path, required=True)
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="lotusgb-netpacket-probe-") as temp:
        root = Path(temp)
        rom_dir = root / "roms"
        subprocess.run(
            [sys.executable, str(args.generator), str(rom_dir),
             "--client-start", "button", "--host-start", "button",
             "--transfers", "16"],
            check=True, capture_output=True, text=True,
        )
        client_rom = rom_dir / "client.gb"

        before_input = run_probe(
            args.runner, args.core, client_rom, 12, root, "before-input")
        if before_input[0x10] != 0x11:
            raise AssertionError("client ROM did not reach its input gate")
        if before_input[0x11] == 0x22:
            raise AssertionError("client sent before Game Boy A was pressed")
        if not (before_input[0x12] != 0x33 and before_input[0x13] != 0x44):
            raise AssertionError("client unexpectedly completed a transfer before input")

        input_script = root / "press-a.txt"
        input_script.write_text("5 12 A\n")
        after_input = run_probe(
            args.runner, args.core, client_rom, 48, root, "after-input",
            input_script, root / "before-input.srm")
        if after_input[0x11] != 0x22:
            raise AssertionError("Game Boy A did not start the transfer")
        if not (after_input[0x12] == 0x33 and after_input[0x13] == 0x44):
            raise AssertionError("client did not finish its standalone serial transfer")
        if after_input[0x14] != 16:
            raise AssertionError("client did not complete all 16 transfers")
        if after_input[0x20:0x30] != bytes((0xFF,) * 16):
            raise AssertionError("client did not store each received byte in order")

        host_rom = rom_dir / "host.gb"
        host_before_input = run_probe(
            args.runner, args.core, host_rom, 12, root, "host-before-input")
        if host_before_input[0x10] != 0x11:
            raise AssertionError("host ROM did not reach its input gate")
        if host_before_input[0x11] == 0x22:
            raise AssertionError("host started before Game Boy A was pressed")
        if not (host_before_input[0x12] != 0x33 and host_before_input[0x13] != 0x44):
            raise AssertionError("host unexpectedly completed a transfer before input")

        host_after_input = run_probe(
            args.runner, args.core, host_rom, 48, root, "host-after-input",
            input_script, root / "host-before-input.srm")
        if host_after_input[0x11] != 0x22:
            raise AssertionError("Game Boy A did not start the host transfer")
        if not (host_after_input[0x12] != 0x33 and host_after_input[0x13] != 0x44):
            raise AssertionError("host without a peer unexpectedly completed its external-clock transfer")

        auto_dir = root / "auto"
        subprocess.run(
            [sys.executable, str(args.generator), str(auto_dir),
             "--transfers", "16"],
            check=True, capture_output=True, text=True,
        )
        immediate_finish = run_link_probe(args.runner, args.core, auto_dir, root, 0)
        delayed_finish = run_link_probe(args.runner, args.core, auto_dir, root, 50)
        if delayed_finish <= immediate_finish:
            raise AssertionError("delay queue did not postpone delivery")

        auto_client = run_probe(
            args.runner, args.core, auto_dir / "client.gb", 120,
            root, "auto-client")
        if not (auto_client[0x11] == 0x22 and auto_client[0x13] == 0x44):
            raise AssertionError("automatic client mode no longer completes without input")
        if not (auto_client[0x14] == 16 and auto_client[0x20:0x30] == bytes((0xFF,) * 16)):
            raise AssertionError("automatic client mode did not complete its ordered transfer sequence")

    print("Netpacket probe ROMs: PASS (button gates, ordered transfers, dual SRAM reload)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
