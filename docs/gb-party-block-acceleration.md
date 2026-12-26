# GB party prefetch (ShadowPrefetch)

## 1. The problem and the idea

Pokémon link transfers move one serial byte at a time: send a byte, wait
for the other side's byte, send the next. A party transfer is hundreds of
bytes, so on a network each byte costs a round trip and the trade menu
can sit waiting for minutes.

The implementation, **DoubleTeamPrefetch**, predicts the local game's
output and sends it in bulk:

1. **A clone runs ahead.** A temporary local copy of the machine, built
   from a snapshot with private copies of SRAM and RTC storage, runs the
   exchange locally and produces the bytes the game is about to send.
2. **The bulk goes in one packet.** Once both sides agree the prediction
   is trustworthy, the agreed span is sent as a single block instead of
   hundreds of round trips.
3. **The main game audits.** The real game still shifts every byte and
   receives its serial interrupt; each outgoing byte is checked against
   the clone's prediction.
4. **Nothing extra crosses the wire.** Each player runs their own
   original ROM and keeps their own save. The other player receives
   serial data, including the party information the games normally
   exchange. Neither SRAM nor a machine snapshot is transmitted, the
   main game never rolls back, and the clone's writes, audio and video
   are discarded.

## 2. When it activates

- Both peers need `LotusGB-serial-stream-v5`. The core and its tests
  share `LOTUSGB_NETPACKET_PROTOCOL_VERSION` in
  [`netpacket_protocol.hpp`](../src/libretro/include/netpacket_protocol.hpp).
  Earlier protocols do not negotiate the same block boundaries.
- The title gate recognises English Red, Blue, Yellow, Gold, Silver and
  Crystal. A matching title alone cannot start a block.
- `lotusgb_party_block` defaults to `on`; reload content after changing
  it. No ping measurement or RTT threshold is involved. Each endpoint
  announces whether its option and cartridge gate permit acceleration,
  and both must opt in. Until then ordinary serial traffic continues.
- `LOTUSGB_PARTY_OBSERVE=1` enables detection logging. To observe without
  acceleration, also set the core option to `off`.

## 3. How it works

### Stage 1: detect the moment, then snapshot

The detector watches link traffic for the exchange handshake. The
frontend host ID does not determine which game supplies the serial
clock; the clone uses the local clock role observed during link traffic.

| Link flow | Required bidirectional actions | When to schedule a local snapshot |
| --- | --- | --- |
| Gen 1 | At least four 0x60 values in each direction | First paired 0xFD after confirmation |
| Gen 2 trade | At least two 0x75 values each way, then at least two 0x76 each way | On confirmation |
| Gen 2 battle | Same order and counts with 0x85 and 0x86 | On confirmation |

Gen 1 also sends 0x60 while entering the room. Cloning there left the
clone waiting for player input, so the snapshot waits for a paired
preamble and keeps the observed local prefix, letting the clone start
inside the exchange. Gen 2 action runs shorten with latency: a
five-frame one-way delay test observed three repeats per action, which
the earlier four-repeat threshold missed. The detector discards earlier
second-action counts when the first action qualifies.

### Stage 2: the clone predicts, except the random numbers

The next frontend frame creates the scheduled clone. Before the bulk
transfer, the Gen 2 clone mirrors its sync output; once the preamble
starts, the clone uses its own previous output as simulated input.
External-clock completion is paced at 4096 base clocks per byte. Clone
execution has an 8 ms work budget per frontend frame, checked between
batches, and collection has byte, no-data and cycle limits.

The transfer parses into fixed canonical segments. These are parsing
lengths in bytes **including canonical preambles**; repeated markers and
waiting bytes make wire lengths variable, and team size changes the
contents of the fixed-size party area.

| Flow | Random numbers | Party | Patch list | Mail | Total |
| --- | ---: | ---: | ---: | ---: | ---: |
| Gen 1 trade | 17 | 424 | 200 | — | 641 |
| Gen 2 trade | 17 | 453 | 200 | 390 | 1060 |
| Gen 2 battle | 17 | 453 | 200 | — | 670 |

The 17-byte random-number segment (seven 0xFD markers, ten data bytes)
cannot be predicted: the main game and clone generate different numbers,
so the whole segment stays on ordinary serial transport. The party and
patch list use six and three canonical 0xFD markers respectively; mail
uses five 0x20 markers. The clone parser checks the segment layout and
rejects 0xFE no-data sentinels in the canonical payload.

### Stage 3: negotiate how much to send in bulk

1. Boundary bytes travel normally until both games reach the preamble.
   For example, a Gold/Crystal run paired 0xFD with 0x00 at sequence 51,
   then 0xFD with 0xFD at 52; neither sequence starts suppression.
