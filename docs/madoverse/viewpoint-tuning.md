# 視点の滑らかさ・奥行き軸・覗き込み（SPEC 10.4〜10.6、M7・M8）

頭の追従のカクつきを原因ごとに切り分け、ジッター（静止時の揺れ）と遅延（動いてから表示が追いつくまで）を
**同じ記録で両方**測って設定を決める手順。あわせて、奥行き（z）の扱いを内容に合わせて切り替える仕組みの使い方。
カメラを開くのは、この文書の「記録」の手順を利用者が明示して行うときだけで、画像は保存しない（ランドマークの数値だけ）。

## 1. 奥行き軸（z）のモード

| モード | 動き | 既定で選ばれる場面 |
|---|---|---|
| `fixed` | zを `eye_z_ref_m` に固定。x・yは「カメラ中心→推定した眼」の光線と平面 z=`eye_z_ref_m` の交点 | 窓から一番近い見える物が1.5m以上奥（遠景中心の風景、パノラマだけの風景） |
| `smoothed` | zだけ強く平滑化（One Euro、min_cutoff 0.3Hz、beta 0）し、`z = eye_z_ref_m + 0.5 × (z平滑 − eye_z_ref_m)`。x・yは同じ光線と平面 z の交点 | 0.5〜1.5m |
| `tracked` | 推定のまま | 0.5m未満、基本画面 foundation_lab、実物との幾何一致の測定 |

- 決まり方：`runtime.json` の `viewpoint.eye_z_mode`（`auto` 以外なら利用者の指定が優先）→ パックの `eye_z_mode` →
  パックの形状（必須面のどれかの平面から、観察範囲のどこかの眼がその面を通して見る形状（方向背景を除く）までの最短距離 d）。
  d は2cm間隔の点で調べるので、真の値より最大2cm大きく出ることがある。遮蔽は考えない（隠れた物でも近ければ数える＝慎重な側）。
- 切替：風景の交換では暗転中に即座に、操作で変えたときはzを0.5秒かけて新しいモードの値へ移す（途中で変えても値は連続）。
- コントロールページの「頭の追跡」の欄にある「前後（奥行き）の動き」で選ぶ。APIは
  `POST /api/v1/viewpoint` に `{"eye_z_mode": "auto|fixed|smoothed|tracked"}`（トークンが必要。`runtime.json` に保存）。
- `eye_z_ref_m`：普段の席での、面Aの平面から両眼の中点までの距離（W の z）。
  `./build/madoverse-calibrate viewer --output local/viewer.json --eye-z-ref-m 0.8` で書き、Windowに `--viewer local/viewer.json` で渡す。
  渡さなければ画面設定の基準眼位置の z を使う。
- 対象外：`--mode fixed --eye`（幾何の確認用の正確な眼）、追跡オフの基準眼、記録再生（描画に使った眼をそのまま再現）。
  マウスと自動軌跡は同じ規則を通る（x・yはそのまま、zだけ規則どおり）。
- 観察範囲の判定は描画に使う眼で行う。状態の `eye.measured_world_m` が規則を通す前の眼、`render_eye_world_m` が描画に使った眼。

## 2. 描画時刻での外挿

眼は観測ごとに One Euro で平滑化した位置と、その差分の速度を持つ。描画のたびに `位置 + 速度 × (描画時刻 − 観測の取得時刻)` で
描画時刻の眼を求める。外挿の時間は次の3つで制限する。

1. 上限 `viewpoint.render_time_extrapolation_ms`（既定100ms、0で無効）。次の観測が来ればそこから測り直す。
2. **フィルタの時定数 τ=1/(2π×その時点のカットオフ)以下**。One Euroの1歩は α/(1−α)=dt/τ を満たすので、
   「平滑化位置＋速度×τ」はちょうど最新の観測値に達し、それ以上は進まない。止まった頭を通り越さない（行き過ぎ0）理由はこれ。
3. 速さによる重み：0.04m/s以下で0、0.12m/s以上で1（間は直線）。静止時の速度の雑音で眼が揺れないようにする。

追跡が切れた（`holding`・`waiting`）ら外挿をやめ、外挿していた分は0.1秒の時定数で平滑化位置へ戻す。
外挿は観測の古さ（取得から描画まで）を埋めるもので、平滑化そのものの遅れ（おおよそ τ）は残る。これを縮めるのは One Euro の調整である。

