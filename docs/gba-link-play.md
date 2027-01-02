# LotusGBA link play in RetroArch

[繁體中文](gba-link-play.zh-TW.md) | English

For the development build with v17 Netplay, **Link Cable** remains the default.
Both players must use the same language and core protocol version. Save in-game
before connecting and follow the device notification to the appropriate club.

Recognized English and Japanese Ruby, Sapphire, Emerald, FireRed and LeafGreen
can use Link Cable; only Emerald, FireRed and LeafGreen can use Wireless
Adapter. Japanese games need no extra core option. Representative Japanese pairs
are verified below; same-language pairs that pass the core
compatibility checks are expected to connect normally, within the
supported generations, cartridge revisions and link devices — please
open an issue if one does not. Back up your saves. The original Generation 3 games support
cross-language trades; Generation 3 cross-language play is still
being validated, so LotusGBA blocks English/Japanese pairs for now.

## Choosing a link device

| Game | Link Cable | Wireless Adapter |
| --- | --- | --- |
| Ruby / Sapphire | Supported | Not supported |
| Emerald | Supported | Supported |
| FireRed / LeafGreen | Supported | Supported |

Both players must select the same device, then reload the game after
switching. For relay sessions, or if Link Cable repeatedly stutters or
disconnects, prefer Wireless Adapter when both games support it.

