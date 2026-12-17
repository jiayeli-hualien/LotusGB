# LotusGB link play in RetroArch

[繁體中文](gb-link-play.zh-TW.md) | English

LotusGB lets two players connect over RetroArch Netplay, each with their own
save, for trading and battling. Validation focuses on the original GB/GBC
Pokémon games. Both players must use the same LotusGB core version.

## What is verified

Results below are the recorded verification sessions; combinations not listed
are not guaranteed to work.

- **LAN direct (Windows to Windows verified):** Red/Blue trade and battle,
  Yellow trade, Gold/Silver trade and battle.
- **Relay server:** Gold/Silver trade and Red/Blue trade (Southeast Asia
  relay) completed, with saves confirmed after the trade.
- **Local delay simulation (headless, one-way delay):** Red/Yellow and
  Gold/Silver trades pass at 50 ms and 75 ms; Gold/Crystal passes at 50 ms.
  Gold/Crystal at 75 ms does not pass yet and is not claimed as
  delay-verified. The Red/Yellow delay result requires a build containing the
  DMG external-clock offer fix
  ([PR #7](https://github.com/jiayeli-hualien/LotusGB/pull/7) or later).
- **Not yet verified:** Gen 1 (Red/Blue/Yellow) relay battles and cold
  restart, other games and language versions (including Japanese Green).

GBC infrared (Mystery Gift) is not supported over the network; use the link
cable mode for trades and battles.

**Saves and safety:** LotusGB does not send the full save file. During a
trade, the game sends the Pokémon data needed for that trade, and each side
updates its own save. Back up your save before connecting and connect only
with players you trust. The save language must match the ROM (for example, a
Japanese save with an English ROM can corrupt or garble the screen).

## Install (manual, before core downloader listing)

1. Put the core file (Windows `.dll`, Linux `.so`, macOS `.dylib`) in
   RetroArch's `cores` folder and the `.info` file in the `info` folder.
2. **Load Core** and select LotusGB; if it is not listed, browse to the core
   file directly.
3. Check the save location under **Settings → Directories**. The `.srm` file
   name must match the ROM file name and live in the saves folder.

## Connect and play

1. **LAN:** One player hosts a Netplay room directly and the other joins
   using the host's LAN IP, without a relay server.
2. **Relay:** The host enables **Use Relay Server** in Netplay settings
   before hosting; the other player joins the same room and does not need to
   enable the relay option.
3. RetroArch showing "connected" does not mean the in-game link is done.
   Both players still go to the Pokémon Center second floor in game and
   choose the same trade or battle activity.
4. Finish the activity, save in game on both sides, then close the game or
   RetroArch normally. Reopen both saves offline separately to confirm the
   result persisted.

## Known limitations

- **Do not use fast-forward while linked.** If fast-forward was on before
  connecting, it may not turn off after connecting; disconnect and restart
  RetroArch, then reconnect.
- Leaving the trade hall occasionally shows an error message; it does not
  affect completed trades or saves.
- A disconnected session cannot resume directly: both sides restart the
  content and the Netplay room before retrying.
- Link mode does not provide save states, rewind, or run-ahead.

When reporting problems, include core and RetroArch versions, LAN or relay,
the step reached, and logs from both sides. Do not attach ROMs or saves.

**Technical background:** [Serial link overview](serial-link-overview.md) ·
[RetroArch Netplay guide](https://docs.libretro.com/guides/netplay-getting-started/)
