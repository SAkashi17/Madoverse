# 準備時の検証結果

実行日：2026年10月15日
場所：この会話のLinux作業環境。新規Codex Cloud環境や手元Ubuntuでの結果ではない。

| 確認 | 結果 |
|---|---|
| `make test` | 7件成功。1〜4面の面数・ID・長方形・法線・基準眼・継ぎ目の隙間・画素予算を確認 |
| C++17の実コンパイルと実行 | 成功。g++ 13.3.0でoptional／filesystemを使うプローブをコンパイル・実行 |
| `make smoke-gl` | 成功。surfaceless EGL 1.5、OpenGL Core 4.5、GLSL 3.3のシェーダー、RGBA32F FBOを確認 |
| float pixel readback | `[0.25, 0.5, 0.75, 1.0]` が期待値と一致 |
| 描画デバイス | Mesa llvmpipe。ソフトウェア描画。Intel GPUの速度確認ではない |
| セットアップのBash構文 | `bash -n scripts/setup-cloud.sh` 成功 |
| OpenCV／EGL／GLの開発パッケージ | 現作業環境にはpkg-configがなく、ネイティブ開発依存の確認は未完了 |
| `make reference-build` | 今回の作業環境では未実施。依存導入後にCodex CloudまたはUbuntuで実行が必要 |
| `scripts/setup-cloud.sh`によるAPT導入 | 作成済み。今回の作業環境では実行していない |
| 新規GitHubリポジトリ・Codex Cloud環境 | 作成・Publishの完了は、Web画面の確認後に別途記録する |
| 作品本体・顔追跡・物理的な複数面 | この準備タスクでは未実装／未検証 |

スモーク試験は開発環境の確認であり、SPECのT01〜T21や実機受入が完了したという意味ではない。

