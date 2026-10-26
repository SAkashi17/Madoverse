# 立体視モードの3面を1台のMacBookから直接出す（Sidecar・AirPlay、2026-10-23）

利用者の決定（2026-10-23）：「表示経路はiPadのSidecar、MacへのAirPlayを想定していたので一旦それで作ってみて。ラグが気になるようだったら別の方法を試すことにしよう」。
機材：前と横がMacBook 1台ずつ、上がiPad（水平に寝かせて上向き）、箱は1辺30 cm（[stereo-island.md](stereo-island.md)）。Window（`madoverse-window`、Madoverse.app）を動かす
MacBookの内蔵画面を1面にし、iPadはSidecar、もう1台のMacBookはAirPlayの受信側として、macOSの拡張ディスプレイにする。どの面をどの機器にするかは利用者が決める
（案：前A＝このMacBook、横B＝AirPlayのMacBook、上C＝iPad）。以前のWi-Fi越しのブラウザ表示では往復120〜490 msの遅れがあった（SPEC 20.2節）。

SPEC 13.5節（面間の表示スキューと遅延）・18.3節（体験モードの受入値）。ここに書くことは、実機で測るまで目標であって合格ではない（SPEC 0.5節）。

## 1. 仕組み

```text
Window（このMacBook、描画は1つのOpenGLの文脈）
  1巡：眼・素材・世代を1度だけ決め、A・B・Cを描く（SPEC 7.3節）
   ├─ 内蔵画面の全画面の窓：レンダラー自身の文脈（スワップ間隔1、画面の更新ごと＝120 Hz）……ループを刻む
   ├─ AirPlayの拡張ディスプレイの全画面の窓：レンダラーと物を共有する文脈（スワップ間隔0）。Bの絵をそのまま転写
   └─ Sidecarの拡張ディスプレイの全画面の窓：同じ。Cの絵を転写
  FrameSetの公開（JPEG・/view・記録）は今までどおり render_target_hz（30組/s）ごと
macOS：拡張ディスプレイの絵を圧縮してAirPlay・Sidecarで送る（ここの遅れが測る対象）
```

- 1巡の3面は同じ `submit` の結果で、同じ眼・同じ素材の時刻・同じ世代（SPEC 7.3節）。面ごとに眼や時刻を変えない。内蔵画面以外の転写は、内蔵画面の更新を待つ前に渡す。
- 面の絵は、その面の出力の大きさ（`output_size_px`）で描き、ディスプレイの全画面へ拡大・縮小して貼る（縦横比は面の実寸に合わせて測る、3章）。内蔵画面でノッチがあれば、今までどおり
  面の形に近い方（画面全体かノッチの下）を使う。
- 実装：`include/madoverse/display_map.hpp`（どの面をどのディスプレイに出すか。表示を開かずに試験できる）、`include/madoverse/display_presenter.hpp`・
  `src/madoverse/display_presenter_macos.mm`（窓と文脈）、`src/madoverse/fake_presenter.cpp`（試験用：窓を開かない）、`src/madoverse/window_app.cpp` の表示の部分。

### 1.1 面とディスプレイの対応（面の設定の `display`）

面の設定（`screens*.json`）の各面に、その面を出すディスプレイを1つ書く：

| 書き方 | 意味 |
|---|---|
| `"display": {"builtin": true}` | このMacBookの内蔵画面 |
| `"display": {"name": "…"}` | macOSでのディスプレイの名前（`NSScreen.localizedName`）が完全に一致するもの |
| `"display": {"uuid": "…"}` | Core GraphicsのディスプレイのUUID（`CGDisplayCreateUUIDFromDisplayID`、大文字小文字は問わない） |

- つながっているディスプレイの名前とUUIDは `./build/madoverse-window --list-displays` で見る（JSON。何も開かない）。SidecarやAirPlayの拡張ディスプレイの名前とUUIDが、つなぎ直しても
  同じかは実機で確かめる（not_run）。まず `name` で書き、同じ名前が2台あれば `uuid` にする。
