# LotusGBA Event-Driven Scheduler 規格書

狀態：2026-12-25 設計定案；deadline batching 子集已實作並 merge 進 dev
（PR #48，2026-12-26），完整 dirty-mask 分派未實作（見下方對照表）。
本文件保留完整設計作為目標形狀，實作進度以對照表為準。
盤點來源：2026-12-25 對 `gba_system.cpp` tick/write 路徑的盤點；
RFU 一節依 PR #41 merge 後（dev，AsyncAdapter 為唯一 completion mode）
的 code 現況撰寫。

目標：在能滿足 ROM 執行需求（可觀察行為與既有 tick 等價）的限制下，
改善效能。等價是限制、效能是目標，順序不顛倒。

> **決策框（2026-12-26）**
>
> - **量測發現**：event counters（PR #45/#46）顯示 segment dirty
>   popcount 0 佔 99.935%、frame union 全亮上限僅 0.05%
>   （segment 是一次 CPU step＋tick 的量測單位，popcount 是
>   當下亮的 node 數；frame union 是一幀內亮過的 node 聯集，
>   RTC／Input 無入邊，全亮上限 7/9）。分布（Emerald
>   站立＋移動量測）：
>
>   | 量測 | 分布 |
>   | --- | --- |
>   | segment dirty popcount | 0 個 99.935%、1 個 0.052%、2 個 0.013%（3 個僅 3 次、4 個以上 0） |
>   | frame union popcount | 4 個 97.0%、5 個 0.5%、6 個 2.4%、7 個 0.05% |
>
>   deadline batching 子集實作後 VM2 Emerald 省約 44% 時間，
>   Galaxy A15 人工驗證 40–60 FPS。後續 perf 顯示 tick 檢查
>   已非大頭（tick inclusive 約 33%，舊約 57%），瓶頸轉到
>   CPU interpreter、render 與 bus 記錄。
> - **最終決策**：只實作 deadline batching 子集（deadline slots
>   決定何時呼叫未改動的 `tick()`）；完整 dirty-mask 分派
>   不實作，理論保留於本文第 2、3、5 節，降格為未實作的
>   未來模型。只寫不讀的 `dirtyMask_` 佔位已移除（Issue #42）。
> - **觸發條件**：未來 perf 若顯示 tick 內檢查佔比重新成為
>   大頭（例如 link batching 或新場景使 tick inclusive 回到
>   約一半以上），再依第 2、3、5 節模型評估 dirty 分派；
>   在此之前不投入拆 tick 的重構與整輪正確性驗收成本。

已實作／未實作對照（2026-12-26）：

| 項目 | 狀態 |
| --- | --- |
| Deadline slots（8 格：display 邊界、timer 0–3 overflow、serial 完成 ×2、audio frame-sequencer edge）決定何時呼叫未改動的 `tick()` | 已實作（PR #48） |
| 可觀察 bus access（IO／palette／VRAM／OAM／EEPROM／save／RTC GPIO）前 flush | 已實作 |
| Flush 後才標 scheduler dirty（deadline cache 失效順序）＋ timer 啟用回歸測試 | 已實作 |
| Kill switch `LOTUSGBA_DISABLE_EVENT_SCHEDULER=1` | 已實作 |
| 遠端 RFU／buffered Cable 閒置時合併 tick，其餘聯機路徑延後重算 deadline | 已實作 |
| Per-node dirty mask 掃描分派、delta 輪次、neighbors 傳播 | 未實作；量測顯示 tick 檢查已非大頭，收益上限低，待 perf 證據再議 |
| Audio sample slot | 未實作；audio 只有 frame-sequencer edge 一格 |
| Halt fast-forward 吸收進 scheduler | 未實作；仍為獨立路徑 |
| 定向時序測試五項 | 已做 timer 啟用一項，其餘未做 |

**完整模型結論（未實作的未來模型，見決策框）**：子系統只在 deadline 到期
或被點亮（dirty）時醒來，CPU 一次跑到最近的 deadline；
段內即時影響傳播到穩定（delta cycle），延遲影響登記 deadline
進下一段；但 delta cycle 只適用於同時間可重算的純狀態邊，
必須遵守原始 tick 時間邊界的邊不得靠 delta 輪次提前或延後
（第 2 節逐邊分類、第 3 節等價條件）。機制只有兩個：current dirty mask + future deadline slots，
不用 event queue。這是等價性改造：保留現行 tick 順序與
link checkpoint 語意，只跳過等待，不改行為。

以下用多層論述：第一層是問題（what／why／how 知道），
第二層是首選解決方案（what／why／how 做，含三方案比較）；後文展開其模型、機制、
限制與驗收，每節第一句是該節結論。

## 1. 問題：低階 Android 效能不足，貴的是 tick 頻率，不是檢查本身

- **What（問題）**：低階 Android 裝置上效能不足、達不到滿速，
  畫面與音訊跟不上；桌機與較強裝置則不明顯，成本被硬體餘裕遮住。
- **Why（原因）**：現行實作每條 CPU 指令後呼叫一次 `tick(cycles)`，
  tick 內依固定順序請所有子系統各檢查一次。子系統只有 9 個，
  單次檢查便宜；貴的是頻率——一幀要跑完整套檢查的次數
  以十萬計，絕大多數在確認「沒事發生」。
  真正的事件時刻很少：display 邊界、audio sample、timer overflow
  每幀合計只有數百到上千次。等待被逐指令重複確認，
  是主要浪費。
- **How（證據）**：火焰圖與前後量測一致顯示 tick 相關路徑
  佔 CPU 時間大宗，且沒有單一熱點函數可以單點修掉；
  成本是固定檢查成本乘上呼叫頻率，不是某個演算法太慢。
  因此修法必須降低檢查頻率，而不是微調單次檢查。
  既有數字：代表性場景（Emerald 實際遊玩）約 114k 指令／幀、
  halt 佔比 0%（busy-wait polling），即全套檢查約 114k 次／幀；
  Display 邊界 228 次／幀；Galaxy A15 約 23–29 FPS，
  同機 mGBA 60 FPS。真事件頻率比檢查頻率低約兩個數量級。
