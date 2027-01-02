# LotusGB link play in RetroArch

[繁體中文](gb-link-play.zh-TW.md) | English

LotusGB lets two players trade and battle over RetroArch Netplay using their
own ROMs and saves. English and Japanese Pokémon games are supported.
Representative pairs in both languages are verified below; same-language pairs that pass the core
compatibility checks are expected to connect normally, within the
supported generations, cartridge revisions and link devices — please
open an issue if one does not. Compatible cross-version pairs may use different ROMs. Both
players must use the same LotusGB build; the v7 protocol is incompatible
with earlier versions. Use games in the same language: in Generations 1–2,
mixing Japanese and English games can corrupt save data, so
cross-language pairs are blocked.

GBC infrared (Mystery Gift) is not supported over the network; use the link
cable mode for trades and battles.

**Saves and safety:** LotusGB does not send the full save file. During a
trade, the game sends the Pokémon data needed for that trade, and each side
updates its own save. Back up your save before connecting and connect only
with players you trust. The save language must match the ROM (for example, a
Japanese save with an English ROM can corrupt or garble the screen).

Set **Settings → Saving → SaveRAM Autosave Interval** to **10 seconds** on
both sides before trading. RetroArch otherwise keeps battery saves in memory
and only writes the `.srm` file on a clean close. Note that RetroArch pauses
SRAM autosave while Netplay is connected and resumes it after a normal
disconnect, so after a trade, save in-game, disconnect normally, and close
the content cleanly before closing the app; a crash or killed app before the
save is flushed may cause the traded Pokémon to be lost. The 10-second
interval does not protect saves during an active Netplay session; it only
helps when autosave is enabled. To apply the interval only to
LotusGB, load content, set the interval, then use **Quick Menu → Overrides →
Save Core Overrides** (or add `autosave_interval = "10"` to
`config/LotusGB/LotusGB.cfg`), and reload the content afterwards.

## Install manually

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

## Which games can connect?

These results are from RetroArch Netplay sessions with English games. LAN
tests used two Windows PCs. A dash means no verified result yet. Same-language combinations that pass the core
compatibility checks are expected to connect normally, within the
supported generations, cartridge revisions and link devices; report
problems as issues with both logs.

| Game pair | Direct LAN | Relay server |
| --- | --- | --- |
| Red ↔ Blue | Trade, battle | Trade (Southeast Asia relay) |
| Gold ↔ Silver | Trade, battle | Trade |

Saves were checked after both relay trades. A local Red/Blue trade also
persisted after a cold restart. Gen 1 relay battles, cold restarts after
relay trades, and other unlisted actual Netplay pairs remain unverified.

### Local automated trade tests

| Game pair | Simulated one-way delays that passed |
| --- | --- |
| Red ↔ Blue | 75 ms |
| Red ↔ Yellow | 50 ms, 75 ms |
| Blue ↔ Yellow | 75 ms |
| Gold ↔ Silver | 50 ms, 75 ms |
| Gold ↔ Crystal | 50 ms, 75 ms |
| Silver ↔ Crystal | 75 ms |
| Crystal ↔ Crystal | 50 ms, 75 ms |

With core-v0.3.0, all six cross-version Gen 1 and Gen 2 pairs above
passed a local trade test at 75 ms simulated one-way delay, each pair in
one host/guest assignment; reverse assignments were not part of that run.
These headless tests simulated frame delays and passed party checks. The
numbers do not establish a ping limit for real Netplay. The Red/Yellow
delay test requires core-v0.1.6 or later.

### Japanese games

Representative Japanese trades are verified with the 0.4.0 protocol:
Crystal (rev 0) ↔ Gold (Rev 1) in both host directions, Red ↔ Green,
Gold ↔ Gold and Crystal ↔ Crystal, each with checksum and headless cold-reload
checks (fresh-process reload on both sides). Frontend/Windows sessions
reopening both saves after a manual Japanese trade are not yet confirmed
and are not claimed. Silver trades passed with a prepared save copy; native-progress
Silver, Blue and Yellow saves are still being prepared, so those pairs are not yet listed as verified;
same-language pairs that pass the core compatibility checks are
expected to connect normally, within the supported generations,
cartridge revisions and link devices. Japanese battles
and Japanese Gen 1/2 LAN/relay sessions are not yet verified. Trades and
battles are verified separately; a verified trade does not imply a
verified battle.

## Known limitations

- **Do not use fast-forward while linked.** If fast-forward was on before
  connecting, it may not turn off after connecting; disconnect and restart
  RetroArch, then reconnect.
- Leaving the trade hall occasionally shows an error message. In observed
  cases the trade result was still saved; both sides should reopen the
  game offline to confirm.
- A disconnected session cannot resume directly: both sides restart the
  content and the Netplay room before retrying.
- From Netplay start until stop, both peers cannot save or load save states.
  Link mode does not provide rewind or run-ahead.

When reporting problems, include core and RetroArch versions, LAN or relay,
the step reached, and logs from both sides. Do not attach ROMs or saves.

**Technical background:** [GB link model and diagrams](gb-link-model.md) · [Serial link overview](serial-link-overview.md) ·
[RetroArch Netplay guide](https://docs.libretro.com/guides/netplay-getting-started/)
