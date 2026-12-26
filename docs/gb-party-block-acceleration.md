# GB party prefetch (shadow-clone transfer)

Technical name: **ShadowPrefetch**; this implementation is
**DoubleTeamPrefetch**. Public documentation uses the descriptive name
*party prefetch* / *shadow-clone transfer*.

## Conclusion

Entering the Pokémon trade menu exchanges roughly a thousand serial
bytes in each direction. On the current byte-stream transport every
byte costs one network round trip, so at about 140 ms ping each menu
transition waits about three minutes (Issue #34). Party prefetch replaces round trips for matching
payload suffixes with checksummed blocks. The game still performs each
serial exchange and interrupt locally. Only transport timing and
packetisation change.

Status: draft, protocol `LotusGB-serial-stream-v5`. The cartridge gate
recognises English Gold, Silver, Crystal, Red, Blue and Yellow. A
recognised title alone cannot start a block.

## Pattern inventory (measured)

Aggregate measurements from qualified headless trade flows (byte
contents stay on the test machine; only structure is recorded here):

| Group | Sync pattern (both directions) | Segments after first preamble | Total/side |
| --- | --- | --- | --- |
| Gen 2 trade | `0x75` run, zero run, `0x76` run, zero run | 17 + 453 + 200 + 390 | 1060 canonical; about 1090 including sync |
| Gen 2 battle | `0x85` run, zero run, `0x86` run, zero run | 17 + 453 + 200 | 670 from first preamble; no mail segment |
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
  |  outgoing 0x75 run >= 2 AND incoming 0x75 run >= 2
  v
SyncCandidate
  |  outgoing 0x76 run >= 2 AND incoming 0x76 run >= 2
  v
Confirmed ---- clone snapshot scheduled
  |  first outgoing 0xFD
  v
InPhase ------ track paired preambles, seed stays on byte stream
  |  final block consumed or detector reaches Done
  v
Done (detector resets for the post-trade resync phase)
```

Guards against false positives:

- Cartridge identity plus pattern: clone acceleration requires an
  eligible header title; the detector alone never accelerates.
- Both directions must show each sync run; one-sided traffic (menu
  actions, battle nybbles) cannot confirm.
- Stale sync counts expire after a long gap; an unconfirmed candidate
  expires instead of latching onto later traffic.
- False-positive measurement: run the detector in `observe` mode over
  recorded flows and compare detections against the true party phases
  (enter menu and post-trade resync). Observe mode logs detections and
  changes nothing on the wire.

Core option `lotusgb_party_block`: `on` (default) or `off` (no clone
or suppression on either side). No player GUI step is required; the player
can simply turn it off. Passive detection logging is a debug facility,
not a player option.

When on, acceleration always runs: even at 20 ms ping the byte-stream
phase waits roughly twenty seconds, so there is no RTT threshold and
no ping measurement. Clone generation cost is bounded by the per-frame
budget below.

Both peers must have the option on. Each side announces its option
state in a hello packet at session start; if either side is off (or
the peer hello has not arrived), neither side generates a clone or
suppresses the byte stream, so a mixed-option session simply keeps
the original transport.

## Clone generation

On confirmation, the next frontend frame snapshots the main machine
and builds a clone with copied save RAM/RTC storage. The clone is fed
preamble bytes until its own preamble starts, then its own outgoing
stream delayed by one byte (delayed mirror loopback; pure mirror
deadlocks the game's ignoring-until-preamble loop when a segment
buffer does not start with the preamble byte). Clone input is
released; clone audio, video, rumble and save writes are discarded
with it. Collected streams are canonicalized: preamble run lengths
vary with timing, segment payload lengths are fixed, so each segment
is parsed by preamble run plus fixed payload and rebuilt in the
canonical 1060-byte layout.

The clone steps under a per-frame time budget while the main machine
continues the sync prefix on the byte stream. Collection stops after
the canonical 1060-byte phase stream; structural validation checks
segment preamble offsets and the absence of the `0xFE` no-data
sentinel. Validation failure before suppression disables acceleration
for the session and the byte stream continues; failure after
suppression is treated as a pulled cable.

The random seed can differ between the clone and the main machine.
Keep it on the ordinary wire. Each side samples its own link clock
role from the sync transfer, independently of the network host ID.
A mismatch during replay terminates acceleration with cable-pull
semantics. The clone never sends an SRAM image or a snapshot.

## Future work: clone as a reusable transaction sandbox

The clone is designed as a general transaction sandbox, not a
party-only hack, so later features (for example an event journal or
atomicity checks) can reuse it. This cut does not implement a
journal; it only keeps the boundaries clean:

- **Snapshot**: the sandbox starts from a main-machine snapshot with
  copied save RAM/RTC storage. The main machine is never mutated by
  sandbox execution.
- **Isolated side effects**: sandbox audio, video, rumble, input and
  save writes are discarded with the sandbox. Its only outputs are
  the collected serial stream and aggregate diagnostics.
- **Commit/abort**: a sandbox result commits only after structural
  validation, by sending the block; any failure before commit aborts
  with no main-machine state change. After commit, the existing
  cable-pull semantics apply and no extra guarantee is promised.
- **Event journal interface (future)**: the sandbox boundary is the
  natural place to record an event log (snapshot point, inputs fed,
  stream produced, validation verdict, commit/abort) for later
  atomicity or replay features. No journal is written by this
  prototype, and no on-disk format is defined yet.

## Block exchange and digestion

Protocol v5 uses bytes 13 and 14 of each 15-byte clock packet for a
big-endian count of predictable bytes **after** the current transfer.
Both sides must run v5. The block header carries the block ID, start
sequence, length and FNV-1a checksum.

1. Keep one-sided FD/00, paired preambles and the seed on the ordinary
   byte stream. Track the next paired preamble independently of how
   many markers each side sent. Mail uses 0x20.
2. Compare the actual local payload prefix with the canonical clone
   segment. Require at least 12 matching non-leading bytes and a matching
   current byte. A missing prediction advertises zero.
3. After both ordinary packets pair, take the smaller advertised count.
   Send exactly that suffix starting at the next sequence. A zero count
   leaves ordinary traffic running.
4. Verify the received ID, start and length. Audit each local byte
   against the prediction during bounded fast-forward. After the last
   pair, resume ordinary transmission without rewriting either sequence.
   A consumed segment cannot advertise its remaining tail again.

Private headless checks at zero injected delay passed trade and SRAM
assertions for Crystal/Crystal, Gold/Crystal, Silver/Crystal and
Gold/Silver. On Crystal/Crystal an extended replay covered both the
initial exchange and post-trade resynchronisation. With a five-frame
one-way delay introduced during the party phase, the two sync actions
repeated only three times each. Requiring four repeats missed that
exchange. The ordered detector handled both rounds, with three audited
blocks per round per endpoint and no sequence errors. This measures
simulated delay during party transfer only. It gives no wall-clock
speedup estimate or real Netplay latency guarantee.

## Risks and unverified scope

- Clone generation cost on low-end Android and the per-frame budgets
  need device measurement; budgets are time-based so slower devices
  take more frontend frames, not longer single frames.
- Audit mismatches beyond preamble repeats would indicate the payload
  is not deterministic from the snapshot; the audit log is the
  evidence source before widening the cartridge gate.
- Battle (Colosseum) phases use the same segment layout without
  mail (670 bytes/side) and sync actions 0x85/0x86; the detector
  selects the battle phase length from the sync action high nybble.
  Battle acceleration is implemented but not yet validated on a
  real-ROM battle flow.
- Time Capsule and Gen 1 trade acceleration need separate validation.
- Relay/LAN behaviour with real RetroArch Netplay, jitter and packet
  loss is unverified; headless delay injection is the first gate.

## References

Pattern lengths above are measured from LotusGB's own headless trade
flows. Factual symbol and flow information from the pret disassembly
projects was used only to cross-check link-phase structure and
checksum timing; no disassembly code or game assets are included.

- [Crystal link flow](https://github.com/pret/pokecrystal/blob/master/engine/link/link.asm)
- [Crystal serial constants](https://github.com/pret/pokecrystal/blob/master/constants/serial_constants.asm)
- pret/pokecrystal wiki, Link Cable Protocol:
  https://github.com/pret/pokecrystal/wiki/Link-Cable-Protocol
- pret/pokered: https://github.com/pret/pokered
