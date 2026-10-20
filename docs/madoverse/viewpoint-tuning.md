# 視点の滑らかさと奥行き軸（SPEC 10.4・10.6、M7）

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

カメラが受け付けた設定は、状態の `camera.capture_controls`（例：`exposure=manual:accepted,absolute=156; exposure_auto_priority=0:accepted`）に出る。
受け付けない機種もあり、その場合も起動は続ける（実際の取得fpsは `camera.capture_hz` で確かめる）。
**解像度を変えたら内部校正を取り直す**（SPEC 9.2。今の校正は1280×720。SPECの推奨640×480にするには撮り直しが要る）。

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

## 5. 記録の列（`render-eye.csv`、schema 2）

M5の24列に、`z_mode`、`z_blend`（切替中は0〜1）、`measured_x_m`〜`measured_z_m`（規則を通す前の推定）、
`velocity_x_mps`〜`velocity_z_mps`、`extrapolation_ns`、`extrapolation_weight` を加えた。`raw_*` はzの規則を通した後の追跡の入力、
`filtered_*` は One Euro の出力、`render_*` は外挿・規則・観察範囲を通した描画の眼。schema 1 の記録も読める。
