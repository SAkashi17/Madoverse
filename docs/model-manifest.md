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
