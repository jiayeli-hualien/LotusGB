# LotusGB 網路連線指南（RetroArch）

繁體中文 | [English](gb-link-play.md)

LotusGB 讓兩位玩家各自使用自己的 ROM 與存檔，透過 RetroArch Netplay 交換與對戰。
目前正式驗證清單以英文版寶可夢為主。相容的跨版本組合可以使用不同 ROM。
雙方須使用相同 LotusGB 核心版本，
v7 開發版協定與舊版不相容。請使用同一語言的遊戲，日英混連可能損壞遊戲資料。
日文版仍在實驗中，已完成的窄範圍測試見下方紀錄。

GBC 紅外線（神秘禮物）不支援網路連線，交換與對戰請走連接線模式。

**存檔與安全：**LotusGB 不會傳送整份存檔；交換時遊戲傳送本次交易所需的
寶可夢資料，兩端各自更新自己的存檔。連線前請先備份存檔，只與信任的玩家連線。
存檔語言必須與 ROM 一致（例如日文存檔配英文 ROM 會損壞或花屏）。

交換前雙方請把 **Settings → Saving → SaveRAM Autosave Interval** 設為
**10 秒**。否則 RetroArch 會把電池存檔留在記憶體裡，只在正常關閉時才寫入
`.srm` 檔。注意 RetroArch 在 Netplay 連線期間會暫停 SRAM autosave，正常
斷線後才恢復，所以交換後請在遊戲內存檔、正常斷線，並正常關閉遊戲內容後
再關閉 app；存檔寫入磁碟前當機或滑掉 app，可能遺失剛交換到的寶可夢。
10 秒 interval 不會保護 Netplay 連線進行中的存檔，只在 autosave 啟用時
（單機、本地連線、正常斷線後）有幫助。
若只想讓這個設定套用到 LotusGB，可在載入遊戲後改好 interval，再用
**Quick Menu → Overrides → Save Core Overrides** 存成 core override
（或在 `config/LotusGB/LotusGB.cfg` 加上 `autosave_interval = "10"`），
之後重新載入遊戲內容。

## 手動安裝

1. 把 core 檔（Windows `.dll`／Linux `.so`／macOS `.dylib`）放進 RetroArch 的
   `cores` 資料夾，`.info` 檔放進 `info` 資料夾。
2. **載入核心（Load Core）**選 LotusGB；清單裡找不到就用瀏覽檔案直接選 core 檔。
3. 確認存檔位置：**設定 → 目錄（Directories）**看 Save Files 路徑；
   `.srm` 檔名通常需與 ROM 檔名對應，放在 RetroArch 設定的 Save Files
   目錄（不一定是預設的 saves 資料夾）。

## 硬體型號（選用）

core option `lotusgb_model` 可選硬體型號：`auto`（預設）、`dmg`、`cgb`。
core options 要載入遊戲後才會出現，但改型號要關閉遊戲並重新載入才生效：
先開遊戲、改 option、關閉遊戲、再重新開啟。

`auto` 是安全預設。想玩 DMG 遊戲的原始畫面時選 `dmg`，例如黃版用黑白畫面
而不是 CGB 加強色彩。純 GBC 遊戲在 `dmg` 模式可能無法運行，請維持
`auto` 或 `cgb`。

## 開始連線

1. **先開啟自己的 ROM。**走到寶可夢中心並在遊戲中存檔，再進行連線。
   雙方各開自己的 ROM，版本可以不同。
2. **同一區域網路（LAN）：**一方直接開 Netplay 房，另一方用主機的 LAN IP 加入，
   不使用中繼伺服器。
3. **使用中繼伺服器（relay）：**開房者在 Netplay 設定啟用 **Use Relay Server**
   並選擇中繼伺服器後開房。加入方不必啟用中繼選項，而是重新整理 Netplay
   大廳的房間清單，選擇開房者的房間加入。加入方的 ROM 必須先掃描進播放清單
   （playlist），RetroArch 才能在從大廳加入時找到遊戲內容。
