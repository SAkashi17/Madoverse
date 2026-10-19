# Ubuntu実機・初回検証の引き継ぎ

作成日：2026年10月15日。README、検証報告、Makefile、実際のCLI・HTTP・校正コードを照合した手順。
**初版作成時点ではUbuntu／Mac実機で未実施**。クラウドで確認した箇所を個別に記し、現場での成功へ読み替えない。
初回はモデル・カメラなしで1面、次に2面を表示する。旧2面水槽は未提供のため対象外。

10月19日追記：初版作成後に共有されたUbuntu通常端末の結果は
[ubuntu-reported-results.md](ubuntu-reported-results.md) に記録した。
Mac通信が使えない間の作品表示・GPU生成性能測定は
[UBUNTU_LOCAL_VALIDATION.md](UBUNTU_LOCAL_VALIDATION.md) を参照。

## 1. 引き継ぐブランチ・コミット

| 項目 | 固定情報 |
|---|---|
| 実装を含むブランチ | `work` |
| 実装コミット | `b7505836fff70f01dcc4852e5f24e3670818237a` |
| 件名 | `Implement N-surface portal renderer and software validation` |
| この引き継ぎ文書 | 上記実装コミットの後続コミット。`git log -1 --format='%H' -- docs/UBUNTU_HANDOFF.md` で確認 |
| リモート反映 | この作業ではpushしない。リモートに同じブランチが存在するとは仮定しない |

引き継ぎ成果物 `ubuntu-handoff.bundle` は、`work` と履歴を含むGit bundle。
Ubuntuへこのファイルをコピーし、ファイルがあるディレクトリから次を実行する。
これはモデル、`local/`、`build/`、過去のクラウド生成物を含まない。
Git未導入の場合は、先にUbuntuで次を実行する（Ubuntu上では未検証）。

```bash
sudo apt-get update
sudo apt-get install -y git
```

```bash
git clone --branch work ./ubuntu-handoff.bundle portal-path-tracing
cd portal-path-tracing
git branch --show-current
git merge-base --is-ancestor b7505836fff70f01dcc4852e5f24e3670818237a HEAD
git log -1 --oneline
```

以降はこのチェックアウトのルート、UbuntuのBashで実行する。
既存の別チェックアウトにクラウドの `local/` や `build/` を上書きコピーしない。

## 2. 依存導入とビルド

基準：**Ubuntu 24.04 amd64、C++17、OpenCVのヘッダー／実行時とも4.6.0、EGL、OpenGL 3.3 Core**。
以下のAPT手順はUbuntuでは未実施。導入一覧は `scripts/setup-cloud.sh` のシステム導入経路と同じ。
GLEW／GLUTは旧試作の `reference-build` 用で、新本体の描画には使わない。

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential make pkg-config python3 ca-certificates curl git \
  libopencv-dev libegl-dev libgl-dev libegl-mesa0 libgl1-mesa-dri libglx-mesa0 \
  freeglut3-dev libglew-dev
pkg-config --modversion opencv4 egl gl
make -j2 all
make doctor
make verify
```

OpenCV出力は `4.6.0` が必要。`make doctor` は実コンパイル・実行で実行時版とJPEG圧縮も検査する。
別版を4.6.0の代わりに合格と扱わない。Nodeを使った模擬ブラウザ試験も実行する場合は、
`sudo apt-get install -y nodejs` でNodeを用意してから `make stream-test` を実行する。
Nodeなしの場合は試験レポートの該当項目がskipになるため記録する。

APTのOpenCVが4.6.0でない場合の**代替手順**は次。ローカル固定依存はDebianクラウドで確認済み、
Ubuntu上の互換性は未検証。コンパイラー等は別途必要で、スクリプトがコンパイラーまで導入するわけではない。

```bash
sudo apt-get install -y --no-install-recommends \
  build-essential make pkg-config python3 ca-certificates curl git dpkg
bash scripts/bootstrap-local.sh
source local/env.sh
make -j2 all
make doctor
make verify
```

この方式はamd64限定で、`local/` 内へ版・ハッシュ固定のパッケージを展開する。
`scripts/run.sh` とMakeは `local/env.sh` があればローカル依存を優先する。
`build/portal-calibrate` を直接実行するシェルでも、上記の `source local/env.sh` が必要。

`bash scripts/setup-cloud.sh` も実在する一括入口だが、Ubuntu 24.04でも通常のパスワード入力が必要なsudoでは
ローカル方式へ進む。システム方式を明確に選ぶ初回は、上記APTコマンドを使う。
`make verify` はモデル・実カメラ・ブラウザを使わず、EGL試験は明示的にソフトウェア描画を選ぶ。
これをIntel GPU確認に使わない。実機起動には `LIBGL_ALWAYS_SOFTWARE=1` を付けない。

## 3. カメラなし・1面を起動する

```bash
mkdir -p local/ubuntu-first
./scripts/run.sh --help
./scripts/run.sh --config config/sample/one_screen.json --check-config
./scripts/run.sh --config config/sample/one_screen.json \
  --mode mouse --scene calibration_grid --render-mode preview \
  --output-width 320 --internal-scale .5 --frames 0 \
  --serve --port 8080 --output local/ubuntu-first/one
