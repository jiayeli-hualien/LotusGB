# LotusGBA 網路連線指南（RetroArch）

[繁體中文](gba-link-play.zh-TW.md) | [English](gba-link-play.md)

一般交換請保留預設的 **Link Cable**，連上 Netplay 後進入 **Cable Club**。升級可能保留舊設定，請確認雙方選用相同裝置。

雙方須使用同一語言的遊戲並選擇相同裝置。已辨識的日英版紅寶石、藍寶石、
綠寶石、火紅、葉綠都可選 Link Cable；Wireless Adapter 僅適用綠寶石、火紅、葉綠。
日文版無須額外核心選項，但仍需備份存檔，尚未列入正式驗證清單。LotusGBA
因驗證覆蓋不足而阻擋日英跨語言配對。

跨地區交換時，火紅／葉綠需取得全國圖鑑並修好[錦輝](https://wiki.52poke.com/zh-hant/%E9%8C%A6%E8%BC%9D)（Celio）的網路機器。綠寶石需進入名人堂並取得全國圖鑑。

## 開始連線

1. 連線後遊戲會重新啟動，**雙方請先在遊戲內存檔**。
2. 雙方使用相同版本的 LotusGBA，依下表核對遊戲版本與開房角色。只與信任的玩家連線。Netplay 可能改變存檔路徑，請確認位置並備份。
3. 同一區域網路（LAN）可直接開房、加入。若使用中繼，只有開房者需先啟用 **Use Relay Server**。
4. 雙方在遊戲內選擇相同活動。結束後正常離場、各自存檔並關閉遊戲。交換後分別離線重開，確認隊伍。

交換時不會傳送整份存檔，雙方各自更新存檔。

交換前雙方請把 **Settings → Saving → SaveRAM Autosave Interval** 設為
**10 秒**。否則 RetroArch 會把電池存檔留在記憶體裡，只在正常關閉時才寫入
`.srm` 檔。注意 RetroArch 在 Netplay 連線期間會暫停 SRAM autosave，正常
斷線後才恢復，所以交換後請在遊戲內存檔、正常斷線，並正常關閉遊戲內容後
再關閉 app；存檔寫入磁碟前當機或滑掉 app，可能遺失剛交換到的寶可夢。
10 秒 interval 不會保護 Netplay 連線進行中的存檔，只在 autosave 啟用時
（單機、本地連線、正常斷線後）有幫助。
若只想讓這個設定套用到 LotusGBA，可在載入遊戲後改好 interval，再用
**Quick Menu → Overrides → Save Core Overrides** 存成 core override
（或在 `config/LotusGBA/LotusGBA.cfg` 加上 `autosave_interval = "10"`），
之後重新載入遊戲內容。

## 原房重連（Link Cable 和 Wireless Adapter）

**core-v0.1.12 尚未包含原房重連修正。** 使用此版本時，若客端斷線，請主機關閉房間後重新開房。

目前包含 [PR #29](https://github.com/jiayeli-hualien/LotusGB/pull/29) 的重連行為，客端可重新加入仍開著的原房間。**重新加入會讓雙方遊戲重新啟動，未存檔的進度會遺失。** 請各自讀取存檔，重新開始交換或對戰。

## 無線通訊（Wireless Adapter）

如果使用 Link Cable 建立連線時反覆斷線，且雙方遊戲都支援無線通訊，可以改用 **Wireless Adapter**。雙方都要切換裝置並重新載入遊戲，再建立新連線。

雙方在 **快速選單 → 核心選項 → Link device** 選 **Wireless Adapter Only**（部分前端顯示 **Wireless Adapter**），關閉並重新載入遊戲。回到 Cable Club 前請雙方切回 **Link Cable** 並重新載入。
重新載入後，請確認雙方的 **Link device** 選項一致，再建立或加入 Netplay。Reset 遊戲或只重開 Netplay 房間不會套用裝置變更。若 Startup 握手失敗，請核對雙方裝置、關閉並重新載入兩邊遊戲，再重新連線。核心偵測到裝置不一致或 Startup 逾時時，會在前端畫面顯示提示。



英文版火紅、葉綠請到無線俱樂部的 **Direct Corner → Trade Center**，一人選 **Become Leader**，另一人選 **Join Group**。綠寶石選 **Join Group** 後，還要在名單中選取隊長，再按一次 **A**。

使用 **core-v0.1.12** Linux 正式版在本機測試時，英文版火紅與葉綠的 Rev 0、Rev 1 四種配對都完成了無線交換，雙方重開遊戲後也確認了隊伍。

Mac 開發版另測了上述四種配對，每組分別由火紅和葉綠擔任傳輸主機，八次交換與雙端重開讀檔都通過。

火紅與葉綠均為 Rev 0 時，Mac 開發版也完成了兩人單打、兩人雙打及正常離場。**雙打（Double Battle）**由兩位玩家各操控兩隻寶可夢。目前只支援兩人連線，不支援四人 **Multi Battle**。Union Room 尚未驗證。

**綠寶石與火紅或葉綠交換時，已驗證的配置是由綠寶石擔任傳輸主機，遊戲內則任一方都可擔任隊長。** 尚未驗證由火紅或葉綠擔任跨版傳輸主機。

Mac 本機雙程序測試使用 core-v0.1.12 原始碼編譯的核心。火紅、葉綠各兩個版次分別擔任隊長，另測綠寶石擔任隊長、火紅 Rev 1 加入。五組各測 0 和 100 毫秒模擬單向延遲，10 次交換及雙端重開讀檔均通過。測試使用已符合跨版交換條件的存檔副本，未驗證 LAN 或中繼。

使用無線模式連接 RetroArch Netplay 時，曾有一端凍結的回報，原因尚未確認。

## 哪些遊戲可以連線？

下表列出英文版遊戲的測試結果，綠寶石皆為初版（Rev 0）。請依表中的角色開房或加入。

| 開房者 | 加入者 | 連線裝置 | 測試結果 |
| --- | --- | --- | --- |
| 綠寶石 | 綠寶石 | Wireless Adapter | LAN 和中繼都曾完成交換與單打。交換後雙方各自離線重開存檔，確認結果已保存。 |
| 綠寶石 | 綠寶石 | Link Cable | LAN 交換成功。部分中繼場次曾斷線。 |
| 藍寶石 Rev 0 | 綠寶石 | Link Cable | 在 RetroArch 完成一場 LAN 交換，另以測試程式重開兩份存檔，確認交換結果。 |
| 藍寶石 Rev 1 或 2 | 綠寶石 | Link Cable | 兩個版本都通過本機自動交換與讀檔測試。 |
| 紅寶石 Rev 0、1 或 2 | 綠寶石 | Link Cable | 三個版本都通過本機自動交換與讀檔測試。 |
| 紅寶石 Rev 0、1 或 2 | 藍寶石 Rev 0、1 或 2 | Link Cable | 九種配對都通過本機自動交換與讀檔測試。 |
| 火紅或葉綠 Rev 0、1 | 另一款遊戲 Rev 0、1 | Wireless Adapter | 四種版次配對均通過本機交換與讀檔測試。火紅與葉綠都曾擔任傳輸主機。 |
| 綠寶石 | 火紅或葉綠 Rev 0、1 | Wireless Adapter | 四種配對均通過本機交換與讀檔測試。遊戲內任一方均可擔任隊長。 |
| 火紅 Rev 0 | 葉綠 Rev 0 | Link Cable | 本機自動交換成功，雙方均已重啟遊戲確認存檔。LAN 和中繼尚未驗證。 |
| 火紅或葉綠 Rev 0 | 綠寶石 | Link Cable | 兩組均通過本機交換與雙端冷重開讀檔測試。 |
| 紅寶石或藍寶石 Rev 0 | 火紅或葉綠 Rev 0 | Link Cable | 四組均通過本機交換與雙端冷重開讀檔測試。 |

英文版火紅／葉綠 Rev 1 已支援 Link Cable。火紅 Rev 1 ↔ 葉綠 Rev 1、火紅 Rev 1 ↔ 綠寶石均通過本機自動交換與讀檔測試；Rev 1 的 LAN 與中繼尚未驗證。

火紅與葉綠的連接線互連需要 core-v0.1.9 或更新版本。最後兩列的跨地區連接線交換需要 core-v0.1.10 或更新版本。火紅與葉綠無線互連需要 core-v0.1.12 或更新版本。

自動測試在同一台電腦上以兩個獨立程序執行，無法據此判斷 LAN 或中繼連線的穩定性。跨遊戲配對尚未確認中繼連線結果。

### 日文版的窄範圍結果

較早的開發／診斷版本曾完成日版綠寶石同版 Cable 與 RFU headless 交換，
其中 Cable 已驗存檔冷開。2026-12-31 另以隔離診斷版本和準備過的存檔副本，
完成火紅開房、綠寶石加入的零新增延遲 RFU 自動交換，雙端校驗與冷開通過。
日文版尚未列入正式驗證清單（核心仍顯示 Unverified）。這些結果只涵蓋上述條件；
其他主客方向、配對、原生進度存檔、對戰及實際 LAN／Relay 仍待驗收。

回報問題時請附核心與 RetroArch 版本、裝置、LAN 或中繼、卡住的步驟及雙端日誌。請勿附上 ROM 或存檔。

**技術資料：**[連線模型與架構圖](gba-link-model.zh-TW.md) · [RFU 無線介面](gba-rfu-protocol.zh-TW.md) · [連接線](gba-pokemon-cable.zh-TW.md) · [RetroArch Netplay 指南](https://docs.libretro.com/guides/netplay-getting-started/)
