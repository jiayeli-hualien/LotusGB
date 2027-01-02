# LotusGBA link model

[繁體中文](gba-link-model.zh-TW.md) · English · [Player guide](gba-link-play.md)

Each peer manages its own Netpacket session. Once the cores agree on a device, the games still need to complete their own handshake before trading. This diagram covers network play with one ROM per peer.

[![Session startup, device activation, failure and host re-entry above. Frontend, core and game responsibilities below.](assets/gba-link-model.svg)](assets/gba-link-model.svg)

## Reading the state diagram

1. **Negotiate.** The v18 host sends a Startup offer with cartridge identity, storage sizes, clock, fresh session ID and preference. The client independently selects a device and replies with its metadata and selection. The host validates the same result and sends StartupConfirm with the session ID and device. Wireless is selected when both players prefer it and both cartridges support it; otherwise an admissible pair uses Cable. Unknown and cross-language pairs are rejected on both devices. The old v16 payload has a different length and cannot activate a v18 session. The frontend protocol version also distinguishes the older v17 development build. Waiting for the peer is counted in frontend polls (about ten seconds) and only warns once on screen; it never fails the session, so a peer in a menu or a paused frontend cannot time out a correct setup.
2. **Configure the device.** After confirmation, the core rebuilds once outside the guest frame, using the local SaveRAM and RTC storage and updating frontend memory maps. On Cable, Ready and FrameProgress can follow confirmation in the same poll; the latest Ready edge retains its original frame. Progress alone cannot signal readiness. Preference changes are deferred to the next peer.
3. **Handle failure and re-entry.** A packet for the wrong device fails the session. The core disconnects the device, clears queues and stops sending. Dashed lines show the host keeping the room open and waiting again when the frontend reports a peer departure. A client that loses its host enters the failed state. Rejoining starts a fresh handshake and cannot resume an interrupted trade.

## Who controls trade progress?

[Link Cable](gba-pokemon-cable-details.md) exchanges individual words during the handshake and then sends commands in eight-word groups. With the [Wireless Adapter](gba-rfu-protocol-details.md), the game discovers and connects to a peer. Each direction sends data independently. The game can reset its adapter while the Netpacket session stays open.

Each path permits up to 32 outstanding messages per direction. A Netpacket admission acknowledgement (ACK) returns send credit. During a device reset the core can also discard stale data and return credit. To verify a trade, check both parties and reload both saves.

[Synthetic regression tests](../src/gba_libretro/gba_libretro_core_test.cpp) cover batched and separate startup packets, failure with full queues, device routing and pairing rules. The 16 recognized profiles and two unknown IDs cover 648 ordered device/pair combinations, plus synthetic future-profile diagnostics. See the [player guide](gba-link-play.md) for the current verified scope: Japanese representative pairs, including Emerald ↔ Emerald over Link Cable and Wireless Adapter on LAN and relay, are verified for 0.4.0; other Japanese pairs, battles and some revisions are not yet verified.
