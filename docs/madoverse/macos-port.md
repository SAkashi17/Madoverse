# macOSへの移植（1画面：MacBook Pro、2026-10-22の決定）

1画面で見るときは、窓（`madoverse-window`：描画・顔の追跡・音）をMacBook Pro（Apple Silicon、14／16インチ）の上で直接動かし、
同じMacのブラウザ（`http://127.0.0.1:8765/view/A`）で全画面にする（SPEC 20.2）。作業はMac上のClaude Codeで行う。
この文書は、Ubuntu側で調べた「Linuxに依存している所」と移植の順番。L字2面（Ubuntuが表示ホスト、Macは面B）はそのまま残す。

## 1. Macへ持っていくもの

| もの | 方法 |
|---|---|
| リポジトリ（ブランチ `madoverse-phase1`） | Macのターミナルで `git clone -b madoverse-phase1 <ユーザー名>@<UbuntuのIP>:<ãªãã¸ããª> madoverse`（同じWi-FiでSSHが通ることは確認済み） |
| モデル（git管理外の `local/models/`） | `scp -r <ユーザー名>@<UbuntuのIP>:<ãªãã¸ããª>/local/models madoverse/local/`。読込時にマニフェストのSHA-256で照合される。ADE20Kの領域分割モデルは個人利用に限る（SPEC 3.3） |
| 環境音のライブラリ | Macで `build/madoverse-make-sounds ~/Library/Application\ Support/madoverse/sounds` などに作り直す（合成なので同じ物ができる） |
| 校正・画面の実寸 | 持っていかない。MacのカメラとMacの画面で測り直す（下の4章） |

## 2. Linuxに依存している所（Ubuntu側の調査）

| 場所 | 今 | macOSでの置き換え |
|---|---|---|
| `src/madoverse/raster.cpp`（170〜260行あたり）、`src/madoverse/gl_probe.cpp`、`window_main.cpp` の `--doctor` | EGLのsurfacelessでOpenGL 3.3 Coreの文脈を作り、FBOに描く（画面は持たない） | CGLのオフスクリーン文脈（`kCGLPFAOpenGLProfile = kCGLOGLPVersion_3_2_Core` で4.1 Coreになる）か、隠したGLFWの窓。シェーダーは `#version 330 core` なので4.1 Coreで動く。4.1にない関数（`glDebugMessageCallback`、DSA等）を使っていないかは確かめる |
| `src/tracking/camera.cpp` の `CameraCapture`（`#ifdef __linux__`、V4L2のmmap・MJPEGの復号・`decode_scale`） | V4L2 | AVFoundation（`AVCaptureSession`、Objective-C++の小さな実装）か、OpenCVの `VideoCapture(CAP_AVFOUNDATION)`。同じ `next(frame, received, drained)` の形にし、最新の1枚だけ渡す・受け取り時刻を付ける・抜けたら失敗を返す、を守る。初回はmacOSのカメラ許可のダイアログが出る（ターミナルかアプリに許可） |
| `src/madoverse/window_app.cpp` の `malloc_trim(0)`（2か所） | glibc | `#ifdef __GLIBC__` で囲む（macOSのmallocは自分で返す） |
| `src/madoverse/frameset.cpp` の `pthread_setaffinity_np` | 符号化スレッドを性能の揃ったコアに寄せる | macOSには同じものがない。`#ifdef __linux__` で囲み、Macでは指定しない（QoSクラスで足りるかは計測で見る） |
| `Makefile` | `pkg-config ... egl gl`、`check-native` がOpenCV 4.6.0とEGLを要求、`LOCAL_RPATH` がUbuntuのsysroot | `uname` で分け、macOSではHomebrewの `opencv`・`ffmpeg`・`pkg-config` と `-framework OpenGL -framework AVFoundation -framework CoreMedia -framework IOKit -framework CoreFoundation`。OpenCVはHomebrewの版（4.6.0でない）になるので、YuNet（2022mar）とMiDaS・ADE20KのONNXが読めるかを最初に確かめる（`--doctor` と各試験） |
| `bin/madoverse`（systemdのユーザーサービス） | systemd | 最初は手で起動。日常運用はlaunchdのエージェント（`~/Library/LaunchAgents`）で後から |
| 音（miniaudio） | PulseAudio（PipeWire）向けの周期の設定がある | CoreAudioの経路はそのまま動く見込み。PipeWire向けの分岐はPulseAudioのときだけ |
| `src/main.cpp`・`src/render/` | 前身のアプリ（パストレーサーは凍結） | 移植しない |

Studio（Python標準ライブラリ）・Webの表示ページ・パックの形式・取込の処理はOSに依存しない。

## 3. 移植の順番（おすすめ）

1. Homebrewで依存を入れ、`make` を通す（EGLとV4L2の所は、まずmacOSでは作らない分岐にする）。
2. CGLの文脈で `madoverse-window --doctor` と `--render-preview`（試験用の風景）が動く。
3. `--run --serve --mode mouse` でブラウザに表示（カメラなし）。ミニチュア（`build/madoverse-make-miniature`）を出す。
4. カメラ（AVFoundation）で `--mode camera`。カメラの内部校正とMacの画面の実寸（4章）。
5. ヒンジの角度センサーで画面の傾きを読む（5章）。
6. 試験（`make verify` のうちOSに依存しないもの）、計測（30組/sの公開、カメラの採用Hz、動作から表示までの遅延）。

## 4. Macで測り直すもの

- 画面の実寸：14インチは表示域が約302×196 mm、16インチは約346×223 mm（3024×1964・3456×2234画素、254 ppiからの概算）。
  上の角は丸く、カメラの切り欠き（ノッチ）がある。`screens.json` の面Aにメジャーで測った値を入れる（[screen-measurement.md](screen-measurement.md)）。
