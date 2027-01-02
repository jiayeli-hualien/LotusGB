# LotusGB 連線模型

繁體中文 · [English](gb-link-model.md) · [玩家連線指南](gb-link-play.zh-TW.md)

兩端獨立執行 GB／GBC 遊戲，透過 RetroArch Netplay 依序交換序列位元組。
每端各自掌管遊戲狀態與電池存檔。前端管理連線，核心管理交換序號，本機序列硬體
決定何時交付位元組。交換或對戰是否成功仍由遊戲判斷。

本模型描述 v7 開發版協定，雙端須使用相同核心版本。[GBA 連線模型](gba-link-model.zh-TW.md)
描述 LotusGBA 的另一套協定。

## 連線狀態

```mermaid
stateDiagram-v2
    state "已停止" as Stopped
    state "主機等待加入" as Waiting
    state "可通訊" as Live
    state "失敗" as Failed
    [*] --> Stopped
    Stopped --> Waiting: 主機 start
    Stopped --> Live: 客端 start
    Waiting --> Live: 主機 connected(peer)
    Live --> Live: 相同 ID start／更新回呼
    Waiting --> Waiting: 相同 ID start／更新回呼
    Live --> Failed: 斷線／致命封包錯誤／承諾段失敗
    Live --> Failed: 尚有未完成交換時 Reset
    Live --> Live: 無未完成交換時 Reset
    Failed --> Failed: 拒絕新對端／Reset
    Waiting --> Failed: 卸載遊戲
    Live --> Failed: 卸載遊戲
    Waiting --> Stopped: stop
    Live --> Stopped: stop
    Failed --> Stopped: stop
```

- 主機等候一個對端，客端啟動時已綁定主機。可通訊後即可普通逐筆交換。
  PartyHello 公告加速資格，尚未知對方模式時會重送。
- 失敗時捨棄交換與預測。對端離線或承諾段失敗時，符合硬體條件的 Pending
  可能以開路 `FF` 完成。致命協定錯誤會終止通訊。
- 失敗後雙方重開遊戲與房間。無未完成交換時 Reset，保留序號並清除預測；
  若有 Pending、排隊資料或承諾段則使連線失敗。start 至 stop 期間均拒絕
  即時存檔與讀檔，包括等候及失敗階段。電池存檔仍可使用。

## 進度由誰決定

```mermaid
flowchart TD
    F["RetroArch 前端<br/>start／綁定對端／stop<br/>可靠且有序的 Netpacket"]
    A["Libretro 配接層<br/>連線、接收驗收、時鐘取樣<br/>相容判斷與封包分流"]
    X["Serial Exchange<br/>ID、Pending、佇列、承諾段"]
    P["寶可夢相容層<br/>角色仲裁／Mobile 初始化<br/>隊伍偵測、副本、逐筆核對"]
    H["本機 GB 序列硬體<br/>SB、SC、時鐘、移位、IF"]
    G["本機遊戲<br/>連線角色、選擇、確認<br/>交換結果與電池存檔"]
    F <-->|封包與連線生命週期| A
    A <-->|發布／驗收／完成| X
    A <-->|相容規則與預測資料| P
    A <-->|時鐘回呼／位元組交付| H
    H <-->|暫存器寫入／序列中斷| G
```

前端主客身分與遊戲的 Internal／External Clock 角色各自獨立。已辨識的
寶可夢遊戲若兩端都發布 Internal `01` 請求，配接層讓主機收到 `02`、客端收到
`01`，讓遊戲選擇互補角色。判斷依發布時的角色與值，其他位元組保留對端原值。
相容層與共用交換使用同一序號。隊伍預測另有標題資格，紅／藍／黃及水晶標題前綴、
英文金／銀標題碼可進入該路徑。日版綠／金／銀只參與角色仲裁，沒有隊伍預測器。

## Serial Exchange 狀態

本圖描述單一端點。序號從 1 開始。對端也有自己的序號，雙向同一位元組的
Request 與 Reply 共用 ID。本機硬體 arm 前，佇列可能已有對端資料。

```mermaid
flowchart TD
    I["無本機 Pending<br/>目前 ID；佇列可有資料"]
    C{"本機時鐘／SC arm"}
    M{"符合本機 Mobile 初始化？<br/>無 Pending 及承諾段"}
    E["External：等對端 Request 或 Block<br/>且距最近 arm 滿 4096 guest T-cycles"]
    L["本機移入高電位<br/>不消耗正式 ID"]
    B{"已有承諾段？"}
    W["發布 Request（Internal）或 Reply（External）<br/>鎖定 ID、角色、SB、提議；只送一次"]
    Q["核對送出值並鎖定 Pending<br/>對端資料由整段提供"]
    P["Pending<br/>等匹配的對端資料"]
    R{"已配對、SC 啟用<br/>且尚未部分移位？"}
    H["硬體完成八次移位<br/>清 SC enable，觸發 serial IF"]
    K["Exchange 完成本 ID<br/>消耗隊首，ID 加一"]
    N{"普通交換且<br/>雙方提議均非零？"}
    D["保留後續 min(提議) 個 ID<br/>送出約定整段"]
    U["承諾段剩餘量減一<br/>最後一筆解除保留"]
    F["連線失敗<br/>清除交換及預測"]
    I --> C
    C -->|Internal，普通或 CGB 高速取樣邊| M
    M -->|是| L --> I
    M -->|否| B
    C -->|External| E
    E -->|時間滿且資料可用| B
    B -->|否| W --> P
    B -->|是| Q --> P
    Q -->|核對失配| F
    W -->|無效發布| F
    P -->|致命封包錯誤／斷線| F
    P --> R
    R -->|否：等待、逾時或清 SC 再 arm| P
    R -->|是| H --> K
    K -->|Block 位元組| U --> I
    K -->|普通位元組| N
    N -->|是| D --> I
    D -->|缺少約定資料／致命整段錯誤| F
    N -->|否| I
```

