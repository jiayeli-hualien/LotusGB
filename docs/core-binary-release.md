# Core binary builds

`Core Binary Release` builds two libretro cores for macOS arm64, Linux x86-64
and arm64, Android arm64, Windows x86-64, and Steam Deck (Linux x86-64). Choose a
`LotusGB-*.zip` for Game Boy or Game Boy Color, or a `LotusGBA-*.zip` for the
experimental Game Boy Advance core. PRs matching the [platform filters](ci-validation.md)
upload artifacts for five platforms. Check macOS locally with `make verify-macos`.
Manual release workflow runs upload artifacts for all six platforms.
Pushing a `core-v*` tag also runs the CI suite on the tagged commit. After the
suite and all six platform jobs pass, the workflow publishes a GitHub Release
with generated notes and one ZIP per core and platform. Visitors can download
the release assets without signing in when the repository is public.

For releases containing both cores, use the title `LotusGB & LotusGBA vX.Y.Z`
with the tag `core-vX.Y.Z`. The workflow sets the title when creating a release
or publishing a draft. Reruns preserve published titles.

GitHub also generates source ZIP and tar.gz archives from the tag. These
include the licensed test fixtures and their notices. The optional Emerald
agent's generated map profile is omitted from both source archives.

Both cores report the release version instead of a fixed string: the
build resolves `LOTUS_CORE_VERSION` (environment or make variable, with an
optional `core-v` prefix), then an exact `core-v*` git tag on HEAD, then
`dev` for untagged builds. The resolved version becomes the core's
`library_version` and the built `.info` `display_version`, and
`tools/verify_core_binary.py` records it as `core_version` in
`manifest.json` and rejects a mismatch when `LOTUS_CORE_VERSION` is set.
The release workflow passes the tag through `LOTUS_CORE_VERSION`, so a
`core-v0.1.7` release reports `0.1.7` in RetroArch; PR and manual-run
artifacts report `dev`.

The workflow uses `src/libretro/Makefile` for LotusGB and
`src/gba_libretro/Makefile` for LotusGBA. Linux builds use
native Ubuntu runners, macOS uses an Apple Silicon runner, Windows uses a
native Windows MSYS2/MinGW runner for DLL load validation, and the Steam Deck
builds use Zig 0.17.0 to target x86-64 Linux.

## Existing build system inventory

- The root `Makefile` selects native development hosts for macOS arm64 and
  Linux x86-64. Its normal build delegates to `src/` and builds both LotusGB
  and LotusGBA.
- `src/libretro/Makefile` builds the LotusGB libretro shared core and matching
  `.info`; it emits `.dylib` on macOS by copying the native shared-library
  output. The release workflow reuses this target.
- `make package-retroarch-macos` builds and validates the existing Universal
  arm64 + x86-64 installer. The release workflow produces a separate arm64
  core because that is the requested release target.
- `make package-retroarch-steam-deck` already cross-compiles an x86-64 Linux
  core with Zig 0.17.0 and packages it with the `.info`, license and
  instructions. The workflow calls that target as-is.
- There were no Linux arm64 or Windows DLL release jobs. These use the same
  `src/libretro/Makefile` target with a native arm64 runner or Windows MinGW
  compiler; no core source or build-system restructuring is needed.

