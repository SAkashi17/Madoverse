# Ubuntuから共有された実行結果 — 2026年10月19日

この文書はユーザーがチャットへ貼り付けたUbuntu端末出力と検証報告の記録。
このクラウド作業環境からUbuntuへ接続・再実行した結果ではない。
Ubuntu上の生ファイル・コミットの実体はここへ転送されていない。
10月15日のクラウド試験は [validation-report.md](validation-report.md) に分離して保持する。

## 実行対象と保存先

- チェックアウト：`<ãªãã¸ããª>`、ブランチ `work`。
- 基点：`04185b3452836f0e60897d3882d61729b9f55f48`。Ubuntuの制限付きセッションの
  初回検証報告を追加したコミットは `3f34822` と共有された。このクラウド側には未取り込み。
- Ubuntu 24.04.3 LTS、g++ 13.3.0、OpenCVヘッダー・実行時4.6.0と報告された。
- 生データはUbuntuのGit除外対象 `local/` にあり、以下の相対パスは上記チェックアウトを基準とする。

## 制限付きセッションと通常端末を区別する

| 実行場所・項目 | 共有された結果 | 判定の範囲 |
|---|---|---|
| Ubuntu上の制限付きセッション | build/doctor成功。配信なし1面・2面各30巡成功。llvmpipe | Intel GPUやブラウザ受入の結果ではない |
| 同セッションのHTTP/verify | socket作成がEPERM。verifyはstream-testで失敗 | 通常端末での後続結果とは別記録 |
| Ubuntu通常端末の1面status | `Mesa Intel(R) Graphics (ARL)`、`software_renderer: false`、Aが`renderable: true` | GPU選択と描画可能性の確認。性能目標の測定ではない |
| Ubuntu通常端末の2面status | 同GPU、`software_renderer: false`、A/Bとも`renderable: true` | 2面生成の状態。2台の物理表示受入ではない |
| Ubuntuブラウザ | ユーザーから表示できたとの報告 | 写真・ブラウザ版・全画面/マウス操作の詳細は未共有 |
| Ubuntu通常端末の`make verify` | 終了0。1〜4面stream、JS模擬DOM、1〜4面integrationがPASS | ソフトウェアEGLを含む自動試験。実ブラウザ4面やIntel GPU性能の受入ではない |

通常端末で採取したAPI JSONの保存先：

- 1面：`local/ubuntu-live-o71pewqc/{status,surfaces,metrics}.json`
- 2面：`local/ubuntu-live-qptb7hur/{status,surfaces,metrics}.json`
- verify：`local/ubuntu-verify.Y0M7gPnL/verify.log`、`exit-code.txt`（0）。
  前の自動試験成果物は同ディレクトリの `artifacts-before/` にコピーするコマンドを案内した。
  今回の生成物は `artifacts/`。コピー先の実ファイルはこのクラウドからは未確認。

既存の試験JSONには `cloud loopback` 等の固定文言が残る。
これだけで実行場所をクラウドと判定せず、上の実行セッションと実際のGPU名を併記する。

## Ubuntu通常端末の1面→2面GPU生成性能

`ubuntu-local-progress.patch` を適用し、次のコマンドが完了した出力が共有された。
変更の元はクラウド側 `work` の `5809a27efaaf077d07068c01bfc36641c5285a76`。
Ubuntuの現在のHEADや、変更をコミット済みかは未共有であり、同じHEADとは仮定しない。

```bash
python3 scripts/benchmark-surfaces.py \
  --renderer hardware --surfaces 1 2 --policies fixed_per_surface \
  --width 960 --frames 300 --warmup 30 --timeout 600
```

静的`portal_showcase`、固定眼、既定seed7・1spp・5相互作用、出力960×640px、内部480×320px/面。
HTTP・カメラ・ブラウザを使わず、先頭30巡を除いた受理済み巡回の開始間隔から算出する。

| 面数 | 合計内部画素 | 開始間隔平均[ms] | p95[ms] | 生成率[組/s] |
|---|---:|---:|---:|---:|
| 1 | 153600 | 3.284 | 4.012 | 304.52 |
| 2 | 307200 | 7.170 | 8.213 | 139.47 |

