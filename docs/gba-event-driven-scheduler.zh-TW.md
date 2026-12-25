# LotusGBA Event-Driven Scheduler 規格書

狀態：2026-12-25 定稿。實作未授權；本文件只定設計與驗收標準，
deadline batching 實作另案進行。
盤點來源：2026-12-25 對 `gba_system.cpp` tick/write 路徑的盤點；
RFU 一節依 PR #41 merge 後（dev，AsyncAdapter 為唯一 completion mode）
的 code 現況撰寫。

## 1. 精神

有事才做事，沒事不 update。

現行實作是每條 CPU 指令後呼叫一次 `tick(cycles)`，tick 內依固定順序
請所有子系統各檢查一次。子系統數量不多（9 個），貴的不是單次檢查，
是頻率：一幀約 278k cycles，busy-wait 的遊戲一幀約 114k 條指令，
等於每幀十萬次全套檢查，絕大多數在確認「沒事發生」。

Event-driven 的做法：

- 每個子系統只在兩種情況下醒來：自己的 deadline 到期，
  或被其他子系統的更新點亮（dirty）。
- 連續狀態（timer 計數、目前 scanline、RTC 經過時間）不逐 cycle 累加，
  改為讀取時由起始時間與速率推導。
- CPU 一次跑到最近的 deadline，中間不碰 scheduler。
- 真正的事件時刻很少：display 邊界 228 次/幀、audio sample 數百次/幀、
  timer overflow 若干次。跳過等待才是收益大頭；dirty 傳播是正確性機制，
  保證被影響的子系統不會被漏掉。兩者一起做。

不用 event queue：子系統固定、數量少，固定 deadline slot 陣列加
dirty bit 就實現了 event-driven。Queue 適合事件來源動態、數量不定的場景，
在這裡只會帶來配置與排序成本。

## 2. 節點與 Graph

9 個節點，約 18 條有向邊，平均出邊約 2。Graph 稀疏，
dirty 傳播只走被點亮的子圖，不退化成全檢查。

Node 是子系統**類型**，不是個體：個體在 node 內部——
Timers node 含 4 個 timer 個體，DMA node 含 4 個 channel。
同類型個體間的連鎖（timer cascade）因此是 node 內部事務，
不算 graph 的邊（第 2 節鄰接表標「node 內部」）。
分組理由：同類型個體共用同一套 update 邏輯與 tick 順序位置，
拆成獨立 node 只會膨脹 mask 與掃描、還要處理個體間的
合併次數問題，沒有收益。硬體暫存器與個體行為的細節
查 Pan Docs 即可，本規格只寫我們的分組決策與理由，
不重述硬體文件。

| 節點 | 狀態 | 現行更新方式 | 可否讀取時推導 |
|---|---|---|---|
| CPU/IRQ | halted、喚醒 mask | 每指令 | 否 |
| Display | `frameCycle_`、已渲染 scanline | 每 tick 檢查、邊界做事 | 是（line/lineCycle） |
| Timers ×4 | counter/reload/prescaler | 每 tick | counter 是；overflow 是 deadline |
| Audio | FIFO、currentSample、phase | 每 tick | 部分；sample 週期、FIFO 由 timer 驅動 |
| DMA ×4 | source/destination、`dmaActive_` | 事件觸發、同步執行 | 無自有時鐘 |
| Serial | busy、倒數 | 每 tick 倒數 | 完成時刻即 deadline |
| RFU adapter | 多欄位 | serial 完成時 | 外部非同步，見第 8 節 |
| RTC | elapsedCycles | 每 tick 累加 | 是，可消節點 |
| Input | `pressedButtons_` | 外部設定 | KEYINPUT 讀取時計算 |

鄰接關係（0 邊／1 邊的定義見第 3 節）：

