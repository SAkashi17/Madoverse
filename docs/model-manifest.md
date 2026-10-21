# YuNet の固定情報と検証状態

2026-10-15 のクラウドでは、上流の Git LFS ポインターとモデルフォルダーのライセンスを
取得した。**ONNX の実体は取得できておらず、実体のハッシュ照合・OpenCV 読込み・推論は未検証**。
これらは SPEC 14.5 における残るソフトウェア検証条件であり、クラウド検証全体を
`software_complete` とする根拠にはしない。

2026-10-19追記：Ubuntu通常端末から、固定取得スクリプトと`make model-test`の終了0が報告された。
保存先は`local/ubuntu-model.ouA6AkPj`。詳細ログ・実体はこのクラウドへ未転送。
[ubuntu-reported-results.md](ubuntu-reported-results.md) に、クラウドの未配置状態と区別して記録する。

| 項目 | 上流で確認した固定情報 |
|---|---|
| リポジトリ | `https://github.com/opencv/opencv_zoo` |
| コミット | `7e062e54cf5410c09b795ff71b4a255e58498c79` |
| パス | `models/face_detection_yunet/face_detection_yunet_2022mar.onnx` |
| 期待 SHA-256 | `50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7` |
| 期待サイズ | `345478` バイト |
| LFS ポインター自身の SHA-256 | `f7f0eec2e4eb57fd14a39b11582aaa1c543a4b9c59ebbc00ff6e6b7439898db5` |
| モデルフォルダーのライセンス | MIT、Copyright (c) 2020 Shiqi Yu |
| LICENSE 自身の SHA-256 | `c83b8120c50ccbd4c4f96edf53141bdd566ebb8f8e9227e415326aa1b1aba958` |

上記のモデル SHA-256 とサイズは、固定コミットの **LFS ポインターに記された期待値**。
クラウド上の ONNX 実体を測定した値ではない。

出典:

- ポインター: `https://raw.githubusercontent.com/opencv/opencv_zoo/7e062e54cf5410c09b795ff71b4a255e58498c79/models/face_detection_yunet/face_detection_yunet_2022mar.onnx`
- ライセンス: `https://raw.githubusercontent.com/opencv/opencv_zoo/7e062e54cf5410c09b795ff71b4a255e58498c79/models/face_detection_yunet/LICENSE`
- 実体の正規取得 URL: `https://github.com/opencv/opencv_zoo/raw/7e062e54cf5410c09b795ff71b4a255e58498c79/models/face_detection_yunet/face_detection_yunet_2022mar.onnx`

正規 URL のリダイレクト先への接続は、クラウドのプロキシで `CONNECT 403 Forbidden` となった。
通常の Git LFS batch API も `403 Resource not accessible by integration` を返した。
プロキシ、認証、許可ホストの迂回は行っていない。
ローカルにはポインターと LICENSE だけがあり、検証済みのモデル manifest は生成していない。

## 許可されたネットワークでの明示的な準備

```bash
scripts/fetch-yunet.sh
sha256sum local/models/face_detection_yunet_2022mar.onnx
make model-test
```

取得スクリプトは固定コミットの正規 URL だけを使い、ポインター、ライセンス、
実体の期待 SHA-256 とサイズを照合する。実体の照合に成功した場合だけ、
`local/models/yunet.manifest` を `key=value` 形式で生成する。
正しいファイルを配置済みならキャッシュを使う。通常起動からは呼ばれず、
カメラを開く処理もない。生成 manifest は以下の形式になる。

```text
model_filename=face_detection_yunet_2022mar.onnx
source_commit=7e062e54cf5410c09b795ff71b4a255e58498c79
sha256=50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7
size_bytes=345478
license=MIT
source_url=https://github.com/opencv/opencv_zoo/raw/7e062e54cf5410c09b795ff71b4a255e58498c79/models/face_detection_yunet/face_detection_yunet_2022mar.onnx
```

`tests/model_check.cpp` は OpenCV 4.6.0 の `FaceDetectorYN` で実体を読み込み、
黒一色の 320×320 BGR 合成画像に顔が検出されないことを確認する。
これは CPU 上の形式・実行互換性確認であり、本人の顔の精度、姿勢推定、
実カメラの取得周期、実環境の追跡品質の確認には代えない。
このクラウドには実体がないため、ここでの試験成功は記録しない。
Ubuntuでの終了0報告を実カメラ・本人の検出精度の受入に読み替えない。

## MiDaS v2.1 small（取込の奥行き推定、M6）

