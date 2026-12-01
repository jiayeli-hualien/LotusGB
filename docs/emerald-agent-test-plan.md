# Pokémon Emerald link battle agent test plan

## Goal

Automate the in-game steps that start a Pokémon Emerald link battle, especially
walking to the link-room attendant, talking to the NPC, navigating the game
menus, and confirming that both players reach the same link-battle stage. The
first milestone is reliable arrival at the expected battle lobby on both
instances; battle completion and save persistence are later milestones.

Keep the game ROM and saves unchanged. Run each endpoint from its own disposable
save copy and keep captured game-derived artifacts outside public source control.

## Test setup

Use two RetroArch instances, one per player, each with its own LotusGBA core,
configuration, screenshot directory, log, and save copy. Record for each side:

- RetroArch and core version, core binary hash, and core options;
- ROM identity/hash and save/RTC copy identity;
- host/client role, selected link device, NCI port, and input backend;
- starting game checkpoint, player position, and visible game state.

Use a prepared checkpoint near the relevant Pokémon Center link-room path
for the first navigation trial. This keeps the test focused on NPC navigation
and menu handling rather than unrelated game progression. Later, test from a
more distant checkpoint if needed.

### Observed tooling results

- **2026-11-24, Ubuntu ARM64:** NCI status, screenshots and inputs worked
  with an isolated software-rendered Wayland profile. One instance reached
  the Colosseum role menu. The screen went black after choosing Become Leader,
  so the run did not establish lobby entry or a two-player handshake.
- **2026-11-25, Ubuntu:** The BPEE RAM observer identified the room attendants,
  and inputs moved the player to the Direct Corner attendant. Screenshot text
  confirmed the dialogue. This checked single-player navigation, not a
  two-endpoint link.
- **2026-11-24, macOS ARM64, RetroArch 1.22.2:** Netplay transport started.
  An NCI status query crashed in the frontend. A later launch failed before
  content loaded. Screenshot-only NCI and a two-endpoint link remain unverified
  for that setup.

The Wireless Club Direct Corner menu includes `TRADE CENTER`, `COLOSSEUM`, and
`EXIT`. The battle-mode menu includes `SINGLE BATTLE`, `DOUBLE BATTLE`,
`MULTI BATTLE`, `INFO`, and `EXIT`. Identify the visible option and cursor
before each confirmation instead of advancing through several prompts with a
blind sequence of A presses. Selecting a battle mode first saves the game; keep
that operation confined to the disposable save copy.

## Interface responsibilities

RetroArch's Network Control Interface (NCI) can provide frontend actions such
as pause, reset, frame advance, screenshot, and memory reads when the core
publishes a suitable map. It does not provide general gamepad button injection
or interpret Pokémon state. A small external bridge should combine:

1. NCI for frontend control and screenshot capture;
2. a host-specific virtual/keyboard controller backend for game buttons;
3. a game adapter that decodes observations and exposes semantic actions.

Keep one bridge connected to each RetroArch instance. Never assume that an
action or observation on host also describes the client.

## Observation data to extract

### First milestone: read-only RAM map

LotusGBA now exposes GBA EWRAM and IWRAM through RetroArch's
`READ_CORE_MEMORY`. `tools/emerald_agent/emerald_map.py` uses the BPEE v1.0
profile in `tools/emerald_agent/emerald_bpee_v1_map_data.json` to discover the
current save block and live map grid, then formats these fields:

- current map/group identifier and map dimensions;
- loaded metatile grid, collision/passability, elevation, and warp tiles;
- player tile coordinates, facing direction, and movement-in-progress state;
- object-event/NPC coordinates and relevant interaction range;

The decoder reads only; `--rom-file` verifies game code BPEE and ROM
version 0. It emits the local map grid, static warp tiles, live object-event
coordinates/labels, and player position/facing/movement status. Collision is a
coarse passability signal from Emerald's grid bits; directional tile rules,
dialogue/menu state, and link state are not decoded yet. Dynamic special layouts
may need a separate profile. The Ubuntu VM check decoded the Direct Corner
room, player position, collision grid, and its three attendants.

### Follow-up: screenshot text and link state

- Screenshot and capture timestamp from each endpoint;
- visible dialogue text and menu options, preferably with the selected item;
- current stage such as overworld, dialogue, menu, link search, lobby, or battle
  setup;