| 來源 | 目標 | Trigger 條件 | 即時/延遲 | 邊類型 |
|---|---|---|---|---|
| Display | DMA | HBlank 且 timing=2、VBlank 且 timing=1 | 即時（0 邊） | 瞬態型 |
| Display | IRQ | HBlank/VBlank/VCount 且對應 enable | 即時（0 邊） | 狀態型 |
| Timers | Audio | overflow 且為 sound timer，FIFO pop | 即時（0 邊） | 瞬態型（計數） |
| Timers | IRQ | overflow 且 IRQ bit 設定 | 即時（0 邊） | 狀態型 |
| Timer n | Timer n+1 | overflow 且 cascade/enable | node 內部 | 瞬態型（計數） |
| Audio | DMA | FIFO ≤16，refill 請求 | 即時（0 邊） | 狀態型 |
| Serial | IRQ | 傳輸完成且 SIO_IRQ_ENABLE | 即時（0 邊） | 狀態型 |
| DMA | Display | 寫 VRAM/palette/OAM/IO≤0x56，flush | 即時（同步寫入鏈） | 瞬態型 |
| DMA | Serial/Audio/Timers | 寫 IO 走一般寫入路徑 | 即時（同步寫入鏈） | 瞬態型 |
| CPU write | Display | flush 條件成立 | 即時（0 邊） | 瞬態型 |
| CPU write | DMA | control 高 byte 寫入且 timing=0 | 即時（0 邊） | 瞬態型 |
| CPU write | Timers | enable 上升緣 reload；prescaler 變更清累積 | 即時（0 邊） | 瞬態型 |
| CPU write | Serial | SIOCNT/RCNT 啟動、中止、模式切換 | 即時（0 邊） | 瞬態型 |
| CPU write | Audio | FIFO/register 寫入、reset | 即時（0 邊） | 瞬態型 |
| IRQ | CPU | IF & IE 成立 | 延遲（1 邊，下一指令邊界） | 狀態型 |
| Link peer/remote | Serial | 外部封包到達 | Checkpoint（第 8 節） | 狀態型 |

每條邊在定義時就分類為**即時觸發**（0 邊，同一個 cycle 的
pipeline 內處理）或**延遲觸發**（1 邊，下一個 pipeline，
以 deadline 登記），上表「即時/延遲」欄即此分類。
分類是定義時靜態決定的，runtime 不臨場決定即時或延遲，
只判斷守衛條件成立與否：條件成立就照既定分類走，
不成立就什麼都不發生。Checkpoint 邊（第 8 節）是第三類，
不進即時/延遲分類。**node 內部**是第四類：四個 timer 同屬
Timers 一個 node，cascade 是 node 內部連鎖，不算 graph 的邊、
不走 dirty 通知，overflow 的同一時刻在 Timers update 內遞迴
把進位次數算完。不要把它廣義成 0 邊——0 邊的定義是標 dirty
同段處理，cascade 標自己 dirty 會被合併吃掉次數，語意正好相反。

邊類型決定這條邊能不能走 dirty 合併（合併語意見第 9 節）：

- **狀態型**：目標只看目前狀態重算（IF bit、FIFO 水位、IF & IE），
  中間值被合併掉不影響語意，走 dirty 點亮不會漏觸發；
  守衛條件在 update 當下以最新狀態判斷。
- **瞬態型**：條件短暫成立又消失、且硬體真的會對那個瞬間反應
  （HBlank 觸發 DMA、enable 上升緣 reload、flush 必須在寫入生效前、
  FIFO 寫入的資料本身），或次數本身有意義（overflow 計數、FIFO pop）。
  這類邊走 dirty 合併會被吃掉，必須走同步即時鏈：
  寫入或事件當下就處理完（第 7 節 DMA 鏈是代表），
  或由 deadline callback 在內部把次數算完，不靠通知次數。

### neighbors mask

Adjacency 以 bitmask 陣列表示，傳播就是 OR：

```cpp
enum class Node : uint8_t {
    Rtc, Serial, Audio, Timers, Display, Dma, Irq, Cpu, Input
};
// neighbors[i] = 節點 i 更新後可能點亮的節點集合（上限）
constexpr uint16_t neighbors[9] = { /* 依上表填 */ };
dirty |= neighbors[i];
```

Mask 是「可能通知」的上限，不是精確觸發：邊上的守衛條件
（例如 HBlank DMA 只在 timing=2 時）仍在各節點的 update 內以 `if` 判斷。
靜態 mask 的用途是讓傳播成本固定、且可用 assert 檢查
「update 回傳的點亮集合必須是 neighbors[i] 的子集」，
抓漏邊與多邊。

