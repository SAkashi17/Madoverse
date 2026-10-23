# Madoverse

頭の位置に合わせて、複数の物理画面の向こうに同じ3D空間として風景を映す1人用の窓アプリ。
仕様は [SPEC.md](SPEC.md)（Madoverse v2.4）。現在は**フェーズ1**（手持ちの風景動画・写真・パノラマを取り込んで、
動き・音のある奥行き付きの窓として実機受入まで仕上げる M0〜M12 と、体験を「窓モード」と「立体視モード」の2つに仕上げる M13〜M15）を
`madoverse-phase1` ブランチで進めている。
声での依頼とAI生成はフェーズ2で、まだ実装しない。

- M0の監査・再利用表・再測定：[docs/madoverse/M0-audit.md](docs/madoverse/M0-audit.md)
- M1（座標とN面投影）の記録：[docs/madoverse/M1-report.md](docs/madoverse/M1-report.md)
- 画面の実寸の入れ方：[docs/madoverse/screen-measurement.md](docs/madoverse/screen-measurement.md)
- M2（追跡と記録再生）の記録：[docs/madoverse/M2-report.md](docs/madoverse/M2-report.md)
- M3（FrameSetと基盤ゲート）の記録：[docs/madoverse/M3-report.md](docs/madoverse/M3-report.md)
- 実機での基盤の確認手順：[docs/madoverse/foundation-installation.md](docs/madoverse/foundation-installation.md)
- M4（動画時計と環境音）の記録：[docs/madoverse/M4-report.md](docs/madoverse/M4-report.md)
- M5（奥行き付きパック）の記録：[docs/madoverse/M5-report.md](docs/madoverse/M5-report.md)
- M6（取込経路）の記録：[docs/madoverse/M6-report.md](docs/madoverse/M6-report.md)
- M7（視点の滑らかさと奥行き軸）の記録：[docs/madoverse/M7-report.md](docs/madoverse/M7-report.md)
- M8（覗き込み時の追跡範囲）の記録：[docs/madoverse/M8-report.md](docs/madoverse/M8-report.md)
- M9（画像起点のD2と動き）の記録：[docs/madoverse/M9-report.md](docs/madoverse/M9-report.md)
- M10（動きと音の自動付与、複数音源の混合）の記録：[docs/madoverse/M10-report.md](docs/madoverse/M10-report.md)
- M11（フェーズ1の仕上げ）の記録：[docs/madoverse/M11-report.md](docs/madoverse/M11-report.md)
- 体験モード（窓モード・立体視モード）：[docs/madoverse/modes.md](docs/madoverse/modes.md)、M13（窓モード）の記録：[docs/madoverse/M13-report.md](docs/madoverse/M13-report.md)
- 日常の起動・停止と障害時の振る舞い：[docs/madoverse/daily-operation.md](docs/madoverse/daily-operation.md)
- 既定値とその根拠：[docs/madoverse/defaults.md](docs/madoverse/defaults.md)、フェーズ1の状態と未実施項目：[docs/madoverse/phase1-status.md](docs/madoverse/phase1-status.md)
- 視点の滑らかさの調整・奥行き軸のモード・覗き込み（追跡可能範囲の測定、視点の増幅）：[docs/madoverse/viewpoint-tuning.md](docs/madoverse/viewpoint-tuning.md)
- 動画・写真・パノラマの取り込み方（Studio）：[docs/madoverse/import-studio.md](docs/madoverse/import-studio.md)
- 風景パックの形式（manifest v2・v3・v4、`motion.json`、`sound.json`）：[docs/madoverse/pack-format.md](docs/madoverse/pack-format.md)
- カメラの校正と cameras.json（1台・2台）：[docs/madoverse/camera-calibration.md](docs/madoverse/camera-calibration.md)
- 依存の一覧：[docs/dependencies.md](docs/dependencies.md)
- 仕様v2.0からの修正理由：[docs/spec-review-v2.md](docs/spec-review-v2.md)

