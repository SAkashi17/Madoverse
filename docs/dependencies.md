# 依存の一覧（Madoverse）

SPEC 3.3節の記録。版は2026-10-19に表示ホスト（Ubuntu 24.04.3 LTS）で `dpkg-query` と `madoverse-window --doctor` により確認した。
旧仕様時代のクラウド用ローカル依存は [native-dependencies.md](native-dependencies.md)、旧来の出典は [third-party.md](third-party.md)、
顔検出モデルの固定情報は [model-manifest.md](model-manifest.md) を参照する。

## 使用中（Window）

| 依存 | 版（パッケージ） | ライセンス | 用途 |
|---|---|---|---|
| g++ / make / pkgconf | 13.3.0（`13.3.0-6ubuntu2~24.04.1`）／4.3／1.8.1 | GPL（ツール） | C++17のビルド |
| OpenCV | 4.6.0（`libopencv-dev 4.6.0+dfsg-13.1ubuntu1`） | Apache-2.0 | 設定のJSON読込、校正、PnP、YuNet、JPEG、検出の合間の特徴点の光学フロー（video、M7）、印の角からのスマートフォンの姿勢（`solvePnP`・IPPE、M14）。印の生成と合成の検出の試験だけがArUcoを使う（4.7以降は objdetect、4.6 は opencv_contrib の `aruco`。Windowは使わない） |
| EGL / OpenGL（libglvnd） | `libegl-dev`・`libgl-dev 1.7.0-1build1` | MIT系（Khronosヘッダー） | 画面なしのOpenGL 3.3 Coreコンテキスト |
| Mesa | 25.2.8（`libgl1-mesa-dri`、`libegl-mesa0`） | MIT | Intel GPU（ARL）のドライバー。試験ではllvmpipe |
| YuNet `face_detection_yunet_2022mar.onnx` | OpenCV Zoo `7e062e54…`、SHA-256 `50ef07f7…`、345478バイト | MIT | 顔の5点検出。OpenCV 4.6.0の `FaceDetectorYN` 用（4.8以降は別版のモデルが必要） |

## 使用中（M4・M5で追加、Window）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| FFmpeg（libavformat、libavcodec、libavutil、libswscale、libswresample） | 6.1.1（`7:6.1.1-3ubuntu5`、`libav*-dev`・`libsw*-dev`） | GPL-2.0以降（Ubuntuのビルド）。リンクした `madoverse-window` を配布する場合はGPLの条件に従う。本アプリは配布しない | 動画・音声のデコード、PTSとフレーム表、YUV→R'G'B'（行列・range）、音声の再サンプリング。`ffmpeg` コマンドは使わない（試験素材も同じライブラリの符号化器で作る） |
| cgltf | 1.15（`third_party/cgltf/cgltf.h`、SHA-256 `e378a21c084bf1f288bb799de827bb26906efb024255f1ecf1705ea13f11c6ec`） | MIT（`third_party/cgltf/LICENSE`） | 風景パックの最小GLB読込（M5）。実装は `src/madoverse/cgltf_impl.c` で1回だけコンパイル |
| miniaudio | 0.11.21（`third_party/miniaudio/miniaudio.h`、SHA-256 `6b2029714f8634c4d7c70cc042f45074e0565766113fc064f20cd27c986be9c9`） | Unlicense または MIT-0（`third_party/miniaudio/LICENSE`） | 音声出力とデバイス。実装は `src/madoverse/miniaudio_impl.c` で1回だけコンパイルし、デコーダ・エンコーダ・エンジン等は無効化。試験は null バックエンド（音を出さない） |

## 使用中（M6で追加、取込経路）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| libx264（libavcodec経由） | `libx264-164 2:0.164.3108+git31e19f9-1` | GPL-2.0以降 | `madoverse-import normalize` の符号化（H.264 High、CRF、1秒ごとのキーフレーム）。`ffmpeg` コマンドは使わない。リンクした道具を配布する場合はGPLの条件に従う（本アプリは配布しない） |
| OpenCV DNN・photo・video（calib3d） | 4.6.0（Windowと同じパッケージ） | Apache-2.0 | MiDaSの推論、`inpaint`（Telea）、特徴点追跡（LK）、相似変換の推定（RANSAC） |
| MiDaS v2.1 small `midas_v21_small.onnx` | isl-org/MiDaS リリース `v2_1`（タグ `94afff70…`）の `model-small.onnx`、SHA-256 `2d8c6cb8f415229daf1eb041024208e2608c9f98e17c81cc7c6ecb449c56fd58`、66764249バイト | MIT（`local/models/MIDAS_LICENSE`、SHA-256 `99ec0b9f…`） | 相対逆深度（256×256）。`scripts/fetch-depth-model.sh` で明示的に一度だけ取得し、ハッシュを確かめる（通常の起動では取得しない）。`madoverse-import` は使う前にハッシュを確かめる。詳細は [model-manifest.md](model-manifest.md) |
| Studio（Python 3.12.3、標準ライブラリのみ） | `local/studio-venv`（`make studio-venv`、`python3 -m venv --without-pip`） | PSF | ジョブ（sqlite3）、API（http.server）、取込の段、ライブラリ。外部パッケージなし |

