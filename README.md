# Madoverse

頭やスマートフォンの位置に合わせて、いくつもの物理的な画面の向こうに、ひとつながりの3D空間を映す1人用のアプリ。
画面ごとに、見ている眼から正しい非対称の投影で描くので、画面が本物の窓や箱のガラスのように見える。

- 仕様の原本は [SPEC.md](SPEC.md)（Madoverse v2.4）。作業の決まりは [AGENTS.md](AGENTS.md)。
- いまは**フェーズ1**を `madoverse-phase1` ブランチで進めている。手持ちの風景（動画・写真・パノラマ）を奥行き付きの窓にする土台（M0〜M12）の上に、
  体験を**窓モード**と**立体視モード**の2つに仕上げる（M13〜M15）。
- 声での依頼・AIでの生成・外部サービス（フェーズ2、M16〜M18）は、まだ作らない。
- 個人の作品として作っているもので、ここに書いた機材（MacBook Pro・MacBook Air・iPad・iPhone）でだけ確かめている。
  ライセンスはMIT（[LICENSE](LICENSE)）。

> **English summary.** Madoverse is a personal, single-viewer art project that turns physical screens into
> windows onto one continuous 3D space: each screen is drawn with an off-axis projection from the viewer's eye,
> tracked from the face (Mac camera, iPad ARKit) or from an iPhone camera that sees markers on the screens.
> The *window mode* shows procedural landscapes, rain on the glass and ambient sound on one screen; the
> *stereo mode* surrounds a floating island with three screens (MacBook Pro, MacBook Air over Thunderbolt,
> iPad via Sidecar) and adds a trick-art game. C++17 / OpenGL 3.3 / OpenCV on macOS and Ubuntu 24.04, with
> Swift apps for iPhone and iPad. Documentation is in Japanese. Licensed under the MIT License.

## 2つの体験モード

| | 窓モード（`window`） | 立体視モード（`stereo`） |
|---|---|---|
| 体験 | 1つの画面を本物の窓にして、CGの写実的な風景を眺める | 前・横・上の3画面で囲んだ箱の中の浮島を、スマートフォン越しにいろいろな角度から覗き、トリックアートの図形を探す |
| 画面 | MacBookの内蔵画面1面。またはiPad単体（iPadアプリ） | 3面：MacBook Pro（前）、ケーブルでつないだMacBook Air（横）、Sidecarで出すiPad（上） |
| 眼 | 顔の位置（Macは内蔵カメラと顔の特徴点、iPadは前面カメラとARKitの顔の追跡） | iPhoneのカメラの光学中心（画面に出す印から求める） |
| 内容 | 遠景・360度の空・手前の物、雲や水の動き、環境音、ガラスの雨粒。取り込んだ自分の風景も見られる | 5つのステージの浮島、ステージごとの図形、光の矢で射抜くゲーム |

体験モードの考え方は [modes.md](docs/madoverse/modes.md)。

## いまできること（2026-10-27）

### 窓モード

- **Madoverse.app**（macOS）。全画面の窓、呼んだときだけの操作帯、メニューバー、ライブラリと取込の窓、ホーム。
  ライブラリは「グリッド／奥行き／地球儀」で見られ、地球儀は場所のある景色を点で並べる（陸地はNatural Earth、2026-10-27に陸と海が逆に見える不具合を直した）。
  内容は [macos-port.md](docs/madoverse/macos-port.md) と [app-ui.md](docs/madoverse/app-ui.md)。
- 内蔵カメラで顔を追う。起動時に顔合わせをし、眼の位置を滑らかにして先回りし、奥行きの扱いを切り替えられる。
  詳しくは [viewpoint-tuning.md](docs/madoverse/viewpoint-tuning.md) と [camera-calibration.md](docs/madoverse/camera-calibration.md)。
- 手続き生成の風景と、ガラスの雨粒（雨の強さ・雨音と連動）。動き（`motion.json`）と音（`sound.json`、合成のCC0の音の文庫）を付けられる。
  形式は [pack-format.md](docs/madoverse/pack-format.md)。
- 自分の動画・写真・パノラマの取り込み（Studio）。区間の選択、奥行きの推定、層への分割、要素ごとの動きと環境音ができ、外部サービスは使わない。
  写真は「そのまま（遠くの景色として）」が既定：奥行きを推定せず、写真の記録（35 mm換算の焦点距離）から画角を求めて約1.5 km先に1枚の絵として置き、
  まわりは写真の縁を広げてぼかした空にする。iPhoneのHEICの写真もmacOSで読める（向きを直し、縦長の写真は短い辺で画角を出す）。
  手順は [import-studio.md](docs/madoverse/import-studio.md)。
