# Development notes

## Project scope

LotusGB is a C++ DMG/CGB emulator with a RetroArch libretro core. The repository also contains LotusGBA, a separate Game Boy Advance core with its own CPU, system and libretro adapter.

**Core values.** Keep games playable and smooth on modern hosts and networks,
protect saves and player progress, and preserve the original ROM whenever possible.

Hardware behavior remains an important reference and should be tested through public component, system and frontend interfaces, but exact hardware fidelity is not an absolute requirement when a documented emulator-side compatibility behavior better serves supported games. Any intentional divergence must be explained in a nearby code comment and in the relevant design/evidence document, with tests for its guest-visible behavior. Do not conflate focused tests or bounded game checkpoints with broad game compatibility; use the roadmap and per-system evidence documents for current scope.

## Task scope and priorities

- **Goal.** Identify the requested outcome, how to verify it and how it
  aligns with the long-term objectives in the [roadmap](docs/roadmap.md).
  Flag any conflict before editing. For emulator changes, name the affected
  system and the behavior a game or frontend can observe.
- **Non-goals.** When scope could expand, state what is out of scope before
  editing. Leave unrelated refactors, other systems and broader compatibility
  work untouched unless the user requests them or the goal depends on them.
- **Incidental findings.** For each issue found along the way, ask what
  it prevents, regardless of how small it looks. Check the current goal, its
  verification and documented long-term objectives. You may defer any non-blocking
  issue. Defer P3 by default unless explicitly requested. For a blocker, cite the evidence
  and name the outcome it prevents. Fix what the current task requires and
  flag blockers that affect only future work for separate prioritization.

## Build and checks

From the repository root:

- `make lint` checks Python scripts and GitHub Actions workflows. Install Ruff 0.17.8 and actionlint 1.7.9 on PATH for this target. CI runs it independently of the build.
- `make build` builds the project.
- `make test` runs the CPU, hardware-component, system, libretro, framebuffer, homebrew and GBA tests. It does not require downloaded ROM suites; the pinned GBIT comparison is a separate integration check.
- `make test-roms` optionally runs available Blargg CH3 ROMs from
  `../test-roms/dmg_sound` through the built libretro core. It writes adapted
  copies, screenshots, logs, and a report under `build/test-roms/`; check the
  screenshots manually for the on-screen result. This local workflow is not
  part of GitHub CI.
- `make test-mooneye MOONEYE_SUITE_DIR=/path/to/extracted-suite` optionally
  runs selected Mooneye PPU and interrupt timing ROMs. ROMs stay outside the
  repository; logs and a report go under `build/test-roms/mooneye/`. This local
  workflow is not part of GitHub CI.
- The GBIT integration executable expects the `gbit` repository beside this repository. Build it with `make -C ../gbit`, then run the test executable from `build/`:

  ```sh
  cd build
  LD_LIBRARY_PATH="../../gbit:.${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ./gbit_test
  ```

GitHub Actions builds the pinned `jiayeli-hualien/gbit` revision, builds LotusGB, runs `make test`, and then runs the GBIT instruction tests. Keep local integration instructions consistent with `.github/workflows/ci.yml`.

## ROM test policy

- Tests committed to the repository or run in GitHub CI must use ROMs with clear terms that allow the intended testing and redistribution. Check the ROM binary's terms separately from its source code, tools, and assets.
- Use clearly licensed homebrew ROMs for reproducible game-level repository and CI checks.
- Game compatibility checks beyond the public fixtures may use private test data. Keep unlicensed game ROMs, game-derived saves, and captures out of the repository and CI. Public documentation may name tested games and report bounded compatibility outcomes, but must not publish private test artifacts or imply broader coverage than the evidence supports.

## Error handling

- Do not silently swallow unexpected errors or report success after an operation fails. Propagate the failure, report it through the relevant interface/logging boundary, or make the test fail.
- If a failure is intentionally ignored (for example, an optional frontend capability is unavailable), document why and test the intended fallback. Do not turn exceptions or failed operations into success-looking default values.
- At C and libretro callback boundaries, catch exceptions before they cross the ABI, log useful context, and set an explicit failure state when execution cannot continue.

## Documentation

- Prefer an answer-first structure based on the Minto Pyramid Principle: state
  the current conclusion, group the main points, then give supporting evidence
  and details. Adapt the structure to the document's purpose; keep procedures
  step-by-step and historical records chronological. See
  [`docs/documentation-guide.md`](docs/documentation-guide.md).
- Keep status claims tied to evidence. Distinguish implemented behavior from
  behavior covered by tests, game compatibility, and hardware verification.
  Prefer linking to one canonical status description over copying it into
  multiple documents.

## Decoder tables