節點依賴圖（節錄主要邊，完整清單以上表為準）：

```mermaid
flowchart LR
    CPU[CPU write] -->|即時| Display
    CPU -->|即時| DMA
    CPU -->|即時| Timers
    Display -.->|延遲| IRQ
    Timers -.->|延遲| Audio
    Display -->|即時| DMA
    Audio -->|即時| DMA
```

實線是即時邊：同一個段內標 dirty 處理。虛線是延遲邊：
不馬上處理，先登記 deadline，時間跳到那裡才標 dirty，
進下一個段。

## 3. Delta Cycle 與分層求值：0 邊與 1 邊

求值模型是 delta cycle，也就是 HDL 模擬器（VHDL/SystemVerilog）
處理同一個時間點內互相影響的方式，學名分層求值
（stratified evaluation）：時間先停在一個段（segment），
段內的即時影響一輪輪傳播到穩定為止，才把時間推進到下一段。

邊因此分兩類：

- **0 邊（即時）**：影響在同一個段內傳播。來源更新後立刻點亮目標，
  目標在本段內依 tick 順序被掃到時處理，直到沒有新的點亮為止——
  這就是 delta cycle 的「傳播到穩定」。
  例：timer overflow → audio FIFO pop。
- **1 邊（延遲）**：影響不進本段，排到下一段。目標不立刻做事，
  只登記自己的 deadline；時間推進到該邊界或 deadline 時才醒來。
  例：IRQ → CPU 等下一指令邊界；display 等下一個 960/1232 邊界。

這裡不算任何距離、也不需要佇列：節點只有 9 個，
dirty mask 加固定順序掃描就完成一輪求值，
成本是一次 9-bit 掃描。直覺上 0 邊像「現在」、1 邊像「之後」，
如此而已。

抽象概念上這是一條 event queue，為了效能壓成兩個機制：
**current dirty mask**（現在要處理的）+ **future deadline slots**
（未來才到期的）。Deadline 到期時不走另一條路，
就是把該節點標 dirty，跟即時通知走同一條掃描路徑。

概念上 dirty 即時通知就是「deadline = 現在」的特例，
規格語言因此只用一種機制描述；實作仍保留 mask 與 slot 分開，
兩個理由：mask 的 OR 天然合併重複通知（第 9 節），
且掃描順序就是固定 tick 拓撲序；全 deadline 化後，
同時間事件的先後要另外用 priority 欄位表達，多一個出錯面，
每次覆寫 slot 也都要比大小、更新快取最小值。

即時或延遲在邊定義時就靜態分類（第 2 節鄰接表），
runtime 只判斷守衛條件成立與否，不臨場決定分類。

Segment pipeline：

```mermaid
flowchart TD
    A[收集：通知只 OR 進 dirty mask，不做事] --> B[處理：依 tick 順序掃描，亮的節點 update]
    B --> C{有新的點亮？}
    C -->|有，反向邊等下一段| B
    C -->|無，段內穩定| D[跳到最近 deadline]
    D -.->|到期標 dirty| A
```

虛線是延遲／跳躍：段內穩定後時間才往前跳，
deadline 到期把節點標 dirty，回到收集階段進下一個段；
實線是同段內的即時傳播。

## 4. 邊界守門員切環

硬體本來有環：Display 觸發 DMA，DMA 寫入又 flush Display；
Timers 餵 Audio，Audio 請求 DMA，DMA 可以寫 timer register。
跨時間的環沒問題，時間會推進；危險的是零時間環——
同一個 cycle 內互相觸發、永遠不結束。

切法：邊界當守門員。HBlank、timer overflow、audio sample、
serial 完成這些 deadline 邊界把時間切成段：

- 段內沿 tick 順序單向傳播，是 DAG，不回頭。
- 反向影響（順序上較晚的節點影響較早的節點）付時間代價：
  等下一個邊界或自己的 deadline，也就是 1 邊。
- 現行 tick 的段長是 1 cycle；event-driven 只是把段拉長到下一個真事件，
  段內規則不變。

