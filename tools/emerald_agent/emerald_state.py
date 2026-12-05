#!/usr/bin/env python3
"""Read-only, coarse Pokémon Emerald state detector using RetroArch NCI RAM reads.

This reports callback-level game states (title, main menu, overworld, battle,
transition, or unknown). It does not identify menu selections, title animations,
dialogue, or link-room sub-states; use a fresh screenshot for those details.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import zlib
from pathlib import Path

from nci import DEFAULT_HOST, DEFAULT_PORT, DEFAULT_TIMEOUT, NciClient


EXPECTED_ROM_CRC32 = 0x1F1C08FB  # Pokémon Emerald (BPEE), checked test ROM
GMAIN_ADDRESS = 0x030022C0
GMAIN_SIZE = 0x43C
CALLBACK1_OFFSET = 0x000
CALLBACK2_OFFSET = 0x004
SAVED_CALLBACK_OFFSET = 0x008
VBLANK_CALLBACK_OFFSET = 0x00C
VBLANK_COUNTER_OFFSET = 0x020
STATE_OFFSET = 0x438
IN_BATTLE_OFFSET = 0x439

# Function pointers come from pret/pokeemerald's BPEE symbol table. Thumb
# pointers have bit 0 set in RAM, so comparisons normalize that bit first.
CALLBACKS = {
    0x0802F6B0: ("CB2_MainMenu", "main_menu"),
    0x0802F6DC: ("CB2_InitMainMenu", "transition"),
    0x080773D0: ("observed_trade_standby", "trade_standby"),
    0x0807825C: ("observed_trade_menu", "trade_menu"),
    0x0807EA2C: ("observed_trade_animation", "trade_animation"),
    0x0807EB50: ("observed_trade_saving", "trade_saving"),
    0x08085E50: ("CB2_OverworldBasic", "overworld"),
    0x08085E5C: ("CB2_Overworld", "overworld"),
    0x08085FCC: ("CB2_LoadMap", "transition"),
    0x08086230: ("CB2_ContinueSavedGame", "transition"),
    0x080AA7A4: ("CB2_InitTitleScreen", "title"),
    0x080AAB2C: ("MainCB2", "title"),
    0x080AAEB8: ("CB2_GoToMainMenu", "transition"),
    0x080AAED4: ("CB2_GoToCopyrightScreen", "transition"),
    # Observed on both peers alongside the game's Communication error screen.
    0x0800B1A0: ("observed_communication_error", "communication_error"),
    # Paired live observations for this exact ROM: this callback appeared on
    # both the Game Freak intro and the PRESS START screen. It is an observed
    # title-sequence address, not a name asserted by the decomp symbol table.
    0x0816CC00: ("observed_title_sequence", "title_sequence"),
    0x081B01B0: ("observed_party_menu", "party_menu"),
}


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Classify coarse Pokémon Emerald state from NCI core memory"
    )
    parser.add_argument("--host", default=DEFAULT_HOST, help="NCI host")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="NCI UDP port")
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT, help="NCI reply timeout")
    parser.add_argument("--rom-file", type=Path, required=True, help="the loaded BPEE test ROM")
    return parser.parse_args()


def rom_identity(path: Path) -> dict[str, object]:
    data = path.read_bytes()
    return {
        "path": str(path.resolve()),
        "size": len(data),
        "crc32": f"{zlib.crc32(data) & 0xFFFFFFFF:08X}",
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def read_memory(client: NciClient, address: int, length: int) -> bytes:
    response = client.send(f"READ_CORE_MEMORY {address:X} {length}")
    match = re.fullmatch(r"READ_CORE_MEMORY\s+(\S+)\s+(.+)", response)
    if not match:
        raise RuntimeError(f"unexpected NCI memory reply: {response}")
    try:
        echoed_address = int(match.group(1), 16)
        values = bytes(int(token, 16) for token in match.group(2).split())
    except ValueError as exc:
        raise RuntimeError(f"invalid NCI memory reply: {response}") from exc
    if echoed_address != address:
        raise RuntimeError(
            f"NCI replied for 0x{echoed_address:08X}, requested 0x{address:08X}"
        )
    if len(values) != length:
        raise RuntimeError(f"NCI returned {len(values)} bytes; requested {length}")
    return values


def classify(block: bytes) -> dict[str, object]:
    if len(block) != GMAIN_SIZE:
        raise ValueError(f"gMain block must be {GMAIN_SIZE} bytes")
    def read_u32(offset: int) -> int:
        return int.from_bytes(block[offset:offset + 4], "little")

    callback1 = read_u32(CALLBACK1_OFFSET)
    callback2 = read_u32(CALLBACK2_OFFSET)
    saved_callback = read_u32(SAVED_CALLBACK_OFFSET)
    vblank_callback = read_u32(VBLANK_CALLBACK_OFFSET)
    normalized_callback2 = callback2 & ~1
    symbol, state = CALLBACKS.get(normalized_callback2, (None, "unknown"))
    in_battle_raw = block[IN_BATTLE_OFFSET]
    if in_battle_raw & 0x02:
        state = "battle"
    return {
        "high_level_state": state,
        "callback1": f"0x{callback1:08X}",
        "callback2": f"0x{callback2:08X}",
        "callback2_normalized": f"0x{normalized_callback2:08X}",
        "callback2_symbol": symbol or "unknown",
        "saved_callback": f"0x{saved_callback:08X}",
        "vblank_callback": f"0x{vblank_callback:08X}",
        "vblank_counter": read_u32(VBLANK_COUNTER_OFFSET),
        "gmain_state_byte": block[STATE_OFFSET],
        "in_battle_raw": in_battle_raw,
        "in_battle": bool(in_battle_raw & 0x02),
    }


def main() -> int:
    args = parse_args()
    if not (1 <= args.port <= 65535):
        raise ValueError("port must be between 1 and 65535")
    if args.timeout <= 0:
        raise ValueError("timeout must be positive")
    identity = rom_identity(args.rom_file)
    if int(identity["crc32"], 16) != EXPECTED_ROM_CRC32:
        raise RuntimeError(
            f"ROM CRC32 {identity['crc32']} does not match checked BPEE "
            f"{EXPECTED_ROM_CRC32:08X}; refusing ROM-specific callback decoding"
        )
    client = NciClient(args.host, args.port, args.timeout)
    block = read_memory(client, GMAIN_ADDRESS, GMAIN_SIZE)
    result = {
        "command": "emerald-state",
        "nci_endpoint": f"{args.host}:{args.port}",
        "rom": identity,
        "rom_profile": "BPEE v1.0 callback symbols",
        **classify(block),
        "interpretation_limit": (
            "Callback-level state only; title animation, dialog, menu selection, "
            "and link-room sub-states need a fresh visual or game-specific check."
        ),
    }
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, ValueError) as exc:
        print(f"emerald_state: {exc}")
        raise SystemExit(2)
