# Madoverse

画面を「窓」にするアプリ。見ている人の眼の位置に合わせて画面ごとに正しい遠近で描くので、
画面の向こうに本当に景色や空間があるように見える。1人で楽しむための個人の作品。

> Madoverse turns screens into windows onto one 3D space, drawn from the viewer's eye (tracked from the
> face, or from an iPhone camera). C++17 / OpenGL / OpenCV on macOS and Ubuntu, Swift apps for iPhone and
> iPad. Documentation is in Japanese. MIT License.

## 2つのモード

| | 窓モード | 立体視モード |
|---|---|---|
| 見え方 | 1つの画面が窓になり、外の風景を眺める | 3つの画面で囲んだ箱の中に浮島が浮かぶ |
| 画面 | MacBook 1台、またはiPad・iPhone単体 | MacBook Pro（前）、MacBook Air（横）、iPad（上） |
| 眼の位置 | カメラで顔を追う | iPhoneのカメラで、画面の隅の印から求める |
| 中身 | 手続き生成の風景、雲や水の動き、雨粒、環境音。自分の写真や動画も取り込める | 5つのステージの浮島と、ある1点からだけ形がそろうトリックアートを探すゲーム |

窓モードは体験として受け入れ済み。立体視モードは実機で遊べるが、受け入れの判定はまだ（[phase1-status.md](docs/madoverse/phase1-status.md)）。

## 必要なもの

- macOS（Apple Silicon、Homebrew の OpenCV・FFmpeg・OpenSSL）または Ubuntu 24.04
- C++17、Make、pkg-config、OpenGL 3.3
- iPhone・iPadのアプリは Xcode

依存の詳細は [dependencies.md](docs/dependencies.md)、macOSでの組み方は [macos-port.md](docs/madoverse/macos-port.md)。

## 使い方

### Macのアプリ（窓モード）

```bash
make install-app    # Madoverse.app を ~/Applications に入れる
```

起動すると全画面の窓になり、Esc で終わる。

### iPhone・iPadのアプリ

```bash
ipad/scripts/bundle-packs.sh    # 窓モードの風景をアプリに入れる
```

`ipad/MadoverseWindow.xcodeproj` を Xcode で開いて実行する。詳しくは [ipad/README.md](ipad/README.md)。

### 本体を直接動かす

```bash
make build/madoverse-window
make window-lab     # 試験用の風景を build/library に作る
./build/madoverse-window --run --screens config/sample/madoverse/screens-one.json --serve --library build/library --scene window_lab
```

操作ページは `http://127.0.0.1:8765/control`（このマシンの中からだけ開ける）。

### 立体視モード

3画面の置き方、MacBook Air とのケーブル接続、iPhone のペアリングが要る。
手順は [stereo-displays.md](docs/madoverse/stereo-displays.md)、[remote-surface.md](docs/madoverse/remote-surface.md)、[phone/ios/README.md](phone/ios/README.md)。

### 自分の写真・動画を取り込む

```bash
scripts/fetch-depth-model.sh && make studio-venv && bin/madoverse-studio serve
```

手順は [import-studio.md](docs/madoverse/import-studio.md)。

## 試験

```bash
make madoverse-test    # カメラ・画面・ネットワークを使わない自動試験
make verify            # すべて
```

## プライバシー

カメラの映像は外へ送らない。iPhoneが送るのは画面の印の位置だけ。
顔の記録や測定値、端末の鍵は git の対象外の `local/`（Macのアプリでは `~/Library/Application Support/Madoverse`）に置く。

## 文書

- [SPEC.md](SPEC.md)：仕様のすべて
- [modes.md](docs/madoverse/modes.md)：2つのモードの考え方
- [pack-format.md](docs/madoverse/pack-format.md)：風景のデータの形式
- [docs/madoverse/](docs/madoverse/)：機能ごとの説明と記録

## ライセンス

[MIT License](LICENSE)。同梱の [cgltf](third_party/cgltf/SOURCE.md)（MIT）、[miniaudio](third_party/miniaudio/SOURCE.md)（Unlicense または MIT-0）、
[Natural Earth](third_party/natural-earth/README.md)（パブリックドメイン）はそれぞれの条件に従う。

モデルはリポジトリに含めず、取得スクリプトで取る（[model-manifest.md](docs/model-manifest.md)）。
写真の領域分割のモデルは学習データ（ADE20K）の条件により個人利用に限る。