- 体験としての受け入れ：利用者の体験で受け入れ済み（2026-10-24。数値の測定は未実施）。記録は [M13-report.md](docs/madoverse/M13-report.md)。
- **iPhone・iPadだけでも**（2026-10-27）。iPhone・iPadの1つのアプリ（[ipad](ipad/README.md)）が、端末の画面を窓にし、前面カメラ（ARKitの顔の追跡）で目を測って、
  Macで作った窓モードの風景を雨・ガラスの雨粒・雨音ごと描く（Metal）。Macも通信も使わない。
  - ホームは地球儀（Macの案C）。景色は撮った場所に点で並び、押すとカードが出て「この窓をひらく」で窓になる。窓からは「地球儀へ」で戻る。
    ドラッグで回り（北は上のまま。指を離しても勢いで回り続けて止まる）、2本指で指の場所を中心に0.8〜5倍に拡大する。
    場所は約1 kmに丸めて、iPadの非公開の場所にだけ置く（景色のデータやログには書かない）。
  - iPadの写真も「写真を追加」でその場で遠くの景色にできる（Macの「そのまま」と同じ形。権利の確認は省かない）。撮影場所の記録があれば地球儀のその場所に置く。
  - 実機（iPad Air 第4世代、iPadOS 27.0.1）で、インストール、顔の追跡、頭の動きに合わせた見え方（頭を右へ動かすと窓の左側が見える）、写真の取込、
    地球儀のホーム（陸と海の表示、ドラッグの勢い）を確かめた。指の場所を中心にした拡大と前の形に戻した回し方、揺れ・遅れの程度、描画の速さ、雨音、
    「水平に保つ」、撮影場所での配置はまだ。
  - ARKitの顔の追跡の座標は部屋の鏡像なので、カメラの向きは鏡の向きを既定にし、顔の上下とiPadの重力から自動で確かめる。
  - 記録は [ipad-window.md](docs/madoverse/ipad-window.md)。

### 立体視モード

- **3画面**
  - 前のMacBook Proに面Aを出す。
  - 横のMacBook Airは、Thunderboltのケーブル越しに自分で面Bを描く（`madoverse-remote-renderer`）。ホストが毎回の描画の眼と時刻を送り、両方が同じ時刻に表示する。
  - 上のiPadは、Sidecarの拡張ディスプレイとして面Cを出す。
  - 手順は [remote-surface.md](docs/madoverse/remote-surface.md) と [stereo-displays.md](docs/madoverse/stereo-displays.md)。
- **iPhoneが眼**
  - iPhoneの目（[phone/ios](phone/ios/README.md)。2026-10-27からiPhone・iPadの1つのアプリの「立体視の目」）が、Windowが画面の隅に描くArUcoの印を見つけ、印の番号と角の座標だけを送る。
    カメラの映像は送らない。Windowはそこからカメラの位置を求める。
  - 初回はQRコードでペアリングし、通信はTLS 1.3。
  - 詳しくは [phone-markers.md](docs/madoverse/phone-markers.md)、[phone-gateway.md](docs/madoverse/phone-gateway.md)、[phone-app.md](docs/madoverse/phone-app.md)。
- **置き方の測り直し**
  - 立体視モードを始めるたびに、最初の数秒でiPhoneが映す画面の印から、AirやiPadが実際にどこに置かれているかを測り直す。
  - 合わない印は自動で外す。結果は描画とAirにすぐ反映し、次の起動のために保存する。
  - 詳しくは SPEC 10.7節と [phone-markers.md](docs/madoverse/phone-markers.md) の10章。
- **トリックアートのゲーム**
  - 浮島のまわりに散らばった岩が、ある1つの視点からだけ図形になる。iPhoneで覗いて形がそろったら、画面をタップして光の矢で射抜く。
  - 5つのステージ（空・夕焼け・雪・砂漠・夜）があり、図形は13種類。各ステージの最後に隠れた図形が現れ、クリアすると島が変わる。
  - 全部の図形を見つけると、次のステージへ自動で進む。
  - 詳しくは [trick-game.md](docs/madoverse/trick-game.md) と [stereo-island.md](docs/madoverse/stereo-island.md)。
- 実機で遊べる状態（2026-10-26〜27、3画面とiPhone 17 Pro Max）。ステージ1・2をクリアし、ステージの切り替えとAirの追従も確かめた。
  受け入れの判定（`stereo_mode_validated`）はまだ。

フェーズ1の完成ゲートと、まだ測っていない項目は [phase1-status.md](docs/madoverse/phase1-status.md) にまとめている。
合成・模擬・ソフトウェア描画の結果は、実機の合格に数えない（SPEC 0.5節）。