- **實測落點（2026-12-26）**：deadline batching 子集在 VM2
  Emerald 站立＋移動場景省約 44% 時間（比例，非絕對 FPS）；
  Galaxy A15 人工驗證 40–60 FPS（戰鬥約 55 FPS、不觸控約 42 FPS，
  間歇掉幀／破音仍在，疑似省電降頻、未量測證實）。
  尚未穩定滿速 60 FPS，後續仍需 renderer／CPU／bus 路徑的改造；
  當時連線路徑仍逐指令 tick，後續調整見第 7 節。

能省的例子（點亮數為推估，未量測）：

- 地圖站立 busy-wait：約 114k 次全套檢查／幀降到事件點
  （數百至上千次），檢查量級降約兩個數量級。
- 一般 deadline 到期：典型 segment 推估點亮 1–2 個 node，
  其餘不檢查。
- VBlank 批次 IO 寫入：寫入集中但 flush 守衛多不成立，
  推估點亮 2–3 個 node。

可能血本無歸的例子（推估，未量測）：

- 連線、HBlank 特效、音樂與 mid-scanline 寫入同時發生：
  接近 9 個 node 全亮，還多付 scheduler 開銷。
- Audio sample 把 segment 切太短：跳躍收益被 slot 掃描與
  deadline 重算開銷吃掉。

上述推估的驗證列入第 9 節效能驗收量測項。

## 首選解決方案（完整模型，未實作部分見決策框）：event-driven 取代 tick loop，跳過沒事的檢查，正確性靠等價驗收守

- **What（手段）**：以 event-driven scheduler 取代逐指令 tick loop：
  子系統登記下一個 deadline，CPU 一次跑到最近的 deadline；
  同段內的即時影響以 dirty 通知傳播，延遲影響登記 deadline
  進下一段（第 2、3 節）。
- **Why（為什麼有效且不會錯）**：沒事的子系統不再被逐指令叫醒，
  收益大頭是跳過等待；dirty 傳播是正確性機制，保證被影響的
  子系統不被漏掉，兩者一起做。正確性靠三件事守：
  掃描順序等於現行 tick 順序（第 5、6 節）、狀態型邊合併不漏、
  瞬態型邊走同步即時鏈不合併（第 2 節），
  外部非同步的 link 狀態保留 checkpoint 不進 deadline 系統（第 7 節）。
  不用 event queue，理由只有一個：事件來源固定且可枚舉。
  Queue 適合來源動態、數量不定的場景，在這裡只帶來配置、排序與
  取消（lazy deletion）成本；固定 slot 陣列加 dirty bit 足以實現
  event-driven。抽象概念上這是一條 event queue，
  為了效能壓成 dirty mask（現在）+ deadline slots（未來）。
- **How（實作細節）**：節點與邊的分類見第 2 節，delta cycle 求值
  見第 3 節，deadline slot 規則見第 4 節，dirty mask 掃描見第 5 節，
  tick 順序保留與 DMA 同步鏈見第 6 節，隱藏限制見第 8 節，
  等價先驗證、效能再量測的驗收見第 9 節。

備選方案比較（優缺點為推估，非量測）：

| 方案 | 優勢 | 劣勢 | 結論（選／不選原因） |
|---|---|---|---|
| 1. Event-driven：deadline slot + dirty mask（首選） | 跳過等待，檢查由逐指令降到事件點；來源固定，機制小 | 漏邊、順序、audio 對齊有風險，靠等價驗收守 | 選：直接打頻率這個根因 |
| 2. Event queue | 同樣跳過等待，次數與順序保留 | 每事件付配置、排序、取消成本；取消語意易出錯 | 不選：來源固定可枚舉，queue 的通用性全是成本 |
| 3. 只做 early-out／微優化，不改架構 | 風險低，不改順序與語意 | 單次檢查變便宜，頻率不變 | 不選為主案：貴的是頻率不是檢查，僅治標；可作輔助 |

## 2.（未來模型，未實作）選 event-driven 取代 tick loop——9 個節點、邊與兩種分類

9 個節點，約 18 條有向邊，平均出邊約 2。Graph 稀疏，
dirty 傳播只走被點亮的子圖，預期不退化成全檢查，待量測（第 9 節）。

Node 是子系統**類型**，不是個體：Timers node 含 4 個 timer 個體，
DMA node 含 4 個 channel。分組理由：同類型個體共用同一套 update
邏輯與 tick 順序位置，拆成獨立 node 只膨脹 mask 與掃描、
還要處理個體間合併次數，沒有收益。硬體暫存器與個體行為細節
查 Pan Docs（GBATEK，https://problemkaputt.de/gbatek.htm）即可，本規格只寫分組決策與理由，不重述硬體文件。

| 節點 | 狀態 | 現行更新方式 | 可否讀取時推導 |
|---|---|---|---|
| CPU | halted、喚醒 mask | 每指令 | 否 |
| IRQ | IF、IE、IME | IF 更新時 | 是（IF & IE） |
| Display | `frameCycle_`、已渲染 scanline | 每 tick 檢查、邊界做事 | 是（line/lineCycle） |
| Timers ×4 | counter/reload/prescaler | 每 tick | counter 是；overflow 是 deadline |
| Audio | FIFO、currentSample、phase | 每 tick | 部分；sample 週期、FIFO 由 timer 驅動 |
| DMA ×4 | source/destination、`dmaActive_` | 事件觸發、同步執行 | 無自有時鐘 |
| Serial | busy、倒數 | 每 tick 倒數 | 完成時刻即 deadline |
| RTC | elapsedCycles | 每 tick 累加 | 是，可消節點 |
| Input | `pressedButtons_` | 外部設定 | KEYINPUT 讀取時計算 |

唯一節點清單即上表 9 個：RTC、Serial、Audio、Timers、Display、
DMA、IRQ、CPU、Input。RFU 不是 scheduler node，屬 Serial／
checkpoint 路徑（第 7 節），不佔 mask bit。

連續狀態（timer 計數、目前 scanline、RTC 經過時間）不逐 cycle 累加，
改為讀取時由起始時間與速率推導；上表右欄即此分類。

### 鄰接關係：事件先到來源，守衛成立才通知目標

每條邊有兩個正交分類，定義時靜態決定，runtime 只判斷守衛條件：

- **即時/延遲**（何時處理）：即時（0 邊）同段標 dirty 處理；
  延遲（1 邊）登記 deadline，下一段到期才標 dirty（定義見第 3 節）。
  另有兩類不進此分類：同步寫入鏈（當場執行，見第 6 節）與
  checkpoint（外部非同步，見第 7 節）；node 內部連鎖不算 graph 的邊。
