# 実機での基盤の確認（foundation_installation_validated）

SPEC 0.5節のゲート foundation_installation_validated の手順。静止の基準シーン foundation_lab を実際の画面に出し、
実寸・継ぎ目・追跡・公開・面間の表示時間差・動作から表示までの遅延・連続運転を確かめる（18.3節。動画と音は対象外）。
ソフトウェアの試験（`make madoverse-test`）はすでに合格している前提で、ここでは実機でしか測れないことだけを扱う。

## 1. 用意

| もの | 文書・コマンド |
|---|---|
| 実寸の画面設定 `local/screens/screens.json`（`calibration_status: calibrated`） | [screen-measurement.md](screen-measurement.md) |
| カメラの追跡用校正 `local/tracking.yml`（1台、`mono_pnp`） | [camera-calibration.md](camera-calibration.md) |
| 固定したYuNetモデル | `local/models/face_detection_yunet_2022mar.onnx`、`local/models/yunet.manifest`（`scripts/fetch-yunet.sh`） |
| 2面目の表示経路 | 表示ホストにつないだ外部モニター（プロファイル `foundation_l2_30_local`）、またはSSH転送したMac（`foundation_l2_30_mac`）。結果を混ぜない |
| 外部カメラ | 240fps以上のスロー撮影ができるスマートフォン等。両方の画面と頭が同時に写る位置に固定する |

## 2. 起動

```bash
./build/madoverse-window --run --screens local/screens/screens.json --mode camera \
  --cameras local/tracking.yml \
  --model local/models/face_detection_yunet_2022mar.onnx --model-manifest local/models/yunet.manifest \
  --serve --record local/run-$(date +%Y%m%d-%H%M)
```

- 起動時に `listening on http://127.0.0.1:8765/` と、使っているGPUが表示される。`Mesa Intel(R) Graphics (ARL)` であること（`llvmpipe` ならソフトウェア描画で、受入には使えない）。
- それぞれの画面のブラウザで `http://127.0.0.1:8765/view/A`、`/view/B` を開き、「全画面で開始」を押す。Macの場合は先にSSHで8765番を転送する。
- `--record` のディレクトリに、実投影眼のログ（`render-eye.csv`）と特徴点のログ（`landmarks.csv`）が書かれる。顔画像は保存しない。Git管理外の `local/` に置く。
- 停止はCtrl+C（SIGINT）。画面設定を変えたら `kill -HUP <pid>` で巡回の境目に読み直す。

## 3. 確かめること

| 項目 | やり方 | 受入値（SPEC 18.3） |
|---|---|---|
| 実寸と継ぎ目 | 基準眼位置（既定は面Aの中心の正面80cm）から片目で、各面の5cm目盛りを定規で、継ぎ目をまたぐ黄色い棒のつながりを見る | 既知格子・継ぎ目の位置誤差p95が3mm以内 |
| 新規有効眼観測 | 正面に座って60秒、`curl -s http://127.0.0.1:8765/api/v1/status` の `camera.accepted_hz` を読む | 平均28.5Hz以上 |
| 眼の絶対位置・静止の揺れ | 既知の位置（床の印・あご台）に頭を置き、`render-eye.csv` の生値を比べる | X/Y各5mm・Z 10mm以内、静止の標準偏差X/Y 2mm・Z 5mm以内 |
| 全面の生成と公開 | `curl -s http://127.0.0.1:8765/api/v1/metrics` の `publisher.published_hz_10s` と `publisher.publish_interval_ms_10s.p95` | 平均29.5組/s以上、間隔p95 36.7ms以下 |
| 面間の表示時間差 | 外部カメラで両方の画面の右上の組番号（赤い印の右に16個の白黒の四角、白が1、右端が最下位の桁）を同時に撮り、同じ撮影フレームに写る番号の差を数える | 最も早い面と遅い面の差のp95が33ms以内 |
| 動作から表示までの遅延 | 頭を素早く横へ動かす様子と画面を同時に撮り、頭の動き始めから画面の遠い柱が動き始めるまでのフレーム数を数える（撮影fpsの分解能を併記） | p95が100ms以内 |
| 観察範囲の外 | 範囲の外へ頭を出す | 全面で同じ眼位置を保持し、画面の右下に戻る案内が出る |
| 連続運転 | 30分。途中でブラウザの再読込、片方のブラウザの切断と再接続、画面設定の読み直し（SIGHUP）を行う | 停止・クラッシュ・メモリ増加・画像の滞留なし |

結果は `docs/madoverse/` に日付付きの記録として残し、撮影した動画の fps・項目ごとの pass／fail／not_run を書く。
目標に合わせて範囲・解像度・しきい値を変えた場合は、変更前の結果も残す（SPEC 18.4節の最後）。

## 4. 2026-10-20時点の事前計測（ブラウザなし、受入ではない）

表示ホストのIntel GPUで、ブラウザも物理画面も使わずに公開側だけを測った値。

| 構成 | 公開 | 公開間隔 p95／最大 | 巡回開始→公開 p50／p95 |
|---|---|---|---|
| 2面×960×640（`encoder_cpus: auto`＝省電力コア4〜11、符号化4スレッド） | 29.92組/s | 34.1／34.9 ms | 11.7／12.6 ms |
| 同上、`encoder_cpus: all` | 29.90組/s | 36.9／39.8 ms | 10.4／13.5 ms |
| 4面（A〜D）、`auto` | 29.91組/s | 36.9／39.0 ms | 19.4／22.5 ms |

カメラモードでは、取得・推論とも約29.2Hzで観測が眼位置の処理まで届くことを確かめた（その時は顔が写っておらず、採用は0件）。
顔検出込みの採用Hz、面間の表示時間差、動作から表示までの遅延、実寸の誤差は、上の手順で実機で測る。