- どの面にも `display` がなければ、今までどおりアンカー面（A）を内蔵画面に出す（窓モードの `window_1_macbook` は何も変えなくてよい）。`display` のない面は自分の窓に出さず、
  今までどおり描いてFrameSetとして公開する（`/view/{面}` のページで見られる）。
- 同じディスプレイを2つの面に書くこと、無効な面に書くことは、読込で拒否する。
- 実行設定（`runtime.json`）には何も足していない。

### 1.2 ディスプレイが抜けた・増えたとき

- 書いたディスプレイがつながっていない面は `missing`（同じ名前が2台なら `ambiguous`）。その面は描画と公開を続けるが、どこにも表示しない。**別のディスプレイへは移さない。**
- SidecarやAirPlayが切れたら、macOSがその窓を別の画面へ動かす前に隠し、次の巡回の境目で設定し直す。残りの面はそのまま続ける。
  状態の `notice`（6秒）と `display.events` に「面Cの表示先（iPad）が外れました。残りの面で続けます」（アプリはこれを内蔵画面の上の案内に出す）、
  ログ（`~/Library/Logs/Madoverse/madoverse-window.log`、端末なら標準エラー）に
  `madoverse-window: display: surface C shown -> missing (iPad)` と書く。
- 同じディスプレイ（名前・UUIDで）がつながり直したら、同じ窓でその面をまた出す（`missing -> shown`）。ループを刻むのは、内蔵画面が面を出していれば内蔵画面、なければ最初に出せた面のディスプレイ。
- 状態 `/api/v1/status` の `display`：今までのキー（`surface`・`drawable_px`・`refresh_hz`・`presented`・`publish_every`・`last_flush_ms`・`max_flush_ms`）に加えて、
  `outputs`（面ごとの表示先・`state`・理由・ループを刻むか・名前・UUID・画素）、`connected`（つながっているディスプレイ）、`events`（最近の抜き差し）、`changes`、`last_error`、`timecode`。
- 面の設定の再読込（SIGHUP）とモードの切替でも、その設定の表示先で設定し直す（窓モード→立体視モードで、AirPlayとSidecarの窓が開き、戻すと閉じる）。

### 1.3 モードの選択（Madoverse.app）

- `--present`（アプリ）のとき、モードの面の設定に書いた表示先がつながっていなければ、そのモードは選べない（`reason_code` `displays_missing`、理由は
  「面Bの表示先（「MacBook Air」）がつながっていません。…」）。アプリのメニューの「モード」は、今までどおり状態の理由を灰色で出し、選べなくする。
- 立体視モードを選べるようにするには、実行設定の `experience_screens.stereo` に3章で作る面の設定を書き、`phone.enabled`・`phone.interface` も書く（M13の決まり。立体視モードの間、スマートフォンの待受がそのLANのインタフェースに開く、M14・SPEC 13.6節）。
  アプリの実行設定（`app.json` が指す runtime）を書き換えるのは利用者に確かめてから。
- 表示の窓を隠す（⌘O「窓を隠す」）のは内蔵画面の窓だけ。ライブラリの窓を開いている間も、ほかのディスプレイの面は出し続ける。

## 2. つなぐ（利用者の操作。Madoverseはシステム設定を変えない）

1. iPad（Sidecar）：コントロールセンターの「画面ミラーリング」かシステム設定の「ディスプレイ」でiPadを選び、**拡張ディスプレイ**（「個別のディスプレイとして使用」）にする。
   iPadのサイドバーとTouch Barは切る（システム設定→ディスプレイ→iPad。出ていると、Macの絵が出る範囲が狭くなる）。
2. もう1台のMacBook（AirPlayの受信側）：受信側で「AirPlayレシーバー」を入れ、このMacから画面ミラーリングでそのMacを選び、**拡張ディスプレイ**にする。
3. 置き方（システム設定→ディスプレイ→配置）は、表示の対応に関係しない（面は名前・UUIDで決まる）。マウスが迷わない並びにしておく。
4. `./build/madoverse-window --list-displays` で3台が見えることと、それぞれの `name`・`uuid`・`size_pt`・`size_px`・`refresh_hz` を控える。

## 3. 3面の実寸を測って面の設定を作る

