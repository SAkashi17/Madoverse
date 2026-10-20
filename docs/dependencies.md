# 依存の一覧（Madoverse）

SPEC 3.3節の記録。版は2026-10-19に表示ホスト（Ubuntu 24.04.3 LTS）で `dpkg-query` と `madoverse-window --doctor` により確認した。
旧仕様時代のクラウド用ローカル依存は [native-dependencies.md](native-dependencies.md)、旧来の出典は [third-party.md](third-party.md)、
顔検出モデルの固定情報は [model-manifest.md](model-manifest.md) を参照する。

## 使用中（Window）

| 依存 | 版（パッケージ） | ライセンス | 用途 |
|---|---|---|---|
| g++ / make / pkgconf | 13.3.0（`13.3.0-6ubuntu2~24.04.1`）／4.3／1.8.1 | GPL（ツール） | C++17のビルド |
| OpenCV | 4.6.0（`libopencv-dev 4.6.0+dfsg-13.1ubuntu1`） | Apache-2.0 | 設定のJSON読込、校正、PnP、YuNet、JPEG |
| EGL / OpenGL（libglvnd） | `libegl-dev`・`libgl-dev 1.7.0-1build1` | MIT系（Khronosヘッダー） | 画面なしのOpenGL 3.3 Coreコンテキスト |
| Mesa | 25.2.8（`libgl1-mesa-dri`、`libegl-mesa0`） | MIT | Intel GPU（ARL）のドライバー。試験ではllvmpipe |
| YuNet `face_detection_yunet_2022mar.onnx` | OpenCV Zoo `7e062e54…`、SHA-256 `50ef07f7…`、345478バイト | MIT | 顔の5点検出。OpenCV 4.6.0の `FaceDetectorYN` 用（4.8以降は別版のモデルが必要） |

## 使用中（M4・M5で追加、Window）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| FFmpeg（libavformat、libavcodec、libavutil、libswscale、libswresample） | 6.1.1（`7:6.1.1-3ubuntu5`、`libav*-dev`・`libsw*-dev`） | GPL-2.0以降（Ubuntuのビルド）。リンクした `madoverse-window` を配布する場合はGPLの条件に従う。本アプリは配布しない | 動画・音声のデコード、PTSとフレーム表、YUV→R'G'B'（行列・range）、音声の再サンプリング。`ffmpeg` コマンドは使わない（試験素材も同じライブラリの符号化器で作る） |
| cgltf | 1.15（`third_party/cgltf/cgltf.h`、SHA-256 `e378a21c084bf1f288bb799de827bb26906efb024255f1ecf1705ea13f11c6ec`） | MIT（`third_party/cgltf/LICENSE`） | 風景パックの最小GLB読込（M5）。実装は `src/madoverse/cgltf_impl.c` で1回だけコンパイル |
| miniaudio | 0.11.21（`third_party/miniaudio/miniaudio.h`、SHA-256 `6b2029714f8634c4d7c70cc042f45074e0565766113fc064f20cd27c986be9c9`） | Unlicense または MIT-0（`third_party/miniaudio/LICENSE`） | 音声出力とデバイス。実装は `src/madoverse/miniaudio_impl.c` で1回だけコンパイルし、デコーダ・エンコーダ・エンジン等は無効化。試験は null バックエンド（音を出さない） |

## 追加予定（導入時に版・ハッシュ・ライセンスをここへ記録する）

| 依存 | 段階 | 方針 |
|---|---|---|
| `ffmpeg` コマンド、`python3-venv` | M6 | Studioの取込。aptで導入（管理者権限が必要。2026-10-19時点で未導入） |
| Studio用Python仮想環境（Python 3.12.3） | M6 | PyTorch（CPU版から実測）、Video Depth Anything Small（Apache-2.0）。重みは明示コマンドで一度だけ取得し、ハッシュを検証する。Base・Large（CC-BY-NC-4.0）は既定にしない |

## テスト用

| 依存 | 版 | 用途 |
|---|---|---|
| Python | 3.12.3 | `make test`・`make madoverse-test` 等の試験スクリプト |
| Node.js | 18.19.1 | 表示ページの模擬DOM試験 |
