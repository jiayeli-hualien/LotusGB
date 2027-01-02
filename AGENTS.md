# Development notes

## Project scope and priorities

LotusGB is a C++ DMG/CGB emulator with a RetroArch libretro core. LotusGBA is a separate GBA core in the same repository. Keep games playable and smooth on modern hosts and networks, protect saves and player progress, and preserve original ROMs whenever possible.

- Identify the requested outcome, verification, and alignment with [the roadmap](docs/roadmap.md). Flag conflicts before editing. For emulator changes, name the system and guest/frontend-visible behavior.
- Define non-goals when scope could expand. Defer unrelated improvements and P3 findings by default unless requested or needed for the goal. For blockers, cite evidence and identify the outcome they prevent. Fix current-task blockers and flag future ones separately.
- Test hardware behavior through public component, system, and frontend interfaces. Favor ROM compatibility and playability when evidence supports a deliberate hardware divergence. Document intentional emulator-side compatibility divergences in nearby code and relevant design/evidence docs, with guest-visible regression tests. Keep compatibility claims bounded by evidence.

## Locate relevant code and documentation

Start in the active checkout at the paths named in the task. Use `git ls-files <path>` to locate tracked files and `rg -l <pattern> <path>` before reading matching code. Expand scope only when evidence requires it.

| Task | Start here |
| --- | --- |
| GB/GBC core | `src/lib/`, `src/unit_test/`, `src/integration_test/` |
| GBA core | `src/gba/`, `src/gba_libretro/` |
| Frontend and libretro | `src/libretro/`, `src/gba_libretro/`, `src/application/` |
| Headless and test tooling | `tools/`, `tests/`, [testing guide](docs/testing.md) |
| Design and status | [architecture](docs/architecture.md), [roadmap](docs/roadmap.md), [CGB compatibility](docs/cgb-compatibility.md), [GBA status](docs/gba-status.md) |
| Link play | [serial link overview](docs/serial-link-overview.md), [GB link](docs/gb-link-play.md), [GBA link](docs/gba-link-play.md) |
| Review and issue triage | [contributor workflow](docs/contributor-workflow.md) |
| Documentation or website | [writing guide](docs/documentation-guide.md), [website maintenance](docs/README.md) |

Read only the relevant sections. Use `rg -n`, `sed -n`, and targeted diffs to keep output bounded. Avoid searching sibling checkouts, build products, generated pages, logs, or historical records by default. For website updates, search the templates and data first. After generation, inspect both `docs/index.html` and `docs/en/index.html` explicitly (for example, `rg -n '<title>' docs/index.html docs/en/index.html`); `.ignore` excludes these generated pages from broad searches only.

## Build and checks

- `make lint` checks Python scripts and GitHub Actions workflows (Ruff 0.17.8 and actionlint 1.7.9). CI runs this independently.
- `make build` builds the project; `make test` runs the CPU, hardware-component, system, libretro, framebuffer, homebrew and GBA tests without downloaded ROM suites.
- Follow the [testing guide](docs/testing.md) for the pinned GBIT integration check, platform-specific commands, and targeted optional ROM suites. Keep local instructions consistent with `.github/workflows/ci.yml`.
- Prefer headless tests, scripted inputs, read-only state assertions, serial counters and filtered logs. Use state transitions to pace inputs when timing varies. Capture screenshots for visual assertions or when diagnostics cannot explain a stall.
- Report key failure lines, evidence, and conclusions instead of dumping full logs. Execute complex tasks autonomously in verifiable steps and report at major milestones, blockers, or decisions. When context grows long, summarize progress, verified results, and open items; suggest a new conversation when needed.

## ROM test policy

- Public repository and CI tests require clear ROM terms permitting the intended testing and redistribution; check binary terms separately from source, tools, and assets. Use clearly licensed homebrew ROMs for reproducible game-level checks.
- Private compatibility tests may use private data. Keep unlicensed ROMs, game-derived saves, captures and raw game data out of repository, CI, and public reports. Report bounded game results without overstating coverage.

## Error handling

- Propagate or report unexpected failures, or fail the test. Do not silently swallow errors or turn failures into success-looking defaults.
- Document intentionally ignored failures (such as unavailable optional frontend capabilities) and test their fallback.
- Catch exceptions at C/libretro ABI boundaries, log useful context, and set explicit failure state when execution cannot continue.

## Decoder and CPU changes

- Edit opcode metadata in `src/lib/include/instruction_table.csv` and `src/lib/include/decode_table.csv`. Regenerate `src/lib/include/generated_decode_tables.hpp` with `python3 tools/generate_decode_tables.py` and commit it with metadata/generator changes. Runtime uses the header; do not hand-edit it.
- Add focused `src/unit_test/` tests for externally observable CPU behavior (registers, flags, cycles, memory, interrupts). Use hardware documentation, targeted tests and GBIT comparison. Document and regression-test compatibility deviations.
- Model CPU progress in M-cycles unless observable timing needs finer detail. Preserve STOP/HALT distinctions and test affected wake-up behavior.

## Review and documentation

- For code reviews and issue labeling, follow [contributor workflow](docs/contributor-workflow.md). Save corruption/data loss, severe systemic failures, unmet essential requirements, major errors, and major compatibility regressions block merge. Match verification to risk and use evidence to resolve findings.
- Follow the [writing guide](docs/documentation-guide.md). Write conclusion-first, preserve chronological historical records and step-by-step procedures, and link canonical status instead of duplicating claims. Distinguish implementation, test coverage, game compatibility, and hardware verification.