- カメラ：内部校正（チェッカーボード、[camera-calibration.md](camera-calibration.md)）と、画面に対する位置（ノッチの中、画面の上端の中央）。
  Macのカメラの取得モード（解像度・縦横比・fps）も、ThinkPadのときと同じように画角を確かめて選ぶ（[viewpoint-tuning.md](viewpoint-tuning.md) の3章）。
- 普段の席の距離（`viewer.json` の `eye_z_ref_m`）。

## 5. ヒンジの角度センサーと画面の傾き

窓の座標Wは画面に固定なので、画面が後ろに傾くと、風景の「上」も一緒に傾く。最初の試験（ThinkPad）では、ミニチュアの海と箱が
傾いて見え、「本当に奥にある」感じが出なかった（[M12-report.md](M12-report.md)）。今は生成ツールの `--tilt-deg` で傾きをパックに焼き込んでいる。

- Apple SiliconのMacBook Pro（14／16インチ）には蓋の角度のセンサーがあり、IOKitのHIDから読めると報告されている
  （Appleの製品ID 0x8104、センサーの使用ページ0x20・用途0x8Aの装置の特徴レポートに角度が入る、とする公開の実装がある）。
  **実機で、どの装置がどの値を返すかを確かめてから使う**（機種やmacOSの版で違う可能性がある）。
- 画面の傾き（垂直から後ろへ）＝ ヒンジの角度 − 90°（本体が水平な机に置いてあるとき）。
- 使い方の案（仕様の変更として利用者の確認が要る）：画面設定に「画面の傾き」を持たせ、窓がすべての風景を重力に合わせて回す
  （パックごとの焼き込みをやめる）。Macではセンサーの値を1秒ほどでなめらかにして追い、蓋を動かしても風景が水平を保つ。
  どこでもドアモードの地平線にも効く。ThinkPadでは手で入れた値（またはカメラ映像の縦の線からの推定、試作は未実施）。
- **実装（2026-10-22、利用者の「見え方は調整が必要。傾き・水平が気になる」を受けて）**：実行設定 `screen_tilt: "lid_sensor"` で、窓がセンサーを
  50 msごとに読み（`madoverse::LidAngleMonitor`）、景色をマニフェストの `screen_tilt_deg`（作ったときの傾き）との差だけ回す（SPEC 10.5.1）。
  焼き込みはやめずに差だけ回すので、今までのパックはそのまま（`screen_tilt_deg` なし＝垂直で作った扱い）。ミニチュアは箱の壁・床・天井を画面の3 cm手前まで延ばし、
  回してもふちにすき間が出ないようにした（約17°まで）。生成ツールは `screen_tilt_deg` を書く。

### 参考（利用者から、2026-10-22）

- **DuoHinge**（https://github.com/JoaoFranco03/DuoHinge 、MIT。センサーの読み出しは Sam Henri Gold の LidAngleSensor、Apache-2.0 を改変したもの）：
  同じ装置（0x05AC:0x8104、使用ページ0x20・用途0x8A）の、角度の要素（使用ページ0x20・用途0x047F）の値を、問い合わせではなく
  入力値のコールバック（`IOHIDManagerRegisterInputValueCallback`）で受ける。`AppleSPUHIDDriver` の `Product` が "las" のサービスの
  `ReportInterval` を8000 µsに頼み（終わるときに元へ戻す）、それでもM2 Proで約100 msごと、ゆっくり動かすと200〜400 msあく。
  描画の周期で臨界減衰のばね（ω＝min(20, 3/報告間隔)）で目標の角度へ寄せ、反転では行き過ぎない。Metalで内蔵画面のリフレッシュ（最大120 Hz）に合わせて描く。
  ④（蓋の角度を常に反映）はこの考え方で作る（コードは写さない。取り入れるなら上の2つのライセンスの表示が要る）。`ReportInterval` の変更は、
  ドライバーの実行時の設定を変えるので、使う前に利用者に確かめる。
- **Portalgraph の紹介記事**（https://zenn.dev/taku_sid/articles/20250503_portalgraph_introduction 、記事自身が「公開情報からの解説」と断っている）：
  画面の四隅と眼の位置からの非対称な視錐台（Madoverseの方式と同じ）と、眼の位置の予測。追跡はVIVE Tracker（遅れ10 ms未満、1 mm未満）が主で、
  Webカメラは精度±5 cm程度の選択肢とされる。遅れが体験を決めるという今回の測定と合う。

## 6. 受け入れの区別

Macの1画面は新しい実機プロファイル（例：`mac_single`）として記録し、L字2面（`baseline_l2_30_mac`）の結果とは混ぜない（SPEC 18.3）。
合成・模擬・ソフトウェア描画の結果を実機の合格に数えない（SPEC 0.5）。

## 7. 進捗（2026-10-22、MacBook Pro 14インチ M3、macOS 26.6.2）

依存はarm64のHomebrew（`/opt/homebrew`）：OpenCV 5.0.0、FFmpeg 9.0.2、pkgconf 3.0.9、node 26（試験のみ）。
`/usr/local` にIntel版のHomebrewもあるが使わない（Makefileは `/opt/homebrew` を先に選ぶ）。Pythonは標準ライブラリのみ（3.12）。
モデルは `local/models/` に置き、3つともマニフェストのSHA-256と一致。

### 入れた変更