4. **連線建立時遊戲會重新啟動一次，這是正常現象：**遊戲會回到你的存檔位置。
   這就是連線前要先在寶可夢中心存檔的原因。
5. RetroArch 顯示已連線不代表遊戲內連線完成。初代（紅／藍／黃）請前往
   寶可夢中心右側的 Cable Club 櫃檯；第二世代（金／銀／水晶）請前往二樓。
   雙方選擇相同的交換或對戰活動。
6. 正常結束活動並各自在遊戲中存檔，再正常關閉遊戲或 RetroArch。
   交換後分別離線重開兩份存檔，確認結果已保存。

## 哪些遊戲可以連線？

以下為英文版的實際 Netplay 紀錄。區網測試使用兩台 Windows 電腦。
「—」表示尚無驗證結果，未列出的組合也不保證可用。

| 遊戲配對 | 區網直連（LAN） | 中繼伺服器（Relay） |
| --- | --- | --- |
| 紅 ↔ 藍 | 交換、對戰 | 交換（東南亞中繼） |
| 金 ↔ 銀 | 交換、對戰 | 交換 |

兩組中繼交換都已確認交換後的存檔。紅／藍本機交換後，完全關閉再啟動遊戲也確認了交換結果。
初代中繼對戰、中繼交換後重新啟動遊戲，以及其他未列出的實際 Netplay 配對仍待驗證。

### 本機自動化交換測試

| 遊戲配對 | 已通過的模擬單向延遲 |
| --- | --- |
| 紅 ↔ 藍 | 75 ms |
| 紅 ↔ 黃 | 50 ms、75 ms |
| 藍 ↔ 黃 | 75 ms |
| 金 ↔ 銀 | 50 ms、75 ms |
| 金 ↔ 水晶 | 50 ms、75 ms |
| 銀 ↔ 水晶 | 75 ms |
| 水晶 ↔ 水晶 | 50 ms、75 ms |

使用 core-v0.3.0 時，上表六組第一、二世代跨版本配對都通過
75 ms 模擬單向延遲的本機交換測試；每組只測一種 host／guest 分配，
反向分配不在該輪範圍內。以上測試以 headless 模式模擬幀延遲，
隊伍檢查均通過。這些數字不代表實際 Netplay 的 ping 上限。
紅／黃的延遲測試需要 core-v0.1.6 或更新版本。

### 日文版與 v7 開發版

2026-12-27 至 12-29，較早版本的 headless 測試曾完成日版赤 Rev 1 ↔ 綠、
金 ↔ 金、水晶 ↔ 水晶及水晶擔任主機的金 ↔ 水晶交換，雙端存檔校驗與冷開通過。
這些窄範圍結果早於 v7。日版藍、黃、銀、其他修訂版、對戰及實際 LAN／Relay
仍未完成驗收，日版尚未列入正式驗證清單。

v7 開發版在 macOS 以零新增延遲通過英文紅藍、金銀各一組 headless 交換與雙端冷開。
候選版仍須補驗延遲、日版及實際前端。詳見[連線模型](gb-link-model.zh-TW.md)。

## 已知限制

- **連線時請勿使用加速（fast-forward）。**連線前開了加速，連上後可能無法解除；
  發生時斷線後重啟 RetroArch 再連。
- 離開交換廳時偶爾會出現錯誤訊息。已觀察到的案例中，交換結果仍有保存。
  建議雙方離線重開遊戲確認。
- 斷線後同一場次不能直接續連：雙方都要重啟遊戲內容與 Netplay 房間再試。
- 從 Netplay 啟動至停止，雙方皆無法即時存檔或讀檔（save state）。連線模式不提供倒帶與 run-ahead。

回報問題時請提供 core 與 RetroArch 版本、LAN 或 relay、進行到的步驟及雙端 log；
請勿附上 ROM 或存檔。

**技術資料：**[GB 連線模型與狀態圖](gb-link-model.zh-TW.md) · [序列硬體概要（英文）](serial-link-overview.md) ·
[RetroArch Netplay 指南](https://docs.libretro.com/guides/netplay-getting-started/)