- **狀態型/瞬態型**（能否合併）：狀態型目標只看目前狀態重算
  （IF bit、FIFO 水位、IF & IE），中間值被合併掉不影響語意，
  走 dirty 不會漏，守衛在 update 當下以最新狀態判斷。
  瞬態型條件短暫成立又消失且硬體真的會反應（HBlank 觸發 DMA、
  enable 上升緣 reload、flush 必須在寫入生效前、FIFO 寫入的資料本身），
  或次數本身有意義（overflow 計數、FIFO pop）；
  走 dirty 合併會被吃掉，必須走同步即時鏈當下處理完，
  或由 deadline callback 內部把次數算完，不靠通知次數。

兩維度不衝突，靠三條必須規則：

- 只有狀態型邊才准走 dirty 合併；狀態型先標 dirty 收集，
  再照 pipeline 依 tick 順序掃一輪處理。
- 瞬態型邊**必須**走同步即時鏈或在 callback 內算完次數，
  **不得**進 dirty mask 合併。
- 即時／延遲與狀態型／瞬態型分類**必須**在邊定義時靜態決定，
  runtime 只判守衛條件，**不得**臨時改分類。

瞬態型繞過 pipeline 是 timing 正確性要求，不是效能選擇：
瞬態條件只在那一瞬間成立、硬體在那一瞬間反應，延後到掃描輪次
條件已消失，結果不等價；狀態型收集後處理與當場處理等價，
所以才准收集。

第三個分類是**時間邊界類別**，與前兩者正交，逐邊標在下表
「時間邊界」欄。它回答的不是能否合併，而是副作用發生的
相對時刻能否移動：

- **純狀態（可同段重算）**：目標更新是目前狀態的純函數，
  且輪次之間沒有觀察者（CPU 指令、DMA 同步鏈、bus read）
  會看到中間值。此類邊才准進 delta cycle 輪次：
  同段多跑一輪、或合併成一輪，最終狀態相同即等價。
  現行邊中只有 IF bit 設定與 IF & IE 評估屬此類，
  且其可見性邊界另由 IRQ → CPU 延遲邊守住（下一指令邊界）。
- **tick 邊界（不可移動）**：副作用必須發生在現行 `tick()`
  內部順序與指令邊界的原相對位置（第 6 節），
  不得因 delta 輪次提前到觀察者之前、或延後到觀察者之後。
  此類邊只能二選一：留在原觸發點同步執行（同步寫入鏈），
  或以 deadline 切段、依第 6 節 tick 順序在該段處理。
  Dirty 合併與掃描順序本身**不構成**此類邊的等價證明。

因此等價主張必須逐邊成立：每條邊在下表標明時間邊界類別，
純狀態邊證明「無觀察者看到中間值」，tick 邊界邊證明
「處理點相對 tick 順序與指令邊界不變」。未標明或未證明的邊
一律當 tick 邊界邊處理，不得進 delta 輪次。

模型：事件先發生在來源，來源檢查守衛條件，成立才點亮目標
dirty；dirty 是通知手段，不是事件本身。

下表是簡化表：硬體暫存器與時序細節以 Pan Docs（GBATEK，https://problemkaputt.de/gbatek.htm）為主，
表格只寫我們的決策——邊、守衛條件與兩種分類。
名詞定義：flush 指在顯示相關寫入生效前，先把目前 scanline
已累積的像素渲染到該寫入時刻；checkpoint／pump／stall 見第 7 節定義。

| 來源 | 事件 | 守衛條件 | 目標 | 即時/延遲 | 邊類型 | 時間邊界 |
|---|---|---|---|---|---|---|
| Display | HBlank／VBlank | timing=2（HBlank）／timing=1（VBlank） | DMA | 即時（0 邊） | 瞬態型 | tick 邊界（display 迴圈內同步觸發） |
| Display | HBlank／VBlank／VCount | 對應 enable | IRQ | 即時（0 邊） | 狀態型 | 純狀態（設 IF bit） |
| Timers | overflow | 為 sound timer | Audio（FIFO pop） | 即時（0 邊） | 瞬態型（計數） | tick 邊界（`incrementTimer` 內同步、次數算完） |
| Timers | overflow | IRQ bit 設定 | IRQ | 即時（0 邊） | 狀態型 | 純狀態（設 IF bit） |
| Timer n | overflow | cascade 且 enable | Timer n+1 | node 內部 | 瞬態型（計數） | tick 邊界（node 內部遞迴） |
| Audio | FIFO 水位下降 | FIFO ≤16 | DMA（refill 請求） | 即時（0 邊） | 狀態型 | tick 邊界（overflow 當下同步請求 DMA，延後會改 FIFO/DMA 相對時刻） |
| Serial | 傳輸完成 | SIO_IRQ_ENABLE | IRQ | 即時（0 邊） | 狀態型 | 純狀態（設 IF bit） |
| DMA | 寫 VRAM/palette/OAM/IO（0x04000000–0x04000056） | —（flush） | Display | 即時（同步寫入鏈） | 瞬態型 | tick 邊界（同步寫入鏈） |
| DMA | 寫 IO | —（走一般寫入路徑） | Serial/Audio/Timers | 即時（同步寫入鏈） | 瞬態型 | tick 邊界（同步寫入鏈） |
| CPU（bus write） | 寫入顯示相關位址 | flush 條件成立 | Display | 即時（0 邊） | 瞬態型 | tick 邊界（指令內同步，先於該指令的 `tick(cycles)`） |
| CPU（bus write） | control 高 byte 寫入 | timing=0（立即） | DMA | 即時（0 邊） | 瞬態型 | tick 邊界（指令內同步） |
| CPU（bus write） | enable 上升緣／prescaler 變更 | —（reload／清累積） | Timers | 即時（0 邊） | 瞬態型 | tick 邊界（指令內同步） |
| CPU（bus write） | SIOCNT/RCNT 寫入 | 啟動／中止／模式切換 | Serial | 即時（0 邊） | 瞬態型 | tick 邊界（指令內同步） |
| CPU（bus write） | FIFO/register 寫入、reset | — | Audio | 即時（0 邊） | 瞬態型 | tick 邊界（指令內同步） |
| IRQ | IF 更新 | IF & IE 成立 | CPU | 延遲（1 邊，下一指令邊界） | 狀態型 | 純狀態評估；可見性邊界在下一指令（`stepCpu()` 開頭檢查） |
| Link peer/remote | 外部封包到達 | — | Serial | Checkpoint（第 7 節） | 狀態型 | tick 邊界（checkpoint，不得跨越） |