`build/madoverse-window` はMadoverseの表示コア。基準シーン foundation_lab を全面に描き、
全面の画像がそろった組（FrameSet）だけを公開し、面別の表示ページへ配信する（待受は127.0.0.1のみ）。
表示するのは1つの風景（パック、manifest v2・v3）：組み込みの foundation_lab、ライブラリのパック（遠景・奥行きの違うレイヤー・
動画・マット・動的マスク・GLB・環境音、v3では写真の層と手続き的な動き：雲・水面・葉の揺れ・雲の影・霧・鳥などの粒子・光の変化・部分動画）、
または `--video` の動画1本（平面に貼るD0のパック）。動画と音は1つの再生時計に従い、
コントロールページ（`/control`）から風景の切替（0.5秒の暗転）・再生・音量・頭の追跡のOn／Off・前後（奥行き）の動きの扱い・左右の動きの増幅ができる。
手持ちの動画・写真は、Studio（`bin/madoverse-studio serve`）を動かすとコントロールページから取り込める（外部サービスなし。
区間選択・ループ化・正規化・奥行き推定・層・補完・外挿・プレビュー・登録。写真・パノラマは画像の検査と、領域分割で見つけた要素
（空・海・川・木・町など）に応じた動きと環境音付き。要素ごとにOn／Offできる。
[import-studio.md](docs/madoverse/import-studio.md)）。

```bash
make build/madoverse-window
./build/madoverse-window --doctor
./build/madoverse-window --check-config config/sample/madoverse/screens-l2.json
./build/madoverse-window --run --screens config/sample/madoverse/screens-l2.json --serve   # 自動軌跡の眼
./build/madoverse-window --run --screens config/sample/madoverse/screens-l2.json --serve --video 風景.mp4 --audio 環境音.m4a
make window-lab        # 合成の基準パックを build/library/window_lab/1/、motion_lab/1/（動き、v3）、sound_lab/1/（音）に作る
./build/madoverse-window --run --screens config/sample/madoverse/screens-l2.json --serve --library build/library --scene window_lab
./build/madoverse-window --validate-pack build/library/window_lab/1 --screens config/sample/madoverse/screens-l2.json
./build/madoverse-window --render-preview --screens config/sample/madoverse/screens-l2.json --pack build/library/window_lab/1 --output /tmp/preview
bin/madoverse install && bin/madoverse start && bin/madoverse urls   # 毎日の起動（窓とStudioをsystemdのユーザーサービスで、M11）
scripts/fetch-depth-model.sh && make studio-venv && bin/madoverse-studio serve   # 取込（M6）
scripts/fetch-segmentation-model.sh   # 写真の動き用の領域分割（M9。ADE20K学習のため個人利用に限る）
./build/madoverse-make-sounds ~/.local/share/madoverse/sounds   # 環境音の初期ライブラリ（M10、合成、CC0。Studioが初回に自動で作る）
./build/madoverse-import inspect 写真.jpg --projection perspective --hfov 65   # 画像の検査（M9）
./build/madoverse-eye-tune --synthetic --screens config/sample/madoverse/screens-l2.json   # 視点の設定の比較（M7。実機は記録したランドマークで）
./build/madoverse-make-markers --layout config/sample/madoverse/markers-stereo.json --output local/markers --check   # 立体視モードの箱に貼る印（M14、docs/madoverse/phone-markers.md）
curl -X POST -H "X-Madoverse-Token: …" http://127.0.0.1:8765/api/v1/phone/pairing   # 立体視モードのスマートフォンのペアリング（QRの文字列、M14、docs/madoverse/phone-gateway.md）
./build/madoverse-phone-mock --port 8767 --cert-sha256 … --pair …   # 模擬スマートフォン（試験用、ループバックだけ）
make madoverse-test
```

