# LotusGB 網路連線指南（RetroArch）

繁體中文 | [English](gb-link-play.md)

LotusGB 支援兩位玩家各自帶著自己的存檔，透過 RetroArch Netplay 連線交換與對戰。
**雙方不需要使用相同的 ROM：**支援跨版本組合，各配對分別在區網、中繼或
本機延遲模擬下驗證，詳見下方支援範圍。這和一般 RetroArch Netplay 要求
雙方內容相同不同。主要針對 GB／GBC 原版
《寶可夢》系列驗證，目前驗證使用英文版 ROM。雙方必須使用相同版本的
LotusGB core，建議使用 core-v0.1.6 或更新版本（包含 DMG external-clock
offer 修正）。

## 支援範圍（依已記錄的驗證場次）

- **LAN 直連（Windows 對 Windows 已驗證）：**紅／藍交換與對戰、黃版交換、
  金／銀交換與對戰。
- **中繼伺服器（relay）：**金／銀交換、紅／藍交換（東南亞 relay）已完成，
  交換後存檔確認保存。
- **單機延遲模擬（headless，單向延遲）：**紅／黃、金／銀、水晶／水晶、
  金／水晶在 50ms 與 75ms 單向延遲交換通過；銀／水晶已驗證 75ms。
  這些場次的隊伍與存檔斷言正確。這是 headless frame-delay 模型，
  不等同真實 Netplay ping 上限。紅／黃延遲結果需要 core-v0.1.6 或更新版本。
- **存檔持久化：**紅／藍本機交換後冷重開已驗證，交換結果有保存。
- **尚未驗證：**初代（紅／藍／黃）relay 對戰、relay 交換後冷重開、
  其他遊戲與語言版本（含日文綠版）。沒寫在這裡的組合不保證能運作。

GBC 紅外線（神秘禮物）不支援網路連線，交換與對戰請走連接線模式。

**存檔與安全：**LotusGB 不會傳送整份存檔；交換時遊戲傳送本次交易所需的
寶可夢資料，兩端各自更新自己的存檔。連線前請先備份存檔，只與信任的玩家連線。
存檔語言必須與 ROM 一致（例如日文存檔配英文 ROM 會損壞或花屏）。

## 安裝（手動，官方核心庫上架前）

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

## 已知限制

- **連線時請勿使用加速（fast-forward）。**連線前開了加速，連上後可能無法解除；
  發生時斷線後重啟 RetroArch 再連。
- 離開交換廳時偶爾會出現錯誤訊息。已觀察到的案例中，交換結果仍有保存。
  建議雙方離線重開遊戲確認。
- 斷線後同一場次不能直接續連：雙方都要重啟遊戲內容與 Netplay 房間再試。
- 連線模式不提供即時存檔（save state）、倒帶與 run-ahead。

回報問題時請提供 core 與 RetroArch 版本、LAN 或 relay、進行到的步驟及雙端 log；
請勿附上 ROM 或存檔。

**技術資料：**[Serial link overview](serial-link-overview.md) ·
[RetroArch Netplay 指南](https://docs.libretro.com/guides/netplay-getting-started/)
