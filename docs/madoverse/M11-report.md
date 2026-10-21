# Madoverse M11 記録：フェーズ1の仕上げ

2026-10-21、`madoverse-phase1` ブランチ、Ubuntu 24.04（ThinkPad T14 Gen 6、Intel Arrow Lake-U）。
SPEC 19章のM11（コントロールページ、通知、障害時表示、全回帰、性能計測、日常の起動・停止）と、14章（操作UI・状態通知・障害時の振る舞い）。
成果物：[既定値とその根拠](defaults.md)、[フェーズ1の状態と未実施項目の一覧](phase1-status.md)、[日常の起動・停止](daily-operation.md)。

## 1. 作ったもの

| 対象 | ファイル | 内容 |
|---|---|---|
| 窓の通知（14.1） | `window_app.cpp`、`frameset.cpp`、`view.js` | FrameSetのmanifest（`content.notice`）に6秒だけ載せ、表示ページが眼の状態の次に出す。風景を開けなかった、カメラの切断・未接続・復帰、取込が終わった・確認が要る（Studioの `health` の `attention` を5秒ごとに見て、新しいジョブにつき1回） |
| カメラの復帰（14.5） | `window_app.cpp`、`src/tracking/camera.cpp`（`failed()`） | 追跡器が止まったら3秒ごとに開き直す。その間は直前の眼を保ち追跡待ち。起動時にデバイスがなくても待つ（設定の誤りは起動時に失敗）。状態の `camera.state`・`attempts`・`last_error` |
| 静止区間のない動画（14.5） | `importer.py`、`reconstruct.cpp`（`writePlanarPack`）、`madoverse-import planar` | needs_decisionで「平面の動画として残す（D0）」「開始位置を選び直す」「取消」。D0は撮影の画角どおりに見える平面と、最初の画面を延ばした方向背景 |
| ディスク残量（14.5） | `library.py`、`server.py`、`import.js` | 取込を始めないときにゴミ箱の大きさを示す。「ゴミ箱を空にする」（表示中のパックは消さない。窓に聞けなければ何も消さない） |
| コントロールページ（14.1） | `control.js`、`control.html`、`import.js` | 「前の風景」「次の風景」。登録後の要素の一覧とOn／Off（`library.json` の `switches`、窓が表示時に上書き、表示中なら表示し直す）。ゴミ箱と空き |
| 窓の上書き | `pack.cpp`（`readPackSwitches`）、`scene.cpp`、`window_app.cpp` | ライブラリのパックを表示するとき、`switches` で `motion.json` の効果と `sound.json` の音源を有効・無効にする。状態の `scene.switches` |
| 日常の起動・停止 | `bin/madoverse` | systemdのユーザーサービス（窓とStudio）：install・start・stop・restart・status・logs・enable・disable・urls・uninstall |
| 事前計測 | `tests/madoverse_soak_measure.py` | このGPUで30分：公開の間隔、動画の更新（操作のない10秒窓）、表示ページ2つ（切断と復帰）、同じ風景の訪問ごとのメモリ、取込1件 |

計測で見つけて直した不具合：

- **ループを切って最後まで再生した後、ループを入れ直すと止まったまま**（M4からの不具合）。パックの時間軸は動画のループ長より最大1 ms長くてよい
  （SPEC 2.4）ため、終わりで保持した時刻がその隙間に入り、どの周回も作らない画像を待ち続けた（buffering）。動画の画像を探す時刻を
  動画のループ長の内側に収めた（`src/madoverse/video.cpp`）。回帰試験 `madoverse_scene_app_check.py` の `test_t17_loop_on_again_after_the_end`。
- **風景を替えるたびに常駐メモリが増える**（30分で254→506 MB）。解放した画像・デコーダの領域をglibcが手元に残していた。古い風景を手放した後に
  `malloc_trim` で返すようにした（15分・切替12回で225〜316 MB、同じ風景に戻ると同じ大きさ）。

決めたこと（SPEC 14.5に「実装（M11）」として記録）：

- 通知は窓の画面に6秒。眼の状態の案内（範囲外・追跡待ち）が先、映像の読込中が後。
- カメラが起動時にない場合、デバイスのパスが存在しなければ待つ（抜いてある）、存在すれば起動を失敗させる（設定やモデルの誤り）。
- D0の平面は、撮影の画角が基準眼から同じ角度に見える大きさにする（引き伸ばさない）。横の面は方向背景で埋めるので穴はないが、
  平面の縁は見える（検査の「硬いレイヤー端」として品質表示に残る。奥行き付きの窓には数えない、F14）。
