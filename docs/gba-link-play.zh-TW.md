# LotusGBA 網路連線指南（RetroArch）

[繁體中文](gba-link-play.zh-TW.md) | [English](gba-link-play.md)

一般交換請保留預設的 **Link Cable**，連上 Netplay 後進入 **Cable Club**。升級可能保留舊設定，請確認雙方選用相同裝置。

## 開始連線

1. 連線後遊戲會重新啟動，**雙方請先在遊戲內存檔**。
2. 雙方使用相同版本的 LotusGBA，依下表核對遊戲版本與開房角色。只與信任的玩家連線。Netplay 可能改變存檔路徑，請確認位置並備份。
3. 同一區域網路（LAN）可直接開房、加入。若使用中繼，只有開房者需先啟用 **Use Relay Server**。
4. 雙方在遊戲內選擇相同活動。結束後正常離場、各自存檔並關閉遊戲。交換後分別離線重開，確認隊伍。

交換時不會傳送整份存檔，雙方各自更新存檔。

客端斷線後，只要主機仍開著原房間，客端就能重新加入。**重新加入會讓雙方遊戲重新啟動，未存檔的進度會遺失。** 請各自讀取存檔，重新開始交換或對戰。

## 無線通訊（Wireless Adapter）

雙方在 **快速選單 → 核心選項 → Link device** 選 **Wireless Adapter Only**（部分前端顯示 **Wireless Adapter**），關閉並重新載入遊戲。回到 Cable Club 前請雙方切回 **Link Cable** 並重新載入。

綠寶石無線連線請雙方使用相同的英文版綠寶石。

英文版火紅、葉綠請到無線俱樂部的 **Direct Corner → Trade Center**，一人選 **Become Leader**，另一人選 **Join Group**。初版（Rev 0）的測試結果見下表。Rev 1 可辨識無線裝置，尚未驗證遊戲內交換。火紅或葉綠與綠寶石的無線交換、火紅／葉綠的無線對戰及 Union Room 均未驗證。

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
| 火紅 Rev 0 | 葉綠 Rev 0 | Wireless Adapter | 本機雙程序 Direct Corner 交換，雙方重開遊戲後確認隊伍。尚未驗證 LAN 或中繼。 |
| 火紅 Rev 0 | 葉綠 Rev 0 | Link Cable | 本機自動交換成功，雙方均已重啟遊戲確認存檔。LAN 和中繼尚未驗證。 |
| 火紅或葉綠 Rev 0 | 綠寶石 | Link Cable | 兩組均通過本機交換與雙端冷重開讀檔測試。 |
| 紅寶石或藍寶石 Rev 0 | 火紅或葉綠 Rev 0 | Link Cable | 四組均通過本機交換與雙端冷重開讀檔測試。 |

英文版火紅／葉綠 Rev 1 已支援 Link Cable。火紅 Rev 1 ↔ 葉綠 Rev 1、火紅 Rev 1 ↔ 綠寶石均通過本機自動交換與讀檔測試；Rev 1 的 LAN 與中繼尚未驗證。

火紅與葉綠的連接線互連需要 core-v0.1.9 或更新版本。最後兩列的跨地區連接線交換需要 core-v0.1.10 或更新版本。火紅與葉綠無線互連則需要 core-v0.1.11 之後加入此功能的版本。

跨地區交換時，火紅／葉綠需取得全國圖鑑並修好 Celio 的網路機器。綠寶石需進入名人堂並取得全國圖鑑。

自動測試在同一台電腦上以兩個獨立程序執行，無法據此判斷 LAN 或中繼連線的穩定性。跨遊戲配對尚未確認中繼連線結果。

日文版綠寶石可辨識無線設定檔，尚未驗證無線遊玩，連接線支援仍待開發。

回報問題時請附核心與 RetroArch 版本、裝置、LAN 或中繼、卡住的步驟及雙端日誌。請勿附上 ROM 或存檔。

**技術資料：**[RFU 無線介面](gba-rfu-protocol.zh-TW.md) · [連接線](gba-pokemon-cable.zh-TW.md) · [RetroArch Netplay 指南](https://docs.libretro.com/guides/netplay-getting-started/)