`src/lib/include/instruction_table.csv` and `src/lib/include/decode_table.csv` are the editable opcode metadata. `tools/generate_decode_tables.py` converts them into `src/lib/include/generated_decode_tables.hpp`; runtime code uses the generated C++ table and does not parse CSV files. Do not edit the generated header by hand. When changing the CSV metadata or generator, regenerate the header with:

```sh
python3 tools/generate_decode_tables.py
```

Commit the generated header together with the CSV or generator change so builds use the matching decoder data.

## CPU changes

- Add focused unit tests in `src/unit_test/` for externally observable CPU behavior, such as registers, flags, cycle count, memory access, and interrupt state.
- Use hardware documentation and targeted tests to understand Game Boy behavior. GBIT is a useful integration check. When evidence shows a difference is needed for ROM compatibility or playability, a deliberate compatibility behavior is acceptable; explain the guest-visible difference and preserve it with a focused regression test.
- Model CPU progress in M-cycle steps unless a demonstrated observable timing requirement needs finer clock detail.
- Preserve the distinction between STOP and HALT state and test their wake-up behavior when changing those paths.

## Code review

These guidelines apply to AI-assisted development and review. Human contributors may use them as a reference.

### Priorities and severity

- Identify essential outcomes and behavior to preserve. Balance correctness, hardware accuracy, compatibility, player experience, and development effort.
- Assess impact and likelihood separately from confidence. Support findings with direct evidence or, when that is unavailable, verifiable indirect evidence and a convincing causal explanation linking a concrete trigger to the impact. Investigate credible severe risks even when rare. Speculation alone merits neither a finding nor a merge block.
- **P0 Critical** — Save corruption, data loss, or severe systemic failure. Block merge and address immediately.
- **P1 Major** — Unmet essential requirements, significant functional errors, or major compatibility regressions. Block merge.
- **P2 Minor** (limited impact) and **P3 Suggestion** (optional improvement) are non-blocking. Weigh the benefit against implementation, maintenance, and opportunity costs.

### Verification and scope

- Prefer regression tests that fail before the fix and pass afterward. A test that passes without the fix cannot demonstrate that fix. Require strong empirical evidence for high-risk changes.
- For low-risk fixes, accept a verifiable explanation when effective testing costs disproportionately more than the risk warrants. Specific test requirements elsewhere in this file still apply.
- If scope or cost grows substantially, reassess what is essential, what to defer, and what to drop. Consider a different approach, narrowing scope, or reverting risky changes. Record unresolved nonessential work for follow-up.
- Focus merge decisions on problems introduced, worsened, or directly relied on by the change. Raise urgent pre-existing problems immediately. Record worthwhile unrelated improvements separately.

### Follow-up and completion

- Label unverified hypotheses clearly. State the basis, the predicted outcome, what observation would refute it, and why investigation is worthwhile.
- Established engineering practices can support non-blocking suggestions. Explain their relevance, benefits, and trade-offs. Convention alone does not establish a defect.
- Exercise independent judgment. Change conclusions when evidence or requirements change. A review may have zero findings.
- Verify earlier fixes and inspect new changes and their effects. Expand review when new evidence calls earlier conclusions into question. Raise missed major problems promptly and record missed minor ones separately.
- Recommend merging once essential outcomes are met, no blockers remain, verification matches the risk, and remaining concerns are accepted or deferred. Stop unless there is a concrete reason for another pass.

## Issue labels

Each issue carries exactly one label from each of three dimensions. Keep
each dimension to at most five labels; adding a new label needs maintainer
agreement.

- Priority: `P1`, `P2`, `P3`.
  - `P1` blocks players or the supported scope, including a policy decision
    and its implementation.
  - `P2` is meaningful player-facing friction or a known limitation.
  - `P3` is cleanup, maintenance, observation or minor player-facing
    issues with negligible impact; it blocks nobody.
- Module: `gb`, `gba`, `link-policy`, `build`, `shared`.
- Type: `decision`, `feature`, `known-limitation`, `bug`, `maintenance`.

## Token-saving rules

- Prefer headless tests, scripted input, read-only state assertions,
  serial counters, and logs. Capture screenshots only when needed to
  diagnose a stall or verify visual output.
- Start from the files named in the task and locate related code with
  targeted searches. Expand the reading scope as needed; avoid
  scanning the whole repo without a purpose.
- Do not paste large logs into the conversation. Filter to the key
  lines and report conclusions, failure causes, and necessary evidence.
- Split complex tasks into verifiable steps and execute them
  autonomously. Report at major milestones, when blocked, or when a
  decision is needed.
- When the conversation context grows long, summarize progress,
  verified results, and open items, and suggest starting a new
  conversation when needed.