| 場所 | 変更 |
|---|---|
| `src/madoverse/gl_context.cpp`（新） | 画面を持たないGL文脈を1か所に：LinuxはEGL surfaceless、macOSはCGL（4.1 Core）。`raster.cpp`・`gl_probe.cpp` はこれを使う。macOSでも `LIBGL_ALWAYS_SOFTWARE=1` でAppleのソフトウェア描画を選ぶ。`--doctor` に `platform`・`context_api` |
| `include/madoverse/gl.hpp`（新） | GLの宣言：Linuxは `GL/glcorearb.h`、macOSは `OpenGL/gl3.h`。使う関数は3.3の範囲だけ（4.1にない物はなかった） |
| `src/tracking/camera_avfoundation.mm`（新） | AVFoundationの取得。V4L2と同じ形（最新の1枚、受け取り時刻、切断は失敗）。BGRAで受け、`decode_scale` は縮小。`device` は `default`・番号（`/dev/videoN` も番号として読む）・unique ID・名前の一部。モードは幅×高さの完全一致（違えば提供されるモードを列挙して失敗）。露出は `unchanged`・`auto`（`manual` は macOS で不可と報告）。装置を先に探し、あるときだけカメラ許可を求める（無いカメラでは許可のダイアログを出さない） |
| `portal::cameraDevicePresent` | 「カメラが無いので待つ」の判定（Linuxは装置ファイル、macOSはAVFoundation） |
| `window_app.cpp`・`frameset.cpp`・`http.cpp`・`studio_relay.cpp` | `malloc_trim` は glibc のみ、`pthread_setaffinity_np` は Linux のみ（macOSでは `encoder_cpus` を無視）、`SOCK_CLOEXEC` が無いので `fcntl(FD_CLOEXEC)` |
| `include/portal/opencv_compat.hpp`（新） | OpenCV 5で calib3d・imgproc から移った関数（チェッカーボード→objdetect、特徴点→features、幾何→geometry）。4.6では何もしない |
| `Makefile` | `uname` で分岐。macOSは pkg-config の `opencv5`（または `opencv4`）、`-isystem`、フレームワーク、`build/camera_avfoundation.o`、`shasum -a 256`。`all` に `build/portal`（凍結したパストレーサー）は入れない。描画の試験の環境変数は `GL_TEST_ENV` |
| `studio/madoverse_studio/tools.py` | macOSには `PR_SET_PDEATHSIG` が無い：子がexec前に見張りのプロセスを分け、kqueueでStudioの終了を待って道具のプロセスグループを止める |
| 試験 | `/proc` が無いときは `ps` でRSS、`/var`→`/private/var` の比較、OpenCVの版はmacOSでは「ヘッダーと実行時が同じ」、macOSでは窓の実時間の試験をGPUで描く（Appleのソフトウェア描画はllvmpipeの約10倍遅く、周期に間に合わない。GPUで描いても実機の合格には数えない）、`tests/import_fixture.cpp` の雑音はOpenCV 5では浮動小数で作る（OpenCV 5.0の `RNG::fill(NORMAL)` は `CV_16S` に壊れた値を入れる） |
| `config/sample/madoverse/screens-mbp14.json`（新） | 14インチの1画面の見本（仕様からの概算、`calibration_status: sample`） |

### 結果

| 項目 | 結果 | 備考 |
|---|---|---|
| `make all`（`build/portal` を除く） | pass | clang 16、警告は `normalize.cpp` の未使用の `fps_` だけ |
| `madoverse-window --doctor` | pass | CGL、Apple M3、4.1 Metal、FBO RGBA8/RGBA16F、PBO読み戻し |
| `PATH=/opt/homebrew/bin:$PATH make madoverse-test` | pass | C++の試験9本、node 3本、Pythonの検査14本。描画・場面の試験はGPU（ソフトウェア描画ではない） |
| `make model-test`（YuNet 2022mar） | fail | OpenCV 5の `FaceDetectorYN` は新しいYuNet（2023mar、出力12）だけを読む。2022mar（出力3）は「the number of requested and actual outputs」で失敗。OpenCV 4.8以降も同じなので Homebrew の `opencv@4`（4.14）でも直らない |
| `make model-test`（YuNet 2023mar、下の決定の後） | pass | 黒画像で顔0件（読込と実行の互換だけ。実際の顔の検出は未測定） |
| `make native-test`、`build/tracking-test`（モデルの照合） | pass | |
| ADE20K・MiDaS（OpenCV 5の新しいDNNエンジン） | pass | `madoverse-import-test` の実モデルの段 |
| 3章の3：`--run --serve --mode mouse`（`screens-mbp14.json`、ブラウザの `/view/A`） | pass（ソフト上の確認） | 30組/s（1面、1512×982、Apple M3）、マウスで視点が動く、ミニチュア（`madoverse-make-miniature`）が表示される、SIGTERMで止まる |
| 3章の4以降（カメラ、校正、ヒンジ、計測） | not_run | カメラを開くのは利用者のいる明示の計測のときだけ |
| `make verify`（macOS、2026-10-22 23時台） | pass | `test`・`native-test`・`stream-test`・`capture-test`・`madoverse-test`（C++の試験9本・node 3本・Pythonの検査、`madoverse_scene_app_check` は1件skip）。Linux専用の `doctor`・`smoke-gl`・`reference-build`・`render-test`・`integration`・`camera-prepare-test`（凍結中のパストレーサーと `build/portal`、EGL/GLEW）は not_run と表示する。`stream-test` の送信期限の確認はmacOSでskip（ループバックの受け皿が大きく、読まない受信側でも16秒詰まらない。同じコードをLinuxで確かめる） |
| `make model-test`（YuNet 2023mar）・`make face-mesh-test` | pass | 黒画像で顔0件・顔らしさ4e-6 |
| Ubuntu（OpenCV 4.6）でのビルド | not_run | このMacにはない。新しいコードはOpenCV 4.8以降の部分（TFLite、freetype）を版で分けてある |

### 決定：顔検出はmacOSでYuNet 2023mar（2026-10-22、利用者）

