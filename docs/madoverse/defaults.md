# 既定値とその根拠（フェーズ1、M11）

SPEC 19章のM11の成果物。各既定値について、どこから来たか（SPECの初期値、実測、仮定）と、実機で確かめたかを示す。
「実測」はこの開発ホスト（ThinkPad T14 Gen 6、Intel Arrow Lake-U、Ubuntu 24.04）での値で、画面・カメラ・人を使う実機受入（M12）の
結果ではない。値を変えるときは、変更前後・理由・旧値を記録に残す（SPEC 18.4の規則）。

## 1. 窓（runtime.json）

| キー | 既定 | 根拠 | 確認 |
|---|---|---|---|
| `render.target_hz` | 30 | SPEC 3.1・18.3（完全なFrameSetを毎秒29.5組以上） | 実測：公開29.95組/s、間隔p95 34.9 ms（M11の30分計測、2面×960×640、実GPU） |
| `jpeg_quality` | 80 | 1面あたり帯域と画質の釣り合い（M3） | 実測：1枚の符号化p50 8.8 ms、巡回から公開まで16 ms。見た目の評価は実画面で（M12） |
| `max_inflight_render_cycles`・`max_building_frame_sets`・`max_retained_frame_sets` | 1・2・4 | 古い組をためない（SPEC 13章）。保持4組は表示ページの再要求の余裕 | 実測：30分で滞留なし（11章の計測） |
| `encoder_workers`・`encoder_cpus` | 4・auto | ハイブリッドCPUで速さのそろったコアに寄せる（M3の計測） | M3で計測 |
| `audio.volume_db` | −6 dB | 環境音は控えめに（SPEC 11.3）。利用者が変えると保存 | 聞こえ方は未評価 |
| `scene_transition` | 0.5秒の暗転 | SPEC 2.1（0.25秒＋0.25秒） | 実測：M5で切替中の巡回間隔36.5 ms以下 |
| `studio_port` | 8766 | SPEC 7.2 | — |
| `startup_alignment` | false（`true`：起動と同時、`"on_request"`：使うが頼まれた時に始める） | SPEC 10.5.1（カメラのモードだけ）。アプリ（Madoverse.app）は `"on_request"`：Home → モードを選んで始める → 顔合わせ → 窓（`ui-design-brief.md` 4.4、`scripts/install-app.sh` が書き換える）。始めるのは `POST /api/v1/alignment {"action": "restart"}` とR | 見え方・流れは実機の確認待ち |
| `viewpoint.eye_z_mode` | auto | SPEC 10.6：窓から一番近い形状が1.5 m以上でfixed、0.5〜1.5 mでsmoothed、未満でtracked | 見え方は未評価（M12） |
| `viewpoint_profiles` | なし（どのモードも `viewpoint` のまま） | 体験モード（`window`・`stereo`、SPEC 6.9）ごとに `viewpoint` のキーを上書きする（[modes.md](modes.md)）。窓モードのプロファイルの `eye_z_mode` はパックが名指ししないときの既定。`viewpoint.eye_z_mode` がauto以外ならそれが勝つ。立体視モードでは `eye_z_mode` と `gain` を使わない（書けば拒否、SPEC 10.7） | 見え方は未評価（M13） |
| `experience` | `window` | 起動時の体験モード（SPEC 2.4）。選べないとき（面が足りない、立体視モードの面の設定・スマートフォンの設定がない）は窓モードで起動し、理由を状態に出す | — |
| `experience_screens` | なし（窓モードは `--screens`、立体視モードは選べない） | モードごとの面の設定ファイル（実行設定のファイルからの相対パス） | — |
| `phone` | `enabled` false、`interface` 空、`port` 8767、`pairing_code_ttl_s` 300、`stale_ms` 150、`lost_s` 2、`markers` `markers-stereo.json`（実行設定のファイルからの相対。`""` なら貼った印なし）、`pose_inlier_px` 4、`pose_max_rms_px` 2、`screen_markers` {`enabled` false、`size_m` 0.02、`inset_m` 0.004、`seam_gap_m` 0（繋ぎ目の角にも置く）、`first_id` 30}（画面に出す印、2026-10-26、[phone-markers.md](phone-markers.md) 9章）、`calibration` {`enabled` true、`min_samples` 150、`max_s` 20}（立体視モードを始めるたびの置き方の測り直し、2026-10-26、[phone-markers.md](phone-markers.md) 10章） | SPEC 16.2の値（`registration_frames` はやめた、M14）。待受とスマートフォンの眼は [phone-gateway.md](phone-gateway.md) | 合成と模擬スマートフォンだけ（実機は not_run） |
| `remote_surfaces` | `enabled` false、`interface` 空、`port` 8768、`budget_ms` 10、`pairing_code_ttl_s` 300、`surfaces` [] | 別のMacで描く面（SPEC 13.7、2026-10-26、[remote-surface.md](remote-surface.md)） | 模擬（ループバックの描く側）だけ（実機は not_run） |
| スマートフォンの眼のKalman（`phone_eye.hpp`） | 加速度の雑音 1、測定の雑音＝姿勢の1σ×5（下限1 mm）、門 4σ、予測は表示時刻へ上限100 ms、復帰0.3秒 | 合成（0.5 px、0.65 m、60 Hz）で、静止の速さの雑音の最大37 mm/s（予測の重みの下限40 mm/sの下）、0.3 m/sを50 ms遅れで受けて2.3 mm以内。`viewpoint_profiles.stereo` に `kalman_accel`・`kalman_gate_sigma` を書けばそれを使う | 実機の記録で決め直す |
| `glass_drops`（実行設定、利用者の雨） | `enabled` true、`scale` 1 | SPEC 2.4。各風景の雨粒の強さに掛ける倍率（0で雨なし、2まで、強さは1まで）。雨の粒子と雨音も同じ倍率で変わる。`enabled` false は雨粒だけ消す。`POST /api/v1/glass-drops` とアプリのメニューで変え、ここに保存する（2026-10-24） | 見え方は未評価 |
| `glass_drops`（motion.json） | `intensity` 0.5、`size_mm` [0.5, 4]、`max_drops` 400、`flow` true | SPEC 6.7。発生は面積あたり0.8個/cm²×雨の強さ（`max_drops` の1.5倍まで）、寿命25〜65秒、大きい粒の約9%が流れる。雨の強さは `intensity` の0.55〜1倍で数分かけてゆっくり変わる（`rain_link` で粒子・音と共有）。屈折は縁で60°の水の小さな球冠（n 1.33）と仮の奥行き40 mm | 見え方は未評価（M13、`window_1_macbook` で利用者が確認） |
| `viewpoint.render_time_extrapolation_ms` | 100 | SPEC 10.4の上限。さらにOne Euroの時定数τで抑え、行き過ぎない（M7） | 合成で確認（T54）。実機の遅延は未測定 |
| `viewpoint.gain` | 1, 1, 1 | 実物との幾何一致は等倍でだけ成り立つ（SPEC 10.5） | — |
| `viewpoint.edge_dim` | 0.15 | 「わずかに暗く」（SPEC 10.5） | 見え方は未評価 |
| `motion.max_cost_ms` | 4 | 30 Hzの巡回（33 ms）の約12%。動きの合計の上限（SPEC 12.7） | 実測：motion_lab 2.7 ms、街の写真1.1 ms |

