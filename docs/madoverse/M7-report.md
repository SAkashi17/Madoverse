# Madoverse M7 記録：視点の滑らかさと奥行き軸

2026-10-21、`madoverse-phase1` ブランチ、Ubuntu 24.04（ThinkPad T14 Gen 6、Intel Arrow Lake-U）。
SPEC 10.6（奥行き軸のモード）と10.4（滑らかさ）。使い方と実機の調整手順は [viewpoint-tuning.md](viewpoint-tuning.md)。
**この段階の結果はすべて合成入力・記録再生・ソフトウェア描画のもの**で、カメラを使った実機の計測はまだ行っていない（4章）。

## 1. 作ったもの

| 対象 | ファイル | 内容 |
|---|---|---|
| 奥行き軸のモード | `include/madoverse/tracking.hpp`、`src/madoverse/tracking.cpp` | `fixed`・`smoothed`・`tracked`。平滑化の前に観測の候補へ（カメラ中心からの光線と平面の交点）、描画の眼にもかけ直す。切替は重みの線形補間（0.5秒、途中の切替でも連続）、暗転中は即時。`eye_z_ref_m`（未設定は基準眼位置のz） |
| 形状からの判定 | `include/madoverse/viewpoint.hpp`、`src/madoverse/viewpoint.cpp` | 必須面を通して観察範囲（27点）から見える形状の最短の奥行き d（2cm間隔の点）。d≧1.5m fixed、0.5〜1.5m smoothed、0.5m未満 tracked。パックの `eye_z_mode` が優先、foundation_labは tracked |
| 描画時刻での外挿 | 同上 | 位置＋速度×(描画−観測)。上限100ms、かつOne Euroの時定数以下（行き過ぎ0の根拠）、速さの重み（0.04→0.12m/s）。追跡が切れたら0.1秒で戻す |
| 光学フロー | `include/portal/landmark_flow.hpp`、`src/tracking/landmark_flow.cpp` | 検出の合間に5点をLK（3段のピラミッド、21px窓）で追い、往復1px以内でなければ同じフレームを検出器へ |
| PnPの前姿勢初期値 | `src/tracking/pose.cpp`（`FacePoseSolver`、`estimateFacePose` の初期値） | 前姿勢からの解と通常の解を両方求め、0.05px以上悪くならなければ前者。200ms以内・点の移動が顔幅の25%以内。記録再生用の `MonoObservationBuilder` も同じ解き方 |
| 取得条件 | `src/tracking/camera.cpp`、`cameras.json` | 画素形式（auto／MJPG／YUYV）、露出（unchanged／auto／manual＋値）、`exposure_auto_priority=0`、検出の間隔、前姿勢初期値。受け付けた設定を状態に |
| Window | `window_app.cpp`、`runtime.cpp`、`window_main.cpp` | `runtime.json` の `viewpoint`（`eye_z_mode`、`render_time_extrapolation_ms`、M8用の `gain`・`edge_dim` は読むだけ）、`POST /api/v1/viewpoint`、風景の確定時にモードを決める、`--viewer`、`--tracking-config`、状態の `eye`（推定の眼・モード・速度・外挿・観測の古さ）と `viewpoint`、カメラの状態（フローの回数・前姿勢初期値の回数・取得条件） |
| 記録 | `render-eye.csv` schema 2 | 推定の眼（規則の前）、`z_mode`・`z_blend`、速度、外挿の時間と重み。schema 1も読める |
| 道具 | `src/madoverse/eye_tune_main.cpp`（`build/madoverse-eye-tune`）、`madoverse-calibrate viewer` | 記録したランドマークを設定ごとに再生して、静止時のジッター・遅延・行き過ぎ・階段の割合を並べる。`viewer.json` を書く |
| 操作画面 | `web/madoverse/control.html`・`control.js` | 「前後（奥行き）の動き」の選択と、この風景の自動設定（理由と距離） |
| パック | `schemas/manifest-v2.schema.json`、`pack.cpp` | 任意の `eye_z_mode` |

決めたこと（SPECの10.4・10.6節に「実装（M7）」として記録）：