保存先：`local/surface-benchmark-shk9vzu4/report.json` と `report-cases/`。
貼り付けられた原文は [validation/ubuntu-benchmark-2026-10-19/reported-console.txt](validation/ubuntu-benchmark-2026-10-19/reported-console.txt)、
共有された値の要約は [reported-summary.json](validation/ubuntu-benchmark-2026-10-19/reported-summary.json) に保持する。
生のレポート・今回のGPU名・各GPUパス/JPEG指標・画像はこのクラウドでは未取得。
同ホストの直前のstatusではIntel ARLだったが、今回の生レポートの値を読み出したとは扱わない。

報告された条件で2面の**生成率30組/s目標と開始間隔p95約33.3ms予算は満たす**。
この数値はCPU submitやGPU処理単独の所要時間ではなく、受理済み巡回の開始間隔。
JPEG送達率、実画面の139Hz更新、追跡30Hz、総遅延100ms、面間表示差33msを証明しない。

## 固定YuNetの取得・カメラなし互換性検証

案内した `set -e` のサブシェルで `bash scripts/fetch-yunet.sh` → `make model-test` を実行する
手順に対し、**終了コード0** と保存先
`local/ubuntu-model.ouA6AkPj` がユーザーから共有された。
`PIPESTATUS[0]` を取得する手順なので、`tee` の成功だけをモデル検証の成功とは扱っていない。

検査コード上、取得処理は固定コミット・ポインター・ライセンス・ONNX実体のサイズ/SHA-256を検査し、
`make model-test` は再度SHA-256を照合して、OpenCV 4.6.0でモデルロードと黒画像の顔0件を確認する。
このコマンド列に対する終了0を**取得・CPUモデル互換性の成功報告**として記録する。
ログの詳細、実体、manifestはこのクラウドへ未転送。出力されるはずの行を実出力として捏造しない。
期待サイズ345478バイト、期待SHA-256は引き続き [model-manifest.md](model-manifest.md) の固定情報であり、
このクラウドがUbuntuのファイルを直接測定した値ではない。

保存対象は `model-test.log` と `exit-code.txt`。共有内容は
[validation/ubuntu-model-2026-10-19/reported-result.json](validation/ubuntu-model-2026-10-19/reported-result.json) に記録した。
この検証はカメラを開かず、本人の顔、カメラ取得Hz、PnPの実空間精度は対象外。

## カメラ取得probeの成功報告

2026年10月19日、通常のUbuntu端末でボードなし取得probeを実行した結果が共有された。
保存先は`local/ubuntu-camera-probe.0rNQkSbH`、終了コードは0。
共有された`session.json`の本文は
[reported-session.json](validation/ubuntu-camera-probe-2026-10-19/reported-session.json)、
報告の範囲と判定は [reported-result.json](validation/ubuntu-camera-probe-2026-10-19/reported-result.json) に保存した。
これはユーザーが端末から共有した値であり、クラウドからデバイスや保存ファイルを直接確認した結果ではない。

| 項目 | 共有された値 |
|---|---|
| scope / result | `uncalibrated_camera_probe` / `acquisition_ok` |
| デバイス / 要求寸法 / 要求fps | `/dev/video0` / 1280×720 / 30 |
| 画素形式 | MJPEG |
| 復号数 / dequeue数 | 297 / 297 |
| 取得ループ所要時間 | 10.004306825秒 |
| 実測復号 / dequeue Hz | 約29.6872 / 約29.6872Hz |
| 保存画像 / 校正 | 0枚 / `calibrated: 0` |

終了0・`acquisition_ok`・復号数が正・対応画素形式という取得確認の条件を満たした報告として扱う。
共有値の件数/秒数も約29.6872Hzと一致する。要求30fpsに近いが、30Hz以上の達成とはしない。
復号数とdequeue数の一致だけでセンサー/ドライバー内の欠落なしとは判定しない。
顔検出・PnP・採用推定Hz・映像の向きや画質・継続追跡精度・10分連続運転は検証していない。
`probe.log`や保存ファイル自体は未受領。校正データと本人画像も受け取っていない。

## Macへの通信は保留

UbuntuはTCP22をIPv4/IPv6で待ち受け、UFWはinactive。
MacとUbuntuは同じWi-Fiとの申告だが、IPv4は異なるネットワークで双方ルーター経由だった。
MacからのSSHはtimeout。UbuntuのWi-FiでのTCP22採取は0件と共有された。
接続試行と採取が重なっていた場合、Ubuntuの当該インターフェースには接続要求が観測されていない。
途中の装置とMac送信側のどこで止まるかは未確定。テザリングも接続できず保留とした。
ファイアウォール無効化やアプリのLAN公開を追加して成功したとは記録しない。

