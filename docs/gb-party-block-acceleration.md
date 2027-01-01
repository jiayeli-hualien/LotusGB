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
   The clone and snapshot validator share the original cartridge's immutable
   ROM image and SHA-256 identity. Mapper registers remain private to each machine.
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

- Both peers need `LotusGB-serial-stream-v7`. The core and its tests
  share `LOTUSGB_NETPACKET_PROTOCOL_VERSION` in
  [`netpacket_protocol.hpp`](../src/libretro/include/netpacket_protocol.hpp).
  Earlier protocols use incompatible serial packet formats.
- The party gate checks the Red, Blue, Yellow and Crystal title prefixes
  and the English Gold and Silver title codes. A matching title alone
  cannot start a block. Role arbitration has a separate eligibility check.
- `lotusgb_party_block` defaults to `on`; reload content after changing
  it. No ping measurement or RTT threshold is involved. Each endpoint
  announces whether its option and cartridge gate permit acceleration,
  and both must opt in. Until then ordinary serial traffic continues.
- `LOTUSGB_PARTY_OBSERVE=1` enables detection logging. To observe without
  acceleration, also set the core option to `off`.

## 3. How it works

![DoubleTeamPrefetch in five panels](assets/double-team-prefetch.svg)

1. **Detect** — both sides sit down and sync; the detector confirms the
   party phase from the two-way sync pattern.
2. **Clone** — snapshot the machine. The main instance plays on while a
   shadow clone runs ahead, off the network.
3. **Loopback + record** — the clone's own outgoing bytes are fed back
   into itself (delayed mirror), so it believes the peer is identical,
   and its predicted segments are recorded
   (the 17-byte random-number segment is not predicted).
4. **Send in bulk** — the recorded segments go to the peer as
   blocks after a short offer exchange. A few round trips instead of
   one round trip per byte.
5. **Digest + audit** — the main instance replays the peer's real block
   locally at speed. Its own output is not sent; it is audited byte by
   byte against the recording. A mismatch after suppression has begun
   takes the cable-disconnect path rather than falling back to the
   normal byte stream (see the failure semantics in Stage 4).

The same flow as a sequence diagram:

```mermaid
sequenceDiagram
    participant A as Main A
    participant SA as Shadow A
    participant SB as Shadow B
    participant B as Main B
    Note over A,B: 1. Both detectors confirm the sync pattern
    A->>SA: 2. Clone snapshot
    B->>SB: 2. Clone snapshot
    SA->>SA: 3. Loopback + record predicted segments
    SB->>SB: 3. Loopback + record predicted segments
    SA-->>A: Recorded segments
    SB-->>B: Recorded segments
    A->>B: 4. Segment blocks (after offer exchange)
    B->>A: 4. Segment blocks (after offer exchange)
    A->>A: 5. Read peer block, replay, audit output
    B->>B: 5. Read peer block, replay, audit output
```

### Stage 1: detect the moment, then snapshot

The detector watches link traffic for the exchange handshake. The
frontend host ID does not determine which game supplies the serial
clock; the clone uses the local clock role observed during link traffic.

| Link flow | Required bidirectional actions | When to schedule a local snapshot |
| --- | --- | --- |
| Gen 1 | 0x60 in both directions, at least four in total (candidate), confirmed by four each way or the first paired 0xFD | First paired 0xFD |
| Gen 2 trade | At least two 0x75 values each way, then at least two 0x76 each way | On confirmation |
| Gen 2 battle | Same order and counts with 0x85 and 0x86 | On confirmation |

Gen 1 also sends 0x60 while entering the room. Cloning there left the
clone waiting for player input, so the snapshot waits for a paired
preamble and keeps the observed local prefix, letting the clone start
inside the exchange. The 0x60 action repeats while one player waits
for the other, so the two directions are routinely asymmetric when
one player confirms earlier: real Netplay sessions measured 4:12 and
47:2 repeats before the seed preamble, and requiring four repeats in
each direction missed the 47:2 flow entirely. Sync evidence from
both directions therefore only raises a candidate; confirmation
comes from the symmetric run or from the first paired preamble byte
itself, on the same pair that starts the seed segment, so the
snapshot cannot be scheduled after the seed has begun. A candidate
without a paired preamble (room entry, room traffic) never clones,
and a candidate with no further sync activity expires. Gen 2 action runs shorten with latency: a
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
3. Bytes 11 and 12 of each 13-byte clock packet carry a big-endian offer
   for bytes **after** that transfer. Requests and replies share the same
   exchange ID in bytes 6 through 9. Once the ordinary pair completes,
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
audit mismatch during suppression ends communication through the
party-failure path; a malformed or conflicting block triggers a fatal
protocol error. A late byte can still cause the normal transport
timeout, and the mechanism provides no additional save guarantees on
disconnect.

