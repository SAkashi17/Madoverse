# 実装・検証結果

2026年10月19日のUbuntu制限付きセッションでの追加検証は
[ubuntu-validation-report.md](ubuntu-validation-report.md) に分離して記録した。
ビルド・診断・配信なし1面/2面描画は成功、HTTPはセッションのsocket制限で失敗、GPUはllvmpipe。
以下は2026年10月15日のクラウド結果を保持した記録であり、Ubuntu実機の受入結果ではない。

実行日：2026年10月15日。対象：今回のDebianクラウド作業環境。

10月19日追記：Ubuntu通常端末でのIntel GPU選択・1/2面status・`make verify` 成功がユーザーから
共有された。原文出力に基づく記録は [ubuntu-reported-results.md](ubuntu-reported-results.md) に分離する。
以下のクラウド測定値をUbuntuの値へ読み替えない。Mac通信を保留した状態で進める
GPU生成性能の採取は [UBUNTU_LOCAL_VALIDATION.md](UBUNTU_LOCAL_VALIDATION.md) を参照。

**状態は `in_progress`。** M0〜M5の新本体と下記ソフトウェア試験を実装・実行した。
固定YuNetの実体を用いたロード・推論はこのクラウドで未検証。
Ubuntuから取得・`make model-test`の終了0が報告されたが、詳細ログは未受領。
この文書のクラウド結果を実機結果へ読み替えて`software_complete`を宣言しない。
Ubuntu実機には接続しておらず、`installation_validated` でもない。
未提供の旧2面水槽は `blocked_missing_source` で、代替シーンの作成を旧表示の保存と扱わない。

引き継ぎ対象の実装はブランチ `work`、コミット
`b7505836fff70f01dcc4852e5f24e3670818237a`（`Implement N-surface portal renderer and software validation`）。
Ubuntu実機の初回手順、対応CLI、採取ログと合否は [UBUNTU_HANDOFF.md](UBUNTU_HANDOFF.md) を参照。
実装のコミットと現場検証の完了は別であり、実寸・追跡・物理2面の受入は引き続き未実施。

## 提供物と今回の環境

開始時のGitは `93f3e1f`、作業ツリーはクリーン。過去の配置先
`~/portalgraph-demo-01a13613` は存在しなかった。
`reference/` のソース・Makefile・READMEは変更していない。
旧試作2件はソースから再ビルドできたが、GLUTウィンドウやカメラは起動していない。
詳細は [implementation-audit.md](implementation-audit.md) を参照。

| 項目 | 今回確認した値 |
|---|---|
| OS | Debian GNU/Linux 13 (trixie)、amd64。Ubuntu実機とは別 |
| C++ | g++ 14.2.0、C++17 |
| OpenCV | ローカル固定依存4.6.0。ヘッダーと実行時を照合 |
| EGL / GL | EGL 1.5、OpenGL 4.5 Core、GLSL 4.50。シェーダーは330 Core |
| 描画デバイス | Mesa llvmpipe (LLVM 19.1.7, 256 bits) |
| float FBO | RGBA32F読み戻し `[0.25, 0.5, 0.75, 1.0]` 一致 |
| MRT | 実環境8、強制4 MRT分割経路も画像一致を検証 |
| 校正・入力 | 未校正配置・合成ランドマーク・合成眼位置ログ |

ローカル依存の100パッケージは版・URL・SHA-256を固定した。システムのOpenCV 4.10を
要求版へ読み替えていない。依存手順は [native-dependencies.md](native-dependencies.md)、
出典は [third-party.md](third-party.md) を参照。

## 段階ごとの実装

| 段階 | 残したコード・成果物 | 検証の範囲 |
|---|---|---|
| M0 | 仕様v1.2、監査、固定依存、ビルド入口 | 旧2面コード・モデル・実寸が開始時に未提供と確認。旧試作ビルド |
| M1 | `src/geometry/`、SurfaceRegistry、原子的保存、`src/calibration.cpp` | 1〜4面、70°/110°、床・傾斜、投影・レイ、既知K・外部変換、合成ボード画像 |
| M2 | `src/tracking/`、実時刻One Euro、EPNP→ITERATIVE、対象維持、状態、記録再生、V4L2/YuNet経路 | 合成6姿勢・状態・CSV・ハッシュ既知ベクトル。実モデル・実カメラは未実施 |
| M3 | EGL新本体、球・箱・平面、Lambert・鏡面・GGX、面光源、5相互作用、HDR基準蓄積 | GPU交差の既知値、独立した直接照明積分、2 seedの収束・再現性・有限値 |
| M4 | 面別整数ID/G-buffer、前回VP、履歴検査、モーメント、3段フィルタ、診断 | 通常移動の再利用、遮蔽解除、鏡面履歴1、世代変更、HDR比較 |
| M5 | PBO各3、先行最大2巡、公平なJPEG worker、面別最新画像、HTTP、ブラウザ、再読込 | 1〜4面描画→JPEG→HTTP、遅いD、epoch、2→3→4→2、模擬DOM |
| M6 | 工程別分位点、同一入力比較、2/3/4面ソフトウェア予算比較 | 小解像度llvmpipeのみ。Intel GPUでの調整は未実施 |
| M7 | [installation.md](installation.md) の校正・起動・停止・復旧・外部撮影手順 | 現場操作手順を作成。展示状態の受入は未実施 |

