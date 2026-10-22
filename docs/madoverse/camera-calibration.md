# カメラの校正と cameras.json（1台・2台）

SPEC 9.2節の手順1・3〜7と10.2節。校正値・画像は個人の設置情報なので、すべてGit管理外の `local/` に置く。
どの手順もカメラを開くのは明示的な撮影コマンドだけで、校正の計算は画像ファイルだけを読む。

## 1. 1台（既定、`mono_pnp`）

1台の校正は既存の手順をそのまま使う。

| 手順 | 文書 | 出力 |
|---|---|---|
| ボード画像の撮影と内部校正 | [CALIBRATION_START.md](../CALIBRATION_START.md)、[calibration.md](../calibration.md) の1 | `local/camera.yml`（K、歪み） |
| 世界座標Wでの外部校正（ボードを既知の姿勢に置く。治具がなければ手測定の近似） | [calibration.md](../calibration.md) の2、[APPROXIMATE_CAMERA_CHECK.md](../APPROXIMATE_CAMERA_CHECK.md) | `local/extrinsics.yml`（`T_W_C`） |
| 本人の顔スケール | [calibration.md](../calibration.md) の3 | `local/viewer.yml` |
| 結合 | [calibration.md](../calibration.md) の4（`portal-calibrate combine`） | `local/tracking.yml` |

内部校正は、追跡時と同じ解像度・クロップ・フォーカスで行う（このPCの記録は1280×720）。
Wは画面設定（[screen-measurement.md](screen-measurement.md)）と同じ、面Aの有効画像の中心が原点の座標である。

`cameras.json` は次の形にする（`config/sample/madoverse/cameras-mono.json` が実行可能な例）。

```json
{
  "schema_version": 1,
  "mode": "mono_pnp",
  "primary": "cam_primary",
  "cameras": [
    {"id": "cam_primary", "device": "/dev/video0", "tracking_calibration": "tracking.yml",
     "width_px": 1280, "height_px": 720, "fps": 30, "enabled": true}
  ]
}
```

各カメラには取得条件も書ける（M7、SPEC 10.4。省略時の既定：`pixel_format` auto、`exposure` unchanged、`keep_frame_rate` true、
`detect_interval` 3、`warm_start_pose` true、`decode_scale` 1）。`decode_scale` を2以上にしたときは、追跡の校正を復号後の大きさ（`width_px`／n × `height_px`／n）で作る（M12）。意味と調整の手順は [viewpoint-tuning.md](viewpoint-tuning.md) の3・4章。

```json
    {"id": "cam_primary", "device": "/dev/video0", "tracking_calibration": "tracking.yml",
     "width_px": 1280, "height_px": 720, "fps": 30, "enabled": true,
     "pixel_format": "MJPG", "exposure": "manual", "exposure_absolute": 156, "keep_frame_rate": true, "detect_interval": 3}
```

普段の視聴距離 `eye_z_ref_m`（SPEC 10.6、奥行き軸のモードで使う）は `./build/madoverse-calibrate viewer --output local/viewer.json --eye-z-ref-m 0.8`
で書き、Windowに `--viewer local/viewer.json` で渡す（面Aの平面から普段の席の両眼の中点までの距離をメジャーで測る）。
同じ `viewer.json` に、カメラ構成ごとの追跡可能範囲（SPEC 10.5）を `madoverse-calibrate tracking-range` で書く
（手順は [viewpoint-tuning.md](viewpoint-tuning.md) の5章）。どちらのコマンドも、もう一方の値は残す。

相対パスは `cameras.json` の置き場所から解決する。`cameras.json` を作らずに `local/tracking.yml` だけを渡しても、
`cam_primary` の `mono_pnp` として同じ意味で読む（旧1台設定の移行、T28）。単眼では2台目やステレオ校正のファイルを要求しない。

## 2. 2台（選択、`stereo_landmarks`）

2台にするのは、同じ条件で単眼と比べて精度が上がると確かめられた場合だけとする（SPEC 10.2節の最後）。
このPCでは `/dev/video0`・`/dev/video1` が内蔵カメラ、`/dev/video2`・`/dev/video3` がもう1つの内蔵デバイス
（名前は "Integrated I..."、赤外線カメラと見られる）として報告されるが、2台目として顔追跡に使えるかは確かめていない。

