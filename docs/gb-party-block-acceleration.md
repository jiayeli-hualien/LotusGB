# GB party prefetch (ShadowPrefetch)

The implementation is called **DoubleTeamPrefetch**. It reduces network
round trips during Pokémon link transfers by predicting parts of the
local game's serial output. The main game still shifts each byte and
receives its serial interrupt. Bounded fast-forward during replay changes
presentation timing, so fixed-frame input scripts may need adjustment.

Each player runs their own original ROM and keeps their own save. A
temporary local clone uses a snapshot and private copies of SRAM and RTC
storage. Its input is released and its writes, audio and video are
discarded. The other player receives serial data, including the party
information normally exchanged by the games. Neither SRAM nor a machine
snapshot is transmitted. There is no rollback of the main game.

## Compatibility and activation

Both peers need `LotusGB-serial-stream-v5`. The core and its tests share
`LOTUSGB_NETPACKET_PROTOCOL_VERSION` in
[`netpacket_protocol.hpp`](../src/libretro/include/netpacket_protocol.hpp).
Earlier protocols do not negotiate the same block boundaries.

- `lotusgb_party_block` defaults to `on`. Reload content after changing it.
  No ping measurement or RTT threshold is involved.
- Each endpoint announces whether its option and cartridge gate permit
  acceleration. Both must opt in. Until then ordinary serial traffic continues.
- The title gate recognises English Red, Blue, Yellow, Gold, Silver and
  Crystal. A matching title alone cannot start a block.
- `LOTUSGB_PARTY_OBSERVE=1` enables detection logging. To observe without
  acceleration, also set the core option to `off`.

## Detection and snapshot timing

The frontend host ID does not determine which game supplies the serial
clock. The clone uses the local clock role observed during link traffic.

| Link flow | Required bidirectional actions | When to schedule a local snapshot |
| --- | --- | --- |
| Gen 1 | At least four 0x60 values in each direction | First paired 0xFD after confirmation |
| Gen 2 trade | At least two 0x75 values each way, then at least two 0x76 each way | On confirmation |
| Gen 2 battle | Same order and counts with 0x85 and 0x86 | On confirmation |

Gen 1 also sends 0x60 while entering the room. Cloning there left the
clone waiting for player input. Waiting for a paired preamble and keeping
the observed local prefix lets the clone start inside the exchange.
Gen 2 action runs shorten with latency. A five-frame one-way delay test
observed three repeats per action, which the earlier four-repeat threshold
missed. The detector discards earlier second-action counts when the first
action qualifies.

The next frontend frame creates the scheduled clone. Before the bulk
transfer, the Gen 2 clone mirrors its sync output. Once the preamble
starts, the clone uses its own previous output as simulated input.
External-clock completion is paced at 4096 base clocks per byte. Clone
execution has an 8 ms work budget per frontend frame, checked between
batches. Collection also has byte, no-data and cycle limits.

## Canonical layouts

These are parsing lengths in bytes **including canonical preambles**.
Repeated markers and waiting bytes make wire lengths variable. Team size
changes the contents of the fixed-size party area.

| Flow | Random numbers | Party | Patch list | Mail | Total |
| --- | ---: | ---: | ---: | ---: | ---: |
| Gen 1 trade | 17 | 424 | 200 | — | 641 |
| Gen 2 trade | 17 | 453 | 200 | 390 | 1060 |
| Gen 2 battle | 17 | 453 | 200 | — | 670 |

The canonical random-number segment has seven 0xFD markers and ten
data bytes. The main game and clone can generate different numbers.
The entire segment stays on ordinary serial transport. The party and
patch list use six and three canonical 0xFD markers respectively. Mail
uses five 0x20 markers. The clone parser checks the segment layout and
rejects 0xFE no-data sentinels in the canonical payload.

## Negotiation, audit and recovery

1. Send boundary bytes normally. For example, a Gold/Crystal run paired
   0xFD with 0x00 at sequence 51, then 0xFD with 0xFD at 52. Neither
   sequence starts suppression. Both games must reach the preamble.
2. For each later segment, skip leading markers and compare the local
   payload prefix against the validated clone. Require at least 12
   previously matched bytes and a matching current byte. A missing
   prediction or mismatch advertises zero.
3. Bytes 13 and 14 of each 15-byte clock packet carry a big-endian
   offer for bytes **after** that transfer. Once the ordinary pair
   completes, both peers take the smaller offer. Zero keeps the normal
   byte stream running.
4. Each peer sends exactly the agreed number of predicted bytes starting
   at the next sequence. A type 6 packet carries a block ID, start
   sequence, length and FNV-1a payload checksum. The decoder caps payloads
   at 2048 bytes. The receiver checks the negotiated ID, start and length.
5. During replay, audit the local outgoing byte against the prediction.
   Advance the cursor only after a successful pair. The core can run
   extra presentations within a 6 ms budget, servicing queued external
   clocks and discarding intermediate audio.
6. After exactly the agreed count, resume ordinary transmission at the
   next sequence. No sequence counter is rewound. A consumed segment
   cannot advertise its tail again. After the last block the detector
   resets so post-trade resynchronisation can start a fresh clone.

A clone failure before commitment disables local acceleration and leaves
ordinary transfers available. An audit mismatch or invalid negotiated
block during suppression takes the cable-disconnect path. A late byte
can still cause the normal transport timeout. The mechanism provides
no additional save guarantees on disconnect.

## Evidence and limits

Private headless checks used local ROMs and separate save buffers. Only
aggregate results are recorded here.

- Red/Yellow and Blue/Yellow traded one member per side. Both party and patch-list blocks
  were audited at menu entry and again after trading. The saved species
  changed sides.
- Gold/Crystal, Silver/Crystal, Gold/Silver and Crystal/Crystal passed
  zero-added-delay trade and SRAM checks. Extended Crystal/Crystal runs
  completed both rounds with three audited blocks per endpoint per round.
- Gold/Silver synthetic save copies covered equal party sizes from one
  through six, plus 2/6 and 6/2. Checks included member identity, ordering
  and save checksums. Removing the selected member shifts later members
  forward, and the received member joins the end. These fixtures test
  transport and ordering only. Their stats and moves came from templates.
- Crystal/Crystal also completed both rounds with a five-frame one-way
  delay injected during the party phase. This is a headless frame-delay
  model. No measured wall-clock speedup or real Netplay latency limit is
  claimed.

Battle acceleration has a detector and segment layout but still needs
a real-ROM battle test. Time Capsule, long sessions, disconnect recovery,
low-end device performance and real RetroArch Netplay under jitter or loss
also need separate validation.

## References

- [Detector, clone parser and packet codec](../src/libretro/include/party_block.hpp)
- [Main-machine replay and Netpacket adapter](../src/libretro/libretro_core.cpp)
- [Crystal link flow](https://github.com/pret/pokecrystal/blob/master/engine/link/link.asm)
- [Crystal serial constants](https://github.com/pret/pokecrystal/blob/master/constants/serial_constants.asm)
- [Red and Blue disassembly](https://github.com/pret/pokered)