## 2. 追跡（cameras.json・内部）

| 項目 | 既定 | 根拠 | 確認 |
|---|---|---|---|
| One Euro | min_cutoff 1 Hz、beta 4 | 前身の値。SPEC 10.4の調整手順（[viewpoint-tuning.md](viewpoint-tuning.md)）で決め直す | **未決**：実機のジッター・遅延の記録が要る（M7のnot_run） |
| 取得モード（このThinkPad） | MJPG 2592×1944、`decode_scale` 2（1296×972） | 16:9（1280×720）はセンサーの上下を切っており、縦の画角が約47°。4:3の全画素を半分の大きさで復号すると約61°で、細かさは同じ（M12の測定、[viewpoint-tuning.md](viewpoint-tuning.md) の3章） | 取得29.4 fpsを確認。校正は720pからの換算の近似で、ボードでの校正は未実施 |
| `detect_interval` | 3 | 検出の合間を光学フローで追い、遅れを縮める（M7） | 合成で確認。実機の採用Hzは未測定 |
| `keep_frame_rate`・`warm_start_pose` | true・true | 自動露出で30 fpsを割らない、PnPを前姿勢から（M7） | 実機の取得は未測定 |
| 見失いの扱い | 100 msの外挿→0.2秒で追跡可能範囲の境界へ | SPEC 10.5 | 合成で確認（T55） |
| カメラの再接続 | 3秒ごと | 抜き差しに十分早く、ログを埋めない（M11） | 存在しないデバイスで確認（実カメラの抜き差しは未確認） |

