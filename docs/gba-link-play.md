# LotusGBA link play in RetroArch

[繁體中文](gba-link-play.zh-TW.md) | English

For regular trades, keep **Link Cable** and use the in-game Cable Club.
Two fresh installs already match. After an upgrade, check that both players
have the same device selected, since saved settings may carry over.

**Advanced option for the Union Room**

With identical English Emerald ROMs, both players can select **Wireless
Adapter Only** (shown as **Wireless Adapter** on some frontends). Only one
device is active at a time. To use the Cable Club again, both players must
switch back to **Link Cable**.

Wireless trades and single battles have succeeded over relay. Players have
also reported one side freezing when connecting through the RetroArch GUI.
The cause is unconfirmed. Neither device guarantees a stable relay session.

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

The automated tests used two local processes. They do not establish LAN
or relay reliability. Mixed pairs have no confirmed relay results.

### Japanese Pokémon Emerald

The core already recognizes the Wireless Adapter profile for Japanese Emerald.
Wireless Adapter gameplay tests and Link Cable development and testing
are awaiting scheduling.

## Before connecting

**Saves and safety:** LotusGBA does not send the full save file. During a
trade, the game sends the Pokémon data needed for that trade, and each side
updates its own save. Using an unmodified ROM does not eliminate security
risks in the core or network connection; connect only with players you trust
and back up your save before trading.

1. Use your own save and the same LotusGBA build on both systems. Wireless
   Adapter requires identical ROMs. For mixed Link Cable pairs, use a
   build that supports both revisions. [PR #5](https://github.com/jiayeli-hualien/LotusGB/pull/5)
   introduced Rev 0 pairs only. `core-v0.1.4` predates mixed-pair support.
2. To change devices, open **Quick Menu → Options → Link device**.
   Close and reload the content after any change, then connect.
3. Check RetroArch's active save path. Netplay settings may redirect it.

## Connect and play

1. **LAN:** Put both devices on the same local network. One player hosts
   directly, and the other connects to that host without a relay server.
2. **Relay:** The host enables **Use Relay Server** before hosting; the other
   player joins that same room and does not need to enable the option
   separately.
3. In both games, enter the matching Wireless Adapter or Cable activity and
   follow the game's prompts. A RetroArch connection alone does not mean the
   games have linked.
4. End the activity normally, save in each game, and close the content or
   RetroArch normally. After a trade, reopen both saves separately and check
   the result.

If the games do not link, check the ROM revisions and host roles against the
table. Confirm that both players selected the same device and activity.
When reporting a problem, include core and
RetroArch versions, device, LAN or relay, the stage reached, and logs from both
ends. Please do not attach ROM or save files to issue reports.

**Details:** [Wireless Adapter (RFU)](gba-rfu-protocol.md#scope-and-evidence) ·
[Link Cable](gba-pokemon-cable.md) ·
[RetroArch Netplay guide](https://docs.libretro.com/guides/netplay-getting-started/)