コントロールページは `http://127.0.0.1:8765/control`。状態を変える要求には、Windowが配信したページに入っている
セッショントークン（`X-Madoverse-Token`）が要る（別のサイトのページからは操作できない）。

再生の操作はコントロールページから（APIは `POST /api/v1/playback?action=play|pause`、`seek_ms=1500`、`loop=0|1`、
`volume_db=-12`、`mute=1`、トークンが必要）。音量と消音は `--runtime` の `runtime.json` に保存される。
状態は `/api/v1/status` の `playback`（PTSの採用規則、色の扱い、デコーダの数値、音のずれ）に出る。

起動したら、各画面のブラウザで `http://127.0.0.1:8765/view/A`、`/view/B` を開いて「全画面で開始」を押す。
`--mode mouse` ならページ上の「マウスで視点を動かす」で眼位置を動かせる。カメラでの追跡は
[foundation-installation.md](docs/madoverse/foundation-installation.md) を参照する。

以下は、このリポジトリの前身「Portal Path Tracing」（仕様v1.2、[docs/previous-spec-v1.2.md](docs/previous-spec-v1.2.md)）の説明である。
パストレーサーは凍結し（削除・拡張しない）、幾何・校正・追跡・配信のコードをMadoverseで再利用する。

## 前身：Portal Path Tracing（凍結）

Ubuntuで共通の眼位置・シーンからN面を描画し、各面をブラウザへ配信するC++17の実装。
最初の実機構成はUbuntu＋MacのL字2面。1・2・3・4面を同じ実装でソフトウェア検証する。

仕様は [previous-spec-v1.2.md](docs/previous-spec-v1.2.md)、提供物の監査は [implementation-audit.md](docs/implementation-audit.md)、
今回の試験結果と未達項目は [validation-report.md](docs/validation-report.md) を参照。
クラウドの合成入力・llvmpipe・loopback HTTPの結果を、Ubuntu実機の校正・顔追跡精度・性能と区別している。

**Ubuntu初回検証は [UBUNTU_HANDOFF.md](docs/UBUNTU_HANDOFF.md) から開始する。**
実装ブランチは `work`、実装コミットは `b7505836fff70f01dcc4852e5f24e3670818237a`。
依存導入、1面→2面、MacのURL/SSH転送、実寸入力、YuNet、採取ログ・合否をまとめている。
Ubuntuから共有された初回結果は [ubuntu-reported-results.md](docs/ubuntu-reported-results.md) に分離して記録。
Mac通信を待たずに行う作品表示・GPU性能測定は [UBUNTU_LOCAL_VALIDATION.md](docs/UBUNTU_LOCAL_VALIDATION.md) を参照。
Ubuntu通常端末で1・2面のGPU生成測定結果が報告された。Mac実機の受入は未検証。
リモートへのpushはこの作業では行わない。

## ビルドと検証

基準はMake / pkg-config / OpenCV **4.6.0** / EGL / OpenGL **3.3 Core**。
通常起動時にモデルやJSをダウンロードしない。OpenAI APIキーは不要。

```bash
bash scripts/setup-cloud.sh
make
make verify
```

Ubuntu 24.04のパッケージ構成を基準とする。非root・Debian 13等では、固定したDebianパッケージを
`local/` に展開する。版・URL・実際のSHA-256と制約は [native-dependencies.md](docs/native-dependencies.md) に記録。
システムのOpenCVを任意の新版へ変更しない。