Timer cascade 特別說明：四個 timer 同屬 Timers 一個 node，
cascade 是 node 內部連鎖，不走 dirty 通知，overflow 同一時刻
在 Timers update 內遞迴把進位次數算完。不要廣義成 0 邊——
0 邊定義是標 dirty 同段處理，cascade 標自己 dirty 會被合併
吃掉次數，語意正好相反。

Adjacency 以 bitmask 陣列表示，傳播就是 OR：

```cpp
using NodeMask = uint32_t;
// enum 順序即完整掃描序（第 5 節）
enum class Node : uint32_t {
    Rtc, Serial, Audio, Timers, Display, Dma, Irq, Cpu, Input
};
// neighbors[i] = 節點 i 更新後可能點亮的節點集合（上限）
constexpr NodeMask neighbors[9] = { /* 依上表填 */ };
NodeMask dirty = 0;
dirty |= neighbors[i];
```

Mask 是「可能通知」的上限，不是精確觸發：守衛條件
（例如 HBlank DMA 只在 timing=2 時）仍在各節點 update 內以 `if` 判斷。
靜態 mask 讓傳播成本固定，且可用 assert 檢查
「update 回傳的點亮集合 ⊆ neighbors[i]」，抓漏邊與多邊。

節點依賴圖（節錄主要邊，完整清單以上表為準）：

```mermaid
flowchart LR
    CPU[CPU（bus write）] -->|即時| Display
    CPU -->|即時| DMA
    CPU -->|即時| Timers
    CPU -->|即時| Audio
    CPU -->|即時| Serial
    Display -->|即時| IRQ
    Timers -->|即時| Audio
    Display -->|即時| DMA
    Audio -->|即時| DMA
    Serial -->|即時| IRQ
    IRQ -.->|延遲| CPU
    Input[Input（外部取樣）]
    RTC[RTC（讀取推導）]
```

圖中 9 個節點全列：Serial 的外部路徑走 checkpoint（見第 7 節）；RTC 讀取時推導、Input 每 frame 外部取樣，兩者不走一般傳播，所以無邊。實線是即時邊：同段標 dirty 處理。虛線是延遲邊：
先登記 deadline，時間跳到那裡才標 dirty，進下一段。

## 3.（未來模型，未實作）Delta Cycle 求值——同段即時傳播到穩定，延遲邊進下一段

時間停在一個段（segment），段內即時影響一輪輪傳播到穩定，
才推進到下一段。運作方式類似 layered BFS：一層收集通知、
一層依 tick 順序處理，新點亮進下一層，直到穩定；
延遲邊不進層，登記 deadline。（學名：HDL 模擬器
VHDL/SystemVerilog 的 delta cycle，分層求值 stratified evaluation。）

一層不是一個 cycle：層是同一時間點的一輪傳播，時間不前進；
穩定後才跳到最近 deadline，一次可能跳多個 cycle，
中間沒事的檢查全部省掉，這就是效能來源。

- **0 邊（即時）**：同段傳播。來源更新後立刻點亮目標，
  目標在本段依 tick 順序被掃到時處理，直到沒有新點亮。
  例：timer overflow → audio FIFO pop。此例是 tick 邊界邊，
  現行實作在 `incrementTimer` 內同步完成；scheduler 化後
  必須維持該處理點，不得改成自由 delta 輪次延後處理。

Delta cycle 等價的成立條件（缺一不可）：

1. 進輪次的邊全是純狀態邊（第 2 節時間邊界欄），或已逐邊
   證明提前／延後一輪無觀察者能分辨。
2. 輪次之間不執行 CPU 指令、DMA 同步鏈與 bus read；
   段結束前最終狀態與現行 `tick()` 結束時相同，
   下一條指令看到的狀態因此相同。
3. Tick 邊界邊不進輪次：同步執行，或在 deadline 段內
   依第 6 節順序處理（第 6 節 batching 基本單位）。

不滿足時，下一輪立即處理與現行 tick 下一 cycle 處理
**不等價**：副作用可能提前到本應先發生的觀察之前。
此時該邊降為延遲邊或同步鏈，不宣稱 delta 等價。
換句話說，delta cycle 在本規格是限定語意：只描述純狀態邊的
段內重算；事件本身依第 6 節沿用 halt fast-forward 的
事件邊界策略處理，不靠輪次傳播取得等價。
- **1 邊（延遲）**：不進本段。目標只登記 deadline，
  時間推進到該邊界或 deadline 時才醒來。
  例：IRQ → CPU 等下一指令邊界；display 等下一個 960/1232 邊界。

不算距離、不需要佇列：9 個節點，dirty mask 加固定順序掃描
就完成一輪求值，成本一次 9-bit 掃描。

概念上 dirty 即時通知是「deadline = 現在」的特例，
規格語言只用一種機制描述；實作保留 mask 與 slot 分開，
兩個理由：mask 的 OR 天然合併重複通知（第 5 節），
且掃描順序就是固定 tick 拓撲序；全 deadline 化後同時間事件
先後要另用順序欄位表達，多一個出錯面，
每次覆寫 slot 也都要比大小、更新快取最小值。
Deadline 到期不走另一條路，就是標 dirty，走同一條掃描路徑。

Segment pipeline：

```mermaid
flowchart TD
    A[收集：通知只 OR 進 dirty mask，不做事] --> B[處理：依 tick 順序掃描，亮的節點 update]
    B --> C{有新的點亮？}
    C -->|有新亮點，再掃一輪| B
    C -->|無，段內穩定| D[跳到最近 deadline]
    D -.->|到期標 dirty| A
```

虛線是延遲／跳躍：段內穩定後時間才往前跳，
deadline 到期標 dirty，回到收集進下一段；
實線是同段內的即時傳播。

### 環怎麼切：模型本來無環，實作靠邊界守門員防零時間打轉

兩種觀點描述同一件事：

- **模型觀點**：把時間展開，節點是（子系統，時間點），
  邊只往同時間或未來走，本來就沒有環。同名 node 看起來
  被循環觸發，只是不同 deadline、不同時間點的節點被壓成一個。
