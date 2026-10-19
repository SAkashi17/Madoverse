# Madoverse M0 監査記録

実施日：2026-10-19。対象：表示ホスト（ThinkPad T14 Gen 6、Ubuntu 24.04.3 LTS）上のこのリポジトリ。
仕様：[SPEC.md](../../SPEC.md)（Madoverse v2.2）の第19章 M0。本記録の値は、このホストで直接実行した結果である
（それ以前の報告は [ubuntu-reported-results.md](../ubuntu-reported-results.md) に分けて残している）。

## 1. 既存の作業の保全とブランチ

| 項目 | 内容 |
|---|---|
| 開始時の状態 | ブランチ `work`、HEAD `3f34822`（`origin/work` より1コミット先行）。変更32ファイル、未追跡48ファイル（Ubuntu追補パッチの適用結果と検証記録） |
| 保全 | 変更をそのまま `work` に1コミットとして記録：`bb45e75`「Snapshot Ubuntu follow-up work before Madoverse M0」。コミット前に、秘密情報・校正の実測値・顔画像が含まれないことを確認した（含まれるPNGは描画プレビュー2枚） |
| 開発ブランチ | `madoverse-phase1`（`bb45e75` から作成）。M0以降の変更はここで行う |
| 旧仕様 | `SPEC.md`（v1.2）を [docs/previous-spec-v1.2.md](../previous-spec-v1.2.md) へ移し、`SPEC.md` をMadoverse v2.2にした。v2.0からの修正理由は [docs/spec-review-v2.md](../spec-review-v2.md) |
| AGENTS.md | Madoverseのフェーズ1向けに書き換えた（パストレーサーの凍結、フェーズ2の未実装、要求元の検査、ディスク容量の注意等） |
| 旧文書 | `docs/CODEX_START.md`、`docs/CLOUD_SETUP_PROMPT.md`、`docs/implementation-audit.md` の先頭に、旧仕様v1.2用の記録である旨を追記した |

## 2. 既存のビルドと試験

| コマンド | 結果 | 範囲 |
|---|---|---|
| `make -j8 all model-test` | pass | 既存3バイナリが最新。固定YuNet（2022mar）をOpenCV 4.6.0で読込み、黒画像で顔0件 |
| `make verify` | pass（終了0、1分33秒） | 既存の全試験（合成追跡・校正・HTTP・1〜4面の描画と配信・取得probeの入力処理等）。描画を伴う試験は `LIBGL_ALWAYS_SOFTWARE` によるllvmpipeで、Intel GPUの性能ではない |
| `make madoverse-test` | pass（5件） | 新しい入口 `madoverse-window` の版表示、引数エラー、1〜4面サンプルの検査、不正設定（ID重複・ファイルなし）の拒否、ソフトウェアEGLでの診断 |

`make verify` には `make madoverse-test` を追加した。

## 3. 既存コードの再利用表（コードで確認）

SPEC 3.4節の表を、実際のコードと照合した。

| 既存 | 確認した内容 | v2.2との差 | 扱いと時期 |
|---|---|---|---|
| `include/portal/geometry.hpp`、`src/geometry/` | 安定した面ID、3隅、検証（直交・長方形・重複ID・隣接辺）、面固定の非対称投影、主光線、SurfaceRegistry、原子的保存 | nearが固定0.01m・farが100m（v2.2はnear＝画面面、far 2,000m）。設定が1ファイルに面・品質（パストレーサー用の内部解像度）を含む | 再利用。M1でnear/farと設定の分割（読込互換を維持） |
| `src/geometry/config.cpp` | OpenCV `FileStorage` のJSONパーサーでレイアウトを読み、範囲を検査 | — | 再利用（設定はJSONを継承） |
| `src/calibration.cpp`、`scripts/capture-board.sh` 等 | 内部校正、外部校正（ボード・手測定の近似）、取得probe・プレビュー・スナップショット | — | 再利用 |
| `src/tracking/` | V4L2直接取得（MJPEG／YUYV）、YuNet、EPNP→改善、One Euro、状態5種、対象維持、短期継続、表示眼位置の補間、眼ログと再生 | `outside_eyebox` 状態と観測源の区別がない。ステレオなし | 再利用・拡張。M2 |
| 2台ステレオ | なし | — | 新規。M2 |
| `src/render/`、`shaders/pathtrace.frag` ほか | EGL surfacelessのパストレーサー、時間履歴、空間フィルタ、PBO・fence | Madoverseはラスタ描画 | 凍結（変更・削除しない）。M3でラスタ描画を新規に作る |
| `include/portal/stream.hpp`、`src/stream/` | 面ごとの最新JPEG、epoch、frameId、ループバック待受、接続数・送信期限の上限 | 原子的なFrameSet公開がない。Host・Origin・トークンの検査がない | 拡張。FrameSetはM3、要求元の検査はM5 |
| `web/` | 面別の表示ページ、`/api/v1/frame/{id}` の取得、マウス・追跡やり直し・状態取得 | FrameSetのmanifest照合、`/control` がない | 拡張。M3・M5 |
| `config/sample/*.json` | 1・2・3・4面の未校正配置 | — | 継承 |
| `reference/` | 旧試作アーカイブ | — | 変更しない |