全対象面へ同じ不変スナップショットを渡す。IDの追加・順序変更を理由に無変更面の履歴を捨てない。
裏面・近すぎる面は個別に除外し、全面無効でも起動・待機・終了できる。
リサイズ時は履歴・旧PBO・配信epochを更新し、古いJPEGや遅いデコードを新世代へ流さない。

## 実行コマンドと結果

作業ディレクトリはリポジトリルート。

```bash
bash scripts/setup-cloud.sh
make -B reference-build
make -j2 all build/model-check > artifacts/final-build.log 2>&1
MESA_SHADER_CACHE_DISABLE=true make verify > artifacts/final-verify.log 2>&1
python3 scripts/benchmark-surfaces.py
source local/env.sh
python3 scripts/record-motion.py --scene disocclusion_test --frames 60
python3 scripts/record-motion.py --scene mirror_test --frames 60
```

`make verify` は成功。次の入口を実際に含む。

| 入口 | 結果 |
|---|---|
| `make test` | C++幾何170項目、Pythonサンプル7件、実取得キューの遅延consumer試験成功 |
| `make doctor` | C++17、ヘッダー/実行時OpenCV4.6.0、JPEG圧縮、EGL/GLの実コンパイル・実行成功 |
| `make smoke-gl` | ソフトウェアEGL/GLSL/float FBO成功 |
| `make reference-build` | 旧試作2件成功。旧2面水槽の実行を意味しない |
| `make native-test` | JSON設定341項目、T11/PnP/CSV/SHA-256/追跡設定、1〜4面JPEGキュー、合成校正64項目成功 |
| `make render-test` | 交差、照明積分、収束、再投影、遮蔽解除、鏡面履歴、4 MRT、4面PBO、格子/棒/床の描画成功 |
| `make stream-test` | 1〜4面、遅いDの送信期限、接続上限、CPU/JPEG上限、再起動epoch、模擬DOM試験成功 |
| `make integration` | 1〜4面実描画・圧縮・HTTP、共通時刻、構成再読込、無効設定拒否、再生、別CWD、モデル不足、全裏面の終了成功 |

`make model-test` は別途実行し、**実モデル未配置の理由で失敗**した（`artifacts/model-test.log`）。
この試験は `make verify` に含めず、未実施を成功・スキップへ置き換えない。
実取得側で使う最新1件キューは2,000件の合成投入と遅いconsumerで試験し、
待機最大1件/4,096B、待機＋処理中最大8,192B、最新番号2,000の受取と停止解除を確認した。
T14には有効表示→全面裏面→正常終了で最後のHDRが残る試験、T20には `front.main` の起動試験も含む。

loopbackソケットを使う試験は、実行ツールのネットワーク権限を有効にした。
クラウドでブラウザ・SSH・カメラ・表示ウィンドウは開いていない。
途中のABI変更と並列ビルドが重なった一時的な失敗は、ソース確定後の再ビルドと上記検証で解消した。

## T01〜T21の状態

`pass_software` は記載の自動・合成・テストクライアント条件での成功であり、現場合格ではない。

| ID | 状態 | 根拠・境界 |
|---|---|---|
| T01/T02/T03 | pass_software | 既知座標、画素復帰、70°/110°、無効矩形拒否 |
| T04 | pass_software | 同巡の眼番号・眼位置・時刻・世代をログとGPU/HTTP出力で確認 |
| T05 | pass_software | 球/箱/平面のGPU交差、放射輝度、独立Lambert積分、NaN/Inf検査 |
| T06 | pass_software | 2 seedで1sppから64sppへ誤差低下、1024spp基準 |
| T07/T08 | pass_software | 視点移動で履歴を再利用。遮蔽解除のID棄却を確認 |
| T09 | pass_software | 鏡面・粗い金属は毎巡新規計算、履歴1。移動動画を保存。実画面の知覚品質は未評価 |
| T10 | pass_software | 明示リセット、シーン世代、面/内部寸法変更、リサイズ世代を試験 |
| T11 | pass_software | 欠測・逆行・非有限・曖昧候補・復帰・One Euro・PnP。実YuNet精度は対象外 |
| T12/T13 | pass_software | 最新待機・圧縮・接続・送信期限と上限、低速DでもA更新。実カメラの処理率は未測定 |
| T14 | pass_software / not_run_installation | モデル不足・別CWD・無効面・終了を自動試験。実ブラウザ全画面は未実施 |
| T15 | blocked_missing_source | 旧2面水槽コードなし。理由付き選択拒否のみ確認 |
| T16/T17 | pass_software | 実描画→JPEG→面別HTTP、2→3→4→2、無変更面履歴/epoch維持、資源数復帰 |
| T18/T20 | pass_software | 床・傾斜・裏面個別除外、ID順変更、重複/無効隣接拒否 |
| T19 | pass_software | DのMJPEGを滞留させ、A更新・送信タイムアウト・面別上限を確認 |
| T21 | pass_software / not_run_browser | 別プロセス再起動と大きい旧after、模擬DOMの旧デコード破棄、2^53超のメタデータ |

## 画質の数値と成果物

64×48px、静的 `portal_showcase`、5相互作用、同じ実装のlinear HDRで比較した。
基準は64spp×16巡の1024spp。JPEG前のRGB誤差を使う。