- **實作觀點**：為了效能，不同 deadline 的同名節點共用同一份
  狀態與處理邏輯（摺疊），看起來像環（Display→DMA→flush Display；
  Timers→Audio→DMA→寫 timer register）。跨時間的環沒問題，
  危險的是零時間環；邊界守門員——HBlank、timer overflow、
  audio sample、serial 完成這些 deadline 邊界——把時間切成段，
  保證不零時間打轉：

- 段內允許已知回邊鏈（見下），但每條回邊鏈必須證明終止；
  未證明的回邊一律降為 1 邊，等下一個邊界或自己的 deadline。
  不主張段內是 DAG。
- 現行 tick 段長是 1 cycle；event-driven 只是把段拉長到下一個真事件，
  段內規則不變。

已知同段回邊鏈的終止理由（實作時逐條驗證）：Display → DMA → Display flush 只渲染目前 pixel，
不重觸發 DMA；Timers → Audio → DMA → Timers 中 DMA 寫 timer register
只走 reload/control、不觸發 overflow，鏈在此斷開；
DMA → DMA 被 `dmaActive_` 擋住。

## 4. How：Deadline slot——固定來源用 slot 記未來時間，不用 event queue

Slot 以**事件來源**為單位，不是 node：每個固定來源一個 slot
（deadline 絕對 cycle），一個 node 可擁有多個 slot——
Audio 有 sample 與 frame sequencer，Display 有 HBlank 與 VBlank，
Timers 每個 timer 各一個 overflow 來源。

Scheduler 快取全域最近 deadline，CPU 跑到該時刻不碰 scheduler；
到期時線性掃 slot 陣列（十幾格），把到期來源所屬 node 標 dirty，
走第 5 節同一條掃描路徑；同時間多來源到期、或同 node 多 slot
同時到期，合併成一次 update。Node update 後重算自己所有 slot，
再算下一個全域最近 deadline。寫入路徑改變某 slot 時
只與快取比一次、較近才更新，不全表重掃——但此捷徑只在
快取仍有效時成立，失效規則如下。

**最近 deadline 快取失效規則**：快取保存（deadline、來源 id），
不變條件是「快取有效時，其值等於全部 slot 的最小值」。
只做「較近才更新」會在最近 slot 被取消或延後時留下過期最小值，
因此：

- 覆寫／取消的 slot **不是**快取來源：新值較近才更新快取，
  較遠或取消不影響快取。
- 覆寫／取消的 slot **就是**快取來源：新值等於快取則不變；
  新值較近則更新；新值較遠或取消（設無限遠）則**標記快取失效**，
  不得保留舊值當作下一個 wakeup 時刻。
- 第 4 節防重複觸發規則 1（到期先清 slot）、node update 後
  重算 slot、savestate 載入與 reset，凡動到快取來源 slot
  都走同一條失效規則。
- 快取失效後，下次查詢最近 deadline 前先線性掃全部 slot 重算
  （十幾格，只在事件點或寫入切分點發生），重算後恢復不變條件。
  不得用失效中的快取決定 CPU 跳躍長度。
- Development build assert：快取有效 ⇒ 快取值 == min(slot)，
  且快取來源的 slot 值等於快取值。
不用 priority queue：十幾格線性掃描比 heap 的 log n 與配置便宜，
覆寫即取消，不需 lazy deletion；掃描只在事件點發生，
（scanline／audio sample 頻率），不是 cycle 頻率。

Slot 在 node 與 edge 之間的位置：slot 不是接管工作，
是延遲邊的存放處——即時邊直達 dirty，延遲邊先進 slot，
到期才標 dirty；slot 只存到期時間、不存工作，
工作由 node 醒來時看自身狀態算出。

```mermaid
flowchart LR
    SRC[來源 node] -->|即時邊| DIRTY[標 dirty，同段掃描]
    SRC -.->|延遲邊：登記到期時間| SLOT[deadline slot<br/>只存時間]
    SLOT -.->|到期| DIRTY
    DIRTY --> DST[目標 node update<br/>自己算工作]
```

名詞定義：本規格的 callback 指 scheduler 在 deadline 到期或
dirty 掃描時呼叫的 node update，兩者是同一機制（到期先標 dirty，
再由掃描呼叫 update）；第 7 節的 pump callback 是 link 路徑的
獨立機制，不在此列。

防重複觸發四條：

1. **先清 slot 再 update**：到期處理前把該 slot 設為無限遠，
   update 後重算時寫入下一個。忘記寫的結果是該來源停用，
   不是無限重觸發——失敗模式選安全的。
2. **新 deadline 嚴格在未來**：`deadline > now`，違反 assert。
3. **週期事件用舊 deadline + period**，不用 now + period，
   避免漂移。Display 邊界、audio sample、frame sequencer 都適用。
4. **同 cycle 一輪**：同一時刻到期的節點依掃描序（第 5 節）各跑一次，
   以該時刻快照為準；update 新登記的 deadline 必須嚴格在未來
   （規則 2），同時刻的即時影響走 dirty 進本段下一輪掃描，
   不登記同時刻 deadline。

各節點 deadline 候選：

- Display：由 `frameCycle_` 推下一個 960（HBlank 起點）/1232 邊界，228 次/幀。
- Timers：overflow 時刻 = prescaler × (0x10000 − counter) − 已累積餘數。
  Cascade timer 無自有 deadline，由前一 timer overflow 在
  Timers update 內部遞迴進位（node 內部，第 2 節），不走 dirty。
- Audio：sample 產生點與 frame sequencer（每 32768 cycles）。
  Direct Sound FIFO pop 由 timer overflow 驅動，不自設 deadline。
- Serial：本地倒數完成時刻即 deadline；對端資料就緒不是，見第 7 節。
- RTC：無事件，讀取時推導，節點可消。
- CPU halt：deadline = 最近能設 IF 且符合喚醒 mask 的事件；
  跳躍是 `tick(N)` 一次推進，不是跳過 tick；
  不可跨 link checkpoint 與 IntrWait mask 恢復邏輯。
  （現行 halt fast-forward 已是此形狀，通用 scheduler 吸收它，
  事件距離計算沿用。）

## 5.（未來模型，未實作）How：Dirty mask 掃描——通知合併、兩階段輪次、依 tick 順序分派