已知同段鏈的終止性：Display → DMA → Display flush 只渲染目前 pixel，
不重觸發 DMA；Timers → Audio → DMA → Timers 中，DMA 寫 timer register
只走 reload/control 路徑、不觸發 overflow，鏈在此斷開；
DMA → DMA 被 `dmaActive_` 擋住。

## 5. Deadline Slot 規則

Slot 以**事件來源**為單位，不是 node 為單位：
每個固定事件來源一個 slot（deadline 絕對 cycle + 優先序），
一個 node 可以擁有多個 slot——例如 Audio 有 sample 與
frame sequencer 兩個來源，Display 有 HBlank 與 VBlank 兩個來源，
Timers 每個 timer 各一個 overflow 來源。

Scheduler 取全域最近的 deadline，快取之，CPU 跑到該時刻為止
不碰 scheduler；到期時線性掃 slot 陣列（來源固定、個位數到十幾格），
把到期來源所屬的 node 標 dirty，走第 9 節同一條掃描路徑——
同一時間多個來源到期、或同 node 多個 slot 同時到期，
dirty 合併成一次 update。Node update 後重算自己擁有的所有 slot，
再算下一個全域最近 deadline。寫入路徑若改變某 slot，
用比較更新快取最小值，不全表重掃。

找最近 deadline 不用 priority queue：slot 只有十幾格，
直接線性掃描找最小值比 heap 的 log n 與配置便宜，
覆寫 slot 即取消舊排程，不需 lazy deletion；
再快取目前最近 deadline，CPU 跑到該時刻前不碰 scheduler，
登記新 deadline 只與快取比一次、較近才更新，不全表重掃。
掃描只發生在事件點（scanline／audio sample 頻率），不是 cycle 頻率。

不需要 event queue：事件來源固定且可枚舉，slot 陣列就是全部。
Queue 只在事件來源動態、數量不定且大量時才需要，
那不是本 scheduler 的形狀。

防重複觸發四條：

1. **先清 slot 再 update**：到期處理前把該 slot deadline 設為無限遠，
   node update 後重算自己所有 slot 時寫入下一個。
   忘記寫的結果是該事件來源停用，
   不是無限重觸發——失敗模式要選安全的。
2. **新 deadline 嚴格在未來**：`deadline > now`，違反 assert。
3. **週期事件用舊 deadline + period**，不用 now + period，
   避免漂移累積。Display 邊界、audio sample、frame sequencer 都適用。
4. **同 cycle 一輪**：同一時刻到期的節點依優先序各跑一次，
   以該時刻的快照為準；callback 新登記的同時刻事件進下一輪，
   不在本輪追趕。

各節點 deadline 候選：

- Display：由 `frameCycle_` 推下一個 960（HBlank 起點）/1232（scanline）邊界，
  228 次/幀。
- Timers：overflow 時刻 = prescaler × (0x10000 − counter) − 已累積餘數。
  Cascade timer 無自有 deadline，由前一 timer 的 overflow 在
  Timers update 內部遞迴進位（node 內部，見第 2 節），不走 dirty。
- Audio：sample 產生點與 frame sequencer（每 32768 cycles）。
  Direct Sound FIFO pop 由 timer overflow 驅動，不自設 deadline。
- Serial：本地倒數完成時刻即 deadline；對端資料就緒不是 deadline，
  見第 8 節 checkpoint。
- RTC：無事件，讀取時推導，節點可消。
- CPU halt：deadline = 最近能設 IF 且符合喚醒 mask 的事件；
  跳躍是 `tick(N)` 一次推進，不是跳過 tick；
  不可跨 link checkpoint 與 IntrWait mask 恢復邏輯。
  （現行 halt fast-forward 已是此形狀，通用 scheduler 吸收它，
  事件距離計算沿用。）

## 6. Tick 順序：保留現行順序

決定：**保留現行 tick 內部順序，不改嚴格時間序。**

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
display 邊界後處理。一條多 cycle 指令跨過 HBlank 時，
timer/audio 的整段推進發生在 HBlank DMA 之前。

保留的理由：

- 這是等價性改造，不是行為修正。改嚴格時間序會改變
  HBlank DMA 與 timer/audio 的相對時刻，屬於另一個行為變更，
  驗收標準與風險都不同，不能混在同一刀。