## 動かし方

### ビルドと試験

基準はC++17 / Make / pkg-config / OpenCV / OpenGL 3.3 Core。macOS（MacBook Pro）とUbuntu 24.04で組める。
通常の起動ではモデルや素材をダウンロードしない。必要なものは、明示の取得スクリプトで版とSHA-256を確かめて取る。

```bash
make build/madoverse-window          # 表示の本体（Window）
./build/madoverse-window --doctor    # 依存と環境の確認
make madoverse-test                  # Madoverseの自動試験（カメラ・画面・LANを開かない）
make native-test                     # 幾何・追跡・配信・校正の試験
make verify                          # すべて
```

依存とその許諾は [dependencies.md](docs/dependencies.md)、モデルの固定は [model-manifest.md](docs/model-manifest.md) に記録している。

### macOSのアプリ（窓モード）

```bash
make install-app        # build/Madoverse.app を作って ~/Applications に入れる（初回だけ設定を書く）
```

Finder・Spotlight・Launchpadから起動し、Escで終わる。日常の起動と停止は [daily-operation.md](docs/madoverse/daily-operation.md) を参照。

### iPhone・iPadのアプリ（窓モードと立体視の目）

```bash
ipad/scripts/bundle-packs.sh   # 窓モードの3つの風景を ipad/Packs に写す（アプリに入る）
make ipad-test                 # 計算の部品の試験（このMacで）
```

`ipad/MadoverseWindow.xcodeproj` をXcodeで開き、iPadかiPhoneをつないで実行する。署名は以前のiPhoneアプリと同じチーム（[ipad/README.md](ipad/README.md)）。
目の印の検出には `phone/ios/scripts/fetch-opencv-ios.sh` でOpenCV for iOSを一度取る。
初回はiPadの「設定」でデベロッパモードをオンにし（項目はMacにつないでから現れる）、「一般」→「VPNとデバイス管理」で開発元を信頼する。
無料のApple IDの署名は7日で切れるので、そのたびにつないで入れ直す。

### Windowを直接動かす

```bash
./build/madoverse-window --check-config config/sample/madoverse/screens-one.json
make window-lab          # 合成の基準パックを build/library に作る
./build/madoverse-window --run --screens config/sample/madoverse/screens-one.json --serve --library build/library --scene window_lab
./build/madoverse-window --validate-pack build/library/window_lab/1 --screens config/sample/madoverse/screens-one.json
./build/madoverse-window --list-displays   # つながっている画面（Sidecarを含む）の名前と大きさ
```

コントロールページは `http://127.0.0.1:8765/control`。待受はループバックだけで、状態を変える要求にはページに入っているセッショントークンが要る。

### 立体視モード（3画面とiPhone）

```bash
python3 scripts/make-stereo-screens.py ...      # 3画面の面の設定（docs/madoverse/stereo-displays.md 3.2節）
./build/madoverse-make-island --screens 面の設定.json --library ライブラリ --stage sky --stage-number 1/5 --next stereo_island_sunset
make air                                        # MacBook Air用の描画プログラム（scripts/build-air-deps.sh の後）
./build/madoverse-window --run --screens config/sample/madoverse/screens-one.json --runtime 実行設定.json \
    --experience stereo --mode mouse --present --serve --library ライブラリ --scene stereo_island
```

- 実行設定の `phone`（iPhoneの待受、画面の印、置き方の測り直し）と `remote_surfaces`（Airへのケーブル）は、
  [defaults.md](docs/madoverse/defaults.md) とSPEC 16.2節にまとめている。
- Air側では `madoverse-remote-renderer --surface B --screens 面の設定.json --pack ライブラリ/stereo_island/2 --library ライブラリ` を動かす。
  ステージが替わると、Airも自分のライブラリから次の浮島を読み込む。
- iPhoneの目（1つのアプリの「立体視の目」）の組み方と入れ方は [phone/ios/README.md](phone/ios/README.md) と [ipad/README.md](ipad/README.md)。

### 取り込み（Studio）

```bash
scripts/fetch-depth-model.sh && make studio-venv && bin/madoverse-studio serve
scripts/fetch-segmentation-model.sh   # 写真の動き用の領域分割（ADE20Kで学習したモデルのため個人利用に限る）
```

## 文書の案内