```

最後のコマンドは前景で動き続ける。Ubuntuのブラウザで
**`http://127.0.0.1:8080/view/A`** を開き、「開始・全画面」を押す。
「マウス入力」を有効にすると眼位置が変わる。格子、色付きの棒、窓枠の上下左右を確認する。
サンプル寸法での表示なので、実寸・継ぎ目の合格には使わない。

別のUbuntuターミナルで、同じチェックアウトのルートから稼働中の情報を保存する。

```bash
curl --fail --silent --show-error http://127.0.0.1:8080/api/v1/status -o local/ubuntu-first/one/status-live.json
curl --fail --silent --show-error http://127.0.0.1:8080/api/v1/surfaces -o local/ubuntu-first/one/surfaces-live.json
curl --fail --silent --show-error http://127.0.0.1:8080/api/v1/metrics -o local/ubuntu-first/one/http-metrics-live.json
```

`status-live.json` の `renderer.renderer`／`vendor`／`software_renderer` と、
`surface_visibility` のAの `renderable`／`reason` を確認する。
Intel GPU名が確認できずllvmpipeなら、表示機能の結果とGPU選択の未達を分けて記録する。
`--check-config` の成功だけでは、眼が面の表側にあって描画されることまでは保証しない。

起動ターミナルでCtrl+Cを押し、終了直後の `echo $?` が0であることを確認する。
`metrics.json`、`A.png`、`A.pfm` が `local/ubuntu-first/one/` に保存される。

## 4. カメラなし・2面を起動し、Macへ表示する

1面プロセスを停止してからUbuntuで起動する。同じ8080番を複数プロセスで使用しない。

```bash
./scripts/run.sh --config config/sample/l_two.json --check-config
./scripts/run.sh --config config/sample/l_two.json \
  --mode mouse --scene calibration_grid --render-mode preview \
  --output-width 320 --internal-scale .5 --frames 0 \
  --serve --port 8080 --output local/ubuntu-first/two
```

Ubuntu側は `http://127.0.0.1:8080/view/A`。
サーバーは**127.0.0.1固定**で、`--host`／`--bind` は存在しない。
MacからUbuntuのLANアドレスの8080番へ直接アクセスする構成ではない。

通信の前提は、Macから到達できるUbuntuのSSH接続先・アカウント、SSH認証、SSHポートへの許可、
SSHサーバー側のローカルTCP転送許可。通常はTCP 22だが、実環境のポートを確認する。
UbuntuにSSHサーバーがない場合のみ、管理者が次を実行する。**この導入・設定とSSH通信は未検証**。

```bash
sudo apt-get install -y openssh-server
sudo systemctl start ssh
sudo systemctl status ssh
```

SSHの転送を許可するサーバー設定（`AllowTcpForwarding`、`PermitOpen` 等）とファイアウォールは
現場ポリシーに従って確認する。アプリの8080番をLANへ公開する設定は不要。

MacのBashで、実際のSSHユーザーとホストを入力して転送を開始する。過去のIPや認証情報は流用しない。

```bash
bash
read -r -p 'Ubuntu SSH user: ' PORTAL_SSH_USER
read -r -p 'Ubuntu SSH host: ' PORTAL_SSH_HOST
ssh -o ExitOnForwardFailure=yes -N \
  -L 127.0.0.1:8080:127.0.0.1:8080 "${PORTAL_SSH_USER}@${PORTAL_SSH_HOST}"
```

Macのブラウザで **`http://127.0.0.1:8080/view/B`** を開く。Ubuntu側・Mac側とも「開始・全画面」を押す。
Macの8080番が使用中なら、SSHコマンドの転送を
`-L 127.0.0.1:18080:127.0.0.1:8080` にし、Macだけ
**`http://127.0.0.1:18080/view/B`** を開く。SSHが22番以外なら実ポートを `ssh -p` へ指定する。
端末は校正する実画面の配置に置く。2ページが出ることとL字実寸表示が成立することは別判定。