| 比較 | MSE |
|---|---:|
| seed1・1spp → 1024spp基準 | 0.113585 |
| seed1・64spp → 同基準 | 0.00382189 |
| seed2・1spp → 同基準 | 0.273119 |
| seed2・64spp → 同基準 | 0.002327 |
| 別seedの1024spp同士 | 0.000681875 |

同じ32フレーム・1spp/巡の拡散領域を比較した結果：

| モード | 平均MSE | フレーム間の変化MSE |
|---|---:|---:|
| 新規のみ | 0.154204 | 0.300535 |
| 再投影 | 0.00455489 | 0.000261487 |
| 再投影＋空間フィルタ | 0.00272110 | 0.0000134987 |

フレーム数・入力・sppをそろえた比較であり、同じ壁時計時間内の処理量比較ではない。
1024spp基準にもseed間差が残る。これらの数値だけで鏡像の正しさ、細部、本人の体験を受入済みとしない。
面光源の直接放射輝度最大誤差は `2.29e-6`、独立した面積積分とのLambert直接光相対差は約1.274%。

成果物はGit除外の `artifacts/` に実体を保存した。

- `render/checks.json`、`render/comparison.png`、同ディレクトリのlinear HDR PFM群。
- `render/sample-view/A.png`：サンプル有効領域での作品シーン確認。
- `motion/disocclusion_test/motion.mp4` と `motion/mirror_test/motion.mp4`、JPEG列・フレームメタデータ。
- `integration/*/{cycles.jsonl,metrics.json,environment.json}`、`integration/results.json`。
- `stream-tests.json`、`environment.json`、`gl-smoke.json`。
- `software-budget-benchmark.json` と生成設定・コマンド・バイナリ/シェーダーhash・生の工程計測値。

動画は合成眼位置の選択フレームを30fpsで再生するプレビュー。
保存したframeIdとUbuntu単調時刻のメタデータを使っても、実ディスプレイ遅延を測ったことにはならない。
工程別タイマーは非同期回収し、GPU各パス・JPEG・HTTPの平均/分位点/最大を有界窓へ保存する。
通常ループに `glFinish` や毎巡のHDR CPU蓄積は入れていない。

### 2・3・4面のソフトウェア予算比較

最終バイナリで各24巡、先頭4巡を除外、固定眼・seed7・1spp・5相互作用、出力幅96pxで実行した。
縦面は96×64px、床面は96×96px。表の時間は**llvmpipeでの巡回開始間隔**で、
GPU実処理時間・物理表示周期・Intel GPU性能とは区別する。

| 方針 | 面数 | 合計内部画素 | 開始間隔平均[ms] | p95[ms] |
|---|---:|---:|---:|---:|
| 面別scale0.5 | 2 | 3072 | 5.186 | 5.879 |
| 面別scale0.5 | 3 | 4608 | 8.214 | 9.672 |
| 面別scale0.5 | 4 | 6912 | 12.676 | 14.372 |
| 合計3072画素予算 | 2 | 3072 | 4.951 | 5.772 |
| 合計3072画素予算 | 3 | 3042 | 5.823 | 7.041 |
| 合計3072画素予算 | 4 | 3040 | 6.783 | 7.352 |

丸め後も合計画素予算内であることを検査した。短い小解像度試験で、ホスト負荷と起動時の影響を含む。
実機の960px出力・30組/s目標を達成した証拠にはしない。生の測定条件・統計・バイナリ/シェーダーhashを
`artifacts/software-budget-benchmark.json` に保存し、バイナリhashとの一致を確認した。

## 未実施と次の受入

固定YuNetモデルの実体は開始時未提供。固定コミットのLFS情報は確認できたが、実体取得先は
クラウドのネットワークポリシーで拒否された。実体のSHA-256照合、OpenCV4.6での実モデルロード・
推論は未実施。想定ハッシュを実体検証済みと報告しない。これが現在のソフトウェア完了判定の残項目。
取得は通常起動に組み込まず、許可されたUbuntu側のネットワークで明示的に一度だけ行う。
期待LFS情報と実体検証の区別、取得コマンド、互換性プローブは [model-manifest.md](model-manifest.md) を参照。

次の現場試験は10月15日時点で `not_run`。10月19日の部分的なUbuntu結果は上の別記録を参照。

- 実寸・隙間・角度・表示有効領域、カメラK/歪み/外部変換、本人の顔スケール。
- 実カメラの画素形式・露光・取得Hz、推論/採用Hz、横向き追跡と位置精度。
- Intel GPUでの960px出力・内部scale0.5・2面30組/sと3/4面の品質予算調整。
- Ubuntu/Macの実ブラウザ全画面、SSH転送、物理リサイズ・再校正、色・継ぎ目。
- 外部動画による総遅延p95 100ms、面間時間差p95 33msの目標評価。
- 実カメラ＋物理2面の10分運転、および追加3/4面を用意した場合の同じ現場試験。

操作手順は [installation.md](installation.md)、校正は [calibration.md](calibration.md)、
追跡は [tracking.md](tracking.md)。過去のUbuntu記録やクラウドの生成率を上記の実測値へ流用しない。

## 10月19日：Mac通信を待たずに進める測定ツール

既存の `scripts/benchmark-surfaces.py` に `--renderer hardware`、1面、対象面数/方針の選択を追加した。
GPU測定では最初の小さなprobeと各本計測の実デバイスを検査し、CPU描画であれば失敗として残す。
OSとデバイス名を実行時に記録する。既定の出力先は毎回新規の `local/surface-benchmark-*/report.json`。
明示した既存のレポートまたはcaseディレクトリを上書きしない。

