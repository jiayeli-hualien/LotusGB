# LotusGBA 網路連線指南（RetroArch）

[繁體中文](gba-link-play.zh-TW.md) | [English](gba-link-play.md)

一般交換請保留預設的 **Link Cable**，連上 Netplay 後進入 **Cable Club**。升級可能保留舊設定，請確認雙方選用相同裝置。

## 開始連線

1. 連線後遊戲會重新啟動，**雙方請先在遊戲內存檔**。
2. 雙方使用相同版本的 LotusGBA，依下表核對遊戲版本與開房角色。只與信任的玩家連線。Netplay 可能改變存檔路徑，請確認位置並備份。
3. 同一區域網路（LAN）可直接開房、加入。若使用中繼，只有開房者需先啟用 **Use Relay Server**。
4. 雙方在遊戲內選擇相同活動。結束後正常離場、各自存檔並關閉遊戲。交換後分別離線重開，確認隊伍。

交換時不會傳送整份存檔，雙方各自更新存檔。

## 無線廣場（Union Room）

雙方使用相同的英文版綠寶石 ROM 時，可在 **快速選單 → 核心選項（Options）→ Link device** 改選 **Wireless Adapter Only**（部分前端顯示 **Wireless Adapter**）。回到 Cable Club 時，雙方都要切回 **Link Cable**。每次切換後請關閉並重新載入遊戲。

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
| 火紅 Rev 0 | 葉綠 Rev 0 | Link Cable | 本機自動交換成功，雙方均已重啟遊戲確認存檔。LAN 和中繼尚未驗證。 |
| 火紅或葉綠 Rev 0 | 綠寶石 | Link Cable | 兩組均通過本機交換與雙端冷重開讀檔測試。 |
| 紅寶石或藍寶石 Rev 0 | 火紅或葉綠 Rev 0 | Link Cable | 四組均通過本機交換與雙端冷重開讀檔測試。 |

英文版火紅／葉綠 Rev 1 已支援 Link Cable。火紅 Rev 1 ↔ 葉綠 Rev 1、火紅 Rev 1 ↔ 綠寶石均通過本機自動交換與讀檔測試；Rev 1 的 LAN 與中繼尚未驗證。

火紅與葉綠互連需要 core-v0.1.9 或更新版本。最後兩列跨地區交換需要雙方使用包含跨地區修正的新版核心，v0.1.9 尚未支援。火紅／葉綠需取得全國圖鑑並修好 Celio 的網路機器。綠寶石需進入名人堂並取得全國圖鑑。

自動測試在同一台電腦上以兩個獨立程序執行，無法據此判斷 LAN 或中繼連線的穩定性。跨遊戲配對尚未確認中繼連線結果。

日文版綠寶石可辨識無線設定檔，尚未驗證無線遊玩，連接線支援仍待開發。

回報問題時請附核心與 RetroArch 版本、裝置、LAN 或中繼、卡住的步驟及雙端日誌。請勿附上 ROM 或存檔。

**技術資料：**[RFU 無線介面](gba-rfu-protocol.zh-TW.md) · [連接線](gba-pokemon-cable.zh-TW.md) · [RetroArch Netplay 指南](https://docs.libretro.com/guides/netplay-getting-started/)