要る版はOpenCVの版で決まる（4.7まで2022mar、4.8以降2023mar）。`include/portal/yunet_model.hpp` の `requiredYunetModel()` が
ファイル名・コミット・SHA-256・サイズ・マニフェスト名を1か所で持ち、`verifyModel`（`camera.cpp`）、`tests/model_check.cpp`、
`tests/tracking_test.cpp`、`--doctor`（`yunet`）が使う。`scripts/fetch-yunet.sh [DIR] [2022mar|2023mar]`（macOSの既定は2023mar）、
`bin/madoverse` と試験のパス、`Makefile` の `model-test` も版ごと。マニフェストは2022marが `yunet.manifest`、
2023marが `yunet-2023mar.manifest`。固定値は [model-manifest.md](../model-manifest.md)。

### 3章の4・5の途中経過（2026-10-22）

**カメラの許可**：Claude Code のシェル（責任のあるアプリ `com.anthropic.claude-code`）には `NSCameraUsageDescription` が無く、
macOSはダイアログを出さずにカメラを断る（`camera access was not granted`）。カメラを開くコマンドは Claude デスクトップアプリの
ターミナル欄か Terminal.app で実行する（そこでは許可され、取得できた）。launchd から起動したときのために、カメラを使う
バイナリには利用目的を書いた `config/macos/Info.plist` を埋め込む（`-sectcreate __TEXT __info_plist`）。

**AVFoundationの直し**：macOSにはモードを保つプリセット（input priority）が無いので、セッションを動かしてから端末をロックして
モードとフレーム時間を設定し、ロックを `close()` まで持つ（切り替わる前の別の大きさのフレームは捨て、約3秒続けば失敗）。
受け取りのコールバックは最新のバッファを持つだけにし、BGRへの変換は `next()`（読む側のスレッド）で行う。AVFoundationが落とした
フレームも「受け取った数」（V4L2の取り出した数と同じ意味）に数える。

**`portal-capture` に加えたもの**：`--list`（カメラとモードの一覧、カメラは開かない）、`--keep-frame-rate`、
`--compare-mode WxH`（2つのモードを1枚ずつメモリ上で取り、ORBの対応点で画素の関係と画角を出す。保存しない）、
`--probe --faces MODEL --model-manifest M`（照合したYuNetを3フレームに1回動かし、顔のあったフレーム数・スコア・検出時間だけを出す）。

| 測ったこと（MacBook Pro 14インチ M3、内蔵「FaceTime HDカメラ」） | 結果 |
|---|---|
| モード（`--list`） | 1920×1080、1280×720、1760×1328、640×480、1552×1552、縦長2種。いずれも15〜30 fps |
| 取得（10秒、`--probe`） | 1280×720：29.8 Hz、1920×1080：30.0 Hz、1760×1328：22.7 Hz（`--keep-frame-rate` でも23.1 Hz、落としたフレーム0。カメラ自体が約23 fpsしか出さない） |
| 1280×720 と 1920×1080 | 1280×720 ＝ 0.6668 × 1080p ＋ (0.3, −0.2)：同じ画角の縮小 |
| 1760×1328 と 1920×1080（2回） | 1760×1328 ＝ 1.000 × 1080p ＋ (−72〜−79, +116〜+124)、回転0.0〜0.4°：同じ画素の大きさの別の切り出し。縦の画角 ×1.23（上下に約120 px ずつ広い）、横 ×0.92（左右に約75 px ずつ狭い） |
| 顔検出（YuNet 2023mar、1760×1328、検出入力640×483、10秒） | 77フレーム中76で顔、平均スコア0.94、検出20.7 ms（最大30.5 ms、CPU、OpenCV 5） |
| 蓋の角度センサー（`build/madoverse-lid-angle`、許可は不要） | 0x05AC:0x8104、使用ページ0x20・用途0x8Aの装置がある。記述子では入力レポート1に9ビット（0〜360、度）。読めた値は114°（生の値 `017200`、画面の傾き24°）。10秒のあいだ一定で、蓋の動きに付いてくるかは未確認 |

**決定（利用者、2026-10-22）**：追跡の取得モードは 1760×1328（4:3、約23 fps）。縦の画角を優先する。内部校正はこのモードで撮る。

**内部校正（2026-10-22）**：ボードはPDF（9×6交点）を別のパソコンの画面に映し、利用者が定規で1マス20 mmに合わせた（利用者の報告）。
`portal-capture --preview --device FaceTime --width 1760 --height 1328 --cols 9 --rows 6 --count 15 --interval-s 2`（ターミナル欄）で15枚。
上限を外した診断の計算（`--max-rms-px 100`、採用しない）では全体1.71 pxで、画像別は13枚が0.09〜0.37 px、012・013だけ4.7・4.6 px
（保存の瞬間にカメラが動いたと見られる）。この2枚を除いた13枚で `portal-calibrate intrinsics ... --square-m 0.020` は RMS 0.176 px（上限1.5 px）、
fx 1446.2・fy 1449.2・cx 875.4・cy 668.5 px、画角は横62.6°・縦49.2°。`local/mac-calibration/camera.yml`（Git管理外）。
Kと歪みはマスの実寸に依らない（実寸はボードの位置にだけ効く）。