The [GB link model](gb-link-model.md) shows how ordinary and reserved
block bytes use the same exchange cursor and hardware completion gate.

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
- Menu-entry wait (seated sync wait until the trade menu is operable,
  entry frames ÷ 60 fps) was measured headless with acceleration on
  and off. Gen 1 is Red/Yellow. Gen 2 at 75 ms is Gold/Crystal; Gen 2
  at 0 ms is Crystal/Crystal. The 75 ms figures use simulated one-way
  delay (frame-clocked, no jitter; roughly a 150 ms round trip, not a
  measured ping).

  0 ms (local):

  | Flow | On | Off |
  | --- | ---: | ---: |
  | Gen 1 | 11.4 s | 26.4 s |
  | Gen 2 | 16.8 s | 42.6 s |

  75 ms simulated one-way:

  | Flow | On | Off |
  | --- | ---: | ---: |
  | Gen 1 | 19.6 s | 112.6 s |
  | Gen 2 | 26.0 s | 184.3 s |

  On-mode entry at 75 ms is faster than off-mode local entry, because
  bounded fast-forward during replay also compresses the game's own
  dialogue, animation and pacing, not only the network wait. These
  are headless measurements, not a real-Netplay guarantee.
- The party hello handshake is acknowledged and resent: a hello is
  answered with an ack even if the receiver already sent its own
  hello, duplicate hellos are answered idempotently, and a side that
  has not received the peer hello resends every two seconds. This
  covers the RetroArch callback order where the client sends its
  hello from `start()` before the host's `connected()` registers the
  peer, so the first hello can be filtered out. A synthetic
  regression test simulates that callback order.
- Real RetroArch Netplay (Red/Yellow, Singapore relay at roughly
  120–130 ms ping) verified the hello fix in both host directions,
  and exposed the Gen 1 detector false negative above: with Red as
  host the 4:12 sync confirmed, both clones validated and menu entry
  took seconds; with Yellow as host the 47:2 sync never confirmed,
  no clone started and entry fell back to the byte stream, with zero
  sequence errors. The candidate-plus-paired-preamble confirmation
  is covered by synthetic regression tests (4:12, 47:2, 2:47,
  late-sync timing and negative cases).
- The final build (`5e9bbeb`) passed manual real-relay verification
  in both host directions (Yellow host / Red client and Red host /
  Yellow client): both clones started, the four block audits for
  menu entry and exit passed, and sequence errors were zero. CI
  checks including the sanitizers passed; the macOS job was
  skipped.

Known limitation: after a completed trade, the next trade-menu entry
(the post-trade resynchronisation round) is not accelerated yet, so
at high latency that wait still runs at ordinary byte-stream speed.
The roughly 86-second trade-menu exit figure comes from the earlier
relay session on build `8e8d50b`, before the Gen 1 detector fix; it
is not a timing from the final `5e9bbeb` verification above. This is
tracked in issue #65 and left for a follow-up change; the first menu
entry is the accelerated path measured above.

Battle acceleration is verified within the following scope. One-turn
Colosseum checks passed for Crystal/Crystal at 0, 50 and 75 ms
injected delay and for a Gen 1 pairing, with both clones active and
no audit mismatch. A full Crystal/Crystal battle at 0 ms also passed:
after a faint forced a switch, the replacement member was sent out,
the battle ran to a win/loss result and exited normally, with zero
audit mismatches. Full battles at injected delay, other pairings,
Time Capsule, long sessions, disconnect recovery, low-end device
performance and real RetroArch Netplay under jitter or loss still
need separate validation.

## References

- [Detector, clone parser and packet codec](../src/libretro/include/party_block.hpp)
- [Main-machine replay and Netpacket adapter](../src/libretro/libretro_core.cpp)
- [Crystal link flow](https://github.com/pret/pokecrystal/blob/master/engine/link/link.asm)
- [Crystal serial constants](https://github.com/pret/pokecrystal/blob/master/constants/serial_constants.asm)
- [Red and Blue disassembly](https://github.com/pret/pokered)
