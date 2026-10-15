# クラウド用のローカル依存環境

2026-10-15、Debian 13 / amd64 のクラウドで確認した。標準の OpenCV ランタイムは
4.10.0 で、開発ヘッダーがなかった。4.10 を仕様の 4.6.0 と読み替えず、
Debian bookworm の **4.6.0+dfsg-12** をプロジェクト配下へ展開した。
`/usr` の変更、sudo、カメラ、ウィンドウ、SSH は使用していない。

```bash
./scripts/bootstrap-local.sh
source local/env.sh
make verify
```

`scripts/setup-cloud.sh` も、sudo がない環境や対象外のディストリビューションでは
このローカル方式を選ぶ。Ubuntu 24.04 / Debian 12 で root または passwordless sudo が
使える場合は、従来どおりシステムパッケージを導入して版を照合する。

`scripts/native-packages.lock.json` に 100 パッケージの正確なバージョン、取得 URL、
SHA-256 を固定した。初回取得量は約 65 MiB。ダウンロード時とキャッシュ再利用時に
SHA-256 を照合してから `dpkg-deb -x` で `local/sysroot` へ展開する。
再実行は同じキャッシュを利用する。起動時に取得する仕組みではない。
プロキシと CA 設定を引き継ぎ、直接接続へのフォールバックはしない。
Codex のシェルで初回取得する場合は、許可されたネットワーク実行が必要になる。

これは既存の互換ランタイムも利用する、検証済みクラウド向けのローカル上書き環境である。
任意の Linux ディストリビューションを一式再現する sysroot や、Ubuntu 実機の性能保証ではない。
`local/` は gitignore 済み。パッケージに含まれるライセンス文書もローカルに展開される。

## 固定した出典

パッケージ情報の取得元は
`https://deb.debian.org/debian/dists/bookworm/main/binary-amd64/Packages.xz`。
実際の全 URL とハッシュは lock ファイルを参照する。

| パッケージ | 版 | 実ファイルの SHA-256 |
|---|---|---|
| libopencv-core-dev | 4.6.0+dfsg-12 | `34df79c399236d1a2e48fe0d2194aaa496f380bfa21bf15a2dc506acb823fd4b` |
| libopencv-core406 | 4.6.0+dfsg-12 | `69b3db57a5e9aa422808534a70016eda3a37b2b6a7c21630b7a013c67e9ff49f` |
| libegl-dev | 1.6.0-1 | `0ec9bffb024527dfb61eaeae44966e2b5b3114b3dc315b4117b0df95b1c96ef8` |
| libgl-dev | 1.6.0-1 | `ebc12df48ae53924e114d9358ef3da4306d7ef8f7179300af52f1faef8b5db3e` |
| libglew-dev | 2.2.0-4+b1 | `447ea2d01c1f98af5ec5f5dc47c0df03ec4888c246f79a6f55856c602788a131` |
| libglut-dev | 3.4.0-1 | `c656d7bd193b5ea138806295fc171cc43f2dff7bb970284370e280b72217c7b5` |

OpenCV は core / imgproc / imgcodecs / calib3d / dnn / objdetect / features2d /
flann / videoio / highgui / video / ml / photo / stitching を含む。
GLEW と GLUT は `reference-build` 用。新しいレンダラーの依存にはしない。
EGL/GL 開発パッケージから不足していたヘッダーとリンク用ファイルを供給し、
Mesa の実ランタイムはクラウドに既存のものを利用する。

`local/env.sh` は pkg-config、ヘッダー、リンク、実行時ライブラリの検索先と
書込み可能な Mesa シェーダーキャッシュ先を設定する。
OpenCV の生成した pc ファイルは 4.6.0 の上記モジュールだけをリンクする。
開発用 `.so` シンボリックリンクの参照先がローカルにない場合は、
存在するホストの同じ SONAME へ接続する。システム側のリンクは変更しない。

アプリの起動には `scripts/run.sh` を利用する。これはチェックアウト位置から
`local/env.sh` を読み、`build/portal` に引数をそのまま渡す。実行ファイルの
`DT_RUNPATH` だけでは OpenCV の間接依存の検索先を保証できないため、
ローカル方式では `./build/portal` の直接起動にも環境の読込みが必要である。
チェックアウトを別の絶対パスへ移動した場合は bootstrap とビルドをやり直す。

```bash
make
scripts/run.sh --config config/sample/l_two.json --mode demo --frames 24
python3 scripts/benchmark-surfaces.py
```

最後のコマンドは 2・3・4 面を同じ面別出力幅・内部倍率と同じ合計内部画素予算で
比較する、小解像度のソフトウェア試験である。各サンプルの縦横比を保持するため、
出力幅 96px では縦面が 96×64px、正方形の床面が 96×96px になる。
生成設定、正確なコマンド、
生の計測値を `artifacts/software-budget-benchmark.json` と関連ディレクトリに保存する。
周期開始時刻の差にはバックプレッシャーとホストのスケジューリングが含まれ、
GPU タイマー値や Ubuntu 実機の受入結果ではない。

## 実行した検証

依存環境の変更後に `source local/env.sh; make verify` を実行し、成功した。
検証時点では設定テスト 7 件、C++17 / OpenCV / EGL / GL のコンパイルと実行、
ソフトウェア EGL の GLSL / RGBA32F FBO 試験、旧試作のビルドが含まれていた。
旧試作は `make -B reference-build` でも両方をソースから再ビルドした。

- `pkg-config --modversion opencv4 egl gl`: `4.6.0`, `1.5`, `1.2`。
- 別途 C++ で `CV_VERSION` と `cv::getVersionString()` を照合:
  `headers=4.6.0 runtime=4.6.0`。2×2 BGR 画像の `cv::imencode(".jpg", ...)` は
  633 バイトの JPEG を生成した。
- Mesa: `llvmpipe (LLVM 19.1.7, 256 bits)`、OpenGL `4.5 Core`、GLSL `4.50`。
- RGBA32F 読み戻し値: `[0.25, 0.5, 0.75, 1.0]`。

これらはクラウドでのソフトウェア検証結果である。
Ubuntu の Intel GPU、実カメラ、物理表示面、表示遅延、表示端末間のずれは未検証。
最終の実装全体の検証結果は [validation-report.md](validation-report.md) を参照する。