**画面とカメラの位置（2026-10-22）**：利用者の求めで、実測の代わりに仕様とOSから決めた。Mac15,3（14インチ M3）のパネルは
3024×1964・254 ppi（＝0.1 mm/画素、302.4×196.4 mm）。OSの `CGDisplayScreenSize` は301.2×195.6 mmで0.4%小さく、対角が14.14"になるので使わない。
ノッチは `safeAreaInsets.top` 32 pt（6.4 mm）、`auxiliaryTopLeftArea`／`RightArea` から横665〜850 pt（中心は画面の中心から右へ0.3 mm）。
ブラウザの全画面はノッチの下の1512×950 pt＝302.4×190.0 mm（`config/sample/madoverse/screens-mbp14.json`）。
レンズはノッチの横の中心、縦はノッチの真ん中と仮定（パネルの上端から3.2 mm下、±1.5 mm程度の不確かさ）：面Aの中心から y +98.2 mm、x 0、z 0、
画面に垂直（`portal-calibrate manual-extrinsics --assume-screen-normal`、近似）。アプリにして全面を使うときは 302.4×196.4 mm、カメラ y +95.0 mm。
同じやり方（OSの画素数・ノッチと、機種ごとの公表のパネル寸法）で他のノッチ付きMacBookにも広げられる。目までの距離は追跡が毎回推定する（測らない）。

**最初のカメラ追跡（2026-10-22、ミニチュア、画面の傾き29〜30°を焼き込み）**：
- 1760×1328のまま（`decode_scale` 1）では、顔の枠が約365 pxと大きく、一般の顔模型との差（顔幅の約2%）で再投影誤差が中央値7.4 px、92%が上限5 pxを超えて採用されなかった。
  `decode_scale: 2`（880×664）にし、内部校正は保存したボードの画像を同じINTER_AREAで半分にして計算し直した（12枚、RMS 0.077 px。
  元の結果の半分と fx で0.4%以内。011は縮めると角の探索窓がマスより大きくなりずれたので外した）。`local/mac-calibration/tracking-half.yml`。
- 利用者の試行（`run-2`、234秒）：「Linux版より動きが遅い」「すぐ観察範囲の外に出る」「途中で固まり、正面に戻っても追跡が戻らない」。
  - 固まり：89秒に上から覗き込んだときの外れた推定（y +0.29〜0.38、z 0.6〜1.1 m）を最後に採用し、95秒以降の正面の顔（誤差も小さい）は最後の位置から38 cm離れていたため
    `target_mismatch`（30 cm）で落ち続けた。記録では、描画のたびの `advance` が理由を `input_stale` で上書きして隠していた。
    → 利用者の決定で、長く見失った後は1つの顔が同じ所に3回続けば取り直す（SPEC 10.3、`src/tracking/tracking.cpp`、`tests/tracking_test.cpp` の `reacquireAfterLongLoss`）。理由は上書きしない。
  - 範囲：見本の観察範囲が狭かった（±25 cmなど）。M12の値（左右±0.5、上下−0.30〜+0.40、距離0.20〜1.2 m）にした。
  - 追跡の設定（`local/mac-calibration/tracking-runtime.json`）：検出の基準0.6（M12と同じ）、再投影誤差の上限8 px（正面でも中央値4.6・90%点6.9 pxのため。
    採用が23 Hz中13.5 Hz→22.5 Hzになった）。
  - 遅れの内訳（Window内）：受信→姿勢2.2 ms（中央値）、描画時の観測の古さ26 ms、描画→配信7.7 ms（JPEG 4.5 ms）、描画30 Hz。
    残る要因はカメラの23 fps（Linuxは30 fps）、カメラ自体の遅れ（未測定）、One Euroの遅れ。

**2回目の試行（`run-3b`、178秒、上の直しの後）**：追跡中91.6%（1回目19.8%）、最長の切れ2.9秒（顔が画像の外・欠け）。目の位置の1〜99%は
左右−22〜+20 cm、上下−17〜+14 cm、距離43〜78 cm（中央値49.7 cm）。いつもの席の距離 `eye_z_ref_m` 0.50（`local/mac-calibration/viewer.json`）。
追跡可能範囲は、端まで動く手順で測っていないこの記録からは書かない（狭く出て、有効な観察範囲を狭めるため）。

**カメラ自体の遅れ**：AVFoundationのPTS（撮影時刻、ホストの時計）から受け取りまで中央値56 ms（95%点59 ms、最大68 ms、1760×1328・23 fps）。
`portal-capture --probe` の出力と状態の `camera.capture_timing` に出す。利用者の決定で、観測の代表時刻をこの撮影時刻にした（SPEC 10.3）：
受け取り時刻から遅れを引いて窓の時計へ移し、`landmarks.csv` の `exposure_known` を1にする。描画時の観測の古さは約61 msになり、
外挿（上限100 ms）がその分を補う。V4L2（Ubuntu）は受信時刻のまま。

**3回目の試行（`run-5`、撮影時刻を使った後）と利用者の評価（2026-10-22）**：「画面の奥に空間があるようには到底見えない。根本的に直す必要がある」
「蓋の角度も想定している動きになっていない」。
- 蓋の角度センサー（`lid-angle-1.jsonl`）は蓋に付いてくる（28〜131°をなめらかに）。窓はまだセンサーを読まない（傾きは作るときに焼き込むだけ）ので、
  蓋を動かしても絵が変わらない。試行の最後は127°（傾き37°）で、焼き込んだ30°と7°ずれた。
- 追跡：向きは正しい（画像のx・y・顔の幅と、Wのx・y・zの相関 −0.98・−0.91・−0.95）、追跡中92.4%、静止時の揺れは横1.7〜2.8 mm。
- 遅れ（`madoverse-eye-tune`、撮影時刻からの描画の眼の遅れ）：今の設定に近い組で約100〜156 ms。外挿は「最新の観測を越えない」上限があり（SPEC 10.4）、
  カメラ自体の遅れは原理的に取り戻せない。これに描画→配信8 ms・JPEG・ブラウザの表示が加わり、頭の動きから表示まで推定170〜200 ms。