## 5. 実寸入力と継ぎ目の確認

実寸値はまだない。自動測定・画面配置GUIは実装されていない。
JSONを保存して実測値へ手編集する。初回の320px上書きは外し、設定中の出力寸法で確認する。

```bash
./scripts/run.sh --config config/sample/l_two.json --check-config \
  --save-config local/ubuntu-first/screens.json
```

`local/ubuntu-first/screens.json` をテキストエディターで編集する。

| フィールド | 入力する実測情報 |
|---|---|
| `world_anchor` | 校正セッションの固定基準。Aの削除・並び替えで座標原点を動かさない |
| `surfaces[].id` | 同じ物理表示面に固定するID。A/Bの役割を途中で交換しない |
| `bottom_left_m` / `bottom_right_m` / `top_left_m` | 有効画像長方形の左下／右下／左上を世界Wのmで入力 |
| `output_width_px` / `output_height_px` | 配信画像の寸法。有効画像の物理的な縦横比と一致させる |
| `reference_eye_world_m` | 実際に観察する眼中点の基準位置[m] |
| `min_eye_distance_m` | 面からの最小眼距離。初期値0.05mは設定値で、実測値ではない |
| `adjacency` | 面IDと辺名、端点順序の `reverse`、測った有効領域間の `sample_gap_m` |
| `calibration_status` | 未入力は `sample`、手測定近似は `approximate`。測定・表示確認後にだけ `calibrated` |

WはAの**有効画像領域中心**を原点、右+X、上+Y、観察者側+Zの右手系。
ベゼルや黒帯の外側を3隅に入れない。隙間は両面の3隅の座標へ反映する。
`sample_gap_m` は記録用で、入力しただけで面を移動・継ぎ目を自動補正する機能はない。

```bash
./scripts/run.sh --config local/ubuntu-first/screens.json --check-config
./scripts/run.sh --config local/ubuntu-first/screens.json \
  --mode mouse --scene calibration_grid --render-mode preview \
  --frames 0 --serve --port 8080 --output local/ubuntu-first/calibrated-grid
```

この起動前に2面サンプルのプロセスを止める。設定の再読込は `SIGHUP` に対応するが、
初回は停止・検証・再起動の順でよい。校正値を保存したファイルを上書きしてサンプルへ戻さない。

継ぎ目は次の順に確認し、眼位置、両画面の写真、ずれの観測結果を保存する。

1. 各ページの「表示領域」に出るCSS長方形、Canvas画素、配信画素、DPRを記録する。
   余白・ノッチ・黒帯を除いた、画像が実際に描かれる長方形を物理的に測る。引き伸ばし・切り抜きをしない。
2. 観察者の眼中点を設定した `reference_eye_world_m` に置き、A/Bの上下左右・窓枠を確認する。
3. 共通世界の0.1m格子と赤の横棒・緑の縦棒・青の奥行き棒を確認する。
   ベゼルに隠れる区間は欠測として、登録した各隣接辺をまたいで線の向き・奥行き・太さがつながるかを記録する。
4. 左右・前後の別の**実測眼位置**でも `reference_eye_world_m` を更新して再起動し、その位置から確認する。
   マウスモードでは頭だけ動かしても描画眼位置は変わらない。
   ポインターで変えられるのは基準からX±0.12m・Y±0.08m、Z固定なので、前後試験はJSONの眼位置を変える。
5. `status` の両面が描画可能で、PNG/ブラウザの色・上下が正しく、格子・棒の不連続が許容できるかを判定する。
   T01の0.5pxは数学試験の基準であり、物理的な継ぎ目誤差の合格値として流用しない。

実機の継ぎ目許容誤差は現場で決め、未定なら判定は保留。
表示領域変更後は実寸を再確認する。現在の `viewport_requires_calibration` はプロセス内のラッチで、
確認済みに戻すCLI/APIはない。UIの「校正済み」表示を合格条件にせず、実測記録で判断する。

カメラ内部／外部校正と本人スケールは [calibration.md](calibration.md) の実在する
`build/portal-calibrate intrinsics`／`extrinsics`／`template`／`combine` を使う。
これは保存済み画像のツールで、撮影はしない。実機の画像・寸法を用いた工程は未検証。

## 6. YuNetの正確な取得と検査