この追加の実行場所は引き続き**Debian 13クラウド・llvmpipe**であり、Ubuntu Intel GPUではない。
保存した検証要約とログは [validation/local-progress-2026-10-19/checks.json](validation/local-progress-2026-10-19/checks.json)、
[make-test.log](validation/local-progress-2026-10-19/make-test.log)。

| 検証 | 結果 |
|---|---|
| `make test` | 成功。幾何170、最新1件取得キュー2,000投入、Python13件（測定証拠の検査6件を追加） |
| `--renderer software --surfaces 1 2 3 4 --width 48 --frames 8 --warmup 2` | 成功。2つの画素予算方針で計8case、全巡の面集合・共通snapshot・画素予算・画像出力を確認 |
| `--renderer hardware --surfaces 1 2 --policies fixed_per_surface --width 960 --frames 300 --warmup 30` | **期待どおり終了1**。最初のprobeでllvmpipeを拒否し、本計測caseは0。Intel GPU性能の成功ではない |
| 既存report/既存caseディレクトリへの再実行 | 終了2で拒否。既存reportのSHA-256不変 |
| 極小timeout | 終了1と`ok: false`、probeの標準出力/エラーファイルを保持 |
| 出力先指定なし | 成功。自動作成した新しい`local/`内へ保存 |
| `portal_showcase`、640px、pt_realtime、1spp、30巡 | 成功。PNGを目視、球・箱・鏡面反射を確認。非有限診断0。ソフトウェア描画の画像確認 |

細部のコマンドとhashは上の要約JSON、生成物は `artifacts/local-progress-final/` に保存した。
この追加はレンダラー本体・通信処理・依存環境を変更しないため、検証は上記の対象試験を実施した。
既存の全 `make verify` をこの追加に対して再実行したとは扱わない。
追記：このクラウドからのUbuntu GPU測定は未実施だが、ユーザーから通常端末の1・2面完了出力が共有された。
2面139.47組/s、開始間隔p95 8.213msという報告は [ubuntu-reported-results.md](ubuntu-reported-results.md) に分離した。
生reportや画像は未受領。実機用の正確なコマンドは [UBUNTU_LOCAL_VALIDATION.md](UBUNTU_LOCAL_VALIDATION.md) を参照。
Mac通信、実寸、実カメラ、物理2面の受入は引き続き保留し、状態は `in_progress` のままとする。

## 10月19日：モデル成功報告と、校正ボード・撮影の準備

Ubuntuから固定YuNet取得と`make model-test`の終了0・保存先が共有された。
モデル実体・詳細ログはクラウドへ未転送のため、[共有結果](ubuntu-reported-results.md) として記録した。
ユーザーから校正ファイル・チェッカーボードは両方まだないと回答され、準備工程を追加した。

- `scripts/make-calibration-board.py`：追加Python依存のないA4横PDF。内側9×6交点、設計マス20mmと100mm基準線。
  設計値を印刷後の実測値に読み替えない。
- `build/portal-capture` / `bash scripts/capture-board.sh`：明示実行時だけ、追跡と同じ非ブロッキングV4L2経路で
  完全な交点を検出した画像を保存する。既存のカメラ追跡のモデル/校正ゲートは維持する。
  新しい取得関数はモデル・PnP・世界座標を使わず、Kや姿勢を捏造しない。
- 新規出力ディレクトリのみ許可。0700のディレクトリ、0600の写真/metadata。
  取得失敗や不足を記録し、撮影成功も`calibrated: 0`とする。
- `make capture-test` を `make verify` に追加。オフライン画像と存在しないデバイスだけで検査する。

クラウドで `make -j2 all`、`MESA_SHADER_CACHE_DISABLE=true make verify` ともに終了0。
既存の1〜4面GPU/HTTP、合成追跡、校正、再構成/復旧試験に加え、
新規の交点検出、白紙拒否、入力/上書き拒否、失敗記録と権限、PDF描画→交点検出が成功した。
PDFのA4ページ寸法は`pdfinfo`、描画は`pdftoppm`で独立確認した。
固定パスへ出力する既存試験成果物は`artifacts/calibration-prep/before-verify/`へ保全してから再実行した。

検証要約は [validation/calibration-prep-2026-10-19/checks.json](validation/calibration-prep-2026-10-19/checks.json)、
新規試験の実出力は [capture-test.log](validation/calibration-prep-2026-10-19/capture-test.log)。
ビルド/全verifyログ・印刷PDF・プレビューは `artifacts/calibration-prep/` に保存した。
クラウドで実カメラを開いていない。Ubuntuでの撮影、印刷実寸、実際の校正精度・顔追跡は未検証。
次の実機手順は [CALIBRATION_START.md](CALIBRATION_START.md)。

## 10月19日：印刷なしで行うカメラ取得確認の準備

印刷が難しいとの回答を受け、`bash scripts/capture-board.sh --probe` を追加した。
チェッカーボード検出・モデル・校正を使わず、既存のV4L2取得/復号を期限まで動かす。
画像は保存せず、取得数・復号数・経過時間・観測Hz・画素形式を`session.json`へ残す。
要求fps・センサー露光Hz・採用推定Hzとは区別し、取得成功も`calibrated: 0`とする。
取得成功の条件は中断なしで1枚以上の復号であり、30Hzや顔追跡精度の合格ではない。