`dirty` 是 `NodeMask`（9 個有效 bit），點亮 = OR。
完整掃描序固定為：RTC → Serial → Audio → Timers → Display →
DMA → IRQ → CPU → Input，與 enum 順序相同；前五者即現行
tick 順序（第 6 節），DMA 平時走同步寫入鏈、被點亮時在此位置
處理，IRQ 在其後更新 IF/IE 狀態，CPU 只在指令邊界檢查喚醒，
Input 在 frame 邊界取樣、不做段內 update，列在最後只為定序。
只 update 被點亮者；update 回傳它點亮的集合 OR 進 `dirty`。

**CPU 執行迴圈與 IO write 切分點**：CPU 連跑指令時，
寫 RAM 的指令不切段；寫 IO 或其他有副作用位址的指令是
segment 切分點——該指令執行完、同步寫入鏈跑完後，
先掃描 dirty，再執行下一條指令。等價地說，CPU 一次跑到
`min(最近 deadline, 下一個需同步處理的 bus write)`，
但未來 write 無法預知，實作以切分點實現。瞬態邊因此在
寫入當下處理，不被延後到 segment 結束；效能模型須計入
IO write 頻率（第 9 節量測項）。

**合併語意**：同段重複點亮只處理一次，OR 冪等。
前提是 update 看目前狀態重算、不數次數：event queue 保留次數與順序，
dirty 把次數丟掉，狀態型子系統可丟棄次數；需要計數處
（FIFO pop、cascade 進位）由 callback 內部算完。
瞬態型邊不適用合併（第 2 節）。

**兩階段輪次**：收集與處理分開，不遞迴呼叫。
掃描迴圈以 pseudocode 定死，文字只作註解：

```text
while dirty != 0:
    round = dirty; dirty = 0        # 收集階段結束，取快照
    for node in scan_order:         # 處理階段，依完整掃描序
        if round has node:
            dirty |= update(node)   # 新通知進下一輪，不遞迴
# dirty == 0：段內穩定，跳到最近 deadline
```

同輪內較後節點看到較前節點的最新狀態；本輪新點亮的節點
（不論順序前後）進下一輪處理，反向邊不另等下一段，
但已知回邊鏈必須證明終止（第 3 節），未證明的回邊降為 1 邊，
保證迴圈不繞圈。

**菱形傳播**（A→B、A→C、B→C）依掃描順序分兩種，
等價性取決於 C 的時間邊界類別（第 2 節），不是順序本身：

- 順序 A→B→C：B 再點亮 C 時 C 本來就亮，合併一次；
  掃到 C 同時看到 A 與 B 效果，只做一遍。
  C 是純狀態邊時等價；C 是 tick 邊界邊時，須另外證明
  現行 tick 中 C 的處理點本來就在 A、B 效果都成立之後，
  否則合併會讓 C 提前看到 B 的效果。
- 順序 A→C→B：C 先處理只看到 A，之後 B 點亮 C，
  C 進下一輪再處理；C 做兩遍，第二次看到 B。
  C 是純狀態邊、且兩輪之間無觀察者時，與現行 tick 中
  C 下一 cycle 再看到 B 的可觀察結果等價。
  C 是 tick 邊界邊時不等價：第二遍把副作用提前到
  原 tick 時間邊界之前，必須改走同步鏈、延遲邊，
  或把段切在原 tick 邊界處分開處理。

分派與守衛：

- 分派用 enum 代號 + `switch`，不用 function pointer：
  節點固定 9 個，彈性用不到，還擋 inlining、遮蔽呼叫關係；
  switch 跳表效能同級，且與節點表逐行對照。
- 守衛條件寫在各節點 update 內的 `if`，mask 只管「可能點亮誰」。
- Development build assert：update 回傳集合 ⊆ `neighbors[i]`，
  且新登記 deadline 嚴格在未來（第 4 節規則 2）。

## 6. How：保留現行 tick 順序，DMA 同步寫入鏈是不可拆的即時段

決定：**保留現行 tick 內部順序，不改嚴格時間序。**
這是等價性改造，不是行為修正；改嚴格時間序會改變 HBlank DMA
與 timer/audio 的相對時刻，屬於另一個行為變更，
驗收標準與風險都不同，不能混在同一變更；日後要修正獨立成案。

現行順序（`gba_system.cpp` 的 `tick()`）：

1. RTC 累加
2. `tickMultiplayer`（倒數、完成、IRQ_SERIAL）
3. `tickNormalSerial`（倒數、RFU/normal 完成、IRQ_SERIAL）
4. `audio.advanceCycles`（PSG、Direct Sound 混音、sample、frame sequencer）
5. `tickTimers`（prescaler、overflow、FIFO pop、sound DMA 請求、timer IRQ、cascade）
6. Display 迴圈（960/1232 邊界拆分、DISPSTAT/VCOUNT、HBlank 渲染與 DMA、
   VBlank framebuffer 複製與 DMA、VCount IRQ）

入口 `stepCpu()`：先檢查喚醒/IRQ，執行一條指令（bus 寫入先發生），
再 `tick(cycles)`；IRQ 在下一指令前檢查。
注意這不是嚴格時間序：serial/audio/timers 以整段 cycles 先推進完，
display 邊界後處理；多 cycle 指令跨過 HBlank 時，
timer/audio 整段推進發生在 HBlank DMA 之前。
現行順序就是掃描序的前段（第 5 節）：較早節點更新對較晚節點
同輪可見，反向點亮進下一輪（第 3、5 節回邊規則）。

**Batching 基本單位**：等價單位是一次 `stepCpu()` 迭代——
IRQ 檢查、指令執行（bus 寫入同步發生）、`tick(result.cycles)`。
Deadline batching 把多個迭代合成一段執行，但段的處理
必須能還原成原迭代序列的可觀察結果；固定掃描順序只是
其中一條，不足以單獨保證跨邊界等價。規則如下：

1. **指令內 span 不拆**：一條多 cycle 指令的 `tick(cycles)`
   是原子順序單位。即使 span 內同時跨過 timer overflow 與
   HBlank 邊界，也維持現行非時間序：serial、audio、timers
   整段先推進，display 邊界後處理。Scheduler 不得在 span 內
   依真實 deadline 先後重排（那是改行為，不是等價改造）。
   Deadline 切段只能切在指令邊界（第 8 節）。
