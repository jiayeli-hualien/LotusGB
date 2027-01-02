# LotusGBA link model

[繁體中文](gba-link-model.zh-TW.md) · English · [Player guide](gba-link-play.md)

Each peer manages its own Netpacket session. Once the cores agree on a device, the games still need to complete their own handshake before trading. This diagram covers network play with one ROM per peer.

[![Session startup, device activation, failure and host re-entry above. Frontend, core and game responsibilities below.](assets/gba-link-model.svg)](assets/gba-link-model.svg)

## Reading the state diagram

1. **Negotiate.** The host sends Startup first. The client checks the device, cartridge pairing and clock before replying. Both players must select the same device and play in the same language. Ruby and Sapphire require Link Cable. Device disagreement is reported first, then language mismatch, wireless capability and unknown pairing. Identical unknown wire identities still require a supported local profile for activation. The known Ruby/Sapphire message is profile-specific; other cable-only profiles receive generic Wireless Adapter guidance.
2. **Configure the device.** After exchanging Startup, the core rebuilds the system outside the guest frame and reuses local save and clock storage. On Cable, Ready and FrameProgress can arrive in the same poll as a valid Startup. The core applies the latest Ready state with its original frame, then the latest frame progress. Progress alone cannot signal readiness.
3. **Handle failure and re-entry.** A packet for the wrong device fails the session. The core disconnects the device, clears queues and stops sending. Dashed lines show the host keeping the room open and waiting again when the frontend reports a peer departure. A client that loses its host enters the failed state. Rejoining starts a fresh handshake and cannot resume an interrupted trade.

## Who controls trade progress?

[Link Cable](gba-pokemon-cable-details.md) exchanges individual words during the handshake and then sends commands in eight-word groups. With the [Wireless Adapter](gba-rfu-protocol-details.md), the game discovers and connects to a peer. Each direction sends data independently. The game can reset its adapter while the Netpacket session stays open.

Each path permits up to 32 outstanding messages per direction. A Netpacket admission acknowledgement (ACK) returns send credit. During a device reset the core can also discard stale data and return credit. To verify a trade, check both parties and reload both saves.

[Synthetic regression tests](../src/gba_libretro/gba_libretro_core_test.cpp) cover batched and separate startup packets, failure with full queues, device routing and pairing rules. The 16 recognized profiles and two unknown IDs cover 648 ordered device/pair combinations, plus synthetic future-profile diagnostics. See the [player guide](gba-link-play.md) for the current verified scope: Japanese representative pairs, including Emerald ↔ Emerald over Link Cable and Wireless Adapter on LAN and relay, are verified for 0.4.0; other Japanese pairs, battles and some revisions are not yet verified.
