# LotusGB link play in RetroArch

[繁體中文](gb-link-play.zh-TW.md) | English

LotusGB lets two players connect over RetroArch Netplay, each with their own
save, for trading and battling. **The two players do not need the same ROM:**
cross-version play is supported, with different game pairs verified under
LAN, relay, or local delay simulation as detailed below, unlike standard
RetroArch Netplay, which expects identical content on both sides. Validation focuses on the original GB/GBC Pokémon games, verified so
far with English ROMs. Both players must use the same LotusGB core version;
core-v0.1.6 or later is recommended (it includes the DMG external-clock
offer fix).

## What is verified

Results below are the recorded verification sessions; combinations not listed
are not guaranteed to work.

- **LAN direct (Windows to Windows verified):** Red/Blue trade and battle,
  Yellow trade, Gold/Silver trade and battle.
- **Relay server:** Gold/Silver trade and Red/Blue trade (Southeast Asia
  relay) completed, with saves confirmed after the trade.
- **Local delay simulation (headless, one-way delay):** Red/Yellow,
  Gold/Silver, Crystal/Crystal, and Gold/Crystal trades pass at 50 ms and
  75 ms one-way delay; Silver/Crystal is verified at 75 ms. Party and save
  assertions were correct in these runs. This is a headless frame-delay
  model, not a real-Netplay ping cap. The Red/Yellow delay result requires
  core-v0.1.6 or later.
- **Save persistence:** Red/Blue local trade followed by cold restart is
  verified; the trade result persisted.
- **Not yet verified:** Gen 1 (Red/Blue/Yellow) relay battles, cold restart
  after a relay trade, other games and language versions (including
  Japanese Green).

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
   name usually needs to correspond to the ROM file name, and the file
   belongs in the Save Files directory configured in RetroArch (not
   necessarily the default `saves` folder).

## Hardware model (optional)

The `lotusgb_model` core option selects the hardware model: `auto`
(default), `dmg`, or `cgb`. Core options appear after content is loaded,
but changing the model only takes effect after you close and reload the
content: load the game, change the option, close the game, then reopen it.

`auto` is the safe default. Use `dmg` for DMG games when you want the
original look, for example Pokémon Yellow in black and white instead of
its CGB-enhanced colors. Pure GBC games may not run in `dmg` mode; keep
those on `auto` or `cgb`.

## Connect and play

1. **Open your ROM first.** Walk to a Pokémon Center and save in game before
   connecting. Each player opens their own ROM; the versions may differ.
2. **LAN:** One player hosts a Netplay room directly and the other joins
   using the host's LAN IP, without a relay server.
3. **Relay:** The host enables **Use Relay Server** in Netplay settings and
   chooses a relay server before hosting. The joining player does not enable
   the relay option; instead, refresh the Netplay lobby room list and select
   the host's room. The joining player's ROM must be scanned into a playlist
   so RetroArch can find the content when joining from the lobby.
4. **The game restarts once when the connection is established.** This is
   normal: the game returns to your save point. This is why you save at the
   Pokémon Center before connecting.
5. RetroArch showing "connected" does not mean the in-game link is done.
   In Gen 1 (Red/Blue/Yellow), go to the Cable Club counter on the right
   side of the Pokémon Center; in Gen 2 (Gold/Silver/Crystal), go to the
   second floor. Both players choose the same trade or battle activity.
6. Finish the activity, save in game on both sides, then close the game or
   RetroArch normally. Reopen both saves offline separately to confirm the
   result persisted.

## Known limitations

- **Do not use fast-forward while linked.** If fast-forward was on before
  connecting, it may not turn off after connecting; disconnect and restart
  RetroArch, then reconnect.
- Leaving the trade hall occasionally shows an error message. In observed
  cases the trade result was still saved; both sides should reopen the
  game offline to confirm.
- A disconnected session cannot resume directly: both sides restart the
  content and the Netplay room before retrying.
- Link mode does not provide save states, rewind, or run-ahead.

When reporting problems, include core and RetroArch versions, LAN or relay,
the step reached, and logs from both sides. Do not attach ROMs or saves.

**Technical background:** [Serial link overview](serial-link-overview.md) ·
[RetroArch Netplay guide](https://docs.libretro.com/guides/netplay-getting-started/)
