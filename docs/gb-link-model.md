# LotusGB link model

English · [繁體中文](gb-link-model.zh-TW.md) · [Player guide](gb-link-play.md)

Two independently running GB/GBC games exchange ordered serial bytes over
RetroArch Netplay. Each endpoint owns its game state and battery save. The
frontend owns the connection, the core owns the exchange cursor, and the
local serial hardware determines when a byte can be delivered. The games
still decide when a trade or battle succeeds.

This model describes the v7 development protocol. Both peers must use the
same build. The [GBA session model](gba-link-model.md) describes the separate
LotusGBA protocol.

## Session state

```mermaid
stateDiagram-v2
    [*] --> Stopped
    Stopped --> Waiting: host start
    Stopped --> Live: client start
    Waiting --> Live: host connected(peer)
    Live --> Live: same-ID start / refresh callbacks
    Waiting --> Waiting: same-ID start / refresh callbacks
    Live --> Failed: disconnect / fatal packet / committed block failure
    Live --> Failed: Reset with outstanding work
    Live --> Live: Reset at empty exchange boundary
    Failed --> Failed: reject replacement peer / Reset
    Waiting --> Failed: unload content
    Live --> Failed: unload content
    Waiting --> Stopped: stop
    Live --> Stopped: stop
    Failed --> Stopped: stop
```

- The host waits for one peer. A client starts with the host bound. Ordinary
  byte exchange is available as soon as the session is live. PartyHello
  advertises acceleration eligibility and is retried until a mode is known.
- A failure discards the exchange and predictions. Peer loss or a committed
  block failure may complete an eligible pending hardware byte with `FF`
  as an unplugged line. Fatal protocol errors terminate communication.
- Both players restart the content and the room after a failure. A reset
  at an empty exchange boundary preserves the cursor and clears predictions.
  A reset with a pending byte, queued data or block reservation fails the
  session. Save-state and load-state calls are rejected from start to stop,
  including waiting and failed states. Battery saves remain available.

## Who controls progress?

```mermaid
flowchart TD
    F["RetroArch frontend<br/>start / peer binding / stop<br/>reliable ordered Netpacket"]
    A["Libretro adapter<br/>session, admission, clock pacing<br/>compatibility and packet routing"]
    X["Serial Exchange<br/>ID, Pending, queue, reserved block"]
    P["Pokémon compatibility<br/>role arbitration / Mobile init<br/>party detection, clone, audit"]
    H["Local GB serial hardware<br/>SB, SC, clock, shift, IF"]
    G["Local game<br/>link roles, selection, confirmation<br/>trade result and battery save"]
    F <-->|packets and lifecycle| A
    A <-->|publish / admit / commit| X
    A <-->|policy and predicted data| P
    A <-->|clock callback / byte completion| H
    H <-->|register writes / serial interrupt| G
```

Frontend host/client identity and the game's internal/external clock roles
are independent. The adapter uses the published request roles and values
for the recognized Pokémon simultaneous `01` handshake: if both are
internal requests, the host receives `02` and the client receives `01`.
The game can then choose complementary roles. Other bytes retain the peer
value. The compatibility layer shares the same exchange cursor. Party
prediction has a separate title gate: Red/Blue/Yellow and Crystal title
prefixes and English Gold/Silver title codes are eligible. Japanese Green,
Gold and Silver participate in role arbitration without a party predictor.

## Serial Exchange state

The diagram follows one endpoint. Its cursor starts at ID 1. The peer has
its own cursor; the request and reply use the same ID for the byte in both
directions. A queue may already contain peer data when local hardware arms.

```mermaid
flowchart TD
    I["No local Pending<br/>current ID; peer queue may exist"]
    C{"Local clock / SC armed"}
    M{"Eligible local Mobile init?<br/>no Pending or block reservation"}
    E["External: wait for peer Request or block<br/>and 4096 guest T-cycles after latest arm"]
    L["Shift idle-high locally<br/>no wire ID consumed"]
    B{"Block reserved?"}
    W["Publish Request (internal) or Reply (external)<br/>latch ID, role, SB, offer; send once"]
    Q["Audit outgoing byte; latch Pending<br/>wire payload supplied by block"]
    P["Pending<br/>wait for matching peer data"]
    R{"Ready + SC enabled<br/>and zero partial bits?"}
    H["Hardware completes eight shifts<br/>clears SC enable, raises serial IF"]
    K["Exchange commits this ID<br/>consume queue head; increment ID"]
    N{"Ordinary byte with<br/>both offers nonzero?"}
    D["Reserve min(offers) following IDs<br/>send negotiated block"]
    U["Decrement block remaining<br/>last byte releases reservation"]
    F["Failed session<br/>clear exchange and predictions"]
    I --> C
    C -->|internal, normal or CGB fast edge| M
    M -->|yes| L --> I
    M -->|no| B
    C -->|external| E
    E -->|due and data available| B
    B -->|no| W --> P
    B -->|yes| Q --> P
    Q -->|audit mismatch| F
    W -->|invalid publication| F
    P -->|fatal packet / disconnect| F
    P --> R
    R -->|no: wait, timeout or SC clear/rearm| P
    R -->|yes| H --> K
    K -->|block byte| U --> I
    K -->|ordinary byte| N
    N -->|yes| D --> I
    D -->|missing payload / fatal block error| F
    N -->|no| I
```

