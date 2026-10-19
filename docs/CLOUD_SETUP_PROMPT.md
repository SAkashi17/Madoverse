# Codex Cloudの環境準備へ送る指示

> 旧仕様v1.2（パストレーシング作品）用の記録。現行の仕様はリポジトリ直下の `SPEC.md`（Madoverse v2.2）で、v1.2は [previous-spec-v1.2.md](previous-spec-v1.2.md) に保存している。

```text
このリポジトリを、SPEC.mdの作品を実装するためのCodex Cloud環境として準備してください。
今回は環境の準備と検証を完了し、作品本体の実装は環境作成後の別タスクで進めます。

AGENTS.md、README.md、SPEC.md、docs/implementation-audit.mdを読んでください。
C++17、Make、pkg-config、OpenCV 4.6.0、EGL、OpenGL 3.3 Coreの開発環境を用意してください。
Ubuntu 24.04のパッケージ構成を優先してください。
OpenCVの実バージョンを確認し、4.6.0でなければ理由を説明して互換性を確保してください。

scripts/setup-cloud.shが依存導入と検証の入口です。必要なら環境に合わせて調整してください。
make test、make doctor、make smoke-gl、make reference-buildを実行してください。
すべての環境チェックが通ったら、再利用できるInstall scriptを記録してください。
Start skill相当には、通常タスクで依存を再確認する手順を記録してください。
カメラ、GUIウィンドウ、SSH、OpenAI APIキーを必要条件にしないでください。

このリポジトリには単画面の過去試作が2種類あります。
旧仕様書のUbuntu上の2面デモはまだ含まれていません。
参考コードがGLSL 1.20/GLUTでも、新本体の仕様を互換プロファイルへ引き下げないでください。
クラウドのソフトウェアOpenGLは描画の正しさだけの確認に使ってください。
実機Intel GPUの速度、顔追跡、物理的な3・4面、遅延を検証済みと書かないでください。

環境準備の結果、実行コマンド、依存版、残る制約を短く報告し、Publishできる状態にしてください。
```

