#!/usr/bin/env python3
"""Step two libretro ROMs with an in-memory, frame-clocked packet transport."""

import argparse
from collections import deque
from contextlib import ExitStack
from decimal import Decimal, InvalidOperation, ROUND_CEILING
from pathlib import Path
import queue
import re
import shlex
import subprocess
import sys
import threading


class Worker:
    def __init__(self, stack, runner, core, rom, player, save, *, env=None, stderr=None):
        args = [str(runner.resolve()), "--net-worker", str(core.resolve()),
                str(rom.resolve()), str(player)]
        if save is not None:
            args.append(str(save.resolve()))
        self.process = subprocess.Popen(args, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, text=True, env=env, stderr=stderr)
        stack.callback(self.close)
        self.lines = queue.Queue()
        self.player = player
        self.reader = threading.Thread(target=self.read_lines, daemon=True)
        self.reader.start()

    def read_lines(self):
        for line in self.process.stdout:
            self.lines.put(line.rstrip("\n"))
        self.lines.put(None)

    def send(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def receive(self, prefix):
        packets = []
        while True:
            try:
                line = self.lines.get(timeout=10)
            except queue.Empty as exc:
                raise RuntimeError(f"player {self.player} timed out waiting for {prefix}") from exc
            if line is None:
                raise RuntimeError(f"player {self.player} exited before sending {prefix}")
            if line.startswith("packet "):
                packets.append(line.removeprefix("packet "))
            elif line.startswith(prefix):
                return line, packets
            else:
                raise RuntimeError(f"unexpected response from player {self.player}: {line}")

    def finish(self):
        self.send("quit")
        if self.process.wait(timeout=10) != 0:
            raise RuntimeError(f"player {self.player} failed during shutdown")

    def close(self):
        try:
            self.process.stdin.close()
        except BrokenPipeError:
            pass
        try:
            self.process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.reader.join()
        self.process.stdout.close()


class Link:
    def __init__(self, workers, delay_frames, trace):
        self.workers = workers
        self.delay_frames = delay_frames
        self.trace = trace
        self.frame = 0
        self.sent = 0
        self.delivered = 0
        self.pending = [deque(), deque()]
        for player, worker in enumerate(workers):
            _, packets = worker.receive("ready frame=0")
            self.schedule(player, packets)

    def schedule(self, source, packets):
        destination = 1 - source
        due = self.frame + self.delay_frames
        for packet in packets:
            self.pending[destination].append((due, packet))
            self.sent += 1
            if self.trace:
                print(f"queued source={source} frame={self.frame} due={due}")

    def step(self, frames, buttons, quiet=False):
        if not 1 <= frames <= 1_000_000 - self.frame:
            raise ValueError("invalid frame count or session exceeds 1000000 frames")
        if any(not re.fullmatch(r"[A-Z]+|-", button) for button in buttons):
            raise ValueError("expected a joypad button name or -")
        for _ in range(frames):
            for player, worker in enumerate(self.workers):
                pending = self.pending[player]
                while pending and pending[0][0] <= self.frame:
                    _, packet = pending.popleft()
                    worker.send(f"receive {packet}")
                    _, packets = worker.receive("queued")
                    self.schedule(player, packets)
                    self.delivered += 1
                    if self.trace:
                        print(f"delivered destination={player} frame={self.frame}")
            for worker, button in zip(self.workers, buttons):
                worker.send("step 1" if button == "-" else f"press {button} 1")
            for player, worker in enumerate(self.workers):
                _, packets = worker.receive(f"frame={self.frame + 1}")
                self.schedule(player, packets)
            self.frame += 1
        if not quiet:
            print(f"frame={self.frame} sent={self.sent} delivered={self.delivered}",
                  flush=True)

    def output(self, command, player, path):
        if player not in (0, 1):
            raise ValueError("player must be 0 or 1")
        if any(char in path for char in "\r\n"):
            raise ValueError("output path must fit on one line")
        escaped = path.replace("\\", "\\\\").replace('"', '\\"')
        worker = self.workers[player]
        worker.send(f'{command} "{escaped}"')
        reply, packets = worker.receive("captured " if command == "capture" else "saved ")
        self.schedule(player, packets)
        print(f"player={player} {reply}", flush=True)

    def _read_memory_bytes(self, player, address, count):
        """Return the bytes at address, or None when the core reports -1."""
        if player not in (0, 1):
            raise ValueError("player must be 0 or 1")
        if not 0 <= address <= 0xFFFFFFFF or not 1 <= count <= 4096:
            raise ValueError("expected a 32-bit address and 1–4096 bytes")
        worker = self.workers[player]
        worker.send(f"READ_CORE_MEMORY {address:X} {count}")
        reply, packets = worker.receive("READ_CORE_MEMORY ")
        self.schedule(player, packets)
        fields = reply.split()
        if len(fields) < 3 or fields[2] == "-1":
            return None, reply
        return bytes(int(value, 16) for value in fields[2:]), reply

    def read_memory(self, player, address, count):
        _, reply = self._read_memory_bytes(player, address, count)
        print(f"player={player} {reply}", flush=True)

    def wait_memory(self, player, address, expected, max_frames, poll_frames=None):
        """Step both players until player's memory equals expected.

        This polls memory state instead of using fixed frame counts,
        which break under link delay:
        peer state takes longer to arrive, so the next input
        must wait for the state, not the clock. Both players keep stepping
        while waiting, so a second wait for the other player usually finds
        its state already reached. Raises with the last bytes seen when
        max_frames pass without a match, so a stuck session fails loudly
        instead of drifting out of sync.
        """
        if not 1 <= max_frames <= 1_000_000:
            raise ValueError("max frames must be between 1 and 1000000")
        if poll_frames is None:
            poll_frames = min(10, max_frames)
        if not 1 <= poll_frames <= max_frames:
            raise ValueError("poll frames must be between 1 and max frames")
        waited = 0
        while True:
            actual, _ = self._read_memory_bytes(player, address, len(expected))
            if actual == expected:
                print(f"wait-memory player={player} address={address:X} "
                      f"matched frame={self.frame} waited={waited}", flush=True)
                return waited
            if waited >= max_frames:
                seen = "unreadable" if actual is None else actual.hex(" ").upper()
                raise RuntimeError(
                    f"wait-memory player={player} address={address:X} timed out "
                    f"after {waited} frames: expected "
                    f"{expected.hex(' ').upper()}, last saw {seen}")
            chunk = min(poll_frames, max_frames - waited)
            self.step(chunk, ("-", "-"), quiet=True)
            waited += chunk


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--core", type=Path, required=True)
    parser.add_argument("--rom", type=Path, nargs=2, required=True)
    parser.add_argument("--restore", type=Path, nargs=2)
    parser.add_argument("--one-way-ms", type=Decimal, default=Decimal(0))
    parser.add_argument("--trace", action="store_true")
    args = parser.parse_args()

    try:
        if not args.one_way_ms.is_finite() or not 0 <= args.one_way_ms <= 10_000:
            raise ValueError("one-way delay must be between 0 and 10000 ms")
        # DMG and GBA use approximately 59.7275 nominal frames per second.
        delay_frames = int((args.one_way_ms * Decimal("0.0597275"))
                           .to_integral_value(rounding=ROUND_CEILING))
        with ExitStack() as stack:
            workers = [
                Worker(stack, args.runner, args.core, rom, player,
                       args.restore[player] if args.restore else None)
                for player, rom in enumerate(args.rom)
            ]
            link = Link(workers, delay_frames, args.trace)
            print(f"ready delay_frames={delay_frames}", flush=True)
            for line in sys.stdin:
                fields = shlex.split(line, comments=True)
                if not fields:
                    continue
                command, *values = fields
                if command == "quit" and not values:
                    break
                if command == "step" and len(values) in (1, 3):
                    link.step(int(values[0]), values[1:] or ("-", "-"))
                elif command in ("save", "capture") and len(values) == 2:
                    link.output(command, int(values[0]), values[1])
                elif command == "read-memory" and len(values) == 3:
                    link.read_memory(int(values[0]), int(values[1], 16), int(values[2]))
                elif command == "wait-memory" and len(values) in (4, 5):
                    # wait-memory PLAYER HEX_ADDRESS HEX_BYTES MAX_FRAMES [POLL_FRAMES]
                    # HEX_BYTES is contiguous hex, e.g. 01 or 0102FF.
                    link.wait_memory(int(values[0]), int(values[1], 16),
                                     bytes.fromhex(values[2]), int(values[3]),
                                     int(values[4]) if len(values) == 5 else None)
                else:
                    raise ValueError("expected step N [BUTTON0 BUTTON1], "
                                     "save PLAYER PATH, capture PLAYER PATH, "
                                     "read-memory PLAYER HEX_ADDRESS COUNT, "
                                     "wait-memory PLAYER HEX_ADDRESS HEX_BYTES "
                                     "MAX_FRAMES [POLL_FRAMES], or quit")
            for worker in workers:
                worker.finish()
    except (ValueError, InvalidOperation, RuntimeError, OSError, subprocess.TimeoutExpired) as exc:
        print(f"Headless link error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
