# Ubuntu実機の起動・校正・受入手順

この手順は現場で実行するためのもの。今回のクラウド検証結果は [validation-report.md](validation-report.md) を参照する。
クラウドで成功した試験を、Ubuntu／Macの実寸・実カメラ・物理画面で成功したとみなさない。
実機未接続の項目は `not_run`、旧水槽の回帰は元ソース未提供のため `blocked_missing_source` とする。

## 1. ビルドと描画デバイス

リポジトリのルートで実行する。Ubuntu 24.04を基準とし、OpenCVのヘッダーと実行時の両方を4.6.0へ合わせる。
新本体の必須依存はC++17／Make／pkg-config／OpenCV 4.6.0／EGL／OpenGL 3.3 Core。
GLEW／GLUTは `reference-build` 用であり、新本体の描画依存ではない。

```bash
bash scripts/setup-cloud.sh
make
make verify
```

既に依存がある場合はセットアップを省略し、`make doctor` で確認する。
パッケージ版が異なる場合は、理由を記録して4.6.0の独立した開発環境を用意する。
任意の新版へ読み替えない。amd64 Linux用のローカル依存を使う場合の入口は次のとおり。

```bash
bash scripts/bootstrap-local.sh
source local/env.sh
make
make verify
```

`local/` はチェックアウト内の依存であり、Ubuntu実機に同じ依存を導入したとの証明ではない。
起動には `scripts/run.sh` を使う。このラッパーは `local/env.sh` が存在するときだけ読み込み、
ローカル依存の実行時ライブラリを選んで `build/portal` を起動する。
ビルド後の実行もラッパー経由に統一する。
相対の設定・モデル・再生ファイルはリポジトリのリソース基準から解決する。
別の場所へ保存した実測ファイルは絶対パスで指定する。
`make smoke-gl` は明示的にソフトウェア描画を選ぶ。Intel GPUの確認は次の実機起動で行い、
出力先の `environment.json` のGL vendor／renderer／versionを記録する。
llvmpipeが選ばれた起動をIntel GPU性能測定として使わない。

```bash
./scripts/run.sh --help
./scripts/run.sh --config config/sample/l_two.json --check-config
./scripts/run.sh --config config/sample/l_two.json --mode mouse --frames 30 --output artifacts/ubuntu-device-check
```

ここまでのサンプルは未校正である。OpenGL／OpenCVの版やモデルの不足で停止した場合は、
エラーメッセージを検証報告へ残す。カメラは `--mode camera` を選ぶまで開かない。

## 2. まずカメラなしで2面を表示する

Ubuntu上で起動する。`--frames 0` は連続動作、`--serve` はループバックのHTTP配信を有効にする。
この時点では実寸未入力なので、見え方や寸法の受入には使わない。

```bash
./scripts/run.sh --config config/sample/l_two.json --mode mouse --scene calibration_grid --render-mode preview --frames 0 --serve --port 8080 --output artifacts/ubuntu-grid
```