- カメラのモード別（夕方の室内、8秒ずつ）：1280×720 29.6 fps・撮影→受け取り46 ms、1920×1080 29.9 fps・61 ms、640×480 23.1 fps・60 ms、
  1760×1328 23.1 fps・74 ms（昼は56 ms）。

**表示までの予測（①、2026-10-22）**：利用者が「①予測→②アプリ→④蓋」の順を選び、カメラのモードは予測の結果を見て決めることにした。
`viewpoint.prediction: display`（SPEC 10.4）を入れ、`run-5` の再生で比べた（`local/mac-calibration/variants-prediction.json`、One Euro 1 Hz・beta 4、z追跡）：

| 設定 | 遅れ（撮影→描画の眼） | 静止時の揺れ | 行き過ぎ | 階段 |
|---|---|---|---|---|
| 最新の観測まで（従来、上限100 ms） | 87 ms | 3.1 mm | 3.0 mm | 0.13 |
| 表示まで（表示30 ms、上限150 ms） | 32 ms | 3.5 mm | 4.9 mm | 0.59 |
| 表示まで（表示30 ms、上限200 ms） | −1 ms | 3.7 mm | 7.1 mm | 0.25 |
| 同上、min_cutoff 2 Hz | −8 ms | 4.6 mm | 8.1 mm | 0.01 |

試行は上限200 ms・表示の遅れ30 ms（ブラウザの経路の見積もり）で、`local/mac-calibration/runtime.json`。ミニチュアは画面の傾き37°で作り直した。

**4回目の試行（`run-6`、予測あり）と利用者の評価（2026-10-22）**：写真（利用者撮影、19:16）と「見え方があまりに角度と合っていない」
「前回とそこまで滑らかになった感じはしない」「追跡の精度はある程度犠牲にしてよいので、とにかくカクつかない仕組みに」「4:3のほうが縦の画角が広くてよい」。
写真の時刻は顔が検出されず（スマートフォンが顔の前）、直前の眼（画面の法線上69 cm、画面が後ろに37°なので画面の中心から約41 cm上）で描いていた。
その眼から計算すると、奥行き34 cmの水平な床の奥の縁がちょうど画面の上端に来るので、「床が画面いっぱいに上から見える」絵は式どおり（傾きの向きも確かめた）。
合っていないと見える原因は、眼の位置と実際の眼のずれ（遅れ・見失い中の保持・カメラの位置と向きの近似）、蓋の角度を追わないこと、カクつき（描画30 Hz・眼の更新23 Hz）。

**②Windowの画面（`--present`、2026-10-22）**：Windowが内蔵画面に全画面の窓を出し、面Aを描いたGLの文脈から直接、画面のリフレッシュごとに表示する
（JPEG・HTTP・ブラウザを通らない）。`include/madoverse/display_presenter.hpp`、`src/madoverse/display_presenter_macos.mm`（AppKit、`NSOpenGLContext` で
描画の文脈をビューへ付け、スワップ間隔1）、`RasterSceneRenderer::present`（面AのFBOを既定のフレームバッファへ `glBlitFramebuffer`）。
描画の巡回は画面のリフレッシュ（このMacは120 Hz、3024×1900画素）で回り、FrameSetの公開（読み戻し・JPEG）は `render_target_hz`（30）ごとだけ
（`ViewFamily::readback`）。表示の窓では組の番号（右上の印）を描かない。Escで止まる。状態の `display` に表示の値。Linuxはまだない（`--present` は失敗を返す）。
確認：固定の眼で240回描いて60組を公開、スワップの待ちは通常約3 ms。

**5回目の試行（`run-7`、`--present`）と利用者の評価（2026-10-22）**：「前よりだいぶ滑らかになった。頭を速く動かすと追従がカクつく」「Escを押しても画面が閉じない」。
- Esc：枠のない窓は既定でキーの窓になれず、キーが届いていなかった。`canBecomeKeyWindow` を返す窓にし、アプリ全体のキーの監視でもEsc・Cmd-Qを拾う。
- カクつき：追跡は速い動き（最大0.49 m/s）でも途切れていない（追跡中99.8%）。速い間（0.25 m/s以上）、描画の眼の1コマの動きは普段2.3 mmなのに、
  新しい観測が届くコマだけ平均6.5 mm・最大24 mmとぶ（予測のずれを観測ごと＝23 Hzに一度に直す段）。
  → 表示の眼のばね（`viewpoint.display_smoothing_ms`、SPEC 10.4）。`run-7` を120 Hzで再生：

| 設定 | 遅れ | 行き過ぎ | 段（2階差分のRMS） |
|---|---|---|---|
| 予測のみ | 10 ms | 11 mm | 5.7 mm |
| ばね25 ms | 20 ms | 14 mm | 0.58 mm |
| ばね40 ms | 29 ms | 15 mm | 0.28 mm |
| 観測まで（従来） | 89 ms | 9 mm | 4.6 mm |

  40 msにした（`local/mac-calibration/runtime-present.json`）。最初の実装は、ばねの1歩の目標にコマの終わりの位置を使い、一定の速さで1コマ分先へ行きすぎた（試験で見つけて直した）。

**6回目の試行（`run-8`、ばね40 ms）と利用者の評価（2026-10-22）**：「カクつきは減ったが、ばねのようにビヨンビヨン動くのが気になる」「Escで閉じた」。
- 予測が最大200 ms（上限）先まで延び（One Euroの遅れ約110 ms＋撮影→表示）、速度の推定のわずかな揺れが位置の大きな揺れになっていた。
- 眼の距離（z）の雑音が横の約8倍（観測の9点の中央値からのずれの標準偏差：x 0.7、y 2.0、z 6.8 mm）。zも速度で先へ運ぶので、絵が伸び縮みし、
  カメラからの光線を通して上下にも揺れる。検出のフレームの段は流れのフレームの約2倍（0.38対0.16 px）だが、横1 mm程度で主な原因ではない。