- 現行順序就是段內 DAG 的拓撲序（第 4 節）：dirty 掃描沿此序進行，
  較早節點的更新對較晚節點同段可見，反向影響等下一段，
  與現行「下一 cycle 才看見」等價。
- 若日後要修正時間序，獨立成案、獨立驗收。

共享狀態注意：`io_[0x400]` 被多節點改寫
（IF、DISPSTAT、VCOUNT、timer control）。
Dirty 化前需定義每個欄位的 owner：誰寫、誰讀、寫入是否點亮讀者。
`write16/32` 拆成 byte/halfword 依序執行，副作用可能觸發兩次
（DMA control 高 byte 在第二 byte 觸發）；此原子性語意保留不變，
規格只記錄、不「修正」。

## 7. DMA 同步寫入鏈：不可拆即時段

`triggerDma` 內的寫入走一般 bus 路徑，可以觸發 display flush、
serial 啟動、audio FIFO、timer reload，全部在同一個呼叫堆疊內同步完成。
這條鏈定義為**即時段**：整段執行完才回到 scheduler，
不可以在中間插入 deadline 處理，CPU 也不可觀察到 DMA 的中間狀態。

- DMA 本身無 deadline，只被 0 邊點亮（CPU write timing=0、
  Display HBlank/VBlank、Audio FIFO refill）。
- `dmaActive_` 擋 DMA → DMA 遞迴，保留。
- DMA IRQ 目前未實作（`triggerDma` 內未設 IF），記錄為已知缺口，
  不在本規格範圍補上。

## 8. RFU / Remote Checkpoint

原則：外部非同步狀態不是純時間函數，不進 deadline 系統。

現況（PR #41 merge 後）：RFU completion mode 只剩 AsyncAdapter 一種。
TX 與 RX 是獨立 stream：本機傳輸進入有界 transport 後即本地完成，
不等待網路往返；對端封包之後獨立進入 RX。Link Cable remote 路徑
同樣有 buffered protocol 與 stall checkpoint。Scheduler 設計必須
原樣保留以下既有 checkpoint 語意：

- **Pump 時機**：`runFrame()` 內每幀最多 pump 8 次
  （每 `CYCLES_PER_FRAME / 8` cycles 一次），RFU 與 Cable buffered
  路徑共用此節奏。Pump callback 可能在執行中斷線並清除自己，
  呼叫端必須先保存 callback、返回後重新檢查狀態。
- **Stall checkpoint**：remote word 未到、buffered data block 未就緒、
  或 frame pacing 要求等待時，`runFrame()` 直接返回並標記 stalled，
  不讓 guest code 跑過未完成的傳輸，也不捏造 receive word 或完成 IRQ。
  這些停頓點是 checkpoint，scheduler 不得跨越。
- **跳躍停用條件**：link peer、remote link 或 remote RFU 任一啟用時，
  halt fast-forward 停用，維持一 cycle 節奏，讓 network polling、
  stall checkpoint 與 linked-frame 交錯的時刻不變。
  Deadline batching 沿用同一原則：link 啟用期間，跳躍長度不得跨過
  下一個 pump 邊界（幀的 1/8）與任何 stall checkpoint；
  若無法證明不跨越，就退回逐指令推進。
- **Serial deadline 的邊界**：本地 serial 倒數完成是 deadline（第 5 節），
  但「對端資料到達」不是。完成時刻可登記，資料內容的就緒只能在
  checkpoint 上確認，兩者不可混為一談。

驗收上，link 路徑的等價性由交換矩陣證明（第 11 節第 3 項），
不以 deadline 推導宣稱。

## 9. Dirty Mask 掃描與分派

實作形狀：

- `dirty` 是 9-bit mask。點亮 = OR；同段重複點亮自動合併，
  一個節點一段最多 update 一次（除非被後續 0 邊再次點亮且順序未掃過）。
- 掃描依 tick 順序（第 6 節）固定進行，只 update 被點亮者；
  update 回傳它點亮的集合，OR 進 `dirty`；
  掃描中順序較後的目標本段處理，較前的目標留待下一段（1 邊語意）。

