# GB party prefetch (shadow-clone transfer)

Internal codename: **DoubleTeamPrefetch**. Public documentation uses the
descriptive name *party prefetch* / *shadow-clone transfer*.

## Conclusion

Entering the Pokémon trade menu exchanges roughly a thousand serial
bytes in each direction. On the current byte-stream transport every
byte costs one network round trip, so at about 140 ms ping each menu
transition waits about three minutes (Issue #34). Party prefetch
removes the per-byte round trips for that phase: a shadow clone of the
local machine produces the outgoing stream locally, the stream crosses
the network as one checksummed block, and the peer digests it locally
while fast-forwarding emulation. The guest-visible serial byte order
and interrupt semantics are unchanged; only timing and packetisation
differ. This is an intentional, documented divergence from hardware
timing, in line with the project scope in `AGENTS.md`.

Status: prototype, Pokémon Crystal (English) only, protocol
`LotusGB-serial-stream-v4`. Gold/Silver share the Gen 2 pattern group
and Red/Blue/Yellow form the Gen 1 group; both are detector/design
only until separately validated. Time Capsule and non-Pokémon content
keep the byte-stream transport.

## Pattern inventory (measured)

Aggregate measurements from qualified headless trade flows (byte
contents stay on the test machine; only structure is recorded here):

| Group | Sync pattern (both directions) | Segments after first preamble | Total/side |
| --- | --- | --- | --- |
| Gen 2 trade | `0x75` run, zero run, `0x76` run, zero run | 17 + 453 + 200 + 390 | 1060 from first preamble; about 1090 including sync |
| Gen 1 trade | `0x60` run, zero run | 17 + 424 + 200 | 641 from first preamble; about 661 including sync |

Facts that shape the design:

- Each bulk segment starts with a `0xFD` preamble run (mail uses
  `0x20`). Preamble run length varies with peer timing because the
  sender repeats the first byte while synchronising; segment payload
  lengths are fixed.
- Local pacing is about two guest frames per byte, so even with zero
  network delay the phase takes tens of seconds of guest time.
  Digestion therefore fast-forwards; clone generation is budgeted
  across frontend frames instead of blocking one frame.
- There is no party-data checksum validation point inside the
  exchange; validation (party count, patch restoration, mail
  processing) happens after all segments arrive. A clone fed its own
  outgoing bytes passes the game's own checks, so no checksum guard
  point is needed inside the phase. Disconnects keep the original
  cable-pull semantics; no extra save guarantee is added.
- Program-counter sampling at transfer start is diffuse (dozens of
  distinct values, top value about 5% of samples) and would bind the
  trigger to per-version addresses. The bidirectional byte pattern is
  the trigger; PC is not used.

## State machine (passive, bidirectional)

The detector observes outgoing and incoming paired bytes. It never
modifies traffic by itself; acceleration actions hang off its events.

```
Idle
  |  outgoing 0x75 run >= 4 AND incoming 0x75 run >= 4
  v
SyncCandidate
  |  outgoing 0x76 run >= 4 AND incoming 0x76 run >= 4
  v
Confirmed ---- clone snapshot scheduled
  |  first outgoing 0xFD
  v
InPhase ------ outgoing suppression starts, block may be sent
  |  phase byte count passed and action byte 0x70-0x7F seen
  v
Done (detector resets for the post-trade resync phase)
```

Guards against false positives:

- Cartridge identity plus pattern: clone acceleration requires an
  English Crystal header title; the detector alone never accelerates.
- Both directions must show each sync run; one-sided traffic (menu
  actions, battle nybbles) cannot confirm.
- Stale sync counts expire after a long gap; an unconfirmed candidate
  expires instead of latching onto later traffic.
- False-positive measurement: run the detector in `observe` mode over
  recorded flows and compare detections against the true party phases
  (enter menu and post-trade resync). Observe mode logs detections and
  changes nothing on the wire.

Core option `lotusgb_party_block`: `auto` (default), `on` (force),
`observe` (passive detection logging), `off` (no clone or suppression;
a peer block is still digested so a mixed-option session does not
break). No player GUI step is required; the player can simply turn it
off.

Auto mode measures round-trip time with a ping/pong packet pair when
the sync candidate is first detected, and only generates a clone when
the measured RTT is at or above the threshold. Low-ping sessions keep
the original byte-stream path. The threshold is provisional (20 ms)
and must be calibrated by delay-injection measurement comparing
byte-stream and block phase wall time across RTTs, not chosen by
intuition; the decision and measured RTT are logged each phase.

## Clone generation

On confirmation, the next frontend frame snapshots the main machine
and builds a clone with copied save RAM/RTC storage. The clone is fed
its own outgoing byte at every serial transfer (mirror loopback):
internal-clock transfers return the outgoing bit, external-clock
transfers complete with the armed byte. Clone input is released;
clone audio, video, rumble and save writes are discarded with it.

The clone steps under a per-frame time budget while the main machine
continues the sync prefix on the byte stream. Collection stops after
the canonical 1060-byte phase stream; structural validation checks
segment preamble offsets and the absence of the `0xFE` no-data
sentinel. Validation failure before suppression disables acceleration
for the session and the byte stream continues; failure after
suppression is treated as a pulled cable.

Why the clone stream matches the main stream: party data preparation
finishes before the sync pattern, so the outgoing payload is already
determined at snapshot time. Mirror input only changes the clone's
received buffers, not its outgoing payload. Remaining differences are
sync/preamble repeat counts, which the receiving game tolerates by
design. The main machine's outgoing bytes are audited against the
block during digestion and the mismatch count is logged.

## Block exchange and digestion

Protocol v4 keeps the 15-byte byte packets and adds a block packet:
magic, type, version, phase id, start sequence, length, FNV-1a
checksum, payload (the guest stream). One outstanding block per phase
bounds the receive queue (maximum payload 2048 bytes).

- Suppression starts at the first outgoing preamble byte. Covered
  bytes are not published per-byte; the block carries them with
  sequence numbers starting at that transfer.
- The receiver queues block bytes in sequence order. Real byte
  packets covered by the block are ignored as duplicates; bytes
  already paired are never replaced.
- Pairing is order-based in v4: the next peer byte in sequence order
  pairs with the local transfer, regardless of the local transfer
  counter, because each side's phase can cover a different number of
  transfers. After the phase, the sender resumes the byte stream
  right after the block's sequence range.
- Digestion fast-forwards guest frames under a time budget while the
  block queue is non-empty, discarding intermediate audio and
  presenting only the final frame of each frontend frame. Normal
  speed resumes when the queue drains.
- Commit point: the block is sent only after structural validation.
  Disconnect or checksum failure before digestion completes follows
  cable-pull semantics; after the block is queued, a disconnect does
  not stop local digestion of already-received data.

Compatibility: the protocol version string changes to
`LotusGB-serial-stream-v4`, so a v3 peer cannot silently desync; both
peers must run a v4 core. Library version is unchanged by this
prototype.

## Risks and unverified scope

- Clone generation cost on low-end Android and the per-frame budgets
  need device measurement; budgets are time-based so slower devices
  take more frontend frames, not longer single frames.
- Audit mismatches beyond preamble repeats would indicate the payload
  is not deterministic from the snapshot; the audit log is the
  evidence source before widening the cartridge gate.
- Battle (Colosseum) phases share the sync pattern with different
  action values and no mail segment; not accelerated yet.
- Gold/Silver, Gen 1 and Time Capsule remain byte-stream until their
  own qualified validation runs.
- Relay/LAN behaviour with real RetroArch Netplay, jitter and packet
  loss is unverified; headless delay injection is the first gate.