- 登録したパックは変えない。要素のOn／Offは `library.json` に置き、窓が上書きする。
- 公開の間隔は、公開側の実測（`publisher.publish_interval_ms_10s`）で判定する。描画ループ側の数字は集計のずれを含むので併記だけ。

## 2. 試験と結果

| コマンド | 結果 |
|---|---|
| `python3 tests/madoverse_operations_check.py` | pass：4件（存在しないカメラを3秒ごとに再試行し窓は動き続ける、開けない風景で今の風景を保ち通知、取込の終了・確認待ちを1回ずつ通知、ライブラリのOn／Offを表示時に反映） |
| `python3 tests/madoverse_launcher_check.py` | pass：2件（サービスの定義（マウス／カメラ、絶対パス、再起動、nice）、`systemd-analyze verify`、URL） |
| `python3 tests/madoverse_studio_check.py` | pass：15件（482秒）。追加：静止区間のない動画をD0で残す、ゴミ箱を空にする（表示中は残す、窓に聞けなければ消さない）、登録後の要素のOn／Off |
| `node tests/madoverse_view_client_test.js`・`madoverse_control_client_test.js`・`madoverse_import_client_test.js` | pass（通知、前／次の風景、登録後の要素の一覧、ゴミ箱） |
| `python3 tests/madoverse_scene_app_check.py` | 追加：ループを入れ直すと次の周回へ進む（上の不具合の回帰試験） |
| `make verify` | pass（終了0、25分57秒、コンパイラの警告なし）。前身とM1〜M10の試験を含む |

## 3. 事前計測（18.3、このホスト）

`python3 tests/madoverse_soak_measure.py --minutes 30`（2026-10-21 19:23、AC電源、Intel ARL＋Mesa 25.2.8、sample Lの2面×960×640、null音声）。
記録は `local/measurements/soak-20261021-*.json`。30秒ごとに操作（風景の切替（window_lab→motion_lab→sound_lab→取り込んだ写真）・一時停止5秒・
シーク・ループを3秒切る・表示ページAを10秒外して戻す・音量）、10分目に写真1枚を実際のモデルで取込・承認。

| 18.3の項目 | 目標 | 結果 | 判定 |
|---|---|---|---|
| 全面の生成と公開 | 平均29.5組/s以上、公開間隔p95 36.7 ms以下 | 平均29.95組/s（10秒窓の最小29.90）。公開間隔p95の中央値34.9 ms（最大37.2 ms）。描画ループ側の値は35.3 ms | pass（このホスト） |
| 動画の実更新 | 公称fpsの95%以上 | 操作のない10秒窓で99.8%（最小99.6%） | pass |
| 連続運転：停止・クラッシュ | なし | なし。公開53,982組、期限切れ・取りこぼし・符号化失敗0 | pass |
| 連続運転：画像滞留 | なし | 保持4組・最大0.45 MB。表示ページへの遅れp50 3.8 ms・p95 4.6 ms、取得の失敗0（Aは9回外して戻した） | pass |
| 連続運転：メモリ増加 | なし | 224〜306 MB（最初253 MB、最後272 MB）。同じ風景の訪問どうしで最大+41 MB（window_lab 224→234→265 MB、写真278→298 MB）で、自前の基準（+32 MB以内）を超えた。別に、window_lab↔motion_lab・window_lab↔sound_labを各24往復（約4分）したところ、239〜273 MB・232〜252 MBで、最初の10往復ほどで落ち着き、増え続けなかった | **要再計測**：漏れの傾向は見つからないが、30分では落ち着きと区別しきれない。M12で2時間の連続運転で確かめる |
| 取込1件 | 取込中も上の値 | 写真（MiDaS small＋領域分割＋合成の音）：I5 11.8秒、I7 4.5秒。取込中も公開は29.9組/s | pass |

カメラ・人・画面を使う項目（眼の位置・揺れ・遅延・面間のずれ・覗き込み・見え方・動きの評価）は測っていない（M12）。

## 4. 未実施の項目

[phase1-status.md](phase1-status.md) にまとめた。M12（実機受入）で、決めた表示経路の実画面とカメラ・本人で18.3の残り（幾何・眼の位置・揺れ・遅延・スキュー・
覗き込み・見え方・動きの評価）を測る。実写の素材（scenic_reference）が要る項目は、素材が用意されるまで blocked／保留のまま。