## 使用中（M9で追加、取込経路の領域分割）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| 領域分割 `ade20k_mobilenetv2dilated_c1.onnx` | CSAILVision/semantic-segmentation-pytorch（コミット `8f27c9b9…`、2020-10-31）の学習済み重み MobileNetV2dilated + C1_deepsup（`encoder_epoch_20.pth` SHA-256 `f9271676…`、`decoder_epoch_20.pth` SHA-256 `23acb59a…`）を `scripts/convert-segmentation-model.py` でONNXにしたもの（SHA-256 `6e612914…`、8175053バイト） | **重み・コード：BSD-3-Clause**（`local/models/segmentation/CSAIL_SEGMENTATION_LICENSE`、SHA-256 `c745c9e0…`）。**学習データ：ADE20K**（MIT CSAILは画像の著作権を持たず、利用は「非営利の研究・教育目的」に限る。https://ade20k.csail.mit.edu/terms/ 、2026-10-21確認） | 写真・パノラマの空・水・植物等の領域（ADE20Kの150クラス）。**利用者の判断（2026-10-21）で、個人利用に限り採用**。重みとデータセットの両方が商用利用可という基準（SPEC 3.3）を学習データが満たさないため、Web版・iPad版などで配布する前に、両方が商用可のモデルへ差し替える。詳細は [model-manifest.md](model-manifest.md) |
| 環境音の初期ライブラリ（M10） | `madoverse-make-sounds` が固定の種から合成（土台の音9本・点の音10本、48 kHz WAV、約57 MB）。外部の素材・取得なし | CC0-1.0（このリポジトリのコードで生成） | 写真の環境音（SPEC 5.9、6.8）。利用者が録音を `library.json` に足すときは、その条件を各項目の `license` に書き、来歴に残る |

領域分割の候補と判断（2026-10-21）：ADE20Kで学習したモデルはどれも学習データの条件（非営利の研究・教育のみ）を満たさない。
COCO系は画像ごとのFlickrのライセンスに従い、商用可とは言えない。利用者に (1) 学習モデルを使わない規則による検出、
(2) 個人利用に限りADE20Kを使う、(3) 商用可のモデルを探し続ける、を示し、(2) が選ばれた。重みのライセンスがBSD-3で、
OpenCV 4.6で確実に動く単純なCNN（MobileNetV2＋C1、ADE20K val mIoU 34.8%）として上のものを選んだ
（SegFormerは重みがNVIDIAの非商用ライセンス、TopFormerはONNXの入手元がGoogle Driveのみ）。

## 使用中（M14で追加、Window：立体視モードのスマートフォンの待受）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| OpenSSL（libssl・libcrypto、`pkg-config openssl`） | macOS：Homebrew の `openssl@4` 4.0.3（FFmpeg が既に依存して入っている。取得元 https://openssl-library.org 、bottle）。Ubuntu 24.04：`libssl-dev` 3.0.13（`3.0.13-0ubuntu3.*`、apt。導入は利用者の操作） | Apache-2.0（`/opt/homebrew/opt/openssl@4/LICENSE.txt`） | PhoneGateway の TLS 1.3（SPEC 13.6）：初回に作る自己署名の証明書（EC P-256、`<private dir>/phone-tls-cert.pem`）と鍵（`phone-tls-key.pem`、0600）、待受の TLS 1.3 だけの接続、QRコードの `cert_sha256`（証明書のDERのSHA-256）。試験の模擬スマートフォンの TLS のクライアント（指紋で固定、ループバックだけ）。使うのは `madoverse-window` と `madoverse-phone-test`・`madoverse-phone-mock` だけ（`src/madoverse/phone_tls.cpp`） |

利用者の了承（2026-10-23）：「M14のTLSは案A（OpenSSLをpkg-configで使う。macOSはHomebrewのopenssl@4、Ubuntuはlibssl-dev）で進めて。docs/dependencies.mdに版とライセンスを記録して」。
比べた案：B（macOS の Network.framework・Security.framework。macOS だけで、秘密鍵がキーチェーンに入る）、C（mbedTLS 3.6 LTS の同梱）。
`pkg-config openssl` が見つからないとき（Ubuntu で libssl-dev がない）は、PhoneGateway の TLS なしでビルドし（`src/madoverse/phone_tls_stub.cpp`）、
立体視モードの待受は開かずに状態の `experience.phone.error` に `tls_unavailable`（libssl-dev を入れる案内）を出す。TLS の試験は not_run になる。
SHA-1・SHA-256・base64（WebSocket の握手、端末トークンのハッシュ）は既存の FFmpeg の libavutil を使い、乱数は OS（`arc4random_buf`・`getrandom`）。