| 項目 | 固定値 |
|---|---|
| 対応するOpenCV | ヘッダー／実行時 **4.6.0**、`FaceDetectorYN`、2022marモデル。2023marへ自動更新しない |
| 上流 | `opencv/opencv_zoo`、コミット `7e062e54cf5410c09b795ff71b4a255e58498c79` |
| パス | `models/face_detection_yunet/face_detection_yunet_2022mar.onnx` |
| 実体取得URL | https://github.com/opencv/opencv_zoo/raw/7e062e54cf5410c09b795ff71b4a255e58498c79/models/face_detection_yunet/face_detection_yunet_2022mar.onnx |
| 配置先 | `local/models/face_detection_yunet_2022mar.onnx` |
| 成功時のmanifest | `local/models/yunet.manifest` |
| 期待サイズ | **345478バイト** |
| 期待SHA-256 | `50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7` |
| ライセンス | モデルフォルダーのMIT、Shiqi Yu。取得時に `local/models/YUNET_LICENSE` を保存 |

このサイズ・ハッシュは固定コミットのLFSポインター由来の期待値。
クラウドではリダイレクト先がポリシーで拒否され、**実体未取得・未検証**。
`raw.githubusercontent.com` の同じパスはLFSポインターであり、ONNX実体として使わない。

許可されたネットワークのUbuntuで明示的に一度だけ実行する。通常起動からは呼ばれない。

```bash
bash scripts/fetch-yunet.sh
wc -c local/models/face_detection_yunet_2022mar.onnx
sha256sum local/models/face_detection_yunet_2022mar.onnx
printf '%s  %s\n' \
  '50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7' \
  'local/models/face_detection_yunet_2022mar.onnx' | sha256sum --check
make model-test
```

スクリプトはポインター、ライセンス、実体のハッシュ・サイズを検査し、成功時だけmanifestを生成する。
`make model-test` は実体ハッシュ、OpenCV4.6.0でのCPUロード、黒一色320×320画像の顔検出0件を検査する。
カメラは開かない。これは互換性確認であり、本人の検出精度・PnP・横向き追跡の合格ではない。
`make verify` には含まれず、現在のモデルなし状態では明示的に失敗する。
取得・サイズ・ハッシュ・モデル試験の出力を `local/ubuntu-first/` 配下へ保存する。
詳しい出典と未検証理由は [model-manifest.md](model-manifest.md) を参照。

## 7. 採取するログと合否

実測値、本人画像、追跡ログはGit除外対象の `local/` に置く。公開コミットへ入れない。
各試験を別の出力ディレクトリにし、再起動で以前のログを上書きしない。

```bash
git rev-parse HEAD > local/ubuntu-first/checkout.txt
git status --short > local/ubuntu-first/worktree.txt
uname -a > local/ubuntu-first/kernel.txt
cat /etc/os-release > local/ubuntu-first/os-release.txt
pkg-config --modversion opencv4 egl gl > local/ubuntu-first/dependency-versions.txt
```

ローカル依存方式の `pkg-config` は、先に `source local/env.sh` を実行したシェルで採る。
Ubuntu・Mac機種、ディスプレイ解像度とリフレッシュ、接続方式、SSH経路、ブラウザ名・版・倍率、
実寸・眼位置・校正方法、完全な起動コマンド、観察結果は別の現場記録へ記載する。
カメラ時にはデバイス・要求解像度/FPS・画素形式・露光設定・照明条件も別記する。アプリが全部自動保存するわけではない。

| 採取物 | 実際の保存・取得方法 |
|---|---|
| 環境・GL名 | 各 `--output` 内の `environment.json`。診断用 `artifacts/environment.json` と区別 |
| 使用眼・面・時刻 | 各出力の `cycles.jsonl`。同じ `frame_id` の両面が眼番号・眼座標・シーン時刻・開始nsを共有するか確認 |
| 最終GPU/圧縮指標 | 正常終了時の `metrics.json`。GPU各パス/CPU submit、JPEG等の有界窓の平均・分位点・最大 |
| 最新画像 | 正常終了時の `A.png`/`B.png` とlinear HDR `A.pfm`/`B.pfm`。無効で一度も描けなかった面は生成されない |
| 稼働中状態・配信 | `GET /api/v1/status`、`/api/v1/surfaces`、`/api/v1/metrics` をcurlで保存。HTTP全体の指標は終了後のmetricsだけでは残らない |
| 表示領域・デコード | ブラウザの「表示領域」「計測表示」のスクリーンショット/現場記録。ブラウザJSONログの保存機能はない |
| 生/平滑化眼位置 | `--record local/ubuntu-first/eyes.csv`。カメラ時は推論観測、demoは合成値、mouseは眼番号が変わった時のみ |
| 総遅延・両面時間差 | 頭と両画面のframeIdを同時に写した外部動画。撮影fpsと時間分解能、判定方法を保存 |