**合併語意**：同一時間被點亮多次，收集起來只處理一次——
OR 是冪等的，標五次跟標一次一樣。成立的前提是 update 是
「看目前狀態重算」，不數事件次數：event queue 保留次數與順序，
dirty 把次數丟掉，狀態型子系統丟得起。真的需要計數的地方
（FIFO pop 次數、cascade 進位）由 deadline callback 自己在內部算完，
不靠通知次數。瞬態型邊不適用合併，分類與處理方式見第 2 節。

**兩階段輪次**：點亮（收集）與處理分開，不遞迴呼叫。
通知只是把 bit OR 進 mask，不做事；處理階段依 tick 順序掃 mask，
亮的節點 update，update 產生的新通知再 OR 進 mask；
掃完看有沒有新亮點，有就再掃一輪，直到穩定——
這就是 delta cycle 的輪次。鏈狀傳播（A 點亮 B、B 點亮 C）
在掃描過程中依順序一個一個做，每個節點看到最新狀態，
不是全部收集完才一起做。保證終止的原因：段內只有往前
（順序後面）的邊能在同段傳播；反向邊（點亮排在自己前面的節點）
一律等下一段，不在同段重掃，不會繞圈。

**菱形傳播**（A→B、A→C、B→C）依掃描順序分兩種，
兩種都與現行 tick 行為等價，順序決定語意：

- 順序 A→B→C：A 點亮 B 與 C，B update 又點亮 C，
  C 的 bit 本來就亮著，合併成一次；掃到 C 時它同時看到
  A 與 B 的效果，只做一遍。
- 順序 A→C→B：A 點亮 C，掃到 C 先處理（只看到 A 的效果），
  之後 B 才點亮 C，但 C 已掃過，這次點亮等下一段；
  C 總共做兩遍，第二次看到 B 的效果。
  這正是現行 tick 裡 C 排在 B 前面的行為：
  先看到 A、下一 cycle 才看到 B。
- 分派用 enum 代號 + `switch`，不用 function pointer：
  節點固定 9 個，function pointer 的彈性用不到，
  還擋 inlining、讓除錯時看不見呼叫關係。
  Switch 跳表效能同級，且與規格的節點表逐行對照。
- 守衛條件寫在各節點 update 內的 `if`，mask 只管「可能點亮誰」。
- Development build 加 assert：update 回傳集合 ⊆ `neighbors[i]`，
  且新登記 deadline 嚴格在未來（第 5 節規則 2）。

## 10. 隱藏限制（必須句式）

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

## 11. 驗收方式

等價性驗收，改造前後輸出必須一致：

1. **音訊波形逐 frame 比對**：同一輸入、同一 frame 數，
   逐 frame sample 數與波形 checksum 一致。Audio sample 產生點對齊
   是本改造最容易出錯處，波形比對是主要守門員。
2. **Framebuffer checksum**：逐 frame 或固定 frame 數後比對。
3. **交換矩陣**：既有代表性 link 交換組別全跑，
   含 save counter 推進與冷重開讀檔。Serial/RFU 路徑雖保留 checkpoint，
   仍須證明 scheduler 改造未改變其可觀察行為。
4. **Frame 邊界全檢查 assert**（development build）：
   每幀邊界跑一次舊式全檢查，與 dirty/deadline 路徑的狀態比對，
   抓漏邊造成的狀態不一致與 deadline 累積誤差。
   注意它抓不到幀內時刻偏移與 audio 對齊問題，那是第 1、2 項的工作。
5. **Sanitizer 抽驗**：release 前以 UBSan+ASan build 跑測試套件
   與代表性場景，無報告。只涵蓋執行到的路徑，是抽驗不是證明。
6. **既有測試套件**：`make test-gba` 全過，CI 各平台綠燈。

效能驗收：同一場景、同一量測方法的前後對照，附量測環境；
只報比例不外推到其他硬體。

## 附錄：未確定事項

- PSG（`DmgApu::advanceTCycles`）內部逐 T-cycle 迴圈，
  bulk advance 的 sample 序列不變（已確認 chunk-invariant）；
  但 audio deadline 的精確切分點仍需在實作前定案。
- `io_` 欄位 owner 表（第 6 節）待實作前逐欄位盤點。
- Tick 順序修正為嚴格時間序：不在本規格範圍，日後獨立評估。