採用しなかったもの（2026-10-20）：`ffmpeg` コマンドと `python3-venv`（上のとおり不要）、PyTorchとVideo Depth Anything Small
（利用者の選択でMiDaS small＋OpenCV DNNにした。時間的な安定性を上げる候補として残す。Base・LargeはCC-BY-NC-4.0）。

## テスト用

| 依存 | 版 | 用途 |
|---|---|---|
| Python | 3.12.3 | `make test`・`make madoverse-test` 等の試験スクリプト |
| Node.js | 18.19.1 | 表示ページ・コントロールページ（取込を含む）の模擬DOM試験 |

## macOS（1画面、[madoverse/macos-port.md](madoverse/macos-port.md)）

arm64のHomebrew：OpenCV 5.0.0（Apache-2.0）、FFmpeg 9.0.2（HomebrewのビルドはGPL-2.0以降、配布しない）、pkgconf 3.0.9、
node 26（試験のみ）。システムのフレームワーク：OpenGL（CGL）、AVFoundation、CoreMedia、CoreVideo、CoreAudio、AudioToolbox、IOKit、ImageIO・CoreGraphics（取込でHEIC・HEIFの写真を読む、2026-10-27）。
OpenCV 5の `FaceDetectorYN` は YuNet 2022mar を読めないので、macOSでは YuNet 2023mar（OpenCV Zoo `f12e1279…`、SHA-256 `8f2383e4…`、232589バイト、MIT）を使う（2026-10-22の決定、[model-manifest.md](model-manifest.md)）。
顔の密な特徴点（任意、`--face-mesh`）：MediaPipe Face Mesh V2 `face_landmarks_detector.tflite`（`face_landmarker.task` 版1の中、SHA-256 `c7d54204…`、2553590バイト）、
重みは Apache-2.0（モデルカード）、学習データはGoogleの自社収集の自撮り（公開データセットではない）。同梱の標準の顔（`geometry_pipeline_metadata_landmarks.binarypb`）も同じ配布物。
利用者の許可で取得（2026-10-22、[model-manifest.md](model-manifest.md)）。TFLiteの読込はOpenCV 4.8以降（UbuntuのOpenCV 4.6では使えない）。
手のモデル（任意、`--hand-models`）：MediaPipe Hand Landmarker（`hand_landmarker.task` 版1の中の `hand_detector.tflite`・`hand_landmarks_detector.tflite`、
SHA-256 `945f713b…`・`6acda74a…`）、重みは Apache-2.0（モデルカード）、学習データはGoogleの自社収集の写真。利用者の許可で取得（2026-10-22）。

## 別のMacで描く面（立体視モードの横の面、2018年のMacBook Air、[remote-surface.md](madoverse/remote-surface.md) 9章）

Airには何も入れない。このMacで x86_64・macOS 14 向けに組んだ実行ファイル（`madoverse-render-bench`・`madoverse-remote-renderer`）を写す（`make air`）。システムのフレームワーク（OpenGL・AppKit・CommonCrypto）のほかには動的なライブラリに依存しない。FFmpegは使わない（`-DMADOVERSE_NO_FFMPEG`：パックのSHA-256はCommonCrypto、音と動画は調べない）。

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| OpenCV | **4.12.0**、`https://github.com/opencv/opencv/archive/refs/tags/4.12.0.tar.gz`、**95254890バイト**、**SHA-256 `44c106d5bb47efec04e531fd93008b3fcd1d27138985c5baf4eafac0e1ec9e9d`**（2026-10-26に取得した実物の値を固定した。GitHubの公開値との照合はしていない） | Apache-2.0。同梱して組む zlib（zlibライセンス）、libpng（PNG Reference Library License）、libjpeg-turbo（IJG・BSD-3-Clause・zlib） | core・imgproc・imgcodecs・calib3d（features2d・flann）だけを静的に組む（`scripts/build-air-deps.sh`：新しい空のディレクトリへ取り、大きさとSHA-256、中のパスを確かめてから展開して組む。IPP・OpenCL・FFmpeg・構成時のダウンロードなし）。置き場所は git に入れない `local/air-build/`（約410 MB）。通常のビルドや起動では取らない。組むのに Homebrew の CMake 4.4.4 を使う（利用者の了承、2026-10-26） |
| OpenSSL | **3.5.9**（長期サポートの3.5系）、`https://github.com/openssl/openssl/releases/download/openssl-3.5.9/openssl-3.5.9.tar.gz`、**53279637バイト**、**SHA-256 `603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a`**（GitHubのリリースに付いた `.sha256` と一致を確かめた、2026-10-26） | Apache-2.0 | 描く側の TLS 1.3（ホストの証明書の指紋で固定）。libssl・libcrypto だけを静的に組む（`no-shared no-tests no-apps no-docs no-legacy no-engine`、`scripts/build-air-deps.sh`、同じ取得の確かめ方）。置き場所は `local/air-build/openssl-x86_64` |