2面実行中のAPI採取コマンドは次。停止前に実行する。

```bash
curl --fail --silent --show-error http://127.0.0.1:8080/api/v1/status -o local/ubuntu-first/two/status-live.json
curl --fail --silent --show-error http://127.0.0.1:8080/api/v1/surfaces -o local/ubuntu-first/two/surfaces-live.json
curl --fail --silent --show-error http://127.0.0.1:8080/api/v1/metrics -o local/ubuntu-first/two/http-metrics-live.json
```

`input_age_ns` はカメラ時の稼働中statusで確認し、mouse試験にカメラ取得率があるとは扱わない。
正常終了はCtrl+Cまたは対象PIDへの `kill -TERM`。SIGKILLやクラッシュでは最終metrics/画像が欠け得る。
生成ログのscope文字列は実機起動でもソフトウェア用のままなので、実機条件を現場記録へ明記する。

### 初回の機能確認

- ビルド・doctor・verifyが成功する。Nodeなしのskip、実モデル試験の未達は個別に残す。
- 1面、次に2面がID通り更新し、両面の `surface_visibility` が描画可能。
- 実機GPU名を記録し、`software_renderer: false` を確認する。llvmpipeはIntel GPU選択の未達。
- 共通フレームで眼・時刻が一致し、`nonfinite_diagnostic_values` が0。
- 接続断・再接続・全画面の出入りで復旧する。片面の停止で他面の生成を止めない。
- 正常終了コード0で、期待するログ・画像が残る。実寸を入れた試験は継ぎ目の写真と現場判定も残る。

これらの成功は**初回機能確認**の合格。previewの成功をパストレーサの30Hz受入にはしない。

### 後続の実機受入（すべて今回未実施）

校正後の性能計測入口は実在する次のコマンド。2面、設定の配信幅960px、内部scale0.5、1spp、
5相互作用の静的showcaseを基準とする。`screens.json` の出力幅を960pxと正しい縦横比へそろえてから使う。

```bash
./scripts/run.sh --config local/ubuntu-first/screens.json \
  --mode mouse --scene portal_showcase --render-mode pt_realtime \
  --internal-scale .5 --spp 1 --seed 7 --frames 300 --benchmark \
  --output local/ubuntu-first/showcase-benchmark
```

`--benchmark` は30Hzへの待機を外す。持続生成率は `cycles.jsonl` の巡回開始時刻から求め、
最終画像保存も含む `elapsed_s` だけを描画FPSと呼ばない。JPEG公開率を物理リフレッシュレートと呼ばない。

| 後続の目標 | 合否の扱い |
|---|---|
| 2面生成30組/s、約33.3ms予算 | 上記条件・Intel GPUで生成率と工程分位点を実測。未達は数値を残す |
| 新規採用追跡30Hz | 実カメラの取得/推論/採用Hzを別々に実測。30fps描画だけで追跡合格にしない |
| 総遅延p95≤100ms | 頭と画面の外部動画で計測。Ubuntu単調時刻とMac時計を直接引かない |
| 面間時間差p95≤33ms | 両物理画面を同時撮影し、frameIdの表示差を計測 |
| 位置・横向き・継ぎ目 | 静止分散、既知位置の誤差、顔回転時の奥行き変動を分ける。数値許容値未確定なら保留 |
| 10分安定動作 | 実カメラ＋物理2面＋配信を同時使用。停止・クラッシュ・待機画像蓄積がない |
| 待機上限 | 面別pending≤1、CPU/JPEG量が公開上限内、GPU先行≤設定値（既定2）。上書き・ドロップ自体は即失敗としない |

モデル・実測追跡校正を用意した後のカメラ起動は [installation.md](installation.md)／[tracking.md](tracking.md) を参照。
上記を満たすまで `installation_validated` としない。今回のクラウド結果と未達の正本は
[validation-report.md](validation-report.md)。

## この引き継ぎ準備での確認

- `scripts/run.sh --help`、環境読込み後の `build/portal-calibrate --help` を実行してCLIを照合。
- 文中のBashコードの構文、ローカル文書リンクを検査。
- §3/§4の1面・2面コマンドを、このクラウドだけ `LIBGL_ALWAYS_SOFTWARE=1` を与えて再実行。
  ページ・API・JPEG取得、SIGINT後の終了コード0、ログ・PNG/PFMの保存を確認。
  結果は作業環境の `artifacts/handoff-check/`。Ubuntu上のGPU・ブラウザ検証ではない。
- Ubuntu APT導入、Macブラウザ、SSH、実寸入力、実体モデル、実カメラと実機合否は未検証。