| 分類 | 文書 |
|---|---|
| 全体・状態 | [SPEC.md](SPEC.md)、[AGENTS.md](AGENTS.md)、[phase1-status.md](docs/madoverse/phase1-status.md)、[defaults.md](docs/madoverse/defaults.md)、[daily-operation.md](docs/madoverse/daily-operation.md)、[M0-audit.md](docs/madoverse/M0-audit.md) |
| 窓モード | [modes.md](docs/madoverse/modes.md)、[window-installation.md](docs/madoverse/window-installation.md)、[viewpoint-tuning.md](docs/madoverse/viewpoint-tuning.md)、[camera-calibration.md](docs/madoverse/camera-calibration.md)、[mac-display.md](docs/madoverse/mac-display.md)、[macos-port.md](docs/madoverse/macos-port.md)、[app-ui.md](docs/madoverse/app-ui.md)、[ipad-window.md](docs/madoverse/ipad-window.md) |
| 風景と取り込み | [pack-format.md](docs/madoverse/pack-format.md)、[import-studio.md](docs/madoverse/import-studio.md)、[screen-measurement.md](docs/madoverse/screen-measurement.md) |
| 立体視モード | [stereo-displays.md](docs/madoverse/stereo-displays.md)、[remote-surface.md](docs/madoverse/remote-surface.md)、[phone-markers.md](docs/madoverse/phone-markers.md)、[phone-gateway.md](docs/madoverse/phone-gateway.md)、[phone-app.md](docs/madoverse/phone-app.md)、[stereo-island.md](docs/madoverse/stereo-island.md)、[trick-game.md](docs/madoverse/trick-game.md) |
| 段階ごとの記録 | [M1](docs/madoverse/M1-report.md)・[M2](docs/madoverse/M2-report.md)・[M3](docs/madoverse/M3-report.md)・[M4](docs/madoverse/M4-report.md)・[M5](docs/madoverse/M5-report.md)・[M6](docs/madoverse/M6-report.md)・[M7](docs/madoverse/M7-report.md)・[M8](docs/madoverse/M8-report.md)・[M9](docs/madoverse/M9-report.md)・[M10](docs/madoverse/M10-report.md)・[M11](docs/madoverse/M11-report.md)・[M12](docs/madoverse/M12-report.md)・[M13](docs/madoverse/M13-report.md) |
| 依存 | [dependencies.md](docs/dependencies.md)、[model-manifest.md](docs/model-manifest.md) |
| 経緯 | [spec-review-v2.md](docs/spec-review-v2.md)（仕様v2.0からの修正理由）、[previous-spec-v1.2.md](docs/previous-spec-v1.2.md)（前身の仕様） |

## 私的なデータ

顔の画像や記録、校正の実測値、置き方の測定結果、iPhoneやAirの端末トークン、TLSの鍵は、git の対象外の `local/`
（macOSのアプリでは `~/Library/Application Support/Madoverse`）に置き、コミットしない。自動試験はカメラ・画面・ブラウザ・SSHを開かず、
LANのインタフェースにも待受を開かない。

## 前身：Portal Path Tracing（凍結）

このリポジトリは、Ubuntu＋MacのL字2面をパストレーシングで描く「Portal Path Tracing」（仕様v1.2）から始まった。
パストレーサー（`src/render/`、`shaders/pathtrace.frag` など）は凍結し（削除・拡張しない）、幾何・校正・追跡・配信のコードをMadoverseで再利用している。
以前このREADMEにあった前身のビルド・校正・実機の説明は [docs/portal-path-tracing.md](docs/portal-path-tracing.md) に移した。

## ライセンス

このリポジトリのコードと文書は [MIT License](LICENSE)。同梱した第三者のものは、それぞれの条件に従う。

| 同梱物 | 条件 |
|---|---|
| [third_party/cgltf](third_party/cgltf/SOURCE.md) | MIT |
| [third_party/miniaudio](third_party/miniaudio/SOURCE.md) | Public Domain（Unlicense）またはMIT No Attributionの選択 |
| [third_party/natural-earth](third_party/natural-earth/README.md) | パブリックドメイン（Natural Earth） |
| [scenes/landscapes](scenes/landscapes/README.md) の風景シェーダー | このリポジトリで作成し、各ファイルの冒頭でCC0と明記 |

モデル（YuNet・MiDaS・領域分割・MediaPipe）、OpenCV for iOS、ビルド用の依存はリポジトリに含めず、取得スクリプトが版とSHA-256を確かめて取る。
それぞれの条件は [dependencies.md](docs/dependencies.md) と [model-manifest.md](docs/model-manifest.md) にある。
特に写真の領域分割に使うADE20Kで学習したモデルは、学習データの条件により**個人利用に限る**。配布する製品に入れる前に、重みと学習データの両方が商用利用を許すモデルに替える必要がある。
