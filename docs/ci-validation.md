# CI and release validation

Require the stable **build-and-test** check. It fails if selection or any
selected suite fails. Selected platform builds must also succeed. The aggregate check accepts a skipped
platform workflow only when the selector explicitly excludes it. A PR tests the merge against its first parent, counting
both sides of renames. Documentation-only PRs check whitespace. GBA and GB
unit changes select their corresponding suites. Shared sources, workflows,
tools and unknown paths select both. See tools/ci_matrix.py for the rules.
Branch pushes outside main no longer duplicate PR jobs.

Main, manual CI and release tags run both suites independently. Reproduce
with `make -j4 test-gb`, `make -j4 test-gba` and `make test-gbit` with the
pinned sibling checkout. CI also tests GBIT itself. The compiler cache stores
individual translation units per suite. Look at each job summary for hit
rates. Sanitizer jobs run GB core and runner tests, GB DMG and CGB
short two-process exchanges, the GB 4096-byte exchange, and GBA tests in
separate runners according to the selected suites. Each job has its own
compiler cache. Reproduce the GB split with these commands, running them
sequentially because they share the sanitizer build directory:

```sh
make -j4 test-gb SANITIZE=1 GB_LIBRETRO_TEST_ARGS=--core
make -j4 test-gb-pair-dmg SANITIZE=1
make -j4 test-gb-pair-cgb SANITIZE=1
make -j4 test-gb-pair-long SANITIZE=1
```

Ordinary `make test-gb SANITIZE=1` still runs all GB tests.
PRs run five platform builds for changes to build rules, workflows,
libretro adapters, platform paths, GBA RTC, decoder generation, packaging
tools or smoke ROMs. Adapter test files ending in `_test.cpp` still run
regressions without platform builds. Maintain the rules in
`tools/ci_matrix.py` when adding platform code elsewhere.

PRs cover Linux x86-64 and arm64, Windows x86-64, Steam Deck and Android
arm64. For trusted LotusGB changes on an Apple Silicon Mac, run
`make verify-macos` from the repository root. It rebuilds both cores, runs
120 frames of licensed Pong per core and verifies the binaries and metadata
under `build/verify-macos/`. This local check is manual and does not report
a required status to GitHub. No self-hosted runner is needed.

Manual Core Binary Release runs and core-v tags always use the same six
build jobs. Only tags publish, after platform builds and full CI succeed.
Android checks the binary without a runtime smoke test. Public fixtures bound
the compatibility claims. Keep private gameplay evidence outside Actions.

## Baseline before splitting suites

Seconds from Actions job timestamps, one sample per event. These are not
post-change benchmarks.

| Run | Build | Regressions | GBIT integration | CI total |
| --- | ---: | ---: | ---: | ---: |
| 50699144810 branch | 33 | 538 | 1 | 577 |
| 50699150425 PR | 34 | 567 | <1 | 610 |
| 50700654706 main | 40 | 650 | 1 | 698 |
| 50700679850 tag | 45 | 697 | 2 | 751 |

PR packaging run 50699150437 took 32/34 s on Linux x64/arm64, 100 s on
Windows, 47 s on macOS, 98 s on Steam Deck and 37 s on Android. Tag builds
took 35/36, 78, 38, 89 and 43 s respectively, plus 10 s to publish.
Previously multiple GB tests each compiled every lib source, and GBA tests
recompiled the CPU and system. Each suite now links shared test objects.
Compare cold and warm runs separately before reporting a speedup.
