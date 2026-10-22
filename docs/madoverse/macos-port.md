# macOSへの移植（1画面：MacBook Pro、2026-10-22の決定）

1画面で見るときは、窓（`madoverse-window`：描画・顔の追跡・音）をMacBook Pro（Apple Silicon、14／16インチ）の上で直接動かし、
同じMacのブラウザ（`http://127.0.0.1:8765/view/A`）で全画面にする（SPEC 20.2）。作業はMac上のClaude Codeで行う。
この文書は、Ubuntu側で調べた「Linuxに依存している所」と移植の順番。L字2面（Ubuntuが表示ホスト、Macは面B）はそのまま残す。

## 1. Macへ持っていくもの

| もの | 方法 |
|---|---|
| リポジトリ（ブランチ `madoverse-phase1`） | Macのターミナルで `git clone -b madoverse-phase1 <ユーザー名>@<UbuntuのIP>:<リポジトリ> madoverse`（同じWi-FiでSSHが通ることは確認済み） |
| モデル（git管理外の `local/models/`） | `scp -r <ユーザー名>@<UbuntuのIP>:<リポジトリ>/local/models madoverse/local/`。読込時にマニフェストのSHA-256で照合される。ADE20Kの領域分割モデルは個人利用に限る（SPEC 3.3） |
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

## 6. 受け入れの区別

Macの1画面は新しい実機プロファイル（例：`mac_single`）として記録し、L字2面（`baseline_l2_30_mac`）の結果とは混ぜない（SPEC 18.3）。
合成・模擬・ソフトウェア描画の結果を実機の合格に数えない（SPEC 0.5）。
