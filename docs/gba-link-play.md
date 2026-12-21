# LotusGBA link play in RetroArch

[繁體中文](gba-link-play.zh-TW.md) | English

For regular trades, keep **Link Cable** (the default) and enter the **Cable
Club** after connecting. Upgrades may keep older settings, so check that both
players have the same device selected.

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

If the client disconnects and the host keeps the room open, the client can rejoin. **Rejoining restarts both games.** Load each player’s own save and start the activity again. An interrupted trade or battle cannot resume.

## Wireless Adapter

Both players select **Quick Menu → Core Options → Link device → Wireless
Adapter Only** (**Wireless Adapter** on some frontends), then close and reload
the game. Switch both players back to **Link Cable** and reload for the Cable Club.

For Emerald wireless play, use identical English Emerald games.

For English FireRed and LeafGreen, go to **Wireless Club Direct Corner →
Trade Center**. One player chooses **Become Leader** and the other chooses
**Join Group**. See the Rev 0 result below. Rev 1 is recognized but untested
in game. Wireless trades with Emerald, wireless battles and Union Room play
involving FireRed or LeafGreen remain unverified.

One side has reportedly frozen when connecting in wireless mode through the
RetroArch GUI. The cause is unconfirmed.

## Which games can connect?

These results cover English games in the roles shown. Emerald is Rev 0.

| Host | Guest | Link device | What worked |
| --- | --- | --- | --- |
| Emerald | Emerald | Wireless Adapter | Trades and single battles over LAN and relay. Both players reopened their saves offline to confirm the trades. |
| Emerald | Emerald | Link Cable | LAN trade. Some relay sessions disconnected. |
| Sapphire Rev 0 | Emerald | Link Cable | One RetroArch LAN trade. Both saves were reopened and checked separately. |
| Sapphire Rev 1 or 2 | Emerald | Link Cable | Local automated trade and save reload for each revision. |
| Ruby Rev 0, 1 or 2 | Emerald | Link Cable | Local automated trade and save reload for each revision. |
| Ruby Rev 0, 1 or 2 | Sapphire Rev 0, 1 or 2 | Link Cable | Local automated trade and save reload for all nine pairs. |
| FireRed Rev 0 | LeafGreen Rev 0 | Wireless Adapter | Local two-process Direct Corner trade. Both parties checked after restart. LAN and relay unverified. |
| FireRed Rev 0 | LeafGreen Rev 0 | Link Cable | Local automated trade and cold reload on both sides. LAN and relay unverified. |
| FireRed or LeafGreen Rev 0 | Emerald | Link Cable | Local trade and cold reload on both sides for both pairs. |
| Ruby or Sapphire Rev 0 | FireRed or LeafGreen Rev 0 | Link Cable | Local trade and cold reload on both sides for all four pairs. |

English FireRed/LeafGreen Rev 1 is supported over Link Cable. Local automated trades with save reload passed for FireRed Rev 1 ↔ LeafGreen Rev 1 and FireRed Rev 1 ↔ Emerald; LAN and relay with Rev 1 are unverified.

FireRed ↔ LeafGreen via Link Cable requires core-v0.1.9 or later. The last
two Cable rows require core-v0.1.10 or later. FireRed/LeafGreen wireless
play requires a build newer than core-v0.1.11 with RFU support for these games.

For cross-region trades, use saves with
the National Pokédex and Celio’s Network Machine restored in FireRed or
LeafGreen. In Emerald, enter the Hall of Fame and obtain the National Pokédex.

The automated tests used two local processes. They do not establish LAN
or relay reliability. Mixed pairs have no confirmed relay results.

For Japanese Emerald, the core recognizes the wireless profile. Wireless
gameplay remains unverified and Link Cable support is pending.

When reporting issues, include core and RetroArch versions, device, LAN or
relay, the step that failed and both logs. Do not attach ROMs or saves.

**Details:** [Wireless Adapter (RFU)](gba-rfu-protocol.md#scope-and-evidence) ·
[Link Cable](gba-pokemon-cable.md) ·
[RetroArch Netplay guide](https://docs.libretro.com/guides/netplay-getting-started/)