クラウドで`make -j2 all`、`make capture-test`は終了0。
既存の合成ボード/白紙/PDF描画検査に加え、probeのモード競合拒否、既存出力保全、
存在しないデバイスの失敗記録と画像なし出力を確認した。実カメラは開いていない。
今回の変更は取得CLIとその試験・説明のみで、共有V4L2/追跡・描画・配信は変更していない。
全`make verify`は前節の校正準備版で成功しており、今回の差分では再実行していない。

検証要約は [validation/camera-probe-2026-10-19/checks.json](validation/camera-probe-2026-10-19/checks.json)、
試験出力は [capture-test.log](validation/camera-probe-2026-10-19/capture-test.log)。
ビルドと追加パッチの適用確認は`artifacts/camera-probe/`へ保存した。
Mac画面に静的PDFを表示する代案も記載したが、実カメラ検出・精度は未検証。
画面上のマスの実測が必要で、PDF設計値・100%表示・OSピクセルを実寸へ読み替えない。
この準備時点ではUbuntuの取得probe、本人追跡、実寸・継ぎ目・Mac表示の受入は未実施だった。

## 10月19日：Ubuntuから共有された実カメラ取得結果

ボードなし取得probeの`session.json`本文、終了0、保存先`local/ubuntu-camera-probe.0rNQkSbH`が共有された。
`/dev/video0`、要求1280×720/30fps、MJPEGで297枚を10.004306825秒に復号・dequeueし、約29.6872Hz。
`result: acquisition_ok`、`calibrated: 0`、保存画像0枚だった。
今回の**カメラ取得確認は成功報告**として記録する。クラウドでの実行結果や、顔追跡30Hzの達成へ読み替えない。