The workflow uses GitHub-hosted [Ubuntu arm64 and macOS arm64 runners](https://docs.github.com/en/actions/reference/runners/github-hosted-runners).

## Build commands

Run these from the repository root. Build outputs should be kept outside
tracked source files (the examples use `build/release-*`).

### Native macOS arm64 and Linux x86-64 / arm64

```sh
make -C src/libretro build build_dir="$PWD/build/release-native"
```

On macOS, this creates `lotusgb_libretro.dylib`; on Linux, it creates
`lotusgb_libretro.so`. For macOS release builds, use Xcode Command Line Tools
and the workflow's arm64 / macOS 11.0 flags. Linux arm64 should be built on an
arm64 Linux host, as in the workflow.

### Windows x86-64 DLL

The GitHub workflow builds and smoke-loads the DLL on a native Windows runner
using MSYS2/MinGW. An Ubuntu development host can also cross-compile it for a
format check, but that does not replace the Windows runtime smoke test:

```sh
sudo apt-get install g++-mingw-w64-x86-64
make -C src/libretro build_dir="$PWD/build/release-windows" \
  CXX='x86_64-w64-mingw32-g++ -static -static-libgcc -static-libstdc++'
cp build/release-windows/lotusgb_libretro.so \
  build/release-windows/lotusgb_libretro.dll
```

The linker emits a Windows PE DLL; the copy gives it the expected `.dll`
extension. Validate and stage it with:

```sh
python3 tools/verify_core_binary.py --platform windows-x86_64 \
  --core build/release-windows/lotusgb_libretro.dll \
  --info build/release-windows/lotusgb_libretro.info \
  --output build/release-windows/artifact
```

For both cores on the development host, use `make build`.

### Steam Deck

Use the existing package target after installing Zig 0.17.0 at
`build/toolchains/zig-0.17.0/zig` (or set `STEAM_DECK_ZIG`):

```sh
make package-retroarch-steam-deck
```

The local package is `build/packages/LotusGB-Steam-Deck-x86_64.zip`; it contains
the core, matching `.info`, instructions, license and manifest. This target
builds the Linux x86-64 ABI used by Steam Deck and does not require a Deck to
build. The GitHub Release workflow stages the built core in the common layout
below. On Steam Deck, copy the `.so` and `.info` from the release ZIP to the
configured RetroArch core and info directories, respectively.

## Artifact contents and acceptance checks

Each platform job loads both newly built cores through the libretro API and
runs a licensed Pong ROM for 120 frames per core. It checks video callbacks
at 160×144 for LotusGB and 240×160 for LotusGBA, validates the binary format
and architecture, and checks that each `.info` declares its matching ROM
extensions. Every release ZIP contains the corresponding core,
the matching `.info`, `LICENSE`, `THIRD_PARTY_NOTICES.txt`, `manifest.json`
and `SHA256SUMS` at the archive root. After extracting any ZIP, run
`sha256sum -c SHA256SUMS` (or `shasum -a 256 -c SHA256SUMS` on macOS) from its
extracted directory to verify the core and info files. PRs run the [selected regression suites](ci-validation.md).
Main and release tags run both suites, including pinned GBIT integration.
These checks cover the tested
regressions and basic dynamic-load/frame delivery behavior. Broad game
compatibility and full device acceptance require additional testing.

Local acceptance on 2026-11-26: the macOS arm64 core built with the workflow
flags, passed `tools/verify_core_binary.py`, and loaded GB Pong for 120 frames
through `tools/smoke_libretro_core.py`; `file` identified it as a Mach-O arm64
dynamic library. Its SHA-256 was
`c9fa677dc839e580ff770da3296ff614ca934fbabc9d2573292ef25e6b29fe04`. The
full local `make build` and `make test` also passed on macOS arm64, including
the GB/CGB, libretro, GBA, netpacket probe, Mooneye protocol, homebrew checker
and PPU frame runner checks.

GitHub Actions acceptance on 2026-11-26: [PR #1's Core Binary Release run](https://github.com/jiayeli-hualien/LotusGB/actions/runs/45735338534)
passed all five platform jobs. Each loaded the target core and ran licensed
GB Pong for 120 frames; the Windows job ran on native Windows, and Steam Deck
ABI smoke ran on Ubuntu x86-64. All five artifacts were downloaded and
checked for expected files, formats, manifests, notices and SHA-256 values.
The [existing PR CI run](https://github.com/jiayeli-hualien/LotusGB/actions/runs/45735338407)
also passed, including `make test` and GBIT instruction comparisons.
Build and smoke success do not establish broad compatibility or prove loading
in RetroArch's GUI. The Steam Deck manifest explicitly keeps device
verification pending; its Ubuntu smoke test does not replace loading the
artifact on an actual Deck. The existing native and Steam Deck runtime
evidence is tracked separately in [Steam Deck checks](steam-deck-check.md) and
[macOS packaging](macos-package.md).

The macOS artifact is an arm64 development binary. It is not Developer ID
signed or notarized. The Windows binary is a MinGW-built x86-64 DLL, and this
workflow does not run Windows RetroArch. Linux arm64 depends on GitHub's
arm64-hosted Ubuntu runner. The Steam Deck target remains x86-64; ARM Linux
receives a separate native artifact.