Before trading between Kanto and Hoenn, obtain the National Pokédex and
repair [Celio](https://bulbapedia.bulbagarden.net/wiki/Celio)’s Network Machine
in FireRed or LeafGreen. In Emerald, enter the Hall of Fame and obtain the
National Pokédex.

## Connect and play

1. **Save in-game before connecting.** Netplay restarts both games.
2. Use the same LotusGBA build and check the revisions and host roles below.
   Connect only with trusted players. Netplay may redirect your save path.
   Check the location and back up your save.
3. On a LAN, host and join directly. For relay play, only the host needs to
   enable **Use Relay Server** before opening the room.
4. Choose the same activity in both games. Leave normally, save on each
   system and close both games. After a trade, reopen each save offline
   and check the party.

Trades send the required Pokémon data. Each game updates its own save.

Set **Settings → Saving → SaveRAM Autosave Interval** to **10 seconds** on
both sides before trading. RetroArch otherwise keeps battery saves in memory
and only writes the `.srm` file on a clean close. Note that RetroArch pauses
SRAM autosave while Netplay is connected and resumes it after a normal
disconnect, so after a trade, save in-game, disconnect normally, and close
the content cleanly before closing the app; a crash or killed app before the
save is flushed may cause the traded Pokémon to be lost. The 10-second
interval does not protect saves during an active Netplay session; it only
helps when autosave is enabled. To apply the interval only to
LotusGBA, load content, set the interval, then use **Quick Menu → Overrides →
Save Core Overrides** (or add `autosave_interval = "10"` to
`config/LotusGBA/LotusGBA.cfg`), and reload the content afterwards.

## Rejoining with Link Cable or Wireless Adapter

**core-v0.1.12 does not include the rejoin fix.** On that release, the host should close and reopen the room after a client disconnects.

With the current rejoin behavior introduced by [PR #29](https://github.com/jiayeli-hualien/LotusGB/pull/29), the client can rejoin while the host keeps the room open. **Rejoining restarts both games.** Unsaved progress is lost. Each player must load their own save and start the trade or battle again.

## Wireless Adapter

Set **Quick Menu → Core Options → Link device** before the next peer joins.

| Host / Client | Cable | Wireless | Auto |
| --- | --- | --- | --- |
| Cable | Cable | Negotiate | Negotiate |
| Wireless | Negotiate | Wireless | Negotiate |
| Auto | Negotiate | Negotiate | Negotiate |

Matching manual choices must be supported by both cartridges. Negotiation
prefers Wireless for English Emerald pairs, English Emerald hosting English
FireRed/LeafGreen, English FireRed versus LeafGreen in either host direction,
and recognized Japanese Emerald pairs.
Other compatible pairs use Cable. To require Cable, both players select Link
Cable. To request explicit wireless play, both select Wireless Adapter Only.

The selected device is shown on both screens after agreement. Changes while
connected apply to the next peer, including rejoining the same room. The local
two-ROM subsystem still uses the preference loaded with content (Auto uses
Cable). A successful network startup restarts each guest with its own save and
clock. An incompatible cartridge or protocol version fails startup with an
on-screen error. Waiting itself never fails startup: after about ten seconds
of waiting, the frontend shows a one-time still-waiting reminder, and the
session completes normally once the peer confirms.
Use the same updated core on both sides. The v17 feature is in development.
For the released 0.4.0 core, both players must select the same device, close
and reload content before connecting.

For wireless trades involving English FireRed or LeafGreen, go to **Wireless Club Direct Corner →
Trade Center**. One player chooses **Become Leader** and the other chooses
**Join Group**. When joining from Emerald, select the leader in the list
and press **A** again.

Local tests with the **core-v0.1.12** Linux release confirmed wireless trades
for all four Rev 0 and Rev 1 combinations of English FireRed and LeafGreen.
Both players reopened their saves and verified their parties.

On a Mac development build, we tested each of those four pairs twice,
once with FireRed hosting and once with LeafGreen hosting. All eight
trades passed, and both players verified their parties after reloading.

With both games on Rev 0, two players also completed Single and Double
Battles on the Mac build and exited normally. In a **Double Battle**, each
player controls two Pokémon. LotusGBA supports two players only, so the
four-player **Multi Battle** mode is unavailable. Union Room remains unverified.

**For trades with FireRed or LeafGreen, have Emerald host the network
session.** Either player can lead the trade in-game. We haven't tested
FireRed or LeafGreen as the network host for trades with Emerald.

Local Mac tests used a core built from the core-v0.1.12 source.
FireRed and LeafGreen each led in-game trades on both
Rev 0 and Rev 1. Emerald also led a trade with FireRed Rev 1. All five
setups passed at both 0 and 100 ms of simulated one-way delay. Both saves
were reopened and checked after each of the ten trades. The test saves
already met the trade requirements below. LAN and relay trades with these
pairs remain unverified.

While the in-game connection is being set up, network latency and device
performance can cause brief frame drops or audio stutter. If both games
support Wireless Adapter, you can also try wireless mode. Wireless mode
has had reports of one side's picture freezing; the cause is unconfirmed.

## Which games can connect?

The table covers English games. **Host** and **Guest** refer to the network
connection. **Rev** is the game revision, not the LotusGBA version.
Emerald is Rev 0 throughout the table.

| Host | Guest | Link device | What worked |
| --- | --- | --- | --- |
| Emerald | Emerald | Wireless Adapter | Trades and single battles over LAN and relay. Both players reopened their saves offline to confirm the trades. |
| Emerald | Emerald | Link Cable | LAN trade. Some relay sessions disconnected. |
| Sapphire Rev 0 | Emerald | Link Cable | One RetroArch LAN trade. Both saves were reopened and checked separately. |
| Sapphire Rev 1 or 2 | Emerald | Link Cable | Local automated trade and save reload for each revision. |
| Ruby Rev 0, 1 or 2 | Emerald | Link Cable | Local automated trade and save reload for each revision. |
| Ruby Rev 0, 1 or 2 | Sapphire Rev 0, 1 or 2 | Link Cable | Local automated trade and save reload for all nine pairs. |
| FireRed or LeafGreen Rev 0 or 1 | The other title, Rev 0 or 1 | Wireless Adapter | Both games were tested as host. All four revision pairs passed local trades and save reloads. |
| Emerald | FireRed or LeafGreen Rev 0 or 1 | Wireless Adapter | Local trades and save reloads for all four pairs. Either player can lead the trade in-game. |
| FireRed Rev 0 | LeafGreen Rev 0 | Link Cable | Local automated trade and cold reload on both sides. LAN and relay unverified. |
| FireRed or LeafGreen Rev 0 | Emerald | Link Cable | Local trade and cold reload on both sides for both pairs. |
| Ruby or Sapphire Rev 0 | FireRed or LeafGreen Rev 0 | Link Cable | Local trade and cold reload on both sides for all four pairs. |

Link Cable also supports English FireRed and LeafGreen Rev 1. Local trade
and save reload tests passed for FireRed Rev 1 with LeafGreen Rev 1 and
for FireRed Rev 1 with Emerald. LAN and relay trades with Rev 1 remain unverified.

FireRed ↔ LeafGreen via Link Cable requires core-v0.1.9 or later. The last
two Cable rows require core-v0.1.10 or later. FireRed/LeafGreen wireless
play requires core-v0.1.12 or later.

The automated tests used two local processes. They do not establish LAN
or relay reliability. Mixed pairs have no confirmed relay results.

### Japanese games

Japanese Emerald ↔ Emerald trades are verified over Link Cable and
Wireless Adapter, including LAN and relay sessions. Save persistence for
these Japanese pairs is verified by headless cold-reload checks, and both
saves were also reopened and checked after a manual frontend session. Local automated trades also passed for Japanese
Ruby ↔ Sapphire, FireRed ↔ LeafGreen (Cable and Wireless) and
Ruby ↔ Emerald. Other Japanese pairs, other host orders, battles and
some revisions are not yet verified;
same-language pairs that pass the core compatibility checks are
expected to connect normally, within the supported generations,
cartridge revisions and link devices. Report problems as issues. Trades and battles are
verified separately.

When reporting issues, include core and RetroArch versions, device, LAN or
relay, the step that failed and both logs. Do not attach ROMs or saves.

**Details:** [Session model and diagram](gba-link-model.md) · [Wireless Adapter (RFU)](gba-rfu-protocol.md#current-validation-results) ·
[Link Cable](gba-pokemon-cable.md) ·
[RetroArch Netplay guide](https://docs.libretro.com/guides/netplay-getting-started/)
