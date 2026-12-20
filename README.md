# LotusGB

Play Game Boy and Game Boy Color games in RetroArch with **LotusGB**. It also
supports link play between two systems over a network. The project includes
**LotusGBA**, a Game Boy Advance core.

The project prioritizes game compatibility and a smooth play experience.
Hardware behavior guides the implementation, but a tested, documented
compatibility behavior may intentionally differ from the original hardware.
See the [development roadmap](docs/roadmap.md#project-objective-and-fidelity-policy)
for this policy and the evidence behind current support claims.

Neither core is a RetroAchievements-supported core. Both explicitly opt out
of achievement support (`RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS` with
`false`), so RetroArch will not unlock RetroAchievements while either core
is loaded.

## Status

The bounded single-player target for Pokémon Crystal on CGB-E has passed user
acceptance, including gameplay, in-game saving, and save persistence after
reopening RetroArch. This is a specific playability checkpoint, not a claim of
complete compatibility with every GB/GBC game or full hardware accuracy.
DMG/CGB implementation and evidence are in the
[DMG validation matrix](docs/dmg-validation.md) and
[CGB development record](docs/cgb-development.md).

LotusGBA has automated homebrew gameplay coverage and a bounded Pokémon
Emerald early-game compatibility checkpoint: movement, in-game save/reload,
and RTC advancement have been observed. Its video, audio, save, BIOS startup and timing
coverage remain bounded; these results do not establish broad GBA compatibility
or hardware-level fidelity. See the [GBA implementation status](docs/gba-status.md).

LotusGBA supports network play in English Pokémon Emerald with the Wireless
Adapter or Link Cable. Link Cable also supports selected pairings with English
Pokémon Ruby and Sapphire. A local two-process test also verified a Link Cable
trade between English FireRed and LeafGreen (both Rev 0) and confirmed both
saves after restarting. See the
[LotusGBA link play guide](docs/gba-link-play.md) for device selection,
compatibility, save precautions and connection steps.

The LotusGB libretro core sends ordered link data through RetroArch Netpacket. Pokémon
Red/Blue LAN trade and battle checks have completed in reported setups, though
these bounded results do not guarantee every game, session, or network will
stay in sync. Synthetic tests also check shared battle RNG and long ordered
data streams with synthetic fixtures. See the
[serial-link design and evidence](docs/serial-link-overview.md) for results and limits.
Public checks use licensed homebrew and original fixtures. No proprietary
game ROMs, game-derived saves, or captures are included.
The [headless ROM runner](docs/homebrew-check.md#interactive-rom-runner) supports automated libretro integration
testing through frame stepping, joypad input, memory reads, and framebuffer
capture. Public headless integration cases use MIT-licensed test ROMs.

## Download and install

Prebuilt cores for Windows, macOS, Linux, Steam Deck and Android (arm64-v8a
preview) are on the
[GitHub Releases page](https://github.com/jiayeli-hualien/LotusGB/releases).
Download the zip for your platform. On desktop, in RetroArch use
**Load Core > Install or Restore a Core** and select the zip.

On Android, use the RetroArch APK from the
[official RetroArch website](https://www.retroarch.com/?page=platforms);
the Google Play build restricts core installation. The Android cores are a
preview for arm64-v8a devices with 16 KiB page alignment. The install flow
above has not yet been verified end to end on Android, and on-device Netplay
verification is still in progress.

## Build and checks

Requirements: GNU Make, a C++17 compiler (GCC or Clang), Python 3, and the
pinned GBIT checkout in the sibling `../gbit` directory. From the repository
root:

```sh
make build
make test
```

`make test` runs the repository's CPU, hardware, system, libretro, framebuffer,
homebrew and GBA checks. The CI-equivalent commands, optional ROM checks and
their limits are described in the [testing workflow](docs/testing.md). Build
outputs include `build/lotusgb_libretro.so` and `build/lotusgba_libretro.so`;
macOS builds also produce `.dylib` variants. See the
[macOS setup](docs/macos-development.md) for host-specific details.

For Windows x86-64, run `make build TARGET=windows-x86_64` from the repo root
in an MSYS2 UCRT64 shell with GNU Make and the UCRT64 GCC package installed.
The DLLs are `build/windows-x86_64/lotusgb_libretro.dll` and
`build/windows-x86_64/lotusgba_libretro.dll`.
Use `make test TARGET=windows-x86_64` for the full local suite, including
the GB libretro adapter, two-process Netpacket tests and ROM runner checks.
Install UCRT64 Python 3 for the runner checks. For just the GB unit and GBA
core suites, use `make test-unit TARGET=windows-x86_64`. To run just the GB
libretro integration tests:

```sh
make -C src/libretro test build_dir="$PWD/build/windows-x86_64"
```

For Android arm64-v8a, install the Android NDK and point `ANDROID_NDK_HOME`
at it (defaults to `~/Library/Android/sdk/ndk/30.0.16248370`), then run
`make android-arm64`. The cores are written to
`build/android/arm64-v8a/api-24/` and are linked with 16 KiB page alignment
for 16 KiB-page devices.

## Documentation

- [Development roadmap](docs/roadmap.md)
- [Current architecture](docs/architecture.md)
- [Testing workflow and ROM policy](docs/testing.md)
- [DMG validation matrix](docs/dmg-validation.md)
- [CGB development and acceptance](docs/cgb-development.md)
- [GBA implementation and evidence](docs/gba-status.md)
- [LotusGB link play in RetroArch](docs/gb-link-play.md)
- [LotusGBA link play in RetroArch](docs/gba-link-play.md)
- [Homebrew gameplay checks](docs/homebrew-check.md)
- [Serial-link design and evidence](docs/serial-link-overview.md)
- [Save-state format and limits](docs/save-states.md)
- [Input and presentation behavior](docs/input-latency.md)
- [Documentation writing guide](docs/documentation-guide.md)
- [macOS RetroArch packaging](docs/macos-package.md)

This project is licensed under the [MIT License](LICENSE). ROMs and other
third-party test assets retain their own terms; see each asset's README and
license. LotusGB is an unofficial, independently developed project; game
titles are referenced only to describe compatibility testing. No commercial
game files are included.