- 直し：等速度のKalmanフィルタで予測を作る（`viewpoint.estimator: kalman`、SPEC 10.4）、距離を `smoothed`、ばね30 ms。

| 設定（`run-8` / `run-7`、120 Hzで再生） | 遅れ | 行き過ぎ | 段 |
|---|---|---|---|
| One Euro＋ばね40、距離そのまま | 87 / 29 ms | 8.0 / 14.7 mm | 0.45 / 0.28 mm |
| Kalman（加速度1、雑音3・3・10 mm）＋ばね30、距離smoothed | 34 / 15 ms | 7.5 / 6.7 mm | 0.42 / 0.37 mm |

  `madoverse-eye-tune` に、動いている間の、遅れを除いた測定の道筋（9点の中央値）からのずれ（`wobble_mm`）と段（`jerk_mm`）を足した。

**7回目の試行（`run-9`、Kalman・距離smoothed）と利用者の評価（2026-10-22）**：「前後に動いたときに圧倒的に揺れやすい」「動きの遅れはそんなに気にならない」。
SPEC 10.6のsmoothedは距離の変化を半分だけ使う（`z = eye_z_ref + 0.5 × (z平滑 − eye_z_ref)`、遠景のため）。画面のすぐ奥のミニチュアでは、
描く眼の距離が実際から平均44〜54 mmずれ、前後に動くと絵が実際の眼に合わずに滑った。`viewpoint.z_smoothed_gain`・`z_smoothing_hz` を足し（既定は仕様どおり0.5・0.3 Hz）、
Macはゲイン1・0.5 Hz。`madoverse-eye-tune` に距離のずれ（`depth_error_mm`）と距離の段（`depth_jerk_mm`）を足した：

| 距離の扱い（`run-8` / `run-7`） | 距離のずれ | 距離の段 |
|---|---|---|
| tracked | 16 / 13 mm | 0.90 / 0.70 |
| smoothed ゲイン0.5・0.3 Hz（前の設定） | 54 / 44 mm | 0.03 |
| smoothed ゲイン1・0.5 Hz（今） | 20 / 23 mm | 0.09 |
| smoothed ゲイン1・1.0 Hz | 15 / 17 mm | 0.13 |

**8回目の試行（`run-10`、距離ゲイン1）と利用者の評価（2026-10-22）**：「前後の揺れは減った。左右にゆっくり頭を動かすと激しく揺れる」「論文などを調べていろいろ試したい」。
原因と調査は [tracking-research.md](tracking-research.md)。光学フローで特徴点を落とした部分顔（候補の約半分）による見失い、一瞬の外れ値、それを予測と見失いの処理（画像端からの進め）が増幅。
直し：毎フレーム検出（`cameras.json` の `detect_interval: 1`）、Kalmanの外れ値の門（4σ）、見失いはその場で止める（`edge_extrapolation_ms: 0`）、予測の上限40 ms・ばね40 ms。
予測の上限による違い（`run-10` / `run-8` / `run-7`、遅れ・本当の道筋からのずれ）：200 msで34/38/20 ms・29/9.7/15 mm、40 msで103/84/66 ms・21/6.7/12 mm、予測なしで120/107/100 ms・15/5.5/10 mm。

**9回目の試行（`run-12`、録画で選んだ特徴点の平均0.5）と利用者の評価（2026-10-22）**：「左右の動きは今までで一番いい感じかも。けど前後のラグが酷い」。
録画で測ると、距離（smoothed 0.5 Hz）の遅れは前後の動きで約0.36〜0.38秒。距離もKalmanで追う（`eye_z_mode: tracked`、`kalman_noise_mm: [3, 3, 60]`）と
0.09〜0.14秒になり、距離の段の増え方は固定の4 Hzの平滑と同じ程度（[tracking-research.md](tracking-research.md) の7章）。10回目の試行（`run-13`）はこの設定。

**10回目の試行（`run-13`、距離tracked）と利用者の評価（2026-10-22）**：「左右の動きは少し悪くなってる。前後に素早く動かした時に反応しない」。
近い顔を再投影の画素の上限で捨て、口がはみ出した顔を捨てていた（描画の37%が見失い）。再投影の上限を顔の上のmmにし、欠けた顔を最後の5点の顔から解き、
距離はsmoothedのままKalmanでならす（`z_smoothing: kalman`）。11回目の試行（`run-14`）はこの設定（[tracking-research.md](tracking-research.md) の9章）。

**13回目の試行（`run-18`、顔合わせと蓋の角度）と利用者の評価（2026-10-22）**：「いいと思う。50 cmは近すぎるので60 cmに」「島をもっと手前に」「島以外のサンプルも見たい」
「手で掴むようにして動かせたら面白い。小さな惑星を浮かせて動かしてみたい」。→ 合わせる距離60 cm（`viewer.json` の `eye_z_ref_m`）、島の中心を10 cmへ、
宇宙と水槽のミニチュア（`--kind`）、窓のN／Pで景色の切り替え（`run-19`）。
続けて「宇宙の背景の星は動かないようにして遠近感を」→ 宇宙の箱をやめ、星を1.5 km先の小さな板、空を1.9 km先の半球にした（頭を30 cm動かして約1画素）。
手で掴む操作（SPEC 10.5.2、`--hand-models`）を入れ、生のカメラでつまんで小さな惑星を動かせた（`run-20`）。

