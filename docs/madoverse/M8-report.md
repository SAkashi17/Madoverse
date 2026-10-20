# Madoverse M8 記録：覗き込み時の追跡範囲

2026-10-21、`madoverse-phase1` ブランチ、Ubuntu 24.04（ThinkPad T14 Gen 6、Intel Arrow Lake-U）。
SPEC 10.5（F53）の3〜6。使い方と実機の測定手順は [viewpoint-tuning.md](viewpoint-tuning.md) の5章。
**結果はすべて合成入力・記録再生・ソフトウェア描画のもの**で、カメラを使った実機の測定はまだ行っていない（4章）。

## 1. 作ったもの

| 対象 | ファイル | 内容 |
|---|---|---|
| 顔が欠けても追う | `src/tracking/landmark_flow.cpp`、`camera.cpp`、`pose.cpp` | 点ごとに見えているかを持つ光学フロー（往復1px、縁から10px以内は不使用、3点以上で継続）、検出器が見失ったフレームもフローで継続（最大30フレーム）、5点未満は前姿勢から解くPnP（3点はITERATIVEの初期値つき）、画像端の判定（縁から顔幅の0.5倍） |
| 切れたときの扱い | `src/madoverse/tracking.cpp`（`EyeProvider`） | 画像端で切れたら直前の速度で最大100ms、その後に追跡可能範囲の境界の最も近い点へ0.2秒（smoothstep）で寄せて保持。画像端でなければ外挿分を0.2秒で戻す。戻ったら寄せた分を0.2秒で消す |
| 戻る方向を示す暗さ | `src/madoverse/raster.cpp`、`tracking.cpp` | 外れた向きを各面の右・上の軸へ射影し、正の側の縁（短辺の8%）を線形光で最大 `edge_dim` だけ暗くする。0.2秒で出入り。描画の最後、全面同じ規則 |
| 視点の増幅 | `tracking.cpp`、Window、操作画面 | `eye_ref + gain × (eye_real − eye_ref)`（軸ごと、既定1）。観察範囲の判定の前に掛ける。正確な眼・基準眼・記録再生には掛けない |
| 追跡可能範囲 | `viewer.json` の `tracking_ranges`、`madoverse-calibrate tracking-range` | カメラモードの記録から、カメラ構成ごとに推定の眼の各軸1〜99%。Windowはカメラモードで読み、寄せ先と状態の `effective_eyebox` に使う |
| 記録 | `render-eye.csv` schema 3、`landmarks.csv` schema 2、FrameSetのmanifest | 実際の眼・gain・暗さの向きと強さ。見えている点の印と検出器／フロー。古いschemaも読める |
| Window | `window_app.cpp`、`runtime.cpp` | `viewpoint.gain`・`edge_dim` を有効化、`POST /api/v1/viewpoint` に `gain`・`edge_dim`、状態に実際の眼・暗さ・追跡可能範囲・有効な観察範囲・フローで続けた回数・5点未満の顔の数 |
| 操作画面 | `control.html`・`control.js` | 「左右の動きの増幅」（1.0〜1.5） |

決めたこと（SPEC 10.5節に「実装（M8）」として記録）：

- **追跡中の眼を追跡可能範囲で止めない。** 範囲は、切れたときの寄せ先と、有効な観察範囲（状態の `effective_eyebox`）の計算に使う。
  SPEC 6.3節は有効な観察範囲を「素材・追跡可能範囲・面の表側の共通部分」とするが、追跡中の眼を範囲で止めると、
  10.5の「100msの外挿→境界へ0.2秒で寄せる」が範囲の外を通るため、止まったあと境界へ跳ぶ。この読み方は利用者が確認した（2026-10-21）。
- 光学フローの点は、画像の縁から窓の半分（10px）以内に入った時点で使わない（試験で、縁の8px手前の点の誤差が0.23pxに増えた）。
- 範囲が未測定のときは、外挿の終点でそのまま保持する（寄せ先がない）。
- 追跡が戻ったときに消すのは「切れている間に動かした分」だけとした。平滑化位置そのものは連続なので、
  1フレームの見失いでは何もしない（最初の実装では戻るたびに0.2秒遅れ、T09の範囲外の判定が変わったので直した）。