- 規則は平滑化の**前**にかける。単眼のzの雑音がOne Euroの速度推定（beta）に入ると、x・yの平滑化まで弱まるため。
- 外挿は上限100msに加えて**One Euroの時定数 τ 以下**とした。One Euroの1歩は α/(1−α)=dt/τ なので、平滑化位置＋速度×τ は最新の観測値にちょうど届き、
  それを越えない（止まった頭を通り越さない）。この制限のため、外挿で埋まるのは観測の古さ（取得→描画）までで、平滑化の遅れ τ は残る。
- 静止時に速度の雑音で揺れないよう、速さの重み（0.04m/sで0、0.12m/sで1）を加えた。
- `detect_interval` の既定は3、`keep_frame_rate` の既定は true（カメラのV4L2設定を変える）、`warm_start_pose` の既定は true。
  露出は既定で変えない（`unchanged`）。
- One Euroの値（min_cutoff 1Hz、beta 4）はまだ変えていない。実機の記録で `madoverse-eye-tune` を使って決める（4章）。
- 気づいた点：既存のOne Euroの速度は「生の値の差分」を平滑化している（原著は前の平滑化値との差分）。調整の結果で必要なら直す（未変更）。

## 2. 試験と結果

| コマンド | 結果 |
|---|---|
| `./build/madoverse-tracking-test` | pass：18147項目（T09〜T12・T28・T29に、T53・T54とM7の設定でのT29を追加） |
| `python3 tests/madoverse_viewpoint_check.py` | pass：2件（実際のWindowでのモードの設定・保存・再起動・正確な眼・不正な設定、`--tracking-config`、`madoverse-calibrate viewer`、`madoverse-eye-tune`） |
| `python3 tests/madoverse_scene_app_check.py` | pass：9件（window_labの確定時に形状からモードを決め、暗転中に切り替える。foundation_labでtrackedに戻る） |
| `node tests/madoverse_control_client_test.js` | pass（模擬DOM：前後の動きの選択と表示、トークン） |
| `./build/tracking-test` | pass（前身の追跡の試験。One Euroのカットオフの記録を加えても同じ） |
| `make verify` | pass（終了0、12分7秒、コンパイラの警告なし）。前身とM1〜M6の試験を含む |

| ID | 内容 | 判定 |
|---|---|---|
| T53 | 合成の眼の軌跡（前後にも動く）で、fixedは追跡の入力のzが `eye_z_ref_m`、x・yがカメラ中心からの光線と平面の交点に一致（1e-9m）、描画の眼のzも一致（1e-12m）。smoothedは0.3HzのOne Euroとゲイン0.5の式どおり（入力1e-9m、描画1e-12m）、trackedは平滑化の値そのまま。描画の眼はカメラ光線の上。全面が同じ眼（ViewPlan）。マウスはx・yそのまま、正確な眼と基準眼は規則なし。形状からの判定：0.49／0.51／1.49／1.51m奥の壁でtracked／smoothed／smoothed／fixed（距離1e-6m）、窓の下の床は見える最も近い点（0.514m、2cmの間隔で）、どの眼からも見えない物は数えない、パノラマだけはfixed、パックの指定が優先、foundation_labはtracked。暗転中の即時の切替、暗転なしの0.5秒の補間（0.25秒で中間）、切替中の切替で値が連続。記録schema 2の往復（推定のzと描画のz、外挿）、schema 1も読める。`viewer.json`・`cameras.json` の新しいキーの読込と不正値 | pass（合成・ソフトウェア） |
| T54 | 15Hz・30Hzの観測、等速0.3m/sと停止：外挿は上限100ms以内かつ最新の観測から、遅れの短縮＝外挿した時間（±5ms）、停止後の行き過ぎ0。観測が途切れても100msまで、追跡が切れたら外挿をやめて平滑化の眼へ戻る。静止時（0.3px雑音）に外挿でジッターが増えない（10%以内、実際は同じ）。光学フロー：1.5px／フレームで動く模様で、検出が3フレームに1回（DFFDFFDF）、追った5点の誤差0.1px未満、別の画像では顔を失い検出器へ戻る。PnP：前姿勢初期値の解が通常の解より0.05px以上悪くならない、前後の連続性が悪くならない、同じ列で同じ結果（記録再生）、200ms以上古い姿勢・大きく動いた顔は通常の解、記録再生用の組立てが実カメラ経路と同じ観測。ジッターと遅延を同じ条件で両方出す（3章） | pass（合成。実機の値はnot_run、4章） |
| T29（M7の設定で再実行） | fixed z・外挿100ms・前姿勢初期値で、0.3px雑音・顔の途切れを含む記録をランドマークから再生し、描画の眼（外挿の巡回を含む）・状態・外挿の時間・推定の眼がすべて一致 | pass |
| T09・T13 | M7の変更後も既存の試験（状態、観察範囲、パックの対応範囲）がそのまま通る | pass |