**接收與交付。** Reply 須對應已發布的本機 Request；對端 Request 可先於本機發布
抵達。當前普通交換或整個承諾段後，可以先排入一筆連續 Request。整段也可在
協商位元組完成前抵達。過期 ID 與完全相同的重複資料忽略；跳號、衝突重複、
無效封包及無匹配 Reply 為致命錯誤。交付時再確認當前 ID 與硬體就緒，硬體成功
完成後才前進 ID。見 [`Exchange`](../src/libretro/include/serial_exchange.hpp) 與
[`DmgSerial`](../src/lib/dmg_serial.cpp)。

**Pending 與時鐘速度。** Internal 普通與 CGB 高速使用相同發布流程。逾時記錄警告
並保留未決身分。清 SC 暫停交付，再 arm 時即使改速度或 SB，也不重發或改寫原樣本。
External 等對端提供時鐘；雙端皆 External 且無發起者時繼續等待。4096 guest
T-cycles 的取樣門檻讓遊戲先替換中斷處理常式暫寫的值。

**Party Block。** 符合資格的兩端在普通 Request／Reply 附上提議；非零的最小值在
協商筆完成後保留後續 ID。雙方送出精確約定長度的整段（最多 2048 bytes），此後
本機硬體逐筆核對預測送出值，使用對端真實資料。零提議或承諾前預測失敗可繼續
普通交換；承諾後關閉新提議也不取消整段。無效整段或核對失敗終止連線。最後一筆
完成後從下一 ID 恢復普通交換。見[隊伍預取](gb-party-block-acceleration.md)（英文）。

**本機裝置初始化。** 日版水晶 rev 0 在連接線遊玩前可能初始化未連接的 Mobile Adapter。
原生 CGB 高速、已辨識的驅動狀態與命令符合時，一筆喚醒及 18 筆初始化採本機高電位
移位，不消耗正式 ID。Pending 或承諾段優先。本路徑未實作 Mobile 服務。

## 驗證界線

當事件順序、時鐘角色、ID 與遊戲可見結果相同，下列傳輸等價組可共用測試。
遊戲流程若有不同角色交握、資料段結構、裝置初始化或存檔行為，仍留下不同代表。

| 類別 | 代表測項及保留的差異 |
| --- | --- |
| 普通交換 | DMG／CGB、Internal／External、雙 Internal（`01` 仲裁與原值）、雙 External 等待。 |
| Pending 與時序 | 遲到回覆、清 SC 再 arm、普通轉高速、提前下一筆、重複與衝突；4096 T-cycles 取樣門檻與 Mobile 初始化分開驗。 |
| Party Block | 初代與二代資料段；零／非對稱提議、提前整段或下一筆、首末筆核對、承諾前後失配、恢復普通交換。 |
| 連線 | 主客端通訊前 Reset、未完成或已承諾時 Reset、斷線／stop、拒絕即時存讀檔、遲到封包。 |
| 遊戲結果 | 交換選擇、確認、雙端隊伍、遊戲存檔、正常退出與離線重開。對戰、連續交換、語言與版次差異另需證據。 |

macOS v7 開發版回歸涵蓋 D1～D4、Mobile 初始化、普通轉高速及暫停回覆，兩種
前端步進模式均驗過。先前 v7 的 headless 英文紅藍、金銀交換在零新增延遲下通過
雙端冷開，早於最終候選版。[GB 玩家指南](gb-link-play.zh-TW.md)記錄目前的驗證
範圍與較廣的歷史遊戲結果。日版水晶 ↔ 金雙方向啟動交換、赤 ↔ 緑交換已在
0.4.0 候選版驗證。候選版的 LAN／Relay、對戰、其他日版（包括原生進度的青、
ピカチュウ、銀存檔）、跨平台回歸及實際前端混版行為仍待驗。遊戲結果不代表實體連接線時序精確或全面相容。

測試入口見 [`serial_exchange_test.cpp`](../src/libretro/serial_exchange_test.cpp)、
[`libretro_core_test.cpp`](../src/libretro/libretro_core_test.cpp) 與
[序列硬體概要](serial-link-overview.md)（英文）。