| コマンド | 確認範囲 |
|---|---|
| `make test` | GPU・カメラ不要のC++幾何、1〜4面サンプル |
| `make doctor` | C++17、OpenCVのヘッダー／実行時4.6.0、JPEG、EGL/GL依存 |
| `make smoke-gl` | ソフトウェアEGL、GLSL、RGBA32F FBO |
| `make native-test` | 設定パーサー、合成追跡・PnP、記録再生、校正、圧縮キュー |
| `make render-test` | GPU上の交差・積分器、HDR収束、再投影、鏡面、フィルタ、PBO |
| `make stream-test` | 1〜4面HTTP、低速D、上限、epoch、模擬DOMの遅延デコード |
| `make integration` | アプリの描画→圧縮→HTTP、2→3→4→2面再読込、起動・終了 |
| `make reference-build` | アーカイブの旧試作2件のビルド |
| `make capture-test` | カメラを開かない取得probeの入力/失敗記録、校正画像検出・保存条件・PDFの検査 |
| `make camera-prepare-test` | 合成内部校正を使う近似1面設定、座標・権限・入力保全。カメラは起動しない |

カメラモードでは、待機理由と「顔追跡をやり直す」をブラウザに表示する。
画角外から戻った後の追従停止の報告を受けて追加した操作で、Ubuntuでの復帰は未検証。
再投影誤差が続く場合の診断と再確認は
[APPROXIMATE_CAMERA_CHECK.md](docs/APPROXIMATE_CAMERA_CHECK.md#画角外から戻っても視点が動かない場合)を参照する。

`python3 scripts/benchmark-surfaces.py --help` で、HTTP・カメラなしの1〜4面の生成性能比較を確認できる。
既定はソフトウェア描画。`--renderer hardware` は実行時のCPU描画を拒否し、実機GPUの生成率を採取する。
出力先は毎回新規作成し、物理表示の受入とは区別する。

`make verify` は上記すべてを実行する。HTTP試験はloopbackソケットの利用が必要。
ブラウザ、表示ウィンドウ、SSH、実カメラは自動試験で起動しない。
実モデルの検証入口は別途 `make model-test`。Ubuntuから取得・モデル検証の終了0が報告された
（詳細ログは未受領）。このクラウドには実体がなく、`make verify` 単独で実モデルや実顔を検証したとは扱わない。

## カメラなしで起動

`scripts/run.sh` は `local/env.sh` があれば読み込む。OpenCVの間接依存もあるため、ローカル依存方式では
このラッパーを使う。設定・シェーダー等の相対パスはチェックアウトのリソース基準位置から解決する。

```bash
./scripts/run.sh --config config/sample/l_two.json --check-config
./scripts/run.sh --config config/sample/l_two.json --mode mouse --output-width 320 --internal-scale .5 --frames 0 --serve --port 8080
```

[面A](http://127.0.0.1:8080/view/A) と [面B](http://127.0.0.1:8080/view/B) で「開始・全画面」を押す。
「マウス入力」で基準眼位置から視点を動かせる。自動軌跡は `--mode demo`。
サンプルは未校正であり、表示寸法・本人の顔・カメラ位置の実測値ではない。
サーバーは127.0.0.1だけで待ち受け、Macでは利用者が確認した接続先へのSSHポート転送を使う。

```bash
./scripts/run.sh --config config/sample/front_left_right_floor.json --mode replay --replay config/sample/eye-trajectory.csv --output-width 192 --frames 120 --seed 1 --output artifacts/replay
./scripts/run.sh --config config/sample/one_screen.json --mode mouse --render-mode pt_reference --spp 64 --frames 16 --output-width 192 --internal-scale 1 --seed 1 --output artifacts/reference
```

後者は64spp×16巡の1024spp基準画像。時間／空間フィルタは無効で、`A.pfm` はlinear HDR、`A.png` は表示用。
縮小なしの基準比較では明示的に `--internal-scale 1` を指定する。
`--no-temporal`、`--no-spatial`、`--diagnostics history|rejection|normal|depth|variance` で機能を比較できる。

起動中の `SIGHUP` は現在の設定ファイルを検証して巡回境界で再読込し、失敗時は現在の構成を保つ。
`SIGINT` / `SIGTERM` で停止する。管理上限自体を起動時より増やす場合は再起動する。
通常の眼移動では履歴を全消去せず、面別・画素別に再投影を検査する。鏡面は長期履歴へ混ぜない。

## 校正と実機

[calibration.md](docs/calibration.md) のオフラインツールで内部／外部校正を保存し、本人スケールを入力する。
ボードと写真がない場合は [CALIBRATION_START.md](docs/CALIBRATION_START.md) のボードなし取得probeから始める。
印刷が難しい場合のMac画面へのボード表示も記載したが、実寸の実測が必要で、実機精度は未検証。
Ubuntuではボードなし取得probeの成功報告がある（MJPEG、297枚/約10秒、約29.69Hz）。実顔の採用率・精度とは別の試験。
検出に失敗する場合は同手順の`--preview`または`--snapshot`で映り方を確認する。
Ubuntuから`--preview`付き12枚保存・終了0が報告された。GUI警告があり、表示・キー操作の詳細と`--snapshot`は未確認。
内部校正も12枚採用・既定RMS条件内・終了0との報告がある。外部校正と本人スケールは未検証。
内部校正後、近似を明示した初回確認には[APPROXIMATE_CAMERA_CHECK.md](docs/APPROXIMATE_CAMERA_CHECK.md)を使う。
設定準備はカメラを起動せず、一般顔モデルと姿勢の仮定を近似として保存する。
Ubuntuで格子が変わった後、画角外から戻ると追従が止まると報告された。
APIとログで推論の継続・採用の停止を確認し、明示的な追跡やり直しと棄却理由の診断を追加した。
新操作によるUbuntu実機での復帰・継続追従は未検証。
カクつきの報告を受け、検出入力の縮小・短期欠測後の継続・描画眼位置の補間を追加した。
比較手順と「近づくと奥の格子が画面上で小さくなる」投影の説明は
[SMOOTH_CAMERA_CHECK.md](docs/SMOOTH_CAMERA_CHECK.md)を参照する。改善後の実機速度・精度・滑らかさは未検証。
背景や物体をもっと奥へ置く場合は[SCENE_DEPTH.md](docs/SCENE_DEPTH.md)を参照する。
`--scene-depth-offset-m 0.5`で全シーンを50cm奥へ移す。既存の起動スクリプトには
`PORTAL_SCENE_DEPTH_OFFSET_M=0.5`を渡せる。既定は0、実機の見え方は未検証。
[tracking.md](docs/tracking.md) にモデルmanifest、YuNet/PnP、取得設定、追跡CSVと再生を記載。
[installation.md](docs/installation.md) にUbuntu＋Macの表示・校正・停止・復旧・外部動画による受入手順を記載。
実測校正・本人画像・顔ログはGit除外対象の `local/` に保存する。

固定YuNetはUbuntuで取得・互換性検証の成功報告があり、このクラウドには実体がない。
カメラモードではモデルの検査に加え、実カメラ用の追跡校正データが必要。
固定情報・クラウドの取得制限・Ubuntu側での明示的な一度だけの取得は [model-manifest.md](docs/model-manifest.md) を参照。
実カメラの取得Hz、横向きの追跡範囲、Intel GPU性能、物理画面の継ぎ目、面間時間差、総遅延、
カメラ＋実画面の10分連続運転は現場で検証する。30Hz等は目標であり達成済みの値ではない。

## 提供されていない旧2面水槽

`~/portalgraph-demo-01a13613` は過去のUbuntu上の配置記録。本リポジトリにも今回のクラウドにもない。
`aquarium_preview` は元コード提供後の条件付き移植項目で、現在は未提供と理由を出して拒否する。
新しいシーンを旧水槽の保存・再現と報告しない。

`reference/portal_path_tracing` は単画面＋Haar追跡、`reference/path_tracing_demo` は編集UI付きの旧試作。
どちらもGLSL 1.20 / GLUTで、新本体のN面要件を満たす実装ではない。`reference/` の元ソースは変更していない。
`docs/source-manifest.json` は初期提供時のスナップショットを記録した資料で、現在の実装の完全性検査には使わない。