[screen-measurement.md](screen-measurement.md) と同じく、測るのは「Macの絵が光っている範囲」（有効画像領域）。AirPlayの受信側やSidecarでは、Macの絵の外の黒い帯・枠は含めない。
測った値は個人の設置情報なので `local/`（Git管理外）に置く。

### 3.1 測るもの（mm）

| 面 | 記号 | 測るもの |
|---|---|---|
| 前 A（このMacBook） | W H | 光る範囲の幅・高さ（MacBook Pro 14の画面全体なら仕様の 302.4×196.4 mm、[macos-port.md](macos-port.md)） |
| 横 B（AirPlay） | W H | 受信側の画面の中で、Macの絵が出ている範囲の幅・高さ（受信側の画面より小さいことがある：黒い帯は含めない） |
| | GAP | Aの光る範囲の右端（Bが左ならAの左端）から、Bのガラス面まで、Aの面に沿った距離 |
| | DZ | Bの光る範囲のAに近い縁が、Aのガラス面より何mm奥（箱の内側）にあるか |
| | DY | Bの光る範囲の下縁が、Aの光る範囲の下縁より何mm上か（下なら負） |
| 上 C（iPad、水平・上向き） | W H | Macの絵の幅・高さ（Macから見た絵の向きで。iPadの置き方で絵の上がどちらを向くかを `--top-up` で書く：前の人から見て奥 `away`・手前 `toward`・右 `right`・左 `left`） |
| | GAP | Cのガラス面が、Aの光る範囲の上縁より何mm上か |
| | DZ | Cの光る範囲の手前の縁（前の人にいちばん近い縁）が、Aのガラス面より何mm奥か |
| | DX | Cの光る範囲の左の縁（前の人から見て）が、Aの光る範囲の左縁より何mm右か（左なら負） |

- 水平のiPadは水準器（スマートフォンのアプリでよい）で傾きが1°以内か確かめる。立てたMacBookは蓋をAに対して直角、ガラス面が鉛直になるように置く（蓋の角度は使わない、SPEC 6.9節）。
- 出力の画素（PX_W・PX_H）は、各ディスプレイの `size_pt`（点の大きさ）を最初の値にする（画素 `size_px` で描くと3面×120回/sが重い）。測った縦横比と1%以上違えば、
  スクリプトが警告する（黒い帯を含めていないか、ディスプレイの解像度の設定を確かめる）。

### 3.2 面の設定を作る

```bash
python3 scripts/make-stereo-screens.py \
  --front 302.4 196.4 1512 982 builtin \
  --side  W H PX_W PX_H GAP DZ DY "name:<AirPlayのディスプレイの名前>" \
  --top   W H PX_W PX_H GAP DZ DX "name:<iPadのディスプレイの名前>" --top-up away \
  --output local/stereo/screens-stereo.json
```

- 横を左に置くなら `--side-on left`。DISPLAY は `builtin`・`name:名前`・`uuid:UUID`・`none`（自分の窓に出さない）。
- 基準眼と観察範囲は箱から、サンプル（`config/sample/madoverse/screens-stereo.json`）と同じ決め方で入る（箱の外、角の斜め上。`--reference-eye`・`--volume` で変えられる）。
- 最後に `build/madoverse-window --check-config` で検査する（面の向き・隣接辺のすき間・基準眼から3面が見えること・表示先の重複）。既存のファイルは上書きしない。
- サンプルの値（300×300 mm、隙間10 mm）を入れると、サンプルと同じ3隅になる（`tests/test_make_stereo_screens.py`）。

### 3.3 目で確かめる

```bash
./build/madoverse-window --run --screens local/stereo/screens-stereo.json --runtime config/sample/madoverse/runtime-display-check.json \
  --mode fixed --eye <基準眼 X,Y,Z> --audio-backend none --present
```

- 窓モードとして、この3面の設定で動かす（スマートフォンの設定がなくても3面を出せる）。基準の場面（foundation_lab）の5 cmの目盛り・格子・継ぎ目をまたぐ棒が3面に出る。
  [screen-measurement.md](screen-measurement.md) 3章と同じく、目盛りを定規で確かめ（3 mm以内）、基準眼から片目で継ぎ目をまたぐ棒がつながるかを見る。Escで止まる。
