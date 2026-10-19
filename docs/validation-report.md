# 実装・検証結果

2026年10月19日のUbuntu制限付きセッションでの追加検証は
[ubuntu-validation-report.md](ubuntu-validation-report.md) に分離して記録した。
ビルド・診断・配信なし1面/2面描画は成功、HTTPはセッションのsocket制限で失敗、GPUはllvmpipe。
以下は2026年10月15日のクラウド結果を保持した記録であり、Ubuntu実機の受入結果ではない。

実行日：2026年10月15日。対象：今回のDebianクラウド作業環境。

**状態は `in_progress`。** M0〜M5の新本体と下記ソフトウェア試験を実装・実行した。
固定YuNetの実体を用いたロード・推論は未検証のため、`software_complete` は宣言しない。
Ubuntu実機には接続しておらず、`installation_validated` でもない。
未提供の旧2面水槽は `blocked_missing_source` で、代替シーンの作成を旧表示の保存と扱わない。

引き継ぎ対象の実装はブランチ `work`、コミット
`b7505836fff70f01dcc4852e5f24e3670818237a`（`Implement N-surface portal renderer and software validation`）。
Ubuntu実機の初回手順、対応CLI、採取ログと合否は [UBUNTU_HANDOFF.md](UBUNTU_HANDOFF.md) を参照。
実装のコミットと現場検証の完了は別であり、実機項目は引き続き未実施。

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

次の現場試験はすべて `not_run`。

- 実寸・隙間・角度・表示有効領域、カメラK/歪み/外部変換、本人の顔スケール。
- 実カメラの画素形式・露光・取得Hz、推論/採用Hz、横向き追跡と位置精度。
- Intel GPUでの960px出力・内部scale0.5・2面30組/sと3/4面の品質予算調整。
- Ubuntu/Macの実ブラウザ全画面、SSH転送、物理リサイズ・再校正、色・継ぎ目。
- 外部動画による総遅延p95 100ms、面間時間差p95 33msの目標評価。
- 実カメラ＋物理2面の10分運転、および追加3/4面を用意した場合の同じ現場試験。

操作手順は [installation.md](installation.md)、校正は [calibration.md](calibration.md)、
追跡は [tracking.md](tracking.md)。過去のUbuntu記録やクラウドの生成率を上記の実測値へ流用しない。