**12回目の試行（`run-16`）と利用者の評価（2026-10-22）**：「完璧な動き」「見え方は調整が必要かも。顔の位置を固定してヒンジの角度からまず描画→
カメラの映像に顔の位置の目安→利用者が合わせる→目線追従開始という流れにしては」。気になるのは「傾き・水平」、毎回の起動時に行う、瞳孔間距離は不明（63 mm）。
→ 起動時の顔合わせ（`startup_alignment`）と、蓋の角度の反映（`screen_tilt: lid_sensor`）を入れた（SPEC 10.5.1、`run-18`）。

**11回目の試行（`run-14`）と利用者の評価（2026-10-22）**：「素早く動いた時の動きはほぼ完璧。ゆっくり動かすとどうしても動きすぎる。トレードオフ？」
→ 距離の速さで平滑を変える（`z_smoothing: adaptive`、`run-15`、10章）。続けて利用者の許可で点の多いモデル（MediaPipe Face Mesh V2）を入れ、
距離の揺れが約1/4になってトレードオフがほぼ消えた（11章）。12回目の試行（`run-16`）は、メッシュ＋標準の顔の型＋距離のKalman 20 mm。

**次に要るもの（利用者）**：
- チェッカーボード：`local/mac-calibration/board.pdf`（A4横、9×6交点、設計20 mm）を100%で印刷し、平らな板に貼り、横10マス・縦7マスを定規で測る
  （[CALIBRATION_START.md](../CALIBRATION_START.md) の1章）。撮影は `portal-capture --device FaceTime --width 1760 --height 1328 --preview ...` をターミナル欄で。
- 画面の実寸（[screen-measurement.md](screen-measurement.md)）：表示域の横・縦、表示域の上端からレンズ中心まで、画面中心からレンズへの左右、
  普段の席の目までの距離（`eye_z_ref_m`）。
- 蓋の角度：`build/madoverse-lid-angle --samples 40 --interval-ms 250` を動かしながら蓋を前後に倒し、値が付いてくるかを見る。

### アプリ（Madoverse.app、2026-10-22、利用者「アプリ化して簡単に起動できるようにしたい」）

```sh
make install-app      # build/Madoverse.app を作り、~/Applications に入れ、初回だけ app.json を書く
```

- Finder・Spotlight・Launchpadから起動する。引数なしで起動すると `~/Library/Application Support/Madoverse/app.json`（`{"schema_version": 1, "args": [...]}`）の
  引数で動く（`scripts/install-app.sh` が、このリポジトリの `local/` の較正・モデル・ライブラリへの絶対パスで書く。`--rewrite-config` で書き直す）。
  景色は前回のもの（実行設定 `startup_scene`）。Escで終了、N/Pで景色、Rで顔合わせのやり直し、スペースで顔合わせの省略。
- 出力は `~/Library/Logs/Madoverse/madoverse-window.log`、起動の失敗は日本語のメッセージボックスで出す。
- 署名はアドホック（`codesign -s -`）。カメラの許可はアプリ自身（`local.madoverse.window`）に付き、作り直すと署名が変わるので再び確認されることがある。
- 全画面（2026-10-22、利用者「画面の上部に余白が残らない全画面に。ノッチは気にしなくていい」）：表示は、画面の設定の縦横比に近い方
  （画面全体＝ノッチの帯を含む、またはノッチの下）を選ぶ。アプリは `screens-mbp14-full.json`（302.4×196.4 mm、中心が3.2 mm上）と
  `local/mac-calibration/cameras-mesh-full.json`（カメラの `T_W_C` を3.2 mm下げた `tracking-half-mesh-full.yml`、較正の世代3）を使う。
  ミニチュアはこの画面で作り直す（箱の天井が新しい上端に合う）。
- Webの部品（`/control` など）はビルド時のリポジトリの場所から読む（`PORTAL_RESOURCE_ROOT`）。リポジトリを動かしたら作り直す。アイコンは未定（利用者、あとでデザインを考える）。
- アプリの操作（2026-10-23の試作、[app-ui.md](app-ui.md)）：メニューバーの項目、⌘のショートカット（⌘L ライブラリと取込、⌘O 窓、⌘T 追跡、⌘R 顔合わせ、⌘, 設定・診断）、
  マウス・Tabで出る操作帯、ライブラリと取込の窓、Dockのアイコンへのドロップ。Studioはアプリと一緒に起動・停止する（`app.json` の `"studio"`、
  ログ `~/Library/Logs/Madoverse/madoverse-studio.log`）。`MADOVERSE_UI_SHOW=strip,library` で操作帯とライブラリの窓を出したまま起動できる（見た目の確認用）。

### どこでもドアモード（2026-10-23、利用者「風景がめっちゃ遠くにあるように」「手すりだけ覗き込みモードと同じ挙動に」「地中海のバルコニーも」）

- ライブラリ `local/mac-library` に `door_fuji`（夜明けの富士、木の展望柵ともみじ）と `door_sea`（夕暮れの地中海の港町、白い石の欄干・ゼラニウムの鉢・ブーゲンビリア）。
  窓ではN／Pで切り替える。各約48 MB（遠景7680×4320と空4096×2048のPNG）。
- 遠景は `scenes/landscapes/`（GLSL、CC0）を `build/madoverse-render-landscape` で描いたもの。作り方は [scenes/landscapes/README.md](../../scenes/landscapes/README.md)。
  Apple M3で富士は約1分、地中海は約2分半（8サンプル）。
- 検証：`madoverse-window --validate-pack`（`screens-mbp14-full.json`）で2つとも指摘なし。見え方の確認は `--render-preview` の画像だけ（ソフト上の確認。実機で頭を動かした見え方は利用者の確認待ち）。
- Macの空きは約9 GB（2026-10-23）。大きな描画や取込の前に確かめる。

### 残り

- Apple GLの「unit N GLD_TEXTURE_INDEX_2D is unloadable」の1回だけの注意（使わないサンプラーが空のユニットを指す）。表示に影響は見えない。
