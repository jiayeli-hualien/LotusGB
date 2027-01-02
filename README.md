# LotusGB

English | [繁體中文](README.zh-TW.md)

**Project website:** [jiayeli-hualien.github.io/LotusGB/en](https://jiayeli-hualien.github.io/LotusGB/en/)

The Pokémon you never got to trade as a kid — now you can.

**LotusGB and LotusGBA are RetroArch cores for remote Pokémon link play**.
**Your game. Your save. Your controls.**

Each player runs their own game on their own device. Supported Link Cable
and Wireless Adapter sessions let you trade and
battle across supported versions in Generations 1–3 without sharing save
files, running both players' games on one computer, or using rollback.

LotusGB is an unofficial, independent project. It is not affiliated with,
endorsed by, or sponsored by Nintendo, Game Freak, Creatures Inc., or
The Pokémon Company. Pokémon, Game Boy, and Game Boy Advance are trademarks
of their respective owners; game titles are referenced only to describe
compatibility. No commercial game files are included; use your own legally obtained
games.

## Quick start

1. **Download** the LotusGB / LotusGBA zip for your platform from
   [GitHub Releases](https://github.com/jiayeli-hualien/LotusGB/releases).
   Both players should use the same core version.
2. **Install** it in RetroArch with `Load Core > Install or Restore a Core`
   and select the zip. Back up your save, then save in-game before
   connecting; Netplay restarts both games. Also set
   **Settings → Saving → SaveRAM Autosave Interval** to **10 seconds** on
   both sides before trading. RetroArch pauses SRAM autosave while Netplay
   is connected, so after a trade, save in-game, disconnect normally, and
   close the content cleanly before closing the app; killing the app during
   or right after a trade can lose the traded Pokémon, because the updated
   save is only in memory until RetroArch writes the `.srm` file. The
   10-second interval does not protect saves during an active Netplay
   session; it only helps when autosave is enabled.
3. **Connect** through RetroArch Netplay — LAN, a VPN-based virtual LAN
   such as Tailscale, or the RetroArch relay. For RetroArch hosting and joining
   steps, see the [official Netplay getting-started guide](https://docs.libretro.com/guides/netplay-getting-started/). **For LotusGB/LotusGBA, both players should first load their own ROM and save in-game, then host or join Netplay.** The game restarts when the connection is established. Starting Netplay before loading a ROM has not been verified for these cores. After connecting, enter the
   in-game Cable Club or Wireless Club and choose the same activity on
   both sides. For GBA Wireless Adapter play, both players should select Wireless Adapter First in development builds before the next peer joins. Cable is the default and fallback. Released 0.4.0 requires both players
   to reload content after changing device; see the [GBA link play guide](docs/gba-link-play.md).

**LotusGB/LotusGBA exception:** Unlike ordinary RetroArch Netplay, verified supported Pokémon cross-version pairs can connect using different ROMs and separate saves. The official guide explains RetroArch's hosting/joining controls; use the [GB](docs/gb-link-play.md) and [GBA](docs/gba-link-play.md) guides for supported pairs and limitations.

Prebuilt cores are available for Windows, macOS, Linux, Steam Deck, and
Android (arm64-v8a preview). On Android, use the RetroArch APK from the
[official RetroArch website](https://www.retroarch.com/?page=platforms);
the Google Play build restricts core installation. The Android cores use
16 KiB page alignment. Manual Android Netplay checks have succeeded for
Pokémon Red/Blue between two Android devices and for Pokémon Emerald
between Android and Mac, but the core version and network path were not
recorded, and the Android install flow has not yet been verified end to
end. Treat Android Netplay as a preview, not a broad compatibility claim.

If you are looking for online Game Boy or Game Boy Advance Pokémon trading,
remote Link Cable play, Wireless Adapter trades, or a way for two players
to use different game versions and separate saves without running two
instances on the same computer, start with the
[GB link play guide](docs/gb-link-play.md) and the
[GBA link play guide](docs/gba-link-play.md).

## What works now

The tables in the [GB guide](docs/gb-link-play.md) and
[GBA guide](docs/gba-link-play.md) are the detailed compatibility record.
The summary below covers English games unless stated otherwise.
“Representative pairs verified” means the listed combinations were
tested; it does not mean every possible same-version and cross-version
pair was individually verified.

| Generation | Link mode | Games | Support / verification summary |
| --- | --- | --- | --- |
| Gen 1 | Cable Club (Link Cable) | Red, Blue, Yellow | Red ↔ Blue LAN trade and battle, plus relay trade observed at around 100 ms ping through a Southeast Asia relay. Red ↔ Yellow, Blue ↔ Yellow, and Yellow ↔ Yellow local trades verified; all three cross-version pairs passed local trade tests at 75 ms simulated one-way delay with core-v0.3.0. Relay battle unverified. |
| Gen 2 | Cable Club (Link Cable) | Gold, Silver, Crystal | Gold ↔ Silver LAN trade and battle, plus relay trade. Gold/Silver ↔ Crystal, Crystal ↔ Crystal, Gold ↔ Gold, and Silver ↔ Silver local trades verified; all three cross-version pairs passed local trade tests at 75 ms simulated one-way delay with core-v0.3.0. |
| Gen 1 ↔ Gen 2 | Time Capsule | Red / Blue / Yellow ↔ Gold / Silver / Crystal | Not yet verified. |
| Gen 3 (Hoenn) | Link Cable | Ruby / Sapphire (Rev 0 / Rev 1 / Rev 2), Emerald (Rev 0) | Sapphire Rev 0 ↔ Emerald LAN trade verified. Sapphire Rev 1/2 and Ruby Rev 0/1/2 ↔ Emerald passed local automated trades with save reload checks for each revision; all nine Ruby × Sapphire revision pairs passed the same local checks. Representative Emerald ↔ Ruby/Sapphire local trades passed at 100 ms simulated one-way delay. Mixed-pair relay play remains unverified. |
| Gen 3 (Hoenn) | Wireless Adapter | Emerald ↔ Emerald | LAN and relay trades and single battles verified, with saves reopened offline after trades. Local trade also passed at 100 ms simulated one-way delay. |
| Gen 3 (Kanto) | Wireless Adapter | FireRed, LeafGreen (Rev 0 / Rev 1) | All four revision combinations passed local trades with save reload checks. Rev 0 two-player Single and Double Battles completed on a Mac development build. Four-player Multi Battle is unsupported; Union Room remains unverified. |
| Gen 3 (Kanto ↔ Hoenn) | Wireless Adapter, Direct Corner | FireRed / LeafGreen (Rev 0 / Rev 1) ↔ Emerald | Local trades verified with Emerald hosting the network session and either player leading in-game; five setups passed at 0 ms and 100 ms simulated one-way delay. LAN, relay, and FireRed/LeafGreen as network host remain unverified. |
| Gen 3 (Kanto ↔ Hoenn) | Link Cable | FireRed / LeafGreen ↔ Ruby / Sapphire / Emerald | Selected English Rev 0 pairs, plus FireRed Rev 1 ↔ Emerald, passed local trades with save reload checks. LAN and relay play remain unverified. |

Since 0.4.0, Japanese games are supported at the protocol level across
Generations 1–3, the same as English games. Representative Japanese pairs
are verified — Crystal ↔ Gold in both host directions, Red ↔ Green, and
Emerald ↔ Emerald over Link Cable and Wireless Adapter, including LAN and
relay trades. Same-language pairs that pass the core compatibility checks are
expected to connect normally, within the supported generations,
cartridge revisions and link devices; if one does not, please open an
issue. Cross-language pairs in Generations 1–2 can corrupt save data and are
not supported; Generation 3 cross-language play is still being
validated and stays blocked for now. Japanese battles and some
revisions are not yet verified; see the [GB guide](docs/gb-link-play.md)
and [GBA guide](docs/gba-link-play.md) for the exact scope.

Simulated one-way delay is a local test condition. It is not a ping or
round-trip-time guarantee for real Netplay. Relay ping values above are
observed session conditions, not a guaranteed supported range or limit;
relay sessions without a ping value did not record one.

## Why reinvent the wheel?

Running both games on one computer keeps the link cable local, so trades
can start quickly even when the players live far apart. But if Player 2
controls the host's second game remotely, every button press has to reach
the host first. Loading Player 2's save there also gives the host a copy
they can keep.

With LotusGB, both players' devices handle input locally and each player
keeps their own save. The trade-off is that the link cable now crosses
the network. Waiting for a round trip for every byte can turn opening
the trade menu into a long wait.

### Trading over high-latency connections (GB)

[DoubleTeamPrefetch](docs/gb-party-block-acceleration.md)
sends data in blocks to reduce round trips during supported Gen 1 and 2 trades. In a
headless Gen 1 test with 75 ms of simulated one-way delay, the trade
menu opened in **19.6 seconds instead of 112.6**. Actual times vary by
game and connection.

## FAQ

### My friend lives far away. Is this for remote play?

Yes — that is the main design goal. Connect through LAN, a VPN-based
virtual LAN such as Tailscale, or the RetroArch relay. Actual results
depend on latency, jitter, packet loss, and the game pairing; check the verified
scope in the guides before assuming a particular combination works over
the internet.

### Do both players need the same ROM?

No. Supported cross-version pairs let each player use their own game
version and save — for example Red ↔ Blue, Gold ↔ Silver,
FireRed ↔ LeafGreen, and FireRed/LeafGreen ↔ Emerald within the verified
scope above. Check the pairing tables and in-game unlock requirements in
the guides.

### Why does ordinary link play freeze at higher ping?

The original games expect a short, low-latency cable or wireless link and
give up quickly when responses arrive late. LotusGB and LotusGBA add
network-aware tolerance so the in-game link session can survive network
delay that would otherwise freeze or drop the connection.

### What has actually been verified?

See **What works now** above and the guide tables. The strongest current
delay result is FireRed/LeafGreen ↔ Emerald Direct Corner trade passing
local tests at up to 100 ms of simulated one-way delay with Emerald as
the network host. LAN, relay, and Union Room are not yet verified for
that wireless pairing.

## Status and limits

The bounded single-player target for Pokémon Crystal on CGB-E has passed
user acceptance, including gameplay, in-game saving, and save persistence
after reopening RetroArch. This is a specific playability checkpoint, not
a claim of complete compatibility with every GB/GBC game or full hardware
accuracy. DMG/CGB implementation and evidence are in the
[DMG validation matrix](docs/dmg-validation.md) and
[CGB development record](docs/cgb-development.md).

LotusGBA has automated homebrew gameplay coverage and a bounded Pokémon
Emerald early-game compatibility checkpoint: movement, in-game
save/reload, and RTC advancement have been observed. Its video, audio,
save, BIOS startup, and timing coverage remain bounded; these results do
not establish broad GBA compatibility or hardware-level fidelity. See the
[GBA implementation status](docs/gba-status.md).

The project prioritizes game compatibility and a smooth play experience.
Hardware behavior guides the implementation, but a tested, documented
compatibility behavior may intentionally differ from the original
hardware. See the
[development roadmap](docs/roadmap.md#project-objective-and-fidelity-policy)
for this policy and the evidence behind current support claims.

Neither core is a RetroAchievements-supported core. Both explicitly opt
out of achievement support
(`RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS` with `false`), so RetroArch
will not unlock RetroAchievements while either core is loaded.

The [headless ROM runner](docs/homebrew-check.md#interactive-rom-runner)
supports automated libretro integration testing through frame stepping,
joypad input, memory reads, and framebuffer capture. Headless integration
cases use MIT-licensed test ROMs.

## Build and checks

Supported native build hosts are macOS arm64, Linux x86-64, and Windows
x86-64 through MSYS2. Requirements are GNU Make, a C++17 compiler (GCC or
Clang), and Python 3. From the repository root:

```sh
make build
make test
```

`make test` runs the repository's GB and GBA unit, system, libretro,
framebuffer, and runner-protocol checks. The full required local gate
(including the pinned GBIT instruction comparison), optional ROM checks,
and their limits are described in the
[testing workflow](docs/testing.md). Build outputs include
`build/lotusgb_libretro.so` and `build/lotusgba_libretro.so`; macOS
builds also produce `.dylib` variants. See the
[macOS setup](docs/macos-development.md) for host-specific details.

For Windows x86-64, run `make build TARGET=windows-x86_64` from the repo
root in an MSYS2 UCRT64 shell with GNU Make and the UCRT64 GCC package
installed. The DLLs are `build/windows-x86_64/lotusgb_libretro.dll` and
`build/windows-x86_64/lotusgba_libretro.dll`. Use
`make test TARGET=windows-x86_64` for the full local suite, including the
GB libretro adapter, two-process Netpacket tests, and ROM runner checks.
Install UCRT64 Python 3 for the runner checks. For just the GB unit and
GBA core suites, use `make test-unit TARGET=windows-x86_64`. To run just
the GB libretro adapter tests (VBlank presentation and fixed-step):

```sh
make -C src/libretro test build_dir="$PWD/build/windows-x86_64"
```

For Android arm64-v8a on macOS or Linux, install the Android NDK and point
`ANDROID_NDK_HOME` at it (defaults to
`~/Library/Android/sdk/ndk/30.0.16248370`), then run
`make android-arm64`. The cores are written to
`build/android/arm64-v8a/api-24/` and are linked with 16 KiB page
alignment for 16 KiB-page devices.

## Documentation

- [Development roadmap](docs/roadmap.md)
- [Current architecture](docs/architecture.md)
- [Testing workflow and ROM policy](docs/testing.md)
- [DMG validation matrix](docs/dmg-validation.md)
- [CGB development and acceptance](docs/cgb-development.md)
- [GBA implementation and evidence](docs/gba-status.md)
- [LotusGB link play in RetroArch](docs/gb-link-play.md)
- [LotusGBA link play in RetroArch](docs/gba-link-play.md)
- [GB link model and diagrams](docs/gb-link-model.md)
- [GBA link model and diagrams](docs/gba-link-model.md)
- [Homebrew gameplay checks](docs/homebrew-check.md)
- [Serial-link design and evidence](docs/serial-link-overview.md)
- [Save-state format and limits](docs/save-states.md)
- [Input and presentation behavior](docs/input-latency.md)
- [Documentation writing guide](docs/documentation-guide.md)
- [macOS RetroArch packaging](docs/macos-package.md)

This project is licensed under the [MIT License](LICENSE). ROMs and other
third-party test assets retain their own terms; see each asset's README
and license.