## 校正用ボード12枚の保存報告

2026年10月19日、`--preview`付き撮影の端末ログが共有され、`board-001.png`から`board-012.png`までの保存、
`Saved 12/12 images`と終了0を確認した。保存先は`local/ubuntu-board-preview.d1RzkNj3/images`。
ログは [reported-terminal.log](validation/ubuntu-board-capture-2026-10-19/reported-terminal.log)、
判定範囲は [reported-result.json](validation/ubuntu-board-capture-2026-10-19/reported-result.json) に保存した。
これはユーザーから共有されたログによる撮影完了の報告で、画像ファイル自体はクラウドへ未転送。
画像の鮮明さや姿勢の多様性、内部校正での採用枚数・RMSはまだ確認していない。

`QSocketNotifier: Can only be used with threads started with QThread`も記録された。
その後の12枚保存と正常終了は確認できるが、警告の原因とGUIへの影響は未確定。
実際のウィンドウ表示・ESC/Q/窓閉じによる停止は、ログだけでは検証済みにしない。
1枚保存モード`--snapshot`の実機結果も未受領。

## 内部校正の成功報告

2026年10月19日、`Intrinsics: 12 views, 1280x720`、既定の再投影RMS上限1.5px以内、終了0との出力が共有された。
保存先は`local/ubuntu-board-preview.d1RzkNj3/intrinsics.8M0eikcY/camera.yml`。
最低6枚という条件も満たすため、内部校正は成功報告として記録する。
判定の範囲は[reported-result.json](validation/ubuntu-intrinsics-2026-10-19/reported-result.json)に保存した。
実際のRMS値と共有された生出力は校正記録としてGit管理外の`local/`へ保持し、Kや歪み係数は受け取っていない。
低い再投影RMSだけで画面に対する実位置精度・外部変換・本人スケールを検証済みにはしない。

使用カメラはUbuntuノートPCの画面上部の内蔵カメラとの回答があった。
次はUbuntuの表示領域寸法とカメラ位置を測り、画面中心を基準とする外部校正の準備へ進む。
その後、表示領域寸法と上端からレンズ中心までの距離が共有され、距離の単位訂正とレンズが左右中央にあることを確認した。
実測値はGit管理外の`local/`へ保存する。レンズの前後位置と光軸の向きは未測定。
初回の動作確認用に、仮定を明示して常に近似として保存する
[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md)を実装した。

## 近似カメラモードでの格子変化の報告

2026年10月19日、近似設定でUbuntuの1面を起動し顔を動かす確認を案内した後、
ユーザーから「格子は変わりました」と報告された。目視の反応があったという定性的な報告として記録する。
範囲は[reported-result.json](validation/ubuntu-camera-response-2026-10-19/reported-result.json)に保存した。
この目視報告の時点では起動ログ・保存先・終了状態・API応答は未受領だった。現在の実行のGPU選択、追跡状態、
取得/推定/採用Hz、左右上下の対応・実位置精度・本人スケールは未確認。
顔追跡30Hzや実機受入の合格にはしない。
続いて以下の待機状態の報告とAPI・ログの抜粋を受領した。

## 画角外へ移動した後の追跡待機の報告

2026年10月19日、頭を動かしても格子が変わらず、画面番号は進むと報告された。
8081の3回のAPI応答で描画番号・配信番号・撮影数・推論数は増えるが、
採用数は314のまま、追跡状態はすべて`waiting`だった。
取得は起動後平均約30.08Hz、推論は約16.49Hz。4秒程度の観測で推論は64件増え、採用は0件。
入力の古さは最新の推論対象の取得時刻との差で、最後に採用した眼位置の古さではない。
現在の採用0Hzを、起動後平均約0.54Hzと区別する。

稼働プロセスの`eye.csv`直近120件は`reprojection_error`116件、`target_mismatch`4件。
その後、1度カメラの画角から外れ、それ以降動かなくなったと思うとの申告があった。
これはきっかけの申告として扱い、画角外だけで全棄却の原因が確定したとはしない。
範囲は[reported-result.json](validation/ubuntu-tracking-wait-2026-10-19/reported-result.json)に保存する。
実際の棄却候補のRMS、ランドマーク、顔画像、校正値は未受領。
既存CSVのRMSは最後の採用値が残るため、棄却理由から誤差の実数値を捏造しない。