**Admission and delivery.** The adapter admits a matching Reply only for
an existing local Request. A peer Request can arrive before local
publication. One contiguous successor can be queued after the current
ordinary byte or the reserved block. An agreed block can arrive before
its negotiating byte completes. Stale IDs and exact duplicates are ignored;
gaps, conflicting duplicates, malformed packets and unmatched replies are
fatal. Delivery rechecks the current ID and hardware readiness. Only a
successful hardware completion commits an ID. See [`Exchange`](../src/libretro/include/serial_exchange.hpp)
and [`DmgSerial`](../src/lib/dmg_serial.cpp).

**Pending and clock speed.** Internal normal and native CGB fast clock
publish via the same path. A timeout logs a warning and preserves the
pending identity. Clearing SC pauses delivery. Rearming, even at a different
speed or with a new SB value, does not republish or replace the original
sample. External mode waits for a peer-supplied clock; both external ports
wait if neither initiates. The 4096 guest T-cycle pacing permits an ISR's
initial value to be replaced before sampling.

**Party Block.** Eligible peers advertise offers on ordinary Request/Reply
packets. A committed positive minimum reserves the following IDs. Both
ends send the exact negotiated span (up to 2048 bytes); subsequent local
hardware attempts audit predicted outgoing values and consume the actual
peer data. A zero offer or prediction failure before commitment leaves
ordinary exchange available. Once committed, disabling future offers does
not cancel the block. A malformed block or audit failure terminates the
session. The last committed block byte returns to the ordinary path at the
next ID. See [party prefetch](gb-party-block-acceleration.md).

**Local device initialization.** Japanese Crystal revision 0 can initialize
an absent Mobile Adapter before cable play. With native CGB fast clock,
the recognized driver state and command qualify the one-byte wake and
18-byte initialization command for local idle-high shifts. Those bytes
consume no exchange IDs. Pending or reserved block work takes precedence.
This compatibility path does not implement mobile services.

## Validation boundaries

The transport equivalence groups below share tests when their event order,
clock role, assigned ID and guest-visible outcome match. Game-level flows
still need distinct representatives when they change a role handshake,
segment layout, device initialization or save behavior.

| Group | Representative checks and retained boundaries |
| --- | --- |
| Ordinary byte | DMG/CGB, internal/external, simultaneous internal requests (`01` arbitration and unmodified pairs), both external waiting. |
| Pending and timing | Delayed reply, SC clear/rearm, ordinary-to-fast, early successor, duplicate/conflicting data; 4096 T-cycle arm boundary and Mobile initialization separately. |
| Party Block | Gen 1 and Gen 2 layouts; zero/asymmetric offers, early block/successor, first/last audit, mismatches before/after commitment, return to byte exchange. |
| Session | Host and client Reset before wire work, Reset with pending or committed data, disconnect/stop, rejected save-state calls and late packets. |
| Game outcomes | Trade selection, confirmation, both parties, in-game saves, normal exit and offline reload. Battles, repeat trades, language and revision differences require separate evidence. |

The macOS v7 development regressions cover D1–D4, Mobile initialization,
normal-to-fast and paused reply in both frontend stepping modes. Earlier v7
headless tests completed English Red/Blue and Gold/Silver trades with
both saves reopened at zero added delay. They precede the final candidate.
The [GB player guide](gb-link-play.md) records the current verified scope
and the broader historical game results. Japanese Crystal ↔ Gold startup
and trade in both host directions and Red ↔ Green trades are verified on
the 0.4.0 candidate. Candidate LAN/relay, battles, other Japanese titles
(including native-progress Blue, Yellow and Silver saves), cross-platform
regressions and mixed-version frontend behavior remain to be verified. No game-level result establishes
cycle-accurate cable timing or broad compatibility.

See [`serial_exchange_test.cpp`](../src/libretro/serial_exchange_test.cpp),
[`libretro_core_test.cpp`](../src/libretro/libretro_core_test.cpp), and the
[serial hardware overview](serial-link-overview.md) for the test interfaces.
