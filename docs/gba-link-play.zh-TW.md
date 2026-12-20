# LotusGBA 網路連線指南（RetroArch）

[繁體中文](gba-link-play.zh-TW.md) | [English](gba-link-play.md)

一般交換請使用預設的 **Link Cable（連接線）**。雙方都是新安裝時，無須改設定。連上 Netplay 後，雙方進入遊戲內的連線俱樂部（Cable Club）。升級後若保留了舊設定，請先確認雙方選用相同裝置。

**進階選項：無線廣場（Union Room）**

雙方使用相同的英文版綠寶石 ROM 時，可一起改選 **Wireless Adapter Only**（部分前端顯示 **Wireless Adapter**）。一次只能使用一種裝置，核心不會自動切換。活動結束後，若要再用連接線，雙方都要切回 **Link Cable**。

無線模式曾透過中繼完成交換與單打。也有玩家回報使用 RetroArch 圖形介面連線時單邊凍結，原因尚未確認。兩種裝置都無法保證中繼連線品質。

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

自動測試在同一台電腦上以兩個獨立程序執行，無法據此判斷 LAN 或中繼連線的穩定性。跨遊戲配對尚未確認中繼連線結果。

### 日文版綠寶石的開發進度

核心已能辨識日文版綠寶石的 Wireless Adapter 設定檔。Wireless Adapter 的實際連線與遊玩測試，以及 Link Cable 的開發與測試仍待排程。

## 連線前

**存檔與安全：**LotusGBA 不會傳送整份存檔。交換時，遊戲會傳送本次交易所需的寶可夢資料，並由兩端各自更新自己的存檔。使用未修改的 ROM 仍不能排除核心或網路連線風險；請只與信任的玩家連線，並在交換前備份存檔。

1. 雙方各用自己的存檔，並使用相同版本的 LotusGBA。Wireless Adapter 要求雙方使用相同 ROM。跨遊戲交換時，請確認核心支援雙方的修訂版。[PR #5](https://github.com/jiayeli-hualien/LotusGB/pull/5) 當時僅加入 Rev 0 的跨遊戲配對，更早的 `core-v0.1.4` 尚未支援跨遊戲配對。
2. 如需切換裝置，請到 **快速選單 → 核心選項（Options）→ Link device**。更改後關閉並重新載入遊戲，再建立連線。
3. 確認 RetroArch 使用的存檔位置。Netplay 設定可能會導向不同的存檔路徑。

## 開始連線

1. **同一區域網路（LAN）：**兩台裝置先連到同一個區域網路；一方直接開 Netplay 房，另一方連到該主機，不使用中繼伺服器。
2. **使用中繼伺服器（relay）：**開房者在 Netplay 設定啟用 **Use Relay Server** 後開房；另一方加入同一個房間即可，不必另外啟用中繼選項。
3. RetroArch 顯示已連線，不代表遊戲內連線已完成。雙方還要在遊戲中進入相同的 Wireless Adapter 或連接線活動，依提示完成交換或對戰。
4. 正常結束活動並各自在遊戲中存檔，再正常關閉遊戲內容或 RetroArch。交換後分別離線重開兩份存檔，確認結果已保存。

若遊戲沒有連上，請先依表格核對 ROM 版本和開房者的遊戲，再確認雙方選擇相同的連線裝置與遊戲活動。回報問題時請提供核心與 RetroArch 版本、連線裝置、LAN 或 relay、進行到的步驟及雙端 log；請勿附上 ROM 或存檔。

**技術資料：**[RFU 無線介面](gba-rfu-protocol.zh-TW.md) · [連接線](gba-pokemon-cable.zh-TW.md) · [RetroArch Netplay 指南](https://docs.libretro.com/guides/netplay-getting-started/)