明示的な追跡やり直し操作と直近の推論棄却理由・候補RMS診断を実装した。
Ubuntuでの新操作・画角外からの復帰は未検証で、継続追従・精度の受入は未完了。
再確認は[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md#画角外から戻っても視点が動かない場合)に記載する。

## 継続追従のカクつきと前後方向の報告

前回の追跡やり直しボタンが表示されるとの回答に続き、強いカクつきと、近づくと背景が遠ざかるように見えるとの報告があった。
3回のAPIで`tracking`→`waiting`→`recovering`となり、候補RMSが5pxの上下にあることを確認した。
約4秒で撮影は120件、推論は66件、採用は27件増加。採用の起動後平均約11.5Hzを、直近の約6.75Hzと区別する。
範囲は[reported-result.json](validation/ubuntu-motion-feedback-2026-10-19/reported-result.json)へ記録し、
本人のRMSや生の時刻はGit除外の`local/`へ保存した。
実際の前後の生眼位置は未受領で、投影の見え方と実入力の符号を分けて調べる。
検出画像の縮小・短期欠測からの継続・表示補間を実装したが、その版での実機速度・精度・滑らかさは未検証。
再比較・符号の確認は[SMOOTH_CAMERA_CHECK.md](SMOOTH_CAMERA_CHECK.md)を参照する。

## 背景や物体を奥へ置きたいという希望

「焦点をもっと遠くに設定したい」は、背景や物体が近すぎるためもっと奥に置きたいという意味と回答された。
シーン配置の希望として記録し、ピントのぼけや眼位置の校正不良と断定しない。
前回の`ubuntu-tracking-smooth.patch`は「まだ適用していない／作業途中」との回答があり、
滑らかさ修正後の速度・精度・主観評価は未受領。
全シーンの奥行き設定を追加し、[SCENE_DEPTH.md](SCENE_DEPTH.md)に50cmから比較する手順を記載した。
クラウドの合成描画検証は成功したが、今回の配置変更をUbuntuで見た結果は未検証。

## 次に進める範囲

カメラ取得の成功報告を受け、次は校正用ボードの表示・実寸測定・画像撮影へ進む。
当初は定規やメジャーも使えず、未測定ボードの検出・画像保存確認までを案内した。
その後、帰宅して印刷と定規を利用できるとの回答があり、続いてMacで進めるとの希望があった。
前後の文脈からMac画面へのボード表示を選ぶ意図として進め、撮影・処理はUbuntuで行うと案内した。
Mac画面上の格子の横・縦の実測値が共有され、縦横で1マスの寸法が一致することを確認した。
実測値そのものは校正データとしてGit管理外の`local/`へ保存する。クラウドによる実寸測定ではない。
撮影中に「Complete board not detected」が続き、Macを非常に近づけると3回程度反応し、離すと検出できなくなると報告された。
この初回の失敗については原因を断定していない。その後、上記の12枚保存・終了0のログが共有された。
保存画像による内部校正の成功報告に続き、近似モードで格子が変わったとの報告を受領した。
現在の次工程は縮小・補間版の比較、棄却と復帰の継続状況、本人の前後入力の符号の確認。その後、本人スケールと精度の確認へ進む。
以前の未測定画像や別の紙ボードの寸法と組み合わせない。
カメラモードは実測または明示的な近似の追跡校正を必須とする。
`config/sample/tracking-calibration.sample.json` の合成K・外部変換を実機校正として流用しない。
ユーザーから校正ファイル・チェッカーボードの両方がまだないと回答された。
印刷が難しいとの回答を受け、[CALIBRATION_START.md](CALIBRATION_START.md) にボードなし取得probeとMac画面の代案を用意した。
その後「完了しました」と共有されたため、前回の校正準備パッチ適用・ビルド完了の申告として扱う。
そのビルドログや終了コードは未受領。その後、上記probeと12枚撮影の結果・終了0が共有された。
Mac画面のボードで検出・保存・内部校正の成功報告がある。外部校正や実空間の精度は未検証。
実顔追跡の状態・性能・精度、画面の実寸校正、
物理的な継ぎ目、Mac表示、総遅延、面間表示差、実カメラ＋2面の10分試験は未検証。
旧2面水槽は引き続き `blocked_missing_source`。
状態は `in_progress` とし、`software_complete` / `installation_validated` は宣言しない。