| 項目 | 値 |
|---|---|
| 取得元 | `https://github.com/isl-org/MiDaS/releases/download/v2_1/model-small.onnx`（タグ `v2_1`、コミット `94afff70fe0873c3af70355e5388e4d482bfc807`） |
| 保存先 | `local/models/midas_v21_small.onnx`（Git管理外） |
| SHA-256 | `2d8c6cb8f415229daf1eb041024208e2608c9f98e17c81cc7c6ecb449c56fd58` |
| サイズ | 66764249 バイト |
| ライセンス | MIT（`https://raw.githubusercontent.com/isl-org/MiDaS/94afff70fe0873c3af70355e5388e4d482bfc807/LICENSE`、SHA-256 `99ec0b9f9bcc9234b649787b8f03b07dbece95764b7879e1e72fb76cb0f96876`） |
| 入出力 | 入力 256×256 RGB、平均 (0.485, 0.456, 0.406)、標準偏差 (0.229, 0.224, 0.225)。出力 256×256 の相対逆深度（大きいほど近い。スケール・シフト不定） |
| 実行 | OpenCV 4.6.0 DNN、CPU。このホスト（Arrow Lake-U）で1枚約0.12秒 |
| 検証 | 2026-10-20、このUbuntuホストで `scripts/fetch-depth-model.sh` を実行しハッシュ一致。`local/models/midas.manifest` に記録 |

## 領域分割 ADE20K MobileNetV2dilated + C1（取込の動きの付与、M9）

| 項目 | 値 |
|---|---|
| 取得元 | `http://sceneparsing.csail.mit.edu/model/pytorch/ade20k-mobilenetv2dilated-c1_deepsup/encoder_epoch_20.pth`（SHA-256 `f9271676aee82c928746d7454dfa93d51fcf51c9ac169e3c61999fa545aee6d7`、7583995バイト）と `decoder_epoch_20.pth`（SHA-256 `23acb59ae788d6987927013167e3253068dfcc4505dfee379e77304a0f985c29`、1486984バイト）。HTTPのため、固定したハッシュで正しさを確かめる |
| 変換 | `scripts/convert-segmentation-model.py`（標準ライブラリのみ。旧形式のPyTorchファイルを、OrderedDictとテンソルの組立て以外を拒む制限付きのunpicklerで読む。BatchNormを畳み込みに畳み込み、Conv・Clip・Relu・Addだけのopset 10のONNXを書く） |
| 保存先 | `local/models/ade20k_mobilenetv2dilated_c1.onnx`（Git管理外）、元の重み・ライセンス・クラス表は `local/models/segmentation/` |
| SHA-256 | `6e6129146d25fae381bec06f8d66a68a971fb6d0a0f6efc13cbcc5aae468427d`（変換は決定的。取得スクリプトが変換結果をこの値と照合する） |
| サイズ | 8175053 バイト |
| ライセンス | 重み・コード BSD-3-Clause（`https://raw.githubusercontent.com/CSAILVision/semantic-segmentation-pytorch/8f27c9b97d2ca7c6e05333d5766d144bf7d8c31b/LICENSE`、SHA-256 `c745c9e08731a11492360b4c7a9f6737f570c55167a6af3cd5978da4acc480f0`）。学習データ ADE20K は非営利の研究・教育目的のみ（個人利用に限り採用、配布前に差し替え。[dependencies.md](dependencies.md)） |
| クラス表 | ADE20Kの150クラス（`object150_info.csv`、SHA-256 `62a130b2db22741a03a296418106dd1cd1242f9d27a76677436e77fbba5336bd`） |
| 入出力 | 入力 RGB、短辺384px（8の倍数）、平均 (0.485, 0.456, 0.406)、標準偏差 (0.229, 0.224, 0.225)。出力 150クラスのロジット（1/8解像度）。softmaxと拡大は呼び出し側 |
| 実行 | OpenCV 4.6.0 DNN、CPU。このホストで 552×384 が約0.11秒 |
| 検証 | 2026-10-21、このUbuntuホストで `scripts/fetch-segmentation-model.sh` を実行し全ハッシュ一致。リポジトリの例の屋外画像（`teaser/ADE_val_00000278.png` の左3分の1）で、面積の上位が建物29%・道路25%・空23%・車6%・看板5%・草5%で、配置も正解の図と一致することを目で確かめた（変換の確認。精度の評価ではない） |

取得は明示的なコマンドだけで行う（`scripts/fetch-depth-model.sh`）。`madoverse-import reconstruct` は読み込む前にSHA-256を確かめ、
一致しなければ使わない。試験は合成の深度（モック）で動き、モデルがなければ実モデルの試験だけを not_run にする。
