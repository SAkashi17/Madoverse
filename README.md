# Portal Path Tracing

頭部位置に追従する、複数画面のパストレーシング作品を開発するためのリポジトリ。
最初はUbuntu＋MacのL字2面で確認し、同じ構成で3面・4面へ増設する。

## 現在の内容

- `SPEC.md`：実装仕様 v1.1。完成済み機能の一覧ではない。
- `reference/portal_path_tracing/`：単画面＋簡易顔追跡の過去の試作。
- `reference/path_tracing_demo/`：カメラなしの球・箱・編集UIの過去の試作。
- `config/sample/`：1・2・3・4面の未校正サンプル。
- `scripts/`：依存導入、C++開発環境確認、EGL/GLSL/FBOの描画確認。
- `docs/CODEX_START.md`：環境作成後にCodexへ送る実装指示。
- `docs/CLOUD_SETUP_PROMPT.md`：Codex Cloudの環境準備へ送る指示。

過去のUbuntu上の2面デモは、この一式にはまだ含まれていない。
`~/portalgraph-demo-01a13613` は旧仕様書の記録であり、クラウド内のパスではない。
本リポジトリにある参考試作はGLSL 1.20／GLUTの旧構成。新しい本体はSPECのEGL／OpenGL 3.3 Coreへ実装する。

## クラウド環境の準備

GitHubへ本フォルダの内容を登録し、Codexで `Work in > Cloud > Create environment` を選ぶ。
このリポジトリを選び、`docs/CLOUD_SETUP_PROMPT.md` の内容を送る。
Codexに依存導入と検証を実行させ、結果を確認して環境をPublishする。

Ubuntu 24.04または同じパッケージ構成でのセットアップ入口：

```bash
bash scripts/setup-cloud.sh
make verify
```

OpenCVは実機との互換性のため4.6.0を要求する。異なる版の環境では、スクリプトは理由付きで停止する。
その場合はUbuntu 24.04の環境を用意するか、OpenCV 4.6.0の導入方法をCodexに調整させる。
自動で最新OpenCVへ置き換えない。

## 個別の確認

```bash
make test
make doctor
make smoke-gl
make reference-build
```

`make test` はPython標準ライブラリだけで画面サンプルの幾何と面数を確認する。
`make doctor` はC++17、OpenCV、EGL/OpenGLの開発パッケージを確認する。
`make smoke-gl` は明示的にソフトウェア描画を選び、surfaceless EGL、GLSL 3.3、浮動小数点FBOを検証する。
`make reference-build` は2種類の参考コードをビルドする。新しいN面本体の完成を意味しない。

成果物と環境診断は `artifacts/` に出力する。GPU、カメラ、実機性能の最終確認はUbuntu側で行う。
クラウドのソフトウェア描画速度をIntel GPUの性能値として扱わない。

## 参考コードを実行する場合

参考コードはウィンドウを必要とする。クラウドの環境確認では対話ウィンドウやWebカメラを起動しない。
手元のUbuntuでの操作は各フォルダの `README_ja.md` を参照する。

## 実装開始

環境の作成後、`docs/CODEX_START.md` の指示でM0から進める。
ソフトウェアの検証結果と、実機でまだ確認していないことを分けて記録する。

公式の環境作成手順：https://learn.chatgpt.com/docs/environments/cloud-environments

