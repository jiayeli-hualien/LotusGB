# LotusGB

[English](README.md) | 繁體中文

**專案網站：** [jiayeli-hualien.github.io/LotusGB](https://jiayeli-hualien.github.io/LotusGB/)

小時候沒跟朋友換到的寶可夢，現在可以換了。

**LotusGB / LotusGBA** 是為遠端寶可夢連線交換與對戰設計的 RetroArch 核心。
**各自玩自己的遊戲、用自己的存檔、自己操作。**

兩位玩家各自在自己的裝置上玩，無需分享存檔、在同一台電腦雙開兩人的遊戲，
也不用回滾（rollback）。透過連接線或無線適配器，
第一至第三世代的部分版本可以跨版本交換與對戰。

LotusGB 是非官方、獨立開發的專案，與 Nintendo、Game Freak、
Creatures Inc. 或 The Pokémon Company 無關聯，亦未經其背書或贊助。
Pokémon、Game Boy 與 Game Boy Advance 為各自權利人的商標；遊戲名稱
僅用於說明相容性。本專案不包含商業遊戲檔案，請使用自己合法取得的遊戲。

## 快速開始

1. **下載：** 到
   [GitHub Releases](https://github.com/jiayeli-hualien/LotusGB/releases)
   下載你平台的 LotusGB / LotusGBA zip，雙方請使用相同 core 版本。
2. **安裝：** 在 RetroArch 用 `Load Core > Install or Restore a Core`
   選取 zip。連線前先備份存檔並在遊戲內存檔；Netplay 會讓雙方遊戲
   重新啟動。交換前雙方也請把 **Settings → Saving → SaveRAM Autosave
   Interval** 設為 **10 秒**。RetroArch 在 Netplay 連線期間會暫停 SRAM
   autosave，所以交換後請在遊戲內存檔、正常斷線，並正常關閉遊戲內容後
   再關閉 app；交換中或交換後立刻滑掉 app，可能遺失剛交換到的寶可夢，
   因為更新後的存檔在 RetroArch 寫入 `.srm` 檔之前只存在記憶體裡。10 秒
   interval 不會保護 Netplay 連線進行中的存檔，只在 autosave 啟用時
   （單機、本地連線、正常斷線後）有幫助。
3. **連線：** 透過 RetroArch Netplay 連線（LAN、Tailscale 等 VPN
   虛擬區域網路，或 RetroArch relay）。建立房間與加入連線的操作請參考
   [RetroArch 官方 Netplay 入門教學](https://docs.libretro.com/guides/netplay-getting-started/)。**使用 LotusGB/LotusGBA 時，雙方請先載入各自的 ROM 並在遊戲內存檔，再建立或加入 Netplay。** 連線建立時遊戲會重新啟動；「先建立 Netplay 再載入 ROM」尚未驗證。連線後再進入遊戲內的
   連線俱樂部 / 無線俱樂部，雙方選相同活動。GBA 無線適配器模式需
   開發版雙方在下一位玩家加入前先選 Wireless Adapter First，預設及退回裝置均為 Cable。正式版 0.4.0 切換裝置後仍須重新載入遊戲，詳見
   [GBA 連線指南](docs/gba-link-play.zh-TW.md)。

**LotusGB/LotusGBA 特別說明：**不同於一般 RetroArch Netplay 的相同遊戲內容要求，本專案支援**已驗證的跨版本寶可夢配對**，雙方可使用不同 ROM 與各自的存檔。RetroArch 官方教學僅用於建立房間與加入連線；實際支援配對及限制請以 [GB 指南](docs/gb-link-play.zh-TW.md) 與 [GBA 指南](docs/gba-link-play.zh-TW.md) 為準。

目前提供 Windows、macOS、Linux、Steam Deck 與 Android
（arm64-v8a preview）的預編譯 core。Android 請使用
[RetroArch 官方網站](https://www.retroarch.com/?page=platforms) 的 APK；
Google Play 版限制 core 安裝。Android core 使用 16 KiB page alignment。
手動 Android Netplay 檢查曾成功完成兩台 Android 裝置之間的
寶可夢紅版/藍版，以及 Android 與 Mac 之間的寶可夢綠寶石，
但當時未記錄 core 版本與網路路徑，Android 安裝流程也尚未完整驗證。
請把 Android Netplay 視為 preview，不要當成廣泛相容性宣稱。

如果你想找 GB / GBA 寶可夢線上交換、遠端連接線對戰、無線適配器交換，
或讓兩位玩家使用不同版本與各自存檔進行連線（不用同一台電腦雙開），
請先看 [GB 連線指南](docs/gb-link-play.zh-TW.md) 與
[GBA 連線指南](docs/gba-link-play.zh-TW.md)。

## 目前已驗證範圍

這裡用中文說明，不代表已驗證中文版遊戲。下表除另有註明外，驗證範圍
都是英文版遊戲；表中以中文版名標示，括號內為英文版名。日文版的已驗證
範圍見下方段落；漢化版與改版 ROM 不在已驗證範圍內。
「代表配對已驗證」表示表中列出的組合有測過，不表示每一種同版本與
跨版本配對都逐一驗證。詳細相容性紀錄見
[GB 連線指南](docs/gb-link-play.zh-TW.md) 與
[GBA 連線指南](docs/gba-link-play.zh-TW.md)。

| 世代 | 連線方式 | 遊戲 | 支援 / 驗證摘要 |
| --- | --- | --- | --- |
| Gen 1 | 連線俱樂部（Link Cable） | 紅版（Red）、藍版（Blue）、黃版（Yellow） | 紅版 ↔ 藍版 已驗證 LAN 交換與對戰，以及經東南亞 relay、實測約 100 ms ping 的 relay 交換。紅版 ↔ 黃版、藍版 ↔ 黃版、黃版 ↔ 黃版 已驗證本機交換；三組跨版本配對都以 core-v0.3.0 通過 75 ms 模擬單向延遲的本機交換測試。Relay 對戰尚未驗證。 |
| Gen 2 | 連線俱樂部（Link Cable） | 金版（Gold）、銀版（Silver）、水晶版（Crystal） | 金版 ↔ 銀版 已驗證 LAN 交換與對戰，以及 relay 交換。金版/銀版 ↔ 水晶版、水晶版 ↔ 水晶版、金版 ↔ 金版、銀版 ↔ 銀版 已驗證本機交換；三組跨版本配對都以 core-v0.3.0 通過 75 ms 模擬單向延遲的本機交換測試。 |
| Gen 1 ↔ Gen 2 | 時空膠囊（Time Capsule） | 紅版 / 藍版 / 黃版 ↔ 金版 / 銀版 / 水晶版 | 尚未驗證。 |
| Gen 3（豐緣） | Link Cable | 紅寶石 / 藍寶石（Rev 0 / Rev 1 / Rev 2）、綠寶石（Rev 0） | 藍寶石 Rev 0 ↔ 綠寶石已驗證 LAN 交換。藍寶石 Rev 1/2 與紅寶石 Rev 0/1/2 ↔ 綠寶石，每個修訂版都通過本機自動交換與存檔重新載入檢查；紅寶石 × 藍寶石九種修訂版配對也都通過相同本機檢查。代表性的綠寶石 ↔ 紅寶石/藍寶石本機交換通過 100 ms 模擬單向延遲。混合配對的 relay 連線尚未驗證。 |
| Gen 3（豐緣） | Wireless Adapter | 綠寶石 ↔ 綠寶石 | 已驗證 LAN 與 relay 交換及單打對戰，交換後也已離線重新開啟存檔確認。本機交換另通過 100 ms 模擬單向延遲。 |
| Gen 3（關都） | Wireless Adapter | 火紅（FireRed）、葉綠（LeafGreen）（Rev 0 / Rev 1） | 四種修訂版組合都通過本機交換與存檔重新載入檢查。Rev 0 兩人單打與雙打已在 Mac 開發版完成。四人 Multi Battle 不支援；Union Room 尚未驗證。 |
| Gen 3（關都 ↔ 豐緣） | Wireless Adapter，Direct Corner | 火紅 / 葉綠（Rev 0 / Rev 1）↔ 綠寶石 | 已驗證本機交換，由綠寶石建立網路連線，任一方可擔任遊戲內隊長；五種設定通過 0 ms 與 100 ms 模擬單向延遲。LAN、relay，以及由火紅/葉綠建立網路連線尚未驗證。 |
| Gen 3（關都 ↔ 豐緣） | Link Cable | 火紅 / 葉綠 ↔ 紅寶石 / 藍寶石 / 綠寶石 | 部分英文 Rev 0 配對，以及 火紅 Rev 1 ↔ 綠寶石，已通過本機交換與存檔重新載入檢查。LAN 與 relay 尚未驗證。 |

0.4.0 起，日文版與英文版相同，第一至第三世代都支援協定層級的連線。
代表組合已驗證：水晶 ↔ 金（兩個開房方向）、赤 ↔ 緑，以及綠寶石 ↔
綠寶石的連接線與無線交換（含區網與中繼）。通過核心相容性檢查的同語言組合，預期可正常連線（仍受支援世代、
卡匣版本及連線裝置限制）；若遇到不能連的，請開 issue 回報。第一、二世代跨語言連線可能損壞存檔，目前不支援；第三世代跨語言連線驗證中，目前同樣阻擋。日版對戰與部分修訂版尚未驗證，確切範圍見
[GB 指南](docs/gb-link-play.zh-TW.md)及 [GBA 指南](docs/gba-link-play.zh-TW.md)。

模擬單向延遲是本機測試條件，不等於實際 Netplay 的 ping 或往返時間保證。
表中 relay ping 是該場次的實測條件，不是保證支援的範圍或上限；未寫
ping 的 relay 場次沒有留下 ping 數值。

## 為什麼要重造輪子？

如果把兩人的遊戲都放在同一台電腦上跑，連接線通訊就能在本機完成。即使兩人
相隔很遠，也能很快開始交換。但如果 P2 遠端操作 P1 電腦上的第二個遊戲，
每次按鍵都得先傳到 P1 那邊，操作起來容易有延遲。P2 把存檔交給 P1 載入後，
也無法控制對方是否留存副本。

LotusGB 讓兩邊的按鍵都在本機處理，存檔也各自保管。代價是連接線通訊得跨越網路。
如果每傳一個位元組都要等一次網路往返，光是進入交換選單就可能等上好一陣子。

### 高延遲下的交換效率（GB）

[DoubleTeamPrefetch](docs/gb-party-block-acceleration.md) 在第一、二世代支援的交換流程中，
將部分資料整批傳送，減少網路往返次數。在模擬單向延遲 75 毫秒的第一世代無畫面測試中，
進入交換選單的時間從 **112.6 秒縮短到 19.6 秒**。實際時間因遊戲和網路狀況而異。

## 常見問題

### 朋友住得很遠，這適合遠端連線嗎？

適合，這正是主要設計目標。可透過 LAN、Tailscale 等 VPN 虛擬區域網路，
或 RetroArch relay 連線。實際結果取決於延遲、jitter、封包遺失與遊戲
配對；在假設某個組合能透過網際網路運作前，請先查看指南中的已驗證範圍。

### 雙方需要使用同一份 ROM 嗎？

不需要。支援的跨版本配對可讓每位玩家使用自己的遊戲版本與存檔，
例如紅版 ↔ 藍版、金版 ↔ 銀版、火紅 ↔ 葉綠，以及上表
已驗證範圍內的火紅/葉綠 ↔ 綠寶石。配對表與遊戲內解鎖條件
請見連線指南。

### 為什麼一般連線在 ping 較高時會卡死？

原始遊戲預期的是短距離、低延遲的連接線或無線連線，回應太晚時很快
就會放棄。LotusGB 與 LotusGBA 加入網路延遲容忍，讓遊戲內連線能
承受原本會卡死或斷線的網路延遲。

### 目前實際驗證了什麼？

請看上方「目前已驗證範圍」與指南中的表格。目前最強的延遲結果是
火紅/葉綠 ↔ 綠寶石 Direct Corner 交換，在綠寶石建立網路
連線時，通過最高 100 ms 模擬單向延遲的本機測試。該無線配對的 LAN、
relay 與 Union Room 尚未驗證。

## 狀態與限制

寶可夢水晶版在 CGB-E 上的有限單人遊玩目標已通過使用者驗收，
包含遊玩、遊戲內存檔，以及重新開啟 RetroArch 後的存檔持久化。
這是特定的可玩性檢查點，不代表與每一款 GB/GBC 遊戲完全相容，
也不代表完整硬體精確度。DMG/CGB 實作與證據見
[DMG 驗證矩陣](docs/dmg-validation.md) 與
[CGB 開發紀錄](docs/cgb-development.md)（英文）。

LotusGBA 有自動化 homebrew 遊玩覆蓋，以及有限的寶可夢綠寶石
前期相容性檢查點：已觀察到移動、遊戲內存檔/重新載入與 RTC 推進。
其影像、音訊、存檔、BIOS 啟動與 timing 覆蓋仍有限；這些結果不代表
廣泛 GBA 相容性或硬體層級精確度。詳見
[GBA 實作狀態](docs/gba-status.md)（英文）。

本專案優先考慮遊戲相容性與流暢遊玩體驗。硬體行為會指導實作，
但經過測試並記錄的相容性行為，可能刻意不同於原始硬體。此政策與
目前支援宣稱背後的證據見
[開發路線圖](docs/roadmap.md#project-objective-and-fidelity-policy)（英文）。

兩個 core 都不是 RetroAchievements 支援的 core。兩者都明確選擇不支援
成就（以 `false` 呼叫
`RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS`），因此載入任一 core 時，
RetroArch 不會解鎖 RetroAchievements。

[Headless ROM runner](docs/homebrew-check.md#interactive-rom-runner)
透過 frame stepping、joypad input、記憶體讀取與 framebuffer 擷取，
支援自動化 libretro 整合測試。Headless 整合案例使用 MIT 授權的
測試 ROM。

## 建置與檢查

支援的原生建置主機為 macOS arm64、Linux x86-64，以及透過 MSYS2 的
Windows x86-64。需求為 GNU Make、C++17 編譯器（GCC 或 Clang）與
Python 3。在 repo 根目錄執行：

```sh
make build
make test
```

`make test` 會執行 repo 的 GB 與 GBA unit、系統、libretro、framebuffer
與 runner-protocol 檢查。完整必要本機 gate（包含釘住版本的 GBIT
指令比較）、選用 ROM 檢查及其限制見
[測試流程](docs/testing.md)（英文）。建置產物包含
`build/lotusgb_libretro.so` 與 `build/lotusgba_libretro.so`；macOS
建置也會產生 `.dylib` 版本。主機相關細節見
[macOS 設定](docs/macos-development.md)（英文）。

Windows x86-64 請在 MSYS2 UCRT64 shell 中，從 repo 根目錄執行
`make build TARGET=windows-x86_64`，並安裝 GNU Make 與 UCRT64 GCC
套件。DLL 位於 `build/windows-x86_64/lotusgb_libretro.dll` 與
`build/windows-x86_64/lotusgba_libretro.dll`。完整本機測試套件
（包含 GB libretro adapter、雙程序 Netpacket 測試與 ROM runner 檢查）
請執行 `make test TARGET=windows-x86_64`；runner 檢查需要安裝
UCRT64 Python 3。若只跑 GB unit 與 GBA core 套件，執行
`make test-unit TARGET=windows-x86_64`。若只跑 GB libretro adapter
測試（VBlank presentation 與 fixed-step）：

```sh
make -C src/libretro test build_dir="$PWD/build/windows-x86_64"
```

Android arm64-v8a 請在 macOS 或 Linux 安裝 Android NDK，並將
`ANDROID_NDK_HOME` 指向它
（預設為 `~/Library/Android/sdk/ndk/30.0.16248370`），再執行
`make android-arm64`。Core 會寫入 `build/android/arm64-v8a/api-24/`，
並以 16 KiB page alignment 連結，供 16 KiB page 裝置使用。

## 文件

- [開發路線圖](docs/roadmap.md)（英文）
- [目前架構](docs/architecture.md)（英文）
- [測試流程與 ROM 政策](docs/testing.md)（英文）
- [DMG 驗證矩陣](docs/dmg-validation.md)（英文）
- [CGB 開發與驗收](docs/cgb-development.md)（英文）
- [GBA 實作與證據](docs/gba-status.md)（英文）
- [LotusGB 在 RetroArch 中的連線遊玩](docs/gb-link-play.zh-TW.md)
- [LotusGBA 在 RetroArch 中的連線遊玩](docs/gba-link-play.zh-TW.md)
- [GB 連線模型與狀態圖](docs/gb-link-model.zh-TW.md)
- [GBA 連線模型與狀態圖](docs/gba-link-model.zh-TW.md)
- [Homebrew 遊玩檢查](docs/homebrew-check.md)（英文）
- [Serial-link 設計與證據](docs/serial-link-overview.md)（英文）
- [Save-state 格式與限制](docs/save-states.md)（英文）
- [輸入與呈現行為](docs/input-latency.md)（英文）
- [文件寫作指南](docs/documentation-guide.md)（英文）
- [macOS RetroArch 打包](docs/macos-package.md)（英文）

本專案以 [MIT License](LICENSE) 授權。ROM 與其他第三方測試素材保留
各自條款；請見各素材的 README 與授權。