共有本文と判定範囲は [ubuntu-reported-results.md](ubuntu-reported-results.md#カメラ取得probeの成功報告) と
[validation/ubuntu-camera-probe-2026-10-19/reported-result.json](validation/ubuntu-camera-probe-2026-10-19/reported-result.json) に保存した。
件数/秒数と共有されたHzの一致を確認した。ソース・依存は変更しておらず、ビルド/`make verify`は再実行していない。
`probe.log`とUbuntu上の保存ファイル自体は未受領。
実寸校正、実顔検出/PnP、ボード撮影、継ぎ目・Mac表示・総遅延・10分運転は引き続き未検証。
当初は定規/メジャーが使えず、未測定ボードの検出・画像保存確認までを案内した。
帰宅後に印刷と定規を利用できるとの回答に続き、Macで進めるとの希望があった。
現在はMac画面へのボード表示・実測とUbuntuでの撮影を案内している。
その後、画面上の横10マス分・縦7マス分の実測値が共有され、1マスの寸法が縦横で一致することを計算確認した。
実測値はユーザー申告としてGit管理外の`local/`に保持する。公称PDF寸法から推定した校正値ではない。
その固定倍率で新規撮影へ進む。画面表示の実カメラ検出・校正精度は未検証で、撮影結果はまだ未受領。
旧2面水槽のT15は`blocked_missing_source`、全体状態は`in_progress`を維持する。

## 10月19日：ボード検出失敗の調査用プレビューと1枚保存

「Complete board not detected」が続き、Macを非常に近づけると3回程度反応し、離すと検出できないとの報告があった。
画像・撮影ログ・完了枚数は未受領。ボードが小さい、ピント、反射等を実画像で切り分ける段階とし、原因は未確定。

- 撮影CLIへ`--preview`を追加。明示した場合だけ通常のUbuntuデスクトップでライブ像と最後の検出状態を表示する。
  交点の重ね描きは表示用コピーに限定し、保存する校正画像は元の画像とする。ESC/Q・窓閉じ・Ctrl+Cで停止する。
- 表示窓なしの`--snapshot`も追加。復号後1秒の待機後に元画像を1枚保存し、ボード検出や校正とは別の結果を記録する。
- モード競合と表示先なしをカメラ/出力作成前に拒否し、既存の出力保全・私有ファイル権限を維持する。
  共有V4L2、追跡・描画・配信、交点検出のアルゴリズムと内部校正のしきい値は変更しない。

クラウドで`make -j2 all`と`make capture-test`を実行。結果は
[validation/capture-preview-2026-10-19/checks.json](validation/capture-preview-2026-10-19/checks.json) と
[capture-test.log](validation/capture-preview-2026-10-19/capture-test.log) に記録した。
テストは合成画像と存在しないデバイスのみを使い、GUI・実カメラは開いていない。
プレビュー表示・ESC/窓閉じ・実カメラの1枚保存・実物ボードの検出改善はUbuntuで未検証。
依存環境や共有コードに変更はなく、全`make verify`は再実行していない。
ビルドログと追加パッチ適用確認は`artifacts/capture-preview/`へ保存する。
実寸は測定時のMac表示倍率を固定したまま使い、倍率を変更した場合は再測定・新規撮影とする。

## 10月19日：Ubuntuでのボード12枚保存の報告

`--preview`付き撮影の端末ログで連番001〜012、`Saved 12/12 images`、終了0が共有された。
保存先は`local/ubuntu-board-preview.d1RzkNj3/images`。**撮影完了は成功報告**として記録する。
生画像は未受領。実画像の品質・観測の多様性・内部校正での採用枚数とRMSは未確認。

共有ログは [validation/ubuntu-board-capture-2026-10-19/reported-terminal.log](validation/ubuntu-board-capture-2026-10-19/reported-terminal.log)、
範囲と未達項目は [reported-result.json](validation/ubuntu-board-capture-2026-10-19/reported-result.json) に保存した。
ログ上の連番・最終保存枚数・終了状態の整合性を確認した。ソース・依存に変更はなく、ビルド/全verifyは再実行していない。
Qtの`QSocketNotifier`警告も共有され、原因と表示・操作への影響は未確定として残す。
GUIウィンドウが実際に見えたこと、ESC/Q/窓閉じ、1枚保存モードはこのログだけでは合格にしない。
次は保存画像の内部校正で、最低6枚・既定RMS上限1.5px等の既存条件を変更せずに判定する。
内部/外部校正・実顔追跡・物理表示の受入は未達で、状態は`in_progress`。

## 10月19日：Ubuntuの内部校正成功報告

保存した12枚すべての採用、画像寸法1280×720、既定RMS上限1.5px以内、終了0という実出力が共有された。
保存先は`local/ubuntu-board-preview.d1RzkNj3/intrinsics.8M0eikcY/camera.yml`。
**内部校正は成功報告**として扱い、範囲を
[validation/ubuntu-intrinsics-2026-10-19/reported-result.json](validation/ubuntu-intrinsics-2026-10-19/reported-result.json) に記録した。
共有された実数のRMSと生出力は校正データとして`local/`に保存する。画像・YAML・K・歪み係数はクラウドへ未転送。
共有出力の採用枚数・RMS条件・終了状態の整合性を確認した。ソースや依存は変更せず、ビルド/全verifyは再実行していない。
カメラはUbuntu画面上部の内蔵カメラとの回答があり、次は表示領域寸法とカメラ位置の測定から外部校正を準備する。
画面Wへの変換、本人スケール、実顔追跡、継ぎ目・Mac表示・総遅延・10分運転は未検証で、状態は`in_progress`を維持する。

## 10月19日：手測定の近似カメラ設定を準備する入口

表示部分の横幅・高さ、上端からレンズ中心までの距離の申告を受けた。
上端距離の単位訂正とレンズが左右中央にあることを確認し、測定値自体は`local/`へ保持する。
レンズの前後位置と光軸は未測定。SPEC 6.2にある手測定の近似経路を、既存のボード姿勢による経路と別に実装した。

- `portal-calibrate manual-extrinsics`：位置3成分と`--assume-screen-normal`を必須とする。
  画面外向きのカメラ画像右→W左、画像下→W下、光軸前→観察者側となる剛体変換を保存する。
  常に近似フラグを付け、未測定の再投影RMSを捏造しない。既存の`combine`へ渡せる。
- `bash scripts/prepare-camera-check.sh`：実内部校正、表示寸法、カメラ位置、初期表示用の眼距離を明示入力し、
  1面の実寸設定・近似外部姿勢・未測定の一般顔モデル・追跡設定と明示起動用のスクリプトを作る。
  新規私有ディレクトリだけを許可し、内部校正の入力を保持する。面IDは引数で指定し、N面本体は変更しない。
  準備ではカメラ・モデル・GUI・GL描画・HTTPを起動せず、毎回新規ログ先で起動する`launch.sh`を出力する。

クラウドで`make -j2 all build/calibration-test`、`build/calibration-test`と
`MESA_SHADER_CACHE_DISABLE=true make verify`は終了0。既存1〜4面・描画・HTTP・再構成の試験も通過した。
校正試験は80の合成チェックを通過し、座標の向き、近似フラグ伝搬、入力不足・非有限値と失敗時の出力保全を確認した。
`make camera-prepare-test`を全verifyへ追加し、合成内部校正・実寸からの配信縦横比・内部画素予算・私有権限・入力保全を確認した。
全verifyの後、不正な内部校正の失敗伝搬のケースを追加し、この対象試験を再実行した。
結果は[validation/manual-camera-2026-10-19/checks.json](validation/manual-camera-2026-10-19/checks.json)に記録する。
ビルド・全verifyログと以前の固定パス成果物は`artifacts/manual-camera/`へ保全した。
実カメラは開かず、1面の実顔追跡・近似外部姿勢の妥当性・本人スケール・精度受入は未検証。
近似設定を作れたことだけで`installation_validated`へ進めず、状態は`in_progress`のままとする。

## 10月19日：近似カメラ確認での目視反応の報告

近似設定の作成・Ubuntuでのカメラ起動・顔を動かす確認を案内した後、「格子は変わりました」との回答があった。
ユーザーからの定性的な目視反応の報告として
[validation/ubuntu-camera-response-2026-10-19/reported-result.json](validation/ubuntu-camera-response-2026-10-19/reported-result.json) に保存した。
API・起動ログ・終了状態・実行保存先は未受領で、追跡状態・採用Hz・GPU選択・方向や実位置の精度は未確認。
次の採取手順は[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md)に追記した。
起動中のstatus/surfaces/metricsを私有ディレクトリへ保存し、取得/推定/採用の起動後平均Hzを分けて読む。
ソースや依存は変更しておらず、ビルド/全verifyは再実行していない。
近似外部姿勢と一般顔モデルを使った動作の反応を、校正精度・本人スケール・30Hz・物理2面受入の成功へ読み替えない。

## 10月19日：画角外への移動後の追従停止と明示的な再取得

ユーザーから「頭を動かしても格子が変わらない（画面の番号は進む）」と報告された。
Ubuntuの3回のAPI出力で、描画番号は17404→17524、撮影は120件、推論は64件増加し、
採用数314は変化せず、状態は`waiting`だった。稼働中CSVの直近120件は
`reprojection_error`116件・`target_mismatch`4件で、全アプリの停止と区別した。
画角から1度外れた後から動かなくなったと思うとの申告も受領した。
報告の正本は[validation/ubuntu-tracking-wait-2026-10-19/reported-result.json](validation/ubuntu-tracking-wait-2026-10-19/reported-result.json)。
実際の候補RMS・顔画像・ランドマーク・復帰時の位置は未受領で、形状差や姿勢のどれが誤差を生んだかは未確定。

関連付けを明示的に開始し直す既存の`TrackingEngine::resetTarget`を、カメラの実行中操作へ接続した。
ブラウザの「顔追跡をやり直す」から`POST /api/v1/tracking/reset`を要求し、描画ループで適用する。
基準眼位置へ戻り、リセット時刻以降に取得した画像から新セッションを開始する。
以前の取得画像で処理中だったDNN結果は`before_target_reset`として棄却し、新しい対象へ採用しない。
複数候補・信頼度・再投影RMS上限5px・速度等のしきい値は変更しない。
`reprojection_error`自体を解消する変更ではなく、実際の誤差が続く場合の本人形状や検出品質の確認は残る。

ブラウザへ追跡/保持/待機/復帰と理由に応じた案内を表示する。
APIに`tracking`と更新時刻、`camera.last_observation`と現在のPnP候補RMS範囲を追加し、
描画時刻による古さ判定と、実際の推論棄却理由を分けた。顔画像・眼座標・実測校正は診断へ追加していない。
既存CSVのconfidence/RMSが棄却時に最後の採用値を保持する点を文書化し、それを新しい棄却のRMSと誤解しない。

クラウドDebianで`make -j2 all build/tracking-test build/stream-test`と
`MESA_SHADER_CACHE_DISABLE=true make verify`は終了0。
初回ビルドの試験コードの`<atomic>`不足を修正して再ビルドし、両ログを`artifacts/tracking-recovery/`に保全した。
検証結果と全verifyログは[validation/tracking-recovery-2026-10-19/checks.json](validation/tracking-recovery-2026-10-19/checks.json)と
[verify.log](validation/tracking-recovery-2026-10-19/verify.log)に保存する。
合成試験は、喪失後も遠い候補を自動採用しないこと、明示操作後の新規取得、処理中の古い画像の拒否、
誤差超過・複数候補のゲート維持、POST限定のAPI、カメラ以外での拒否、ブラウザ模擬DOMの待機理由とボタンを確認した。
棄却状態の合成再生中も描画と配信が継続し、64bit番号/時刻と引用符を含む理由がAPIで保存されることを確認した。
既存1〜4面・描画・HTTP・面再構成・校正準備の試験も通過した。

クラウドでは実カメラ・実YuNet・GUI・ブラウザを開いていない。
新ボタンでのUbuntu実機の復帰、実際の候補RMS、連続追従・本人精度・Mac表示・物理2面受入は未検証。
再確認手順は[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md#画角外から戻っても視点が動かない場合)。
状態は`in_progress`、旧2面水槽は`blocked_missing_source`を維持する。

## 10月19日：カメラ追従の段差改善と前後投影の確認

強いカクつきと、近づくと背景が遠ざかるように見えるとの報告を受領した。
前回の追跡やり直しボタンが表示されていることも確認された。
3回のUbuntu APIで`tracking`→`waiting`→`recovering`、候補RMSが5pxの上下にあることを確認した。
約4秒で撮影120件・推論66件・採用27件。起動後平均の採用約11.5Hzと直近の約6.75Hzを区別する。
範囲は[validation/ubuntu-motion-feedback-2026-10-19/reported-result.json](validation/ubuntu-motion-feedback-2026-10-19/reported-result.json)に記録する。
本人の実際の候補RMSと生の時刻・API値はGit除外の`local/ubuntu-motion-feedback-2026-10-19/`へ保持し、校正値をコミットしない。

新しいカメラ経路は検出だけを最大横640pxへ縮小し、5点と矩形を元画素座標へ戻してから元K・歪みでPnPを解く。
取得解像度・内部校正・モデルの固定IDを変更せず、`--detector-width 0`で従来寸法と比較できる。
既定の1280×720取得では640×360の入力となり、画素数は1/4だが、実測の高速化倍率ではない。
`make model-test`の任意実モデル試験を、元寸法と縮小寸法の黒画像へ拡張した。
モデル試験用実行物のビルドは成功したが、クラウドに実モデルがなく推論試験は未実施。

確立済みの追跡では、同じ対象の次の有効な取得が0.20秒以内なら、短い棄却から継続する。
曖昧な複数候補・時刻逆行・長い欠測・復帰確認中の欠測には継続を許可せず、3件確認と復帰接続を保つ。
信頼度・RMS上限5px・関連付け・速度のゲートは変更しない。
SPEC 7.3/7.4へ観測時刻の短期継続と表示補間の区別を明記した。

カメラの描画位置は、新しい採用済みOne Euro値へ既定50msで補間する。
`--eye-transition-ms 0`で無効化でき、0〜100msのみ許可する。
新入力がなければ設定時間以降の最初の描画で到達し、外挿しない。棄却したら現在の表示で止まる。
対象・校正の不連続をまたいで接続せず、全N面へ同一の不変な表示眼スナップショットを渡す。
観測CSVは変更せず、実際の描画位置は`cycles.jsonl`へ保存し、補間設定も記録する。
格子線へ画素フットプリントによるアンチエイリアスを加え、細線の表示の段差も減らす。

前後投影は、画面固定の窓に対する相似三角形から検証した。
画面z=0、眼z=e、奥行きdの点の交点は`x_screen=x*e/(e+d)`。
近づくと画面上の奥の模様が小さくなって広い範囲が見え、視角は大きくなる。
CPUの独立した既知値、画面上の点の固定、GPU一次光線の裏壁への交点を確認し、Zの符号は反転しない。
実際の推定入力の符号を観察する`python3 scripts/check-camera-depth.py --port 8081 --assume-screen-normal`を追加した。
既存CSVを読むだけで、各姿勢の採用不足・対象/校正の変更・小さすぎる移動は`inconclusive`にする。
実測の中央値は私有のJSONに保存し、端末は符号判定と件数だけを表示する。

クラウドDebianの最終検証は`MESA_SHADER_CACHE_DISABLE=true make -j2 all verify`で終了0。
その前の表示補間・縮小版でも全verifyを通し、Ubuntu出力を受けた短期継続の修正後に全体を再実行した。
結果とログは[validation/tracking-smooth-2026-10-19/checks.json](validation/tracking-smooth-2026-10-19/checks.json)と
[verify.log](validation/tracking-smooth-2026-10-19/verify.log)に保存した。
合成15Hz入力・30Hz描画では、最大の1回の移動が0.004mから0.00266667mへ減少し、先読み・オーバーシュートをしないことを確認した。
179件のCPU幾何チェック、JSON込み350件、元Kを使う縮小点のPnP、短期継続と曖昧/長期喪失の回帰、
4面の共通補間位置、1〜4面描画/HTTP・再構成・旧試作ビルド・取得/校正準備も成功した。
方向診断は合成の順/逆・不足・対象変更の集計と、静的な合成CSVのCLIを確認した。
静的CSVでは新規観測が増えず`inconclusive`/終了1となり、合格を捏造しない。

実モデルの縮小入力での互換性、Ubuntuでの新しい推論/採用Hz、格子の滑らかさ、本人の前後入力の符号・距離精度、
補間を含む総遅延は未検証。クラウドでカメラ・GUI・ブラウザ・SSHは開いていない。
再比較と合否条件は[SMOOTH_CAMERA_CHECK.md](SMOOTH_CAMERA_CHECK.md)へ記載した。
状態は`in_progress`、旧2面水槽は`blocked_missing_source`のままとする。

## 10月19日：背景・物体の奥行き配置

「焦点を遠くにしたい」の意味を確認し、背景や物体が近すぎるため奥へ置きたいとの回答を受領した。
`--scene-depth-offset-m`を追加した。既定0、有限の0〜10m、正の値で全シーンを世界−Zへ平行移動する。
物体・背景・光源を同時に移動し、画面の3隅、追跡眼位置、実寸と追跡校正を維持する。
光線追跡はシーンのローカル座標、履歴用位置・深度は世界座標へ戻し、陰影と反射の関係を保つ。
既存の私有`launch.sh`には引数の転送がないため、`scripts/run.sh`で
`PORTAL_SCENE_DEPTH_OFFSET_M`をCLIへ変換する。直接のCLI指定を優先する。
起動時だけ適用し、API・環境・終了metrics・面ごとのcyclesへ適用値を記録する。

Debianクラウドで`MESA_SHADER_CACHE_DISABLE=true make -j2 all verify`は終了0。
固定画面・眼から0/0.5/1mの交点深度を確認し、同時平行移動でのHDR・物体ID・世界G-buffer・
光源・鏡面の共変性を4出力経路も含めて確認した。1〜4面のHTTPと面再構成は0.5mで実施した。
実ラッパーによる環境変数とCLI優先、画像の差、他cwd、負数・範囲超過・NaN/infの拒否も通過した。
前回の追跡縮小・短期継続・表示補間、幾何・校正準備・旧試作ビルドの回帰も通過した。
実行ログ・ソースハッシュ・合成比較画像は
[validation/scene-depth-2026-10-19/checks.json](validation/scene-depth-2026-10-19/checks.json)と
[verify.log](validation/scene-depth-2026-10-19/verify.log)に保存した。

ユーザーから前回の滑らかさパッチは「まだ適用していない／作業途中」と回答された。
そのUbuntu実機での改善成功や今回の50cmの見え方は未検証。
既存私有設定を使う手順と採取・合否を[SCENE_DEPTH.md](SCENE_DEPTH.md)へ記載した。
クラウドではカメラ・実YuNet・GUI・ブラウザ・SSHを開いていない。
実機精度・滑らかさ・総遅延・物理2面の受入は未完了。
全体`in_progress`、旧2面水槽`blocked_missing_source`を維持する。