2. For each later segment, leading markers are skipped and the local
   payload prefix is compared against the validated clone. At least 12
   previously matched bytes and a matching current byte are required; a
   missing prediction or mismatch advertises zero.
3. Bytes 13 and 14 of each 15-byte clock packet carry a big-endian offer
   for bytes **after** that transfer. Once the ordinary pair completes,
   both peers take the smaller offer. Zero keeps the normal byte stream
   running.
4. Each peer sends exactly the agreed number of predicted bytes starting
   at the next sequence. A type 6 packet carries a block ID, start
   sequence, length and FNV-1a payload checksum; the decoder caps
   payloads at 2048 bytes, and the receiver checks the negotiated ID,
   start and length.

### Stage 4: replay, audit, and resume

During replay the local outgoing byte is audited against the prediction,
and the cursor advances only after a successful pair. The core can run
extra presentations within a 6 ms budget, servicing queued external
clocks and discarding intermediate audio. Bounded fast-forward changes
presentation timing, so fixed-frame input scripts may need adjustment.

After exactly the agreed count, ordinary transmission resumes at the next
sequence; no sequence counter is rewound, and a consumed segment cannot
advertise its tail again. After the last block the detector resets so
post-trade resynchronisation can start a fresh clone.

Failure semantics depend on timing. A clone failure before commitment
disables local acceleration and leaves ordinary transfers available. An
audit mismatch or invalid negotiated block during suppression takes the
cable-disconnect path. A late byte can still cause the normal transport
timeout, and the mechanism provides no additional save guarantees on
disconnect.

## 4. Evidence and limits

Private headless checks used local ROMs and separate save buffers. Only
aggregate results are recorded here.

- Red/Yellow and Blue/Yellow traded one member per side. Both party and
  patch-list blocks were audited at menu entry and again after trading.
  The saved species changed sides.
- Gold/Crystal, Silver/Crystal, Gold/Silver and Crystal/Crystal passed
  zero-added-delay trade and SRAM checks. Extended Crystal/Crystal runs
  completed both rounds with three audited blocks per endpoint per round.
- Gold/Silver synthetic save copies covered equal party sizes from one
  through six, plus 2/6 and 6/2. Checks included member identity,
  ordering and save checksums. Removing the selected member shifts later
  members forward, and the received member joins the end. These fixtures
  test transport and ordering only; their stats and moves came from
  templates.
- Crystal/Crystal also completed both rounds with a five-frame one-way
  delay injected during the party phase. This is a headless frame-delay
  model, not a real Netplay latency limit.
- Menu-entry wait was measured headless for Gold/Crystal at 75 ms
  simulated one-way delay (frame-clocked, no jitter; roughly a 150 ms
  round trip, not a measured ping), counting only the seated sync wait
  until the trade menu is operable: 11,058 frames with acceleration off
  versus 1,558 frames on. At the 60 fps a player sees in RetroArch that
  is about 184 seconds down to about 26 seconds, roughly 7x. The
  remaining on-mode time is mostly the game's own dialogue, animation
  and local replay pacing. Crystal/Crystal under the same conditions
  measured nearly identically (11,108 versus 1,558 frames).

Battle acceleration carries an error risk that is not yet excluded.
One-turn Colosseum checks passed for Crystal/Crystal at 0, 50 and
75 ms injected delay and for a Gen 1 pairing, with both clones active
and no audit mismatch. A full Crystal/Crystal battle at 0 ms did not
complete: after a faint forced a switch in turn 6, the driving script
could not advance the switch menu, both sides stayed in wait with
sequence numbers still aligned, and win/loss plus normal exit remain
unverified. This does not prove a core bug — the stall may be in the
script — but a timing or forced-switch synchronization risk from
block replay has not been ruled out, so battle acceleration should be
treated as error-prone until a complete battle passes. A retest with
the driving script taught to pick the replacement member is pending;
battle status is undecided until it completes. Time Capsule,
long sessions, disconnect recovery, low-end device performance and
real RetroArch Netplay under jitter or loss also need separate
validation.

## References

- [Detector, clone parser and packet codec](../src/libretro/include/party_block.hpp)
- [Main-machine replay and Netpacket adapter](../src/libretro/libretro_core.cpp)
- [Crystal link flow](https://github.com/pret/pokecrystal/blob/master/engine/link/link.asm)
- [Crystal serial constants](https://github.com/pret/pokecrystal/blob/master/constants/serial_constants.asm)
- [Red and Blue disassembly](https://github.com/pret/pokered)