パストレーサーの凍結：M0ではコードに手を入れない。既存の `make verify` は、共通部分（幾何・配信等）の回帰確認として当面パストレーサーの試験も含めて実行する。Madoverseの完成ゲートの判定には数えない。

## 4. 新しい入口

`build/madoverse-window`（`src/madoverse/window_main.cpp`、`src/madoverse/gl_probe.cpp`）。M0ではカメラ・ウィンドウ・ブラウザ・ソケットを開かない。

| 引数 | 動作 |
|---|---|
| `--doctor` | OpenCVのヘッダー・実行時の版と、EGL surfacelessのOpenGL 3.3 Coreコンテキストを確認し、RGBA8の描画・読み戻しとRGBA16FのPBO読み戻しを試してJSONで出す |
| `--check-config PATH` | 既存のレイアウトJSONを検証し、面ごとに基準眼位置から描画可能かを出す |
| `--version`、`--help` | 版、使い方 |

終了コード：0 正常、1 引数の誤り、2 不正なレイアウト、3 環境の確認に失敗。

## 5. 再測定（このホストで実行）

| 項目 | 結果 | 判定 |
|---|---|---|
| GPU（`./build/madoverse-window --doctor`、ソフトウェア強制なし） | `Mesa Intel(R) Graphics (ARL)`、OpenGL 4.6 Core（Mesa 25.2.8）、EGL 1.5 surfaceless、GLSL 4.60。RGBA8・RGBA16F・PBO読み戻しすべて成功。表示サーバーなしで作成できた | pass（描画性能は未測定。M3で測る） |
| OpenCV | ヘッダー・実行時とも4.6.0（`libopencv-dev 4.6.0+dfsg-13.1ubuntu1`） | pass |
| カメラ取得（`scripts/capture-board.sh --probe --device /dev/video0 --width 1280 --height 720 --fps 30 --timeout-s 10`） | MJPEG、297フレーム／10.0044秒、約29.687Hz。画像は保存していない。記録は `local/m0-camera-probe.pL7V3Zqy/`（Git対象外） | pass（取得のみ。以前の報告の約29.69Hzと一致） |
| 顔検出込みの採用眼位置Hz | 本人がカメラの前にいる状態で測る必要がある | not_run。手順は [APPROXIMATE_CAMERA_CHECK.md](../APPROXIMATE_CAMERA_CHECK.md) のカメラモードで、`/api/v1/status` の `accepted_hz` を60秒読む。M2の実機確認で行う |
| FFmpeg開発ライブラリ | libavformat・libavcodec・libavutil・libswscale・libswresample 6.1.1 | pass（M4で使用） |
| `ffmpeg`／`ffprobe` コマンド、`python3-venv` | なし。`sudo` はパスワードが必要なため、このセッションからは導入できない | blocked（M6までに利用者が `sudo apt install ffmpeg python3-venv`） |
| ディスク | `/` 215GBのうち使用193GB、空き12GB（95%）。このリポジトリは `build/` 33MB、`local/` 120MB | 注意（M6の深度モデルと取込の作業領域で不足し得る） |

## 6. M0の判定

| M0の項目 | 状態 |
|---|---|
| 既存リポジトリ・AGENTS.md・未コミット変更の確認と保全 | pass |
| 旧仕様v1.2の保存、AGENTS.mdの更新、パストレーサーの凍結 | pass |
| 再利用・凍結・新規の一覧 | pass（3節） |
| ビルド・依存・GPU経路 | pass（2節・5節） |
| `madoverse-window` の入口、カメラなし起動 | pass（4節、`make madoverse-test`） |
| カメラ取得Hzの再測定 | pass |
| 顔検出込みの採用Hzの再測定 | not_run（本人の在席が必要） |
| ffmpeg・python3-venvの導入 | blocked（利用者の操作が必要。M6まで影響なし） |

M1（座標とN面投影）へ進める。M1では、near面を画面面に合わせる変更、設定ファイルの分割、マウス／合成眼による格子と棒の診断表示、T01〜T04・T05a・T06a・T08の幾何部分・T13を行う。