2. **跨指令 span 要切在順序會變的邊界**：`tick(a+b)` 一般
   不等於 `tick(a)` 後 `tick(b)`。例：前一指令跨 HBlank、
   後一指令 timer overflow，逐指令順序是 HBlank DMA 先；
   合成一段整段推進則 timers 先、display 後，順序反轉。
   因此段不得跨越「會改變 tick 內相對順序的事件組合」：
   段內只要同時含 serial/audio/timer 事件與 display 邊界，
   就必須在最早的該類邊界所屬指令邊界切段，
   每個子段依上述 tick 順序處理，再繼續下一子段。
   實作上即 deadline 取全部來源最小值、段在最近 deadline
   的指令邊界結束，不跨過它去合併後面的事件。
3. **Bulk advance 需逐子系統證明 chunk 不變性**：
   子系統以整段 cycles 一次推進，必須證明與逐指令
   `tick(cycles_i)` 序列結果相同，含餘數與相位：
   RTC 累加、serial 倒數與完成、audio sample 相位與
   frame sequencer、timer prescaler 餘數與 overflow 次數／
   cascade／sound DMA 觸發點、display 邊界迴圈。
   未證明的子系統，其 deadline 就是切段點，不 bulk 跨過。
4. **Bus read 是觀察點**：CPU 讀取時間相關暫存器
   （DISPSTAT、VCOUNT、IF、timer counter 等）時，
   讀到的值必須是該指令時刻的值。實作二選一：
   讀取時由起始時間推導（第 2 節右欄），或在該指令前切段
   先把子系統推進到該時刻。不得讓 batching 使讀值變舊。
   DMA 同步鏈內的讀取同理，以其觸發點時刻為準。

**限定語意與實作策略**：本規格的等價主張只涵蓋上述限定語意，
不宣稱任意 delta 輪次與任意 batching 都等價。實作策略沿用
既有 halt fast-forward 的事件邊界作法，不另發明一套：
跳躍只跨越無事件區間，停在最近事件前一 cycle
（`haltFastForwardCycles()` 現行作法：最近 display 邊界、
timer overflow、serial 完成、audio frame-sequencer edge
取最小值減一），事件 cycle 本身走原路徑——
`stepCpu()` 指令邊界檢查 IRQ、指令同步寫入、
`tick(cycles)` 依原順序處理。Deadline slot 與 dirty mask
的角色是算出「最近事件在哪、誰被點亮」，不是把事件處理
搬進自由傳播輪次；純狀態邊（IF bit 等）才准在段內重算合併。

不可延後、不可合併的同步副作用（現行 code 即同步鏈，
scheduler 化後維持原觸發點與次數）：

- Timer overflow → Audio FIFO pop → DMA refill 請求
  （`incrementTimer` → `audio_.onTimerOverflow` →
  `requestSoundDma` → `triggerDma`，同一呼叫堆疊；
  overflow 次數與 cascade 進位在此算完）。
- Display 邊界 → HBlank/VBlank DMA（display 迴圈內同步觸發；
  HBlank 先 DMA 後設 IRQ、VBlank 先設 IRQ 後 DMA，順序照現行）。
- CPU/DMA bus write 的副作用（flush、DMA 啟動、timer reload、
  serial 啟動、audio FIFO/register 寫入），在寫入當下完成。

其餘未列明的副作用，實作前逐項對照 code 歸入純狀態或
同步鏈；歸不進去的就切段走原路徑，不擴充本規格成硬體手冊。

共享狀態：`io_[0x400]` 被多節點改寫（IF、DISPSTAT、VCOUNT、timer control），
dirty 化前需定義每欄位 owner：誰寫、誰讀、寫入是否點亮讀者。
`write16/32` 拆 byte/halfword 依序執行，副作用可能觸發兩次
（DMA control 高 byte 在第二 byte 觸發）；此原子性語意保留，
規格只記錄、不「修正」。

**DMA 同步寫入鏈是不可拆即時段**：`triggerDma` 內寫入走一般 bus 路徑，
可觸發 display flush、serial 啟動、audio FIFO、timer reload，
全部在同一呼叫堆疊同步完成；整段執行完才回 scheduler，
中間不插入 deadline 處理，CPU 不可觀察 DMA 中間狀態。

- DMA 無 deadline，只被 0 邊點亮（CPU write timing=0、
  Display HBlank/VBlank、Audio FIFO refill）。
- `dmaActive_` 擋 DMA → DMA 遞迴，保留。
- DMA IRQ 目前未實作（`triggerDma` 內未設 IF），已知缺口，
  不在本規格範圍補上。

## 7. How：RFU / Remote 用 checkpoint，不進 deadline 系統

原則：外部非同步狀態不是純時間函數，不進 deadline 系統，
既有 checkpoint 語意原樣保留。名詞定義：checkpoint 是
`runFrame()` 內檢查外部 link 狀態的停頓點；pump 是在
checkpoint 推進 transport 收送的動作；stall 是資料未就緒時
`runFrame()` 提前返回、不讓 guest 繼續的狀態。

現況（PR #41 merge 後）：RFU completion mode 只剩 AsyncAdapter。
TX/RX 獨立 stream：本機傳輸進入有界 transport 後即本地完成，
不等待網路往返；對端封包之後獨立進入 RX。
Link Cable remote 路徑同樣有 buffered protocol 與 stall checkpoint。

- **Pump 時機**：`runFrame()` 內依每幀八等分排程 pump
  （`nextNetworkPoll` 每 `CYCLES_PER_FRAME / 8` cycles 推進一格，
  到點才 pump；stall 提前返回、額外 pump 點等使實際次數
  不是固定 8 次），RFU 與 Cable buffered 共用此節奏。Pump callback 可能執行中斷線並清除自己，
  呼叫端必須先保存 callback、返回後重新檢查狀態。
- **Stall checkpoint**：remote word 未到、buffered data block 未就緒、
  或 frame pacing 要求等待時，`runFrame()` 直接返回並標記 stalled，
  不讓 guest code 跑過未完成傳輸，不捏造 receive word 或完成 IRQ。
  這些停頓點 scheduler 不得跨越。
- **跳躍停用條件**：link peer、remote link 或 remote RFU 任一啟用時，
  halt fast-forward 停用，維持一 cycle 節奏，讓 network polling、
  stall checkpoint 與 linked-frame 交錯時刻不變。
- **閒置合併**：CPU 仍逐指令檢查 IRQ、pump 和 stall。遠端 RFU
  與要求 buffered protocol 的 Cable 主機、已啟用 buffered protocol
  的子機，在兩種 Serial 都閒置時沿用本地 deadline。Cable 若有
  待送資料塊或排隊的 start，仍逐指令 tick。RFU slave clock 可能
  等待無線事件，故即使本機有倒數，忙碌期間也不合併。