- 合えば `--status calibrated` で作り直す。目で合わせただけなら `approximate` のまま。

## 4. 遅れとスキューを測る（SPEC 13.5節）

### 4.1 時刻コード

`--timecode` で、各面の中央に、巡回の番号のパネルを出す：左右に位置合わせの印（ArUco 5×5、面k（設定の順）は id 2k・2k+1。箱のまわりの印（4×4）とは別の辞書）、
間に18のマス（番号の下16ビットのグレイ符号と、パリティ2ビット）、下に番号の数字。1巡の3面は同じ番号。カメラの露光が2枚の絵にまたがっても、読めないか、どちらかの番号になる（違う番号にはならない）。
`--record DIR` を付けると `DIR/timecode.csv`（番号・巡回・描画の時刻・内蔵画面以外へ渡した時刻・内蔵画面の更新が終わった時刻。このMacの単調時計のns）も書く。

### 4.2 手順

1. 2章のとおり3台をつなぎ、3章の面の設定で、時刻コードを出す：
   ```bash
   mkdir -p local/display-latency
   ./build/madoverse-window --run --screens local/stereo/screens-stereo.json --runtime config/sample/madoverse/runtime-display-check.json \
     --mode fixed --eye <基準眼> --audio-backend none --present --timecode --record local/display-latency/run-1
   ```
2. iPhoneのカメラ（スローモーション、240 fps）を、3面が1枚に入る位置（箱の角の斜め上。基準眼のあたり）に固定して、15〜20秒撮る。人や部屋が映らない向きにする。
3. Escで止め、動画をこのMacの `local/display-latency/run-1/` に移す（AirDropなど）。**動画と画像はコミットしない**（`local/` はGit管理外）。
4. 読む：
   ```bash
   ./build/madoverse-display-timing --video local/display-latency/run-1/<動画>.mov \
     --timecode-log local/display-latency/run-1/timecode.csv --output local/display-latency/run-1/timing
   ```
   `summary.json`：面ごとの、パネルを見つけた・読めたコマ数、1秒あたりの新しい絵の数（AirPlay・Sidecarが60 Hzで送るなら約60）、基準の面（内蔵画面、ログの `# primary`）に対する
   遅れ（`lag_cycles`・`lag_ms` の p50・p95・最大）、同じコマでの最も早い面と遅い面の差（`skew_ms`、SPEC 18.3節の「面間表示スキュー」）。`frames.csv` はコマごとの番号。
5. 別に、内蔵画面の遅れ（描画から光るまで）は、状態の `display.last_flush_ms` と画面の更新（120 Hzで8.3 ms）からの見積もりとして並べて書く（このカメラでは測れない。基準の面との差だけを測る）。

- 動画が読めない（OpenCVのvideoio）ときは、写真アプリなどで画像の連番に書き出し、`--images DIR --fps 240` で読む。
- iPhoneのスローモーションの動画は、時刻の伸び縮みの編集が付くことがある。`ms_per_cycle`（ログがなければ、基準の面の番号と動画の時刻から求めた値）が 1000/120＝8.33 ms に近いことを確かめる。

### 4.3 結果（2026-10-24に実機で一部を測った。4.4節）