- 2台目のカメラで範囲を広げる（10.5の2）はM8の対象外（Windowの2台の実行経路がまだない）。

## 2. 試験と結果

| コマンド | 結果 |
|---|---|
| `./build/madoverse-tracking-test` | pass：18318項目（T09〜T12・T28・T29、T53・T54・M7設定のT29に、T55を追加） |
| `LIBGL_ALWAYS_SOFTWARE=1 ./build/madoverse-render-test` | pass：469項目（端の暗さを追加） |
| `python3 tests/madoverse_viewpoint_check.py` | pass：4件（実際のWindowでの増幅・暗さ・API・保存・manifest・有効な観察範囲、`madoverse-calibrate tracking-range`） |
| `node tests/madoverse_control_client_test.js` | pass（模擬DOM：左右の動きの増幅） |
| `make verify` | pass（終了0、6分35秒、コンパイラの警告なし）。前身とM1〜M7の試験を含む |

| ID | 内容 | 判定 |
|---|---|---|
| T55 | 3点・4点の顔を前姿勢から解き、眼が2mm以内（5点なしの前姿勢なし・2点は解かない）。記録再生の組立ても欠けた顔を続ける（前姿勢のない再生では解かない）。画像端の規則。光学フロー：右へ12px／フレームで動く模様で、縁10px以内に入った点から外れ（5→5→3→3→0）、3点未満で顔を失う。見えている点は0.2px以内。検出器の見失いを数え、次は検出器へ。検出なしは最大フレーム数まで。画像端で切れた眼は、最後の観測から100msまで直前の速度で進み（最も遠くても速度×0.1秒）、その後0.2秒で追跡可能範囲の境界（x 0.15m）へ寄せて保持（1e-12m）。暗さは0.2秒で `edge_dim` に達し、向きは+x。戻るとき1巡回の動きは12mm未満、暗さは消える。範囲の内側・画像端でない見失いは動かず暗くならない。増幅：gain 1は眼そのもの、gain (1.4, 1.2, 1) は式どおり（1e-15m）、全面が同じ仮想の眼、範囲外の仮想の眼は保持、正確な眼には掛からない。描画：右へ出たら正面Aの右端だけが暗く（縁で0、帯の中ほどで中間）、左端・内側・上端は変わらず、横の面Bは変わらない。上へ出たら全面の上端。範囲の測定（1パーセンタイル・重複と非カメラの記録を除く・観測不足は失敗）、`viewer.json` の往復とカメラ構成ごとの選択。ログのschema 3・ランドマークのschema 2の往復。Windowで：増幅がmanifestに実際の眼と仮想の眼として残り、範囲の外では暗さが `edge_dim` に達し、0で消える。不正な値は400 | pass（合成・ソフトウェア） |
| T09・T13・T29 | M8の変更後も既存の試験がそのまま通る（T09の1フレームの見失いでは戻しの補間をしない、を確かめた上で） | pass |

viewpoint_software_complete（F52〜F54、T53〜T55とT09・T13・T29の再実行）：**ソフトウェアとしてpass**。
実機（カメラ・人）の項目はすべてnot_run（3章）で、このゲートの合格を実機の合格に読み替えない。

## 3. 実機の項目（not_run）

| 項目 | 状態 | 必要なこと |
|---|---|---|
| 追跡可能範囲の実測（`madoverse-calibrate tracking-range`） | not_run | カメラで追跡しながら範囲の限界まで動く記録（[viewpoint-tuning.md](viewpoint-tuning.md) の5章） |
| 0.2m/sで近づきながら横へ寄る軌跡10回、0.2秒以上の途切れ0回 | not_run | 同上。広角カメラ・増幅の条件で比較 |
| 検出器が画像端の欠けた顔をどれだけ見失うか（YuNet）、フローでどれだけ続くか | not_run | 状態の `camera.detection_misses`・`partial_faces` を実機で |
| 暗さの見え方（`edge_dim` 0.15が「わずか」か） | not_run | [window-installation.md](window-installation.md) の「覗き込み（M8）」 |
| 広角カメラの選定と内部校正のやり直し（10.5の1） | not_run | 機材の選定 |