## アプリの地球儀の陸地（ライブラリの窓、ui-design-brief.md 6章のC）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| Natural Earth 1:110m の陸地 `ne_110m_land` | 5.1.2（natural-earth-vector のタグ `v5.1.2` の `geojson/ne_110m_land.geojson`、SHA-256 `9e0729ee253ca7d7a5c4ae9395fb1902264c5377c52e224d13dd85010e2835d9`、138160バイト）。`scripts/fetch-natural-earth-land.sh` で明示的に一度だけ取得・検査し、`python3 -I` で小さな形（経度・緯度の輪、0.01°に丸め、128の輪・5001点）にして `third_party/natural-earth/ne_110m_land.json`（SHA-256 `4c67238f606229f140f538d5cea77e427e753c8af22c7c04fb4f91d28c62d922`、64746バイト）として同梱。起動時には何も取得しない | パブリックドメイン（Natural Earth、https://www.naturalearthdata.com/about/terms-of-use/ 。出典の表示は任意） | アプリのライブラリの窓の地球儀の陸地（ui-design-brief.md 6章のC、利用者の決定 2026-10-26）。読むのはアプリだけ（`src/madoverse/globe.cpp` の `parseLand` が形と範囲を検査）。iPadの窓のアプリも同じファイルを束に入れ、ホームの地球儀に描く（`ipad/MadoverseWindowKit` の `parseLand`、2026-10-27）。取得は2026-10-26、利用者の決定を受けて |

## スマホのアプリ（立体視モード、`phone/ios/`、M14）

| 依存 | 版 | ライセンス | 用途 |
|---|---|---|---|
| OpenCV for iOS | **5.0.0**（2026-06-06）。`https://github.com/opencv/opencv/releases/download/5.0.0/opencv-5.0.0-ios-framework.zip`、**44136996バイト**、**SHA-256 `c844d3466f7999b6e920d4ee53c71310c4cdd34b13f1547f373723834e308b0e`**（GitHubのリリースの記録の値。取得した実物で一致を確かめた、2026-10-23）。中身は `opencv2.framework`（静的、x86_64・arm64。arm64は実機用で、シミュレーター用のarm64はない）、展開して153 MB | Apache-2.0 | 印刷したArUcoの検出だけ（`ArucoDetector`、角のサブピクセルの精密化）。**利用者の了承（2026-10-23）を得て取得**。「OSの部品だけ」の唯一の例外（SPEC 3.3節）。`phone/ios/scripts/fetch-opencv-ios.sh` が明示の取得（新しい空のディレクトリへ取り、大きさとSHA-256を照合し、中のパスとリンクが外へ出ないことを確かめてから展開。中のものは実行しない）。置き場所は git に入れない `phone/ios/Vendor/`。通常のビルドや起動では取らない |

- アプリに入るのは使う部分だけ（静的なリンク）：実機用のRelease（2026-10-23）の実行ファイルは約5.6 MB、記号で見ると OpenCV の core（hal・utils・parallel）と objdetect の ArUco だけで、dnn・ml・features・calib・videoio・imgcodecs は入っていない。OpenCV 5 の objdetect が内部で使う2Dの幾何の関数（geometry）を含む。
- シミュレーター用のビルドには OpenCV を入れない（検出なしで動く）。検出の試験は、同じ `ArucoCore.cpp` をこのMacの Homebrew の OpenCV 5.0.0 で組んで行う（`phone/ios/scripts/test-detector-macos.sh`）。
- このMacには CMake がないので、必要な部品だけをソースから組む方法は取っていない（入る部分は上のとおり静的なリンクで絞られる）。
- OSの部品：AVFoundation（カメラ、毎フレームの内部の行列、QRコードの読み取り）、Network（TLS 1.3のWebSocket）、Security（キーチェーン、証明書）、CryptoKit（SHA-256）、SwiftUI・UIKit（画面と振動）。Visionは使っていない。ARKit・CoreMotionは、印が画角にない間のつなぎに使うと利用者が決めたときだけ（SPEC 10.7節）。
- 試験だけ：`/usr/bin/openssl`（LibreSSL 3.3.6、macOS付属）で試験ごとに使い捨ての自己署名の証明書を作る（模擬Window）。