## 3. カメラの取得条件（`cameras.json` の各カメラ）

| キー | 値（既定） | 内容 |
|---|---|---|
| `pixel_format` | `auto`（MJPG、だめならYUYV）／`MJPG`／`YUYV` | MJPGは高い解像度でもfpsが出やすい |
| `exposure` | `unchanged`／`auto`／`manual` | `manual` は露出を固定（暗い部屋で露出が伸びてfpsが落ちるのを防ぐ） |
| `exposure_absolute` | 整数（100µs単位） | `manual` のときの露出時間。例：156＝15.6ms |
| `keep_frame_rate` | `true` | 自動露出でもfpsを落とさせない（V4L2 `exposure_auto_priority=0`） |
| `detect_interval` | `3` | 顔検出を3フレームに1回にし、間は光学フロー（`calcOpticalFlowPyrLK`、往復1px以内）で特徴点を追う。1で毎フレーム検出 |
| `warm_start_pose` | `true` | PnPを前フレームの姿勢から解く（同時に通常の解も求め、0.05px以上悪くならない方を採る） |
| `decode_scale` | `1`／`2`／`4`／`8` | 取得した画像を1/nの大きさで復号する（MJPGはDCT領域で縮めるので速い。YUYVは縮小）。`width_px`・`height_px` はカメラに頼むモードのまま、追跡の校正（`tracking.yml`）は復号後の大きさで作る。センサー全体の4:3モードを、今の16:9と同じ細かさで使うためのもの |

カメラが受け付けた設定は、状態の `camera.capture_controls`（例：`exposure=manual:accepted,absolute=156; exposure_auto_priority=0:accepted`）に出る。
受け付けない機種もあり、その場合も起動は続ける（実際の取得fpsは `camera.capture_hz` で確かめる）。
**解像度を変えたら内部校正を取り直す**（SPEC 9.2。今の校正は1280×720。SPECの推奨640×480にするには撮り直しが要る）。

### このThinkPadの内蔵カメラ：16:9はセンサーの上下を切っている（M12、2026-10-21）

内蔵カメラはMJPGで 640×360〜2592×1944 を30 fpsで出す。1280×720 と 2592×1944 の画像を続けて取り（メモリ上だけ、保存なし）、
ORBの対応点で関係を測ると、2回とも `全画素 = 2.006 × 720p + (10, 250)` だった（対応点の内側1302・951点）。つまり16:9のモードは
センサー（2592×1944）のうち幅2568×高さ1445を使い、上下の約250行ずつを捨てている。

| モード | 横の画角 | 縦の画角 | 1フレームの復号 |
|---|---|---|---|
| MJPG 1280×720（今まで） | 約76° | 約47° | — |
| MJPG 2592×1944、`decode_scale: 2`（1296×972） | 約77° | 約61° | 13.9 ms（全画素の復号は28.6 ms） |

カメラは画面の上にあるので、縦の画角の下側が「画面に近づく・低い位置から覗く」ときの限界になる。4:3にすると、画面から0.5 mでは
今より約8 cm下まで目を追える（画面の中心より約19 cm下まで）。1296×972 の画素の細かさは 1280×720 とほぼ同じ（焦点距離 約820 px）。

設定の例（`cameras.json` の1台）：

```json
{"id": "cam_primary", "device": "/dev/video0", "tracking_calibration": "tracking.yml",
 "width_px": 2592, "height_px": 1944, "decode_scale": 2, "pixel_format": "MJPG", "fps": 30, "enabled": true}
```

校正は 1296×972 で作る。ボードの撮影は `scripts/capture-board.sh --width 2592 --height 1944 --decode-scale 2 ...`。
M12の試験では、720pの内部校正から上の関係で換算した近似（`local/ubuntu-camera-43/tracking.yml`、歪み係数は同じレンズなのでそのまま）を使った。
換算した値の確かめ方と結果は [M12-report.md](M12-report.md) に書く。

### MacBook Pro 14インチ（M3）の内蔵カメラ（2026-10-22）

