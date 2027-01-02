# LotusGB 網站維護指南

日常更新只需修改 [data.json](data.json)，再從儲存庫根目錄執行 `python3 docs/generate.py`。中英文頁面會一起更新。請將產出的 HTML 與來源檔一併提交，讓搜尋引擎能直接索引兩種語言的內容。

## 檔案分工

| 檔案 | 用途 |
| --- | --- |
| [data.json](data.json) | 存放兩種語言共用的版本、日期、量測數字、連結與驗證狀態。 |
| [template-zh.html](template-zh.html)、[template-en.html](template-en.html) | 管理繁中與英文版面及文案。共用數字使用 `{{佔位符}}`，例如 `{{gen1_before}}`。 |
| [generate.py](generate.py) | 檢查驗證狀態、計算衍生數值，將共用資料填入兩份模板。 |
| [index.html](index.html)、[en/index.html](en/index.html) | 繁中與英文靜態頁面。請勿手改，下次產生時會覆寫。 |

## 日常更新

1. 編輯 `docs/data.json`。換版時更新 `version` 與發布日期 `releaseDate`，另用 `pageUpdated` 記錄網頁更新日期。日期格式為 `YYYY-MM-DD`。共用連結放在 `links`。
2. 更新量測結果時，依 `metrics` 中的 `id` 找到對應世代，填入加速前後的秒數 `beforeSeconds` 和 `afterSeconds`。改善百分比、加速倍數與長條寬度由程式計算，請勿手填。
3. 從儲存庫根目錄執行下列指令，產生兩個頁面、執行回歸測試並檢查差異。

   ```sh
   python3 docs/generate.py
   python3 docs/test_generate.py
   git diff -- docs/
   ```

4. 預設搜尋會略過產生的 HTML。更新後請明確指定 `docs/index.html` 與 `docs/en/index.html` 搜尋及檢查輸出，例如 `rg -n '<title>' docs/index.html docs/en/index.html`。確認兩種語言的數字、日期及連結一致，再將來源與更新後的兩份 HTML 一併提交。若遇到未填的佔位符，請核對模板名稱與產生器提供的欄位，修正後重新產生。

## 驗證與宣稱範圍

寫入任一頁面前，產生器會檢查 `verified`。下列組合必須各有一列，且每列的 `status` 都必須是 `pass`。缺列、重複、多出其他項目、平台不符或未通過時，程式會停止，兩份頁面都不會更新。

| id | platform |
| --- | --- |
| `gen1` | `GB/GBC` |
| `gen2` | `GB/GBC` |
| `gba` | `GBA` |

配對名稱與驗證說明寫在模板中。程式只檢查資料欄位，維護者仍須核對實測紀錄。新增宣稱前先取得對應的驗證證據，再同步更新兩份模板。未驗證的項目不宣稱支援。

- 75 ms 代表模擬單向延遲，不能解讀為實測 ping 或連線延遲上限。
- 對戰只宣稱已驗證的代表組。交換通過不能推論同一配對的對戰也通過。
- 跨世代交換（時光膠囊）尚未完成驗證。日文版仍在實驗中，不列為支援。
- iOS 尚未正式發布。

最新條件與限制以[專案 README](../README.md)、[GB／GBC 連線指南](gb-link-play.md)及 [GBA 連線指南](gba-link-play.md)為準。

## 版面原則

延續扁平化蓮花主題，優先使用系統字型，以 Noto 作為備援，不外連字型服務。插圖採抽象圖形，不使用官方遊戲素材。

## 上線與待辦

GitHub Pages 的發布來源為 `main` 分支的 `/docs` 目錄。合併並部署後，檢查[繁中首頁](https://jiayeli-hualien.github.io/LotusGB/)與[英文首頁](https://jiayeli-hualien.github.io/LotusGB/en/)能否互相切換。

- **buildbot 與巴哈姆特**目前的 `links.buildbot` 和 `links.bahamut` 都是 `null`，頁面會自動隱藏對應連結。取得網址後填入 `data.json`，再重新產生頁面。
- **分享預覽圖**目前兩份模板的 `og:image` 都以相對路徑指向 SVG，部分平台可能無法顯示。備妥 PNG 後，將兩份模板改為指向同一張 PNG 的完整 HTTPS 網址，再重新產生頁面。
