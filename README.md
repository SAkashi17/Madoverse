# Portal Path Tracing

Ubuntuで共通の眼位置・シーンからN面を描画し、各面をブラウザへ配信するC++17の実装。
最初の実機構成はUbuntu＋MacのL字2面。1・2・3・4面を同じ実装でソフトウェア検証する。

仕様は [SPEC.md](SPEC.md) v1.2、提供物の監査は [implementation-audit.md](docs/implementation-audit.md)、
今回の試験結果と未達項目は [validation-report.md](docs/validation-report.md) を参照。
クラウドの合成入力・llvmpipe・loopback HTTPの結果を、Ubuntu実機の校正・顔追跡精度・性能と区別している。

**Ubuntu初回検証は [UBUNTU_HANDOFF.md](docs/UBUNTU_HANDOFF.md) から開始する。**
実装ブランチは `work`、実装コミットは `b7505836fff70f01dcc4852e5f24e3670818237a`。
依存導入、1面→2面、MacのURL/SSH転送、実寸入力、YuNet、採取ログ・合否をまとめている。
Ubuntu/Mac実機での手順は未検証。リモートへのpushはこの作業では行わない。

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

`make verify` は上記すべてを実行する。HTTP試験はloopbackソケットの利用が必要。
ブラウザ、表示ウィンドウ、SSH、実カメラは自動試験で起動しない。
実モデルの残る検証入口は別途 `make model-test`。現在は実体がなく失敗するため、
`make verify` の成功だけでソフトウェア全体を完成扱いしない。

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
[tracking.md](docs/tracking.md) にモデルmanifest、YuNet/PnP、取得設定、追跡CSVと再生を記載。
[installation.md](docs/installation.md) にUbuntu＋Macの表示・校正・停止・復旧・外部動画による受入手順を記載。
実測校正・本人画像・顔ログはGit除外対象の `local/` に保存する。

実際のYuNetモデルは未提供。モデルと出典・実体SHA-256の検査が済むまでカメラモードは開始しない。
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