## 3. 取込（studio.json）

| キー | 既定 | 根拠 | 確認 |
|---|---|---|---|
| `loop_length_s` | 30秒（10〜120） | SPEC 2.1 | — |
| `default_hfov_deg` | 65° | スマートフォンの主カメラの16:9（メタデータも入力もないとき。品質表示に「画角は推定」） | 実写で未確認 |
| `crop_hfov_360_deg` | 100° | 360度素材の正面の層 | — |
| `layers` | 3 | 近景・中景・遠景（SPEC 5.5は2〜5） | 合成で確認 |
| `near_m`・`far_m` | 3 m・60 m | 相対深度の2〜98パーセンタイルを当てる仮定の範囲（`assumed_depth_range`） | 実写で未確認 |
| `long_edge`・`long_edge_360` | 1920・3840 | SPEC 5.0 I3 | M6でデコード性能を確認 |
| `library_quota_gb`・`min_free_disk_gb` | 8・3 | 開発ホストの空き（M0）と、取込1件の見積り（動画は区間×25 Mbit/s×3＋300 MB） | — |
| `max_auto_retries` | 2 | SPEC 15.3 | — |
| 環境音のライブラリ | 合成（CC0） | 許諾の確かな録音がない（M10） | 聞こえ方は未評価 |

## 4. 画像の検査（SPEC 5.4、M9）

| 検査 | しきい値 | 根拠 | 確認 |
|---|---|---|---|
| 解像度 | 水平1度あたり25 px | SPEC 5.4 | — |
| 地平線 | 0.5°。線の長さの40%以上が0.3°以内にそろうときだけ読む | SPEC 5.4。そろわない写真（遠近の線）で誤って回さないため（M9） | 合成と実写2枚 |
| ぼけ | 25 px/度へ縮めた画像の勾配のある画素の|ラプラシアン|の90パーセンタイルが40 | 合成のぼけ（σ1.5で境目、σ2で不合格）から仮に決めた | 実写の分布は未確認 |
| 露出 | 0／255の画素が8% | 仮 | — |
| 360度の左右端 | SSIM 0.9 | SPEC 5.4 | 合成で確認 |
| 近くの人物 | 下半分の2% | 仮 | 実写で未確認 |
| T41（画像） | 重なりの食い違い2%（SPEC初期値） | **保留**：MiDaS smallで実写8〜16%。品質表示に残すだけ（利用者の判断、2026-10-21） | — |

## 5. 要素・動き・音（SPEC 5.9、M9・M10）

| 項目 | 既定 | 根拠 | 確認 |
|---|---|---|---|
| 一覧に載せる面積 | 0.5% | 小さな誤検出を出さない | 実写で未確認 |
| Onにする確信度 | 0.6 | 「確信度の低い要素は既定でOff」（SPEC 5.9）の初期値 | T57の実写の検出率は未測定 |
| 風 | 向き90°、強さ0.3、突風0.2 | フェーズ1は風の手がかりを読まない（弱い風、SPEC 5.9） | — |
| 動きの大きさ | 海2.5 px、湖1.2 px、川1.5 px、滝2 px、揺れ3 px（0.4／0.6 Hz）、雲の影0.12、光の変化0.04／30分 | 「最初の数秒で気づく程度」（SPEC 5.6）。揺れの最大3 pxは補完の幅（直径11 px）に収まる | 本人の評価は未実施 |
| 音量 | 基準＋面積と距離（[pack-format.md](pack-format.md) の10章） | SPEC 5.9「面積と距離で音量を決める」 | 聞こえ方は未評価 |
| 点音源の間隔 | 波7〜16秒、カモメ6〜18秒、小鳥4〜12秒、鐘60〜180秒 | 気づくが絶え間なくはない頻度 | 未評価 |

## 6. 計測の記録

- 30分の連続運転と公開の間隔：`local/measurements/soak-*.json`（[M11-report.md](M11-report.md)）。
- 取込中の巡回間隔：M6の記録（`tests/madoverse_import_load_measure.py`）。