| 項目 | 目標 | 結果 |
|---|---|---|
| 3面が同じ巡回の絵を出す（窓を開かない試験：面ごとに読み戻した時刻コード） | 不一致0 | pass（ソフト上、`tests/madoverse_displays_check.py`。実機の表示ではない）。2026-10-23、MacBook Pro 14の内蔵画面120 Hz＋60 Hzの2台を模した一覧で240巡：3面とも240/240が同じ番号、公開した絵の3面も同じ番号 |
| 窓を開かずに試せない部分（AppKitの窓・共有したOpenGLの文脈での転写・抜き差しの通知） | — | pass（2026-10-24、実機。内蔵画面とSidecarのiPadに全画面で出た。抜き差しの通知は試していない） |
| 内蔵画面に対するAirPlay（B）の遅れ p95 | — | blocked（2026-10-24：SidecarとAirPlayは同時に使えない。有線のSidecarでも同じ。Bはブラウザの表示ページに替えた、6章の後の「実機の記録」） |
| 内蔵画面に対するSidecar（C）の遅れ p95 | — | 2026-10-24、無線のSidecar（iPad Air 第4世代）：1回目 p50 50 ms・p95 58 ms（101コマ）、2回目 p50 33 ms・p95 42 ms（128コマ） |
| 面間表示スキュー p95（SPEC 18.3節） | 33 ms以内 | **fail**（2026-10-24、2回目：p50 192 ms・p95 358 ms・最大 567 ms。BをWi-Fi越しの表示ページにした構成。Sidecarだけなら内蔵画面との差 p95 42〜58 ms） |
| B・Cの1秒あたりの新しい絵の数 | — | 2026-10-24、2回目（動画の時間の伸びを直した値）：B（表示ページ、Wi-Fi）約10枚/s、C（Sidecar）は読めたコマから約38枚/s以上 |
| スマートフォンの位置→3画面 p95（SPEC 18.3節） | 60 ms以内 | not_run（実機のスマートフォンで測る。この表示の遅れの測定で、60 msのうち表示がどれだけを使うかが先に分かる） |

### 4.4 実機の記録（2026-10-24、このMacBook Pro 14・iPad Air 第4世代・MacBook Air Retina 13 2018）

- 構成：前A＝内蔵画面（120 Hz）、上C＝iPad（無線のSidecar、`Sidecar Display (AirPlay)`、1116×742 pt、60 Hz）、横B＝MacBook Air のブラウザの表示ページ
  `/view/B`（同じWi-Fi、AirからこのMacへSSHのポート転送、`display: none`）。SidecarとAirPlayの受信側のMacは同時に使えなかった（有線のSidecarでも同じ）。
- 面の設定は、3台をぴったり寄せた置き方を仮定して公表の寸法から計算した値（`local/stereo/screens-stereo.json`、`approximate`）。浮島（`madoverse-make-island`、
  `local/stereo/library`）を基準の眼から出し、合成の画像と同じに見えることを利用者が確かめた（目視。定規の目盛りは測っていない）。
- 遅れ：時刻コードをiPhoneで撮り（2回とも動画は30 fpsの書き出し。2回目はスローモーションの書き出しで、動画の時間は実際の約3.7倍に伸びている）、
  `madoverse-display-timing` で読んだ（同じコマの中の番号の差なので、遅れの巡回数は動画の時間に左右されない）。動画は `local/display-latency/` に置き、コミットしない。

| 面（内蔵画面に対して） | 1回目 | 2回目 |
|---|---|---|
| C：Sidecar | p50 50 ms、p95 58 ms（101コマ） | p50 33 ms、p95 42 ms（128コマ） |
| B：表示ページ（Wi-Fi、SSH） | 測れず（Airの画面が暗かった） | p50 200 ms、p95 492 ms、最大 633 ms（311コマ）、新しい絵は約10枚/s |
| 面間スキュー | — | p50 192 ms、p95 358 ms、最大 567 ms（目標 33 ms以内：fail） |

- 判定：BをWi-Fi越しの表示ページにした構成は、遅れもスキューも立体視モードの受入値（18.3節：スマートフォンの位置→3画面 p95 60 ms以内、スキュー p95 33 ms以内）に届かない。
  Sidecarだけなら内蔵画面との差は p95 42〜58 ms。次に何を試すかは利用者が決める（5章）。

## 5. 遅れが大きかったとき（どれを試すかは利用者が決める）