1280×720 は 1920×1080 の縮小（同じ画角）、1760×1328 は同じ画素の大きさの4:3の切り出しで、縦の画角が約1.23倍・横が約0.92倍。
ただし 1760×1328 はカメラが約23 fpsしか出さない。利用者の決定で 1760×1328 を使う。測り方（`portal-capture --compare-mode`）と
数値は [macos-port.md](macos-port.md) の7章。macOSでは `pixel_format` は `auto` のみ、`exposure` は `unchanged`／`auto`。

## 4. 実機での調整手順

1. **切り分け**：`--mode mouse` でページ上のマウスで視点を動かす。マウスでもカクつくなら描画・配信側（`/api/v1/metrics` の
   公開間隔p95・最大、表示ページの描画間隔）、マウスなら滑らかなら追跡側。
2. **記録**（カメラを使う。画像は保存しない）：
   ```bash
   ./build/madoverse-window --run --screens local/screens.json --runtime local/runtime.json --serve --mode camera \
     --cameras local/cameras.json --model local/models/face_detection_yunet_2022mar.onnx \
     --model-manifest local/models/yunet.manifest --viewer local/viewer.json --record local/records/tune-1
   ```
   普段の席で、①15秒静止、②左右に約30cmをゆっくり（約0.2m/s）3往復、③速め（約0.5m/s）に3往復して止まる、④15秒静止。
   `local/records/tune-1/landmarks.csv` に各フレームの5点の画素位置と時刻が残る（顔画像ではない。`local/` はGit管理外）。
3. **比較**：
   ```bash
   ./build/madoverse-eye-tune --landmarks local/records/tune-1/landmarks.csv --calibration local/tracking.yml \
     --screens local/screens.json --viewer local/viewer.json --output local/records/tune-1/report.json
   ```
   既定では、SPEC 10.4の手順（min_cutoff 1Hz・beta 0から始め、静止時のためにmin_cutoffを下げ、速い動きのためにbetaを10倍ずつ上げる）の
   12通り（fixed z、外挿100ms、PnPの前姿勢初期値）と、M6までの設定（`current_defaults`）を同じ記録で再生する。
   `--variants` で任意の組（`z_mode`・`extrapolation_ms`・`warm_start` も）を比べられる。
4. **読み方**：
   | 値 | 意味 | 大きいとき |
   |---|---|---|
   | `static_jitter_mm` | 静止区間（平滑化の10τ後から）の描画眼の標準偏差 | 推定ノイズ：min_cutoffを下げる、fixed z、照明・露出 |
   | `lag_ms` | 動いている区間で、観測（カメラの受信時刻）の軌跡を何msずらすと描画眼に重なるか | betaを上げる、外挿 |
   | `overshoot_mm` | 止まった後に、止まった位置を動きの向きに越えた最大量 | 外挿の上限を下げる |
   | `stair_ratio` | 動いている間に眼が前の巡回から変わらなかった割合 | 階段状（更新頻度不足）：外挿、取得条件（露出・MJPG） |
   | `input.frame_hz`・`frame_gap_ms` | カメラの実際の取得間隔 | 30Hzより低い・p95が大きい：取得条件 |
   ジッターと遅延は片方だけで良し悪しを決めない（SPEC 10.4）。静止時のジッターが許せる範囲で遅延が最小のものを選ぶ。
5. **反映**：選んだ値を `config/sample/tracking-runtime.json` の形の `local/tracking-runtime.json` に書き、Windowに
   `--tracking-config local/tracking-runtime.json` を渡す。外挿の上限は `runtime.json` の `viewpoint.render_time_extrapolation_ms`。
6. 決めた値と、その根拠の表（report.json の該当行）を記録に残す。

## 5. 覗き込み（SPEC 10.5、M8）

画面へ近づきながら横へ寄ると、顔がカメラの画角から外れて追跡が止まる。次のように扱う。

- **顔が欠けても追う**：検出器が顔を見失っても、直前の5点を光学フローで追い続ける（検出なしで最大30フレーム）。
  画像の縁から10px以内に入った点や、追えなかった点は使わず、3点以上残っていれば前フレームの姿勢から姿勢を解き続ける。
  状態の `camera.detection_misses`（検出器が見失いフローで続けた回数）、`camera.partial_faces`（5点未満の顔）で確かめられる。
