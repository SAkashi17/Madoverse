# M0 実装監査

> 旧仕様v1.2時点（2026-10-15）のM0監査。MadoverseのM0監査は [madoverse/M0-audit.md](madoverse/M0-audit.md)。

監査日：2026年10月15日。対象：このリポジトリのクラウド作業環境。
コマンドと試験の実行結果の正本は [validation-report.md](validation-report.md) に残す。
[preflight-results.md](preflight-results.md) はリポジトリ準備時の過去の記録であり、今回の実行結果ではない。

## 開始時に提供されていたもの

| 資料・コード | 確認した範囲 | 新仕様との関係 |
|---|---|---|
| `SPEC.md` v1.1 | N面・追跡・履歴・配信の設計仕様 | 実装済み機能一覧ではない。今回v1.2へ整合修正 |
| `reference/portal_path_tracing/` | 単画面、Haar検出、顔幅による奥行き、GLSL 1.20、GLUT | N面投影、YuNet/PnP、面別再投影、HTTP配信は未実装 |
| `reference/path_tracing_demo/` | カメラなし、球と箱、編集UI、GLSL 1.20、GLUT | 新本体のCore Profile対応やN面実装を示さない |
| `docs/previous-spec-v0.5.md` | 旧Ubuntu2面デモの報告、実機診断記録 | 過去の報告。現環境での再現結果ではない |
| `docs/research-solutions.md` | 解決策の調査 | 論文・提案であり、この作品での性能保証ではない |
| `config/sample/` | 1・2・3・4面の合成配置 | 未校正サンプル。実寸・カメラ位置・顔スケールの実測ではない |
| `scripts/`、`tests/` | 環境診断、EGLスモーク、サンプル幾何検査 | 環境確認の入口。本体のT01〜T21完了を意味しない |

開始時のGitコミットは `93f3e1f`、未コミット変更はなかった。`reference/` はアーカイブとして保持する。
新本体の作成先は `src/`、`include/`、`shaders/`、`web/` とする。

## 未提供・利用を仮定しないもの

旧仕様書に記載された `~/portalgraph-demo-01a13613` は今回のクラウド環境には存在しない。
このパスや過去のIPアドレスがあることは、ソースの提供や接続許可・認証情報の提供を意味しない。
UbuntuへSSH接続した、旧2面水槽を起動した、旧表示と比較したとは報告しない。

次の実体は開始時にリポジトリへ提供されていない。

- Ubuntu2面デモと、その水槽・ロボット・魚・泡・植物のソース・素材。
- `face_detection_yunet_2022mar.onnx` の実ファイルと実体のSHA-256。
- 本人の顔スケール、カメラ内部行列・歪み・外部変換、表示面の実寸・隙間・角度の実測値。
- Ubuntu実機の操作環境と認証情報。

旧水槽の `aquarium_preview` は元ソース提供後に監査・移植・回帰する条件付き項目とした。
T15の現状は `blocked_missing_source`。新しい簡易シーンや参考試作を旧水槽の保存とみなさない。
この条件未成立は独立した新本体の実装を妨げないが、T15を成功へ変更する根拠にもならない。

## クラウドと実機の境界

今回のホストは `/etc/os-release` で **Debian GNU/Linux 13 (trixie)** と確認した。
旧記録のUbuntu 24.04.3／ThinkPad T14 Gen 6／Intel Arrow Lake-Uとは別環境である。
開始時のOpenCVランタイムは4.10系で、要求される4.6.0の開発環境はそのままでは利用できなかった。
採用した依存の版、導入手順、`make doctor`、EGL描画デバイスの確定結果は `validation-report.md` を参照する。
バージョン差を無視して4.6.0確認済みと扱わない。

| クラウドで実施できる検証 | Ubuntu実機・現場で必要な検証 |
|---|---|
| C++17ビルド、依存診断、ソフトウェアEGL／GLSL 3.3／float FBO | Intel GPUの選択・性能・表示経路 |
| 合成1〜4面の幾何・レイ・共通スナップショット・履歴・資源更新 | 実寸と有効表示領域の対応、ベゼル・継ぎ目・実観察範囲 |
| 合成ランドマークのPnP、状態遷移、One Euro、眼位置ログ再生 | 実カメラ取得Hz、YuNet検出Hz、本人の顔向き・位置精度 |
| 固定seedの積分器・収束・画質比較、PBO・JPEG・HTTPテストクライアント | UbuntuとMacの通信・ブラウザ・物理表示の面間時間差 |
| 再接続・低速クライアント・面増減・終了時の復旧試験 | 外部動画によるmotion-to-photon、実カメラ＋2面の10分連続運転 |

クラウドでは `/dev/video0`、表示ウィンドウ、SSH、ブラウザを開かない。
ソフトウェア描画のFPSはIntel GPUの実測性能ではなく、HTTP公開率も物理画面更新率ではない。
未配置モデルによる実顔検出・現場の実寸校正・物理表示受入は、成功ではなく未実施と記録する。

## 今回の実装と判定の置き場所

M0からM7の順に、新本体・意味のある試験・成果物を追加する。段階ごとの実装範囲、正確なコマンド、
実行結果、T01〜T21と実機項目の状態は `docs/validation-report.md` にまとめる。
`make test`、`make doctor`、`make smoke-gl`、`make reference-build` は環境・ソフトウェア試験の入口であり、
いずれか一つの成功で作品全体を完了にしない。実装したCLIに対応した現場手順は `docs/installation.md` に残す。

必須ソフトウェア試験が未達なら `in_progress`、満たした場合だけ `software_complete` とする。
`installation_validated` は現場での実寸・カメラ・本人・実画面の受入後にだけ宣言する。