Ubuntuのブラウザで [面A](http://127.0.0.1:8080/view/A) を開く。
Macでは、利用者が確認したUbuntuのSSHユーザーと接続先を環境変数へ設定し、次を実行する。
過去のIPアドレスやユーザー名は接続先の確定値として使わない。

```bash
ssh -N -L 8080:127.0.0.1:8080 "$PORTAL_SSH_USER@$PORTAL_SSH_HOST"
```

Macのブラウザで [面B](http://127.0.0.1:8080/view/B) を開き、各ページの「開始・全画面」を押す。
「停止」はそのページの画像取得を止める。表示状態には面ID・frameId・受信後デコード時間が出る。
8080が使用中なら、アプリの `--port` とSSH転送先を同じポートへ変更する。
同じMac上で別のサービスが8080を使う場合は、SSHのローカル側だけ別ポートへ変え、そのURLで開く。
3面・4面では登録した各面IDの `/view/{ID}` を開く。端末台数から面数を推定しない。

マウスモードは基準眼位置から開始し、表示ページの「マウス入力」を有効にしてポインター操作で眼位置を動かす。
自動経路は `--mode demo`。これらは顔追跡検証ではない。

## 3. 表示面の実寸を保存する

校正データはGit管理対象外の `artifacts/installation/` 等へ保存し、公開リポジトリへ入れない。
最初にサンプルの保存機能とJSON形式を確認する。

```bash
mkdir -p artifacts/installation
./scripts/run.sh --config config/sample/l_two.json --check-config --save-config artifacts/installation/screens.json
```

保存された `screens.json` に、次の実測値を入力する。サンプル数値をそのまま実測値へ昇格しない。

1. Wの原点を面Aの有効画像領域中心に固定する。右+X、上+Y、観察者側+Z、単位m。
2. 各面の映像が実際に描かれる長方形の左下 `bottom_left_m`、右下 `bottom_right_m`、左上 `top_left_m` をWで測る。ベゼルや黒帯の外枠を入力しない。
3. 幅・高さ・向き・隙間と、`output_width_px`／`output_height_px` の比率を照合する。表示画像のクロップや引き伸ばしを使わない。
4. `reference_eye_world_m` と `min_eye_distance_m` を設定し、眼が必要な各面の表側にあることを確認する。
5. IDを固定して隣接する辺と `sample_gap_m` を設定する。配列の順番を変えても同じIDの校正を使う。
6. 手測定の近似配置は `calibration_status: "approximate"` とする。実測・表示確認後に限って `"calibrated"` とする。測定日、方法、誤差は別の現場記録へ残す。

```bash
./scripts/run.sh --config artifacts/installation/screens.json --check-config
./scripts/run.sh --config artifacts/installation/screens.json --mode mouse --scene calibration_grid --render-mode preview --frames 0 --serve --output artifacts/installation/grid
```

基準線・格子・継ぎ目の棒を、正面・左右・前後の複数位置から確認する。
数学試験の0.5px条件は物理画面の校正誤差を保証しない。
全画面領域やブラウザの表示倍率を変更したら、画像の有効長方形と実寸を再確認する。
「表示領域」のCSS長方形・Canvas画素・配信画素・DPRを現場記録へ残す。

構成の再読込は起動中のプロセスへ `SIGHUP` を送る。別ターミナルで起動PIDを確認して実行する。

```bash
kill -HUP "$PORTAL_PID"
```

新構成は巡回境界で検証される。無効なJSONや重複IDの場合は旧構成を保ち、ログに拒否理由が出る。
実機で2→3→4→2面を変更する際も、変更しないIDと幾何を保つ。増設に合わせた内部解像度の変化は履歴再作成の対象になる。

## 4. カメラ・顔の校正とYuNetの準備

画面配置と、カメラ内部校正・`T_W_C`・顔スケールは別の設定である。
実カメラを使う前に、SPEC 6章の手順で次を取得する。

- 実際の追跡解像度でのチェッカーボード内部校正。画像寸法、K、歪み、残差、撮影条件を保存する。
- Wに対して既知の姿勢のボードから、`T_W_C = T_W_B * inverse(T_C_B)` を計算する。手持ちボードのPnPだけでWを決定しない。手測定近似なら `approximate` を有効にする。
- カメラ光学中心から眼までの既知距離で本人の顔スケールを調整する。複数距離・左右位置・顔の回転で確かめる。

保存済みボード画像からのオフライン校正は [calibration.md](calibration.md) の
`portal-calibrate intrinsics` → `extrinsics` → `combine` を使う。
カメラを自動起動するツールではない。テンプレートのボード世界姿勢は未測定であり、
実測した `T_W_B` と `world_pose_measured` を設定するまで外部校正で拒否される。
手測定による初回の近似確認には、別の`manual-extrinsics`経路と
[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md)を使える。
位置の3成分と画面法線を仮定する指定を明示し、一般顔モデルも含めて近似のまま保存する。
顔スケールのテンプレートも本人校正済みではない。未測定値を含む結合出力は近似として扱う。

追跡校正の入力形式は、`schema_version`、`image_width_px`、`image_height_px`、`camera_matrix`（行順9値）、
`distortion`、`T_W_C_column_major`（列順16値）、`face_points_head_m`（非共面の5点）、`eye_head_m`、
`face_scale`、`approximate`、`calibration_generation` を持つJSON／OpenCV FileStorage形式。
顔ランドマークはYuNet順の右目・左目・鼻・右口端・左口端を使用する。
単位はm。OpenCVのカメラ座標は右+X、下+Y、前+Zであり、Wと同じ変換にしない。

カメラ校正値や本人のスケールは今回未提供であり、実機用の完成データは同梱していない。
入力ファイルを読み込めることと、校正を実機で完了したことを区別する。
`config/sample/tracking-calibration.sample.json` は入力形式を示す合成の近似例であり、本人や実カメラの値ではない。
この例のKや `T_W_C` を実測値として使わない。
記録・再生・追跡状態・モデルmanifestの詳細は [tracking.md](tracking.md) を参照する。

YuNetは `face_detection_yunet_2022mar.onnx`、OpenCV Zooコミット
`7e062e54cf5410c09b795ff71b4a255e58498c79` の実体を用意する。
取得した実ファイルのSHA-256と出典をモデルmanifestへ記録する。
未検証のハッシュ、Git LFSポインター、別世代のモデルを代用しない。
モデル実体は今回未提供であり、通常起動時にはダウンロードしない。

manifestはJSONではなく、1行1項目の `key=value` テキストである。
`model_filename=face_detection_yunet_2022mar.onnx`、
`source_commit=7e062e54cf5410c09b795ff71b4a255e58498c79`、
`sha256=` に実体の64桁のSHA-256を記録する。
`sha256sum "$PORTAL_MODEL"` の結果を、上記出典コミットから取得した実体であることと併せて確認する。
名前だけを変更した別モデルや、未検証の実体に同じ出典を記録しない。

実体・manifest・実測校正がそろったUbuntuでのみ、次を実行する。
`PORTAL_MODEL`、`PORTAL_MODEL_MANIFEST`、`PORTAL_CAMERA_CALIBRATION` は実在するローカルファイルの絶対パスへ設定する。

```bash
./scripts/run.sh --config artifacts/installation/screens.json --mode camera --device /dev/video0 --model "$PORTAL_MODEL" --model-manifest "$PORTAL_MODEL_MANIFEST" --camera-calibration "$PORTAL_CAMERA_CALIBRATION" --scene portal_showcase --frames 0 --serve --record artifacts/installation/eye.csv --output artifacts/installation/camera
```

取得Hz・推論Hz・採用推定Hz・入力の古さを分けて確認する。
横向き、短い遮蔽、長い喪失、復帰、別候補の出現を試し、突然別人へ切り替わらないことを確認する。
合成PnP試験と眼位置ログ再生だけでは、YuNetの精度や内蔵カメラの可視範囲は確定しない。

## 5. 記録再生と同条件の比較

カメラなしで再生形式を確認する場合は、合成入力で作ったログだと明記する。

```bash
./scripts/run.sh --config config/sample/l_two.json --mode demo --frames 120 --record artifacts/demo-eye.csv --output artifacts/demo-record
./scripts/run.sh --config config/sample/l_two.json --mode replay --replay artifacts/demo-eye.csv --frames 120 --seed 7 --output artifacts/demo-replay
```

現場で保存した `eye.csv` を使う場合も、眼位置ログは元カメラ画像の代用ではない。
同じ設定・seed・入力・フレーム数で `--no-temporal --no-spatial`、`--no-spatial`、既定の3条件を比較し、
JPEG化前のPFMと出力画像・工程ログを保存する。測定ごとに解像度やJPEG品質を同時変更しない。
固定眼位置の基準画像は次で作る。`pt_reference` ではポインターを動かさない。

```bash
./scripts/run.sh --config artifacts/installation/screens.json --mode mouse --render-mode pt_reference --scene portal_showcase --internal-scale 1 --spp 16 --frames 64 --seed 7 --output artifacts/installation/reference-1024spp
```

## 6. 終了・再接続・復旧

アプリは起動したターミナルのCtrl+C、または対象PIDへのSIGTERMで終了する。
ブラウザを閉じても他面の描画を停止させない。SSH転送は別プロセスなので、そのターミナルでもCtrl+Cで終了する。

```bash
kill -TERM "$PORTAL_PID"
```

アプリを同じ設定で再起動し、ブラウザの接続表示と新しいframe epochを確認する。
frameIdが小さく戻っても更新が再開すること、全画面を出入りしても古い画像を描かないことを確かめる。
面が削除された場合は該当URLが404となり、ほかの面は継続する。構成へ戻したら同じURLへ再接続する。
接続できない場合はUbuntu側の `/api/v1/status`、SSH転送、Mac側のローカルポートの順に確認する。
モデル未配置・カメラ使用中ではエラーを記録し、マウス／再生へ切り替えて描画の確認を続ける。
旧水槽 `aquarium_preview` はソース提供まで利用不可であり、代替シーンを保存済みと報告しない。

## 7. M6・M7の現場記録

次の測定は今回のクラウド作業では未実施。現場結果を `docs/validation-report.md` へ追記するか、
非公開の測定記録への参照を残す。実寸・カメラ設定を公開する必要はない。

| 項目 | 測定方法と必要な記録 |
|---|---|
| GPU・画質・生成率 | Intel GPUのrenderer名、面数、配信／内部寸法、spp、相互作用回数、seed、工程ごとのp50/p95/p99、PFM比較 |
| 2・3・4面の負荷 | 面あたり同寸法と合計内部画素を固定した条件を分け、圧縮・通信・メモリも記録 |
| 追跡 | カメラ形式・露光・実取得Hz、推論Hz、採用Hz、静止分散、既知位置誤差、顔回転時の奥行き変化 |
| 実寸・継ぎ目 | 全隣接辺を複数の眼位置から確認。画面枠と隙間を記録し、ベゼル区間は欠測として扱う |
| 面間時間差 | 両物理画面のframeIdと頭部を同時に外部撮影し、最も早い面と遅い面の差のp95を測る |
| motion-to-photon | 同じ外部動画で頭の動きから画面反応までを測る。動画fpsと時間分解能を記録 |
| 10分連続運転 | 実カメラ＋物理2面＋配信を同時に動かし、停止・クラッシュ・待機画像蓄積・復旧を確認 |

Ubuntuの単調時刻とMacの `performance.now()` を直接引き算しない。
30組/s、追跡30Hz、総遅延p95 100ms、面間時間差p95 33msは受入目標であり、未測定時は `not_run` とする。
現場試験の合格後に、検証した配置を明記して `installation_validated` を判定する。