- **画像端で切れたとき**：顔が画像の縁から顔幅の半分以内にあったときに切れたら、直前の速度で最大100ms進め、
  そのあと追跡可能範囲の境界の最も近い点へ0.2秒でなめらかに寄せて止める。画像端でなければその場で止める。
  追跡が戻ると、寄せた分を0.2秒で消して追跡の眼へつなぐ。
- **戻る方向を示す暗さ**：範囲の外へ出た方向の画面端を、`runtime.json` の `viewpoint.edge_dim`（既定0.15、0で無効）の強さで
  わずかに暗くする（0.2秒で出入り）。全部の面に同じ規則で、外れた向きを各面の右・上の向きへ射影して掛かる
  （例：右へ出たら正面の右端。L字の横の面は、その面の左右の向きに沿って出たときだけ）。
- **視点の増幅**：`eye_virtual = eye_ref + gain × (eye_real − eye_ref)`（`eye_ref` は画面設定の基準眼位置）。
  `runtime.json` の `viewpoint.gain`（既定 [1, 1, 1]）、操作画面の「左右の動きの増幅」（1.0〜1.5）、
  `POST /api/v1/viewpoint` に `{"gain": [1.4, 1, 1]}`。全面が同じ仮想の眼を使うので継ぎ目は保たれる。
  **実物との位置合わせの確認は等倍で行う**。記録（描画の眼のログ・manifest）には実際の眼と仮想の眼の両方が残る。

### 追跡可能範囲の測定（カメラを使う）

1. 普段の席から、カメラで追跡しながらゆっくり動く。左右・上下・前後それぞれ、追跡が切れる手前まで行って戻る
   （1〜2分。覗き込む姿勢も含める）。`--record local/records/range-1` を付けて起動する（画像は保存されない）。
2. 範囲を書く：
   ```bash
   ./build/madoverse-calibrate tracking-range --render-eye local/records/range-1/render-eye.csv \
     --cameras local/cameras.json --viewer local/viewer.json
   ```
   受け付けた観測の推定の眼（zの規則の前）の各軸1〜99%を、カメラ構成（例：`mono_pnp:cam_primary`）ごとに `viewer.json` へ書く
   （観測300以上・各軸5cm以上が必要。足りなければ書かずに理由を出す）。
3. `--viewer local/viewer.json` を付けてカメラモードで起動すると、状態の `viewpoint.tracking_range` にその範囲、
   `viewpoint.effective_eyebox` に素材・設置の範囲との共通部分が出る。隠し要素など覗き込みを前提にする内容はこの内側に置く。
4. カメラの位置・向き・解像度を変えたら測り直す。

追跡中の眼はこの範囲で止めない（範囲は寄せ先と、有効な観察範囲の計算に使う）。

### 合格の確かめ方（実機、SPEC 10.5）

Aから0.3〜1.2m、左右±0.35m、上下±0.2mの範囲で、0.2m/sで横へ動きながら近づく軌跡を10回。描画の眼のログで、
`state` が `tracking` 以外になった区間のうち0.2秒以上のものを数える（0回が合格）。広角カメラ・増幅の各条件で、
同じ軌跡の追跡範囲・ジッター・遅延（4章の道具）を並べて記録する。

## 6. 記録の列

`render-eye.csv`（描画の眼、schema 3）：M5の24列に、M7の `z_mode`、`z_blend`（切替中は0〜1）、`measured_x_m`〜`measured_z_m`
（規則を通す前の推定）、`velocity_x_mps`〜`velocity_z_mps`、`extrapolation_ns`、`extrapolation_weight`、M8の `real_x_m`〜`real_z_m`
（増幅の前の実際の眼）、`gain_x`〜`gain_z`、`edge_dim_x`〜`edge_dim_z`（暗さの向き）、`edge_dim_strength` を加えた。
`raw_*` はzの規則を通した後の追跡の入力、`filtered_*` は One Euro の出力、`render_*` は外挿・規則・保持・増幅・観察範囲を通した描画の眼。
schema 1・2 の記録も読める。

`landmarks.csv`（schema 2）：5点に加えて、見えている点の印 `visible_mask`（ビットiが点i）と `landmark_source`（detector／flow）。
schema 1 も読める。