### 2.1 用意

1. 2台を、互いに動かないよう固定する（テープではなく台やクランプ）。置き直したら2.3以降をやり直す。
2. それぞれのカメラで、1台の手順の内部校正・顔スケール・結合を行う（`local/tracking-primary.yml`、`local/tracking-secondary.yml`）。
   外部校正（`T_W_C`）が必要なのは左（primary）だけ。右の `T_W_Cright` はステレオ校正から計算し、別に測った値とは混ぜない。
3. 印刷したチェッカーボードを、平らな板に貼って台に立てる。2台は同期して撮れないため、ボードは撮影中に動かしてはいけない。

### 2.2 画像の組を撮る

ボードの姿勢（距離・傾き・位置）を変えながら、両方のカメラにボード全体が写る位置で10〜15組撮る（最低6組）。
1つの姿勢ごとに、ボードを止めたまま2台を順に撮る。

```bash
mkdir -p local/stereo
bash scripts/capture-board.sh --snapshot --device /dev/video0 --width 1280 --height 720 --fps 30 --timeout-s 10 --output local/stereo/pose01-left
bash scripts/capture-board.sh --snapshot --device /dev/video2 --width 1280 --height 720 --fps 30 --timeout-s 10 --output local/stereo/pose01-right
```

`--output` は毎回新しいディレクトリにする。各ディレクトリの `frame.png` が1枚の画像になる。

### 2.3 ステレオ校正

```bash
build/madoverse-calibrate stereo \
  --left local/tracking-primary.yml --right local/tracking-secondary.yml \
  --left-id cam_primary --right-id cam_secondary \
  --cols 9 --rows 6 --square-m 0.020 \
  --pairs local/stereo/pose01-left/frame.png local/stereo/pose01-right/frame.png \
          local/stereo/pose02-left/frame.png local/stereo/pose02-right/frame.png ... \
  --output local/stereo.json
```

- 両方のカメラの内部校正は固定し（`CALIB_FIX_INTRINSIC`）、右カメラから見た左カメラの位置 `p_Cright = R·p_Cleft + t` だけを求める。
- ボードが片方で見つからない組は理由を出して飛ばす。使える組が6組未満、またはRMSが `--max-rms-px`（既定1.0px）を超えたら失敗とし、前の出力を残す。
  RMSが大きい場合は、2台でボードの角の順序が逆に検出されたか、撮影中にボードが動いたことが多い。
- 出力には両カメラの内部校正のハッシュが入る。後で片方の内部校正を変えると、ステレオ校正の読込みが拒否される（取り直しが必要）。
- 出力された基線（`baseline_m`）を、2台のレンズ中心の間をメジャーで測った値と比べる。5mm以上違えば撮り直す。

### 2.4 cameras.json

```json
{
  "schema_version": 1,
  "mode": "stereo_landmarks",
  "primary": "cam_primary",
  "secondary": "cam_secondary",
  "stereo_calibration": "stereo.json",
  "mono_fallback": true,
  "pairing": {"max_queue": 3, "max_age_ms": 100, "max_wait_ms": 5, "max_time_difference_ms": 20, "interpolate": false},
  "cameras": [
    {"id": "cam_primary", "device": "/dev/video0", "tracking_calibration": "tracking-primary.yml",
     "width_px": 1280, "height_px": 720, "fps": 30, "enabled": true},
    {"id": "cam_secondary", "device": "/dev/video2", "tracking_calibration": "tracking-secondary.yml",
     "width_px": 1280, "height_px": 720, "fps": 30, "enabled": true}
  ]
}
```

有効にできるカメラは2台まで。ペアの待ちの規則と初期値の意味はSPEC 10.2節を参照する。
`mono_fallback: false` にすると、ステレオが成立しないあいだは単眼に退避せず、保持（holding）から待機（waiting）へ進む。

### 2.5 確かめること

ソフトウェアの経路は合成入力の試験（T10〜T12、`make madoverse-test`）で確認済み。実機では次を、単眼と2台で同じ条件で比べ、
悪化した結果も残す（SPEC 10.2節）：既知位置との絶対位置誤差、静止時の揺れ、顔を回したときのzの変動、追跡できる範囲、総遅延。
この比較はまだ行っていない（2台目のカメラが未用意）。