- **結清時機**：定期 pump 前先 flush，避免把先前週期算到新收到的
  狀態。Cable 子機在自主 pulse 前也先 flush，再啟動倒數並計算
  VBlank 距離。IO 存取、幀末、stall 與 CPU 失敗返回前結清。
- **逐指令路徑**：其餘聯機狀態或設定 `LOTUSGBA_DISABLE_EVENT_SCHEDULER` 時，
  每條指令照常執行 `tick()`，只標記 `schedulerDirty_`。此路徑不使用
  deadline。恢復合併時，第一條指令在比較累積週期前重算 deadline。
  `testTimerDeadlineAfterLinkDisconnect` 驗證斷線後首幀的 timer IRQ 時機。
- **Serial deadline 邊界**：本地倒數完成是 deadline（第 4 節），
  「對端資料到達」不是；完成時刻可登記，資料就緒只能在
  checkpoint 確認，兩者不可混為一談。

Link 路徑等價性由交換矩陣驗證（第 9 節第 3 項），不以 deadline 推導宣稱。

## 8. 邊界：隱藏限制，必須句式

以下限制必須遵守，違反即規格違反：

- 跳躍必須有 frame 邊界 cap：最近 deadline 再遠，
  也最多跳到這一 frame 結束，`runFrame` 必須交出畫面與音訊，
  不得 overshoot 到下一 frame。
- 一個 slot 必須只對應一個事件來源；同一來源重新登記 deadline
  等於取消舊排程（覆寫）。Deadline 只是叫醒時間，不帶工作 payload，
  工作由 node 醒來時看自身狀態算出，因此不會後發先至；
  兩個不同工作必須是兩個來源、兩個 slot，不得塞進同一 slot。
- Savestate 載入與 reset 時，全部 deadline 與 dirty mask
  必須清除並依載入後狀態重算，不得沿用舊排程。
- 同一時間多個 deadline 到期，處理順序必須與 tick 順序（第 6 節）
  一致，不得依 slot 陣列位置隨意決定。
- 跳躍只能發生在 CPU 指令邊界，不得切進一條指令中間；
  IRQ 檢查時機維持下一指令邊界（第 6 節）。
- Input 取樣時機必須固定在既有時刻，不得隨跳躍長度漂移，
  否則同一輸入序列的 replay 結果會不一致。
- Tick 邊界邊（第 2 節時間邊界欄）不得進 delta cycle 輪次
  提前或延後處理；未分類或未證明的邊必須當 tick 邊界邊。
- 段不得跨越會改變 tick 內相對順序的事件組合（第 6 節
  batching 規則 2）；指令內 `tick(cycles)` span 不得拆分重排。
- 最近 deadline 快取失效時（第 4 節），必須在下次查詢前
  線性掃描重算，不得用過期快取決定跳躍長度。

## 9. 驗收：等價先驗證，效能再量測

等價性驗收，改造前後輸出必須一致：

1. **音訊波形逐 frame 比對**：同一輸入、同一 frame 數，
   逐 frame sample 數與波形 checksum 一致。Audio sample 產生點對齊
   是本改造最容易出錯處，波形比對是主要守門員。
2. **Framebuffer checksum**：逐 frame 或固定 frame 數後比對。
3. **寶可夢交換矩陣**：既有代表性寶可夢跨版本交換／對戰組別全跑，
   含 save counter 推進與冷重開讀檔。
   Serial/RFU 雖保留 checkpoint，仍須驗證 scheduler 改造未改變其可觀察行為。
4. **Frame 邊界全檢查 assert**（development build）：
   每幀邊界跑一次舊式全檢查，與 dirty/deadline 路徑狀態比對，
   抓漏邊與 deadline 累積誤差；抓不到幀內時刻偏移與 audio 對齊，
   那是第 1、2 項的工作。
5. **Sanitizer 抽驗**：release 前以 UBSan+ASan build 跑測試套件
   與代表性場景，無報告。只涵蓋執行到的路徑，是抽驗不是驗證全部路徑。
6. **CI 合成測試與既有測試套件**：`make test-gba` 全過，CI 各平台綠燈。
7. **時序等價定向測試**（合成場景，逐項對照改造前行為）：
   同一指令 span 內 timer overflow 與 HBlank 同時跨越
   （維持 timers 先、display 後）；相鄰指令分別跨 HBlank 與
   timer overflow（維持逐指令順序，不因 batching 反轉）；
   菱形傳播中 C 為 tick 邊界邊時不提前處理；
   batching 段內 bus read 時間相關暫存器讀值不變舊；
   最近 deadline slot 被取消／延後後快取失效並重算，
   不以過期時刻 wakeup。

把關三層：CI 合成測試、frame 邊界全檢查 assert（第 4 項）抓漏邊、
寶可夢交換矩陣守等價；表格漏了邊，assert 與矩陣抓到後回頭補表。

效能驗收：同一場景、同一量測方法的前後對照，附量測環境；
只報比例不外推到其他硬體。缺的量測（實作前／prototype 時
在私人機器跑）列為驗收項：

- Dirty popcount 分布：代表性場景（地圖站立、走動、戰鬥、交換）
  每 segment 點亮幾個 node，驗證 1–3 個的推估。
- Segment 長度分布：deadline 間隔的平均／中位／最小值，
  檢查 audio sample 是否把 segment 切太短。
- IO write 頻率與 flush 守衛成立率：決定切分點與點亮頻率。
- Tick 檢查本身（扣掉真正做事部分）佔 frame time 的比例，
  算理論上限收益。
- Scheduler 開銷：slot 線性掃描、mask 掃描、deadline 重算成本。
- A15 實機前後對照：同一場景 FPS 與 audio underrun 次數。

## 附錄：未確定事項

- 範圍順序：先改善 GBA，再套 GB；`DmgApu`（GB APU，
  `DmgApu::advanceTCycles` 逐 T-cycle 迴圈）之後再處理。
  其 bulk advance 的 sample 序列不變（已確認 chunk-invariant）；
  audio deadline 精確切分點仍需實作前定案。
- 未定事項：PSG deadline 粒度、`io_` 欄位 owner 表
  （第 6 節逐欄位盤點）、DMA 同步鏈原子邊界、audio sample 對齊驗證。
- Tick 順序修正為嚴格時間序：不在本規格範圍，日後獨立評估。