## 3. 合成入力での測定値

`./build/madoverse-tracking-test` が出す値（雑音なし、またはランドマークに0.3〜0.5pxの正規雑音。カメラは面Aの0.22m上、1280×720、f=900px）。

| 条件 | 値 |
|---|---|
| 0.3m/sの等速、30Hz観測・60Hz描画 | 遅れ 外挿なし100.1ms → あり74.5ms（外挿の平均25.3ms＝観測の古さ。残りはOne Euroの遅れ）。止まった後の行き過ぎ 0mm |
| 同、15Hz観測 | 116.8ms → 74.9ms（外挿の平均41.4ms）。行き過ぎ 0mm |
| 静止、0.3px雑音、fixed z | ジッター x 0.047mm、y 0.046mm（外挿あり・なしで同じ） |
| 同、tracked z | ジッター x 0.055mm、y 0.306mm、z 1.18mm（カメラが上にあるため、奥行きの雑音が光線に沿ってyにも出る）。fixedでzの揺れは0、yも1/6.6 |
| PnP、0.5px雑音、首振り±20° | フレーム間の首振り角の最大の変化：通常5.22°、前姿勢初期値5.22°（この合成では解の取り違えが起きず差なし。悪くはしない） |

`./build/madoverse-eye-tune --synthetic`（30Hz、0.3px雑音、fixed z・外挿100ms、settle＝10τ後の静止区間）：

| min_cutoff | beta | 静止ジッター（横） | 遅延 | 行き過ぎ | 階段の割合 |
|---|---|---|---|---|---|
| M6までの設定（1Hz、beta 4、tracked z、外挿なし） | | 0.555mm | 107ms | 0.23mm | 0.50 |
| 1Hz | 0 | 0.093mm | 144ms | 0 | 0.02 |
| 1Hz | 4 | 0.094mm | 81ms | 0 | 0.02 |
| 0.5Hz | 0 | 0.064mm | 263ms | 0 | 0.04 |
| 0.5Hz | 4 | 0.064mm | 111ms | 0 | 0.03 |
| 0.25Hz | 0 | 0.035mm | 444ms | 0 | 0.07 |
| 0.25Hz | 4 | 0.036mm | 140ms | 0 | 0.04 |

合成の雑音は実機より小さく、ここでの値で既定を決めない（道具の動きの確認）。傾向は期待どおり：min_cutoffを下げるとジッターが減り遅れが増え、
betaを上げると静止時のジッターをほぼ変えずに動作時の遅れが減る。fixed zでジッターが1/6、外挿で階段（30Hzの観測を60Hzで描くと半分の巡回で眼が止まる）が消える。

## 4. 実機の項目（not_run）

| 項目 | 状態 | 必要なこと |
|---|---|---|
| カメラの実取得（MJPG・露出固定・640×480）と `capture_controls` | not_run | 利用者の立会いでカメラを開く計測。640×480にするなら内部校正の撮り直し |
| ジッターと遅延の実測（`madoverse-eye-tune` の記録） | not_run | [viewpoint-tuning.md](viewpoint-tuning.md) の4章の記録（静止15秒・ゆっくり・速め・静止） |
| One Euroの既定値の決定 | not_run | 上の記録の比較表から |
| 奥行き軸の見え方（遠景で前後に動く、切替の滑らかさ） | not_run | [window-installation.md](window-installation.md) の「奥行き軸（M7）」 |

viewpoint_software_complete（SPEC 18）はT55（M8）を含むため、M8の後に判定する。