- link state needed to confirm the lobby/battle transition.

Preprocess screenshots to grayscale or binary before OCR. Preserve recognized
text, coordinates, and confidence so the planner can check which menu item is
selected. The `screen_ocr.py` helper now performs grayscale or binary
preprocessing and OCR; text line boxes are reported in original screenshot
coordinates. Keep the RAM map as the geometry source and compare visible
NPC/menu state against it. The Python wrapper and image-processing dependency
are listed in `tools/emerald_agent/requirements-ocr.txt`; the Tesseract engine
and language data are installed separately. A local smoke check on one
Direct Corner session found both dialogue lines after cropping the dialogue
box, then read the Yes/No menu labels at 4x scale. Grayscale gave better
dialogue confidence than binary on this sample. Some pixel-font glyphs were
still misrecognized; the selected row had to be inferred from the OCR box
position and visible cursor. Repeat the check on both endpoints and more menu
layouts before relying on it for unattended play.

## Normalized observation and action contract

The bridge should return a structured observation per player, with a shape like:

```json
{
  "player": "host",
  "stage": "overworld",
  "map_id": "unknown",
  "position": {"x": 0, "y": 0},
  "facing": "down",
  "room": ["########", "#..N...#", "#..P...#", "####D###"],
  "dialogue": null,
  "menu": null,
  "confidence": {"room": 0.8, "position": 0.7}
}
```

Use low-level actions such as `press(button, duration)` and `release(button)`;
add game-specific actions such as `walk_to_adjacent_tile(NPC)` and
`choose_menu_option("Colosseum")` only in the Emerald adapter. Each action
should be followed by a fresh observation. Long unobserved button holds are
unsafe around NPCs, doorways, and menus.

The initial controller backend may use timed host input. If frame-exact actions
prove necessary, pause the core and combine held input with NCI frame advance,
or add a core-side test-control API. Do not treat elapsed wall-clock time as an
exact number of guest frames.

## Test stages and pass criteria

1. **Observe:** capture both start screens and produce a legible room grid with
   player and target NPC marked. Human-check the map once.
2. **Navigate:** move each player independently to the target attendant, stop
   on an adjacent tile, face the NPC, and verify the dialogue opened.
3. **Select:** read the visible prompt, choose the battle/Colosseum option, and
   wait for the next prompt before confirming. Record each endpoint's screen.
4. **Link setup:** follow the host/client-specific prompts, observing both
   endpoints after each transition. The single-end test reached the
   `JOIN GROUP` / `BECOME LEADER` role menu but did not produce a legible link
   wait screen.
   Pass only when both endpoints reach the expected battle lobby/setup state
   and the core logs show the intended link profile.
5. **Battle smoke check:** if lobby setup passes, continue through team/rules
   selection and verify both games reach the first battle turn.
6. **Repeatability:** repeat from fresh copies at least three times, then swap
   host/client roles. Keep navigation failures separate from link-protocol
   failures.

For each action, retain timestamp, endpoint, button/duration, before/after
observation, screenshot reference, and any NCI/core error. A session is not a
pass merely because RetroArch Netplay connected; both games must reach the
specified in-game stage.

## Implementation order

1. Add the Python NCI helper, isolated configuration, screenshot capture, and
   host-input backend. **Implemented.**
2. Expose LotusGBA EWRAM/IWRAM and build the BPEE v1.0 read-only map observer.
   **Implemented; the Ubuntu VM check decoded the Direct Corner room and all
   three attendants.**
3. Use the map output to route each player to the intended attendant; compare
   the predicted route and interaction tile with screenshots.
4. Implement the Colosseum NPC/menu workflow; the earlier one-instance smoke
   check reached the leader/join role menu. Verify the complete workflow with
   both endpoints running.
5. Decode menu/dialogue/link state only where memory provides stable signals.
6. Validate grayscale/binary screenshot preprocessing and OCR on visible
   dialogue and menus; compare OCR selections against memory observations.
7. Add repeatable two-endpoint acceptance runs and evidence summaries.

Do not install cores, alter active RetroArch settings, or touch original saves
as part of developing the bridge. Use isolated test configuration and save
copies for any live run.