| 方法 | 見込み | 手間 |
|---|---|---|
| Sidecarを有線（USB-CケーブルでiPadをつなぐ） | 無線より遅れと揺れが小さいと言われる（確かめていない） | ケーブルだけ。コードは同じ |
| 外部モニターをUSB-C・HDMIで直結（横か上をモニターにする） | 圧縮も無線もないので、内蔵画面と同じ程度（1〜2回の画面の更新）の見込み | 機材（水平に置ける薄いモニター）。コードは同じ（`display` を書くだけ） |
| ブラウザの表示ページ（`/view/{面}`、13章） | 以前の測定で往復120〜490 ms（Wi-Fi）。有線LANなら小さくなる見込み | コードはある。iPad・MacBookのブラウザで全画面 |
| 各機器で描く（眼の位置だけを送り、iPad・もう1台のMacでそれぞれ描く） | 送るのは数十バイトの眼なので遅れは通信の数msと描画だけ。面間の時刻合わせが要る | 大きい（iPadのMetal描画への移植、もう1台のMacのWindow、眼の配信と時刻合わせ） |
| 前と横を1台のMacの内蔵画面＋外部モニターにし、上だけiPad | AirPlayの分の遅れがなくなる | 機材の組み替え |

## 6. 試験（`make madoverse-test` に入れた）

| 試験 | 内容 |
|---|---|
| `build/madoverse-display-test` | 面の設定の `display`（読込・書出しの往復・拒否：未知のキー・2つのキー・空・`builtin: false`・空の名前・UUIDの形・同じ表示先の重複（UUIDの大文字小文字を含む）・無効な面）、表示先の解決（shown・missing・ambiguous・taken、ループを刻む面、抜けて戻る出来事）、ディスプレイの一覧のJSON、時刻コード（65536の番号の往復とグレイ符号、1ビットの誤りの検出、空白・覆われたパネル、番号の巻き戻り、面の大きさ5通りでの描画と読取、混ざった絵、OpenCVの印の模様との照合、3面を斜めから撮った合成の画からの読取、印が1つだけのとき）、`madoverse-display-timing` の分析（遅れ2・5巡、コードの巻き戻りをまたぐ、ms、スキュー） |
| `tests/madoverse_displays_check.py` | 窓を開かない表示（`--present-fake`）で：3面が別々の表示先に出て、どの巡回でも3面が同じ時刻コード（読み戻した絵）、内蔵画面がループを刻む（120 Hz、FrameSetは4巡ごと）、公開した絵の3面が同じ番号でログにある、iPadが外れるとCだけ止まり（状態・案内・ログ）、戻ると同じ表示先に戻る、SIGHUPで新しい設定の表示先になる、`display` がなければ内蔵画面にAだけ（窓モードは今までどおり）・内蔵画面がなければ起動しない、立体視モードは表示先がそろうまで選べない（409 `displays_missing`） |
| `tests/test_make_stereo_screens.py` | サンプルの箱が測った値から同じ3隅になる、MacBook・MacBook・iPadの箱（横は左右、上の絵の向き4通り）が `--check-config` に通る、上書きしない、誤った指定の拒否 |

試験は窓・カメラ・ブラウザを開かず、LANに待ち受けない（立体視モードへは切り替えない：スマートフォンの待受が開くため）。合成とソフト上の結果で、実機の合格ではない（SPEC 0.5節）。

結果（2026-10-23、このMac、ブランチ `claude/stereo-multi-display`）：`make` pass、`make app` pass、`make madoverse-test` pass（`madoverse-display-test` 272件、
`madoverse_displays_check.py` 6件、`test_make_stereo_screens.py` 3件を含む。スキップ3件は前からのもの：YuNetと深度のモデルを取っていない、巡回が周期を超えない）。
1回目の `make madoverse-test` は `madoverse_motion_check.py` のT56だけが落ちた（雲の流れの描画費用4.52 ms＞上限4 ms。ほかのセッションのビルド・試験と重なった時）。単独で走らせ直してpass、2回目の全体もpass。

## 7. 既知の制約

- 内蔵画面以外の窓はスワップ間隔0で、その画面の更新を待たない。AirPlay・Sidecarは60 Hzで送るので、120 Hzの巡回の半分の絵は送られない（測るのは4.2節の「新しい絵の数」）。
- 3面×画面の更新ごとに描く。面の出力を大きくすると重くなる（3.1節）。FrameSetの公開（JPEG）は30組/sのまま。
- macOSの拡張ディスプレイの名前・UUIDがつなぎ直しで変わるかは未確認（1.1節）。変わるなら名前で書く。
- Linuxでは `--present` も `--list-displays` も使えない（今までどおり）。
- 時刻コードの印は面4つまで（id 0〜7）。
