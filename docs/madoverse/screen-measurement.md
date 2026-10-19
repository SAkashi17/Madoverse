# 画面の実寸の入れ方（screens.json）

SPEC 9.2節の手順2。画面の「有効画像領域」（実際に光る画素の範囲。ベゼル・外枠は含めない）を測り、
世界座標W（面Aの中心が原点、右+X、上+Y、観察者側+Z、単位m）での3隅として `screens.json` に入れる。
測った値は個人の設置情報なので、Git管理外の `local/` に置く。

## 1. 測るもの

用意するもの：mm目盛りの定規かメジャー。L字なら直角定規（または角度を測れるもの）。

| 記号 | 測るもの | 単位 |
|---|---|---|
| W, H | 各画面の有効画像の幅・高さ（光っている部分の端から端） | mm |
| PX_W, PX_H | その画面の表示解像度（Ubuntuなら「設定」→「ディスプレイ」） | px |
| GAP | 正面Aの有効画像の右端（左なら左端）から、横の画面の有効画像の近い側の縁までの、Aの面に沿った距離 | mm |
| DY | 横の画面の有効画像の下縁が、Aの有効画像の下縁よりどれだけ上にあるか（下なら負） | mm |
| DZ | 横の画面の、Aに近い側の縁が、Aの画面の面よりどれだけ手前（観察者側）にあるか（奥なら負） | mm |
| ANGLE | 観察者側から見た、Aと横の画面の内側の角度（L字なら90） | 度 |

有効画像の縦横比（W:H）と解像度の縦横比（PX_W:PX_H）が1%以上ずれる場合は、測り直すか、
表示の拡大縮小・黒帯の設定を確認する。表示ページは画像の縦横比を保ったまま全画面にする（SPEC 8.5）。

## 2. 設定ファイルを作る

正面Aだけ：

```bash
mkdir -p local/screens
python3 scripts/make-screens.py --front W H PX_W PX_H --output local/screens/screens.json
```

L字（Aの右に横の画面B）：

```bash
python3 scripts/make-screens.py --front W H PX_W PX_H \
  --right W H PX_W PX_H GAP DY DZ ANGLE --output local/screens/screens.json
```

左の画面は `--left`（面C）で同じ値を入れる。床（面D）や斜めの配置は、`config/sample/madoverse/screens-flrf.json`
を参考に3隅を直接書く。スクリプトは継ぎ目の `gap_m` を3隅から計算し、最後に
`build/madoverse-window --check-config` で検査する。既存のファイルは上書きしない。

測る前の確認用に、例えば正面600×400mm・960×640px、右に同じ画面を隙間10mm・直角で置いた場合は
`config/sample/madoverse/screens-l2.json` と同じ3隅になる（`tests/test_make_screens.py` で確認している）。

## 3. 実寸を目で確かめる

```bash
./build/madoverse-window --diagnose-geometry local/screens/screens.json --output local/screens/check
```

`local/screens/check/<面ID>.png` を、その面の画面に全画面で（縦横比を保ち、余白なしで）表示し、次を定規で確かめる。

| 見るもの | 合格の目安 |
|---|---|
| 下端と左端の白い目盛り | 短い線が5cm、長い線が10cmごと。端から端まで定規と3mm以内で合う（SPEC 18.3の幾何の受入値と同じ）。合わなければ W・H と表示の拡大縮小を確かめ直す |
| 外周の白い枠 | 有効画像の四辺にぴったり重なる（欠け・黒帯なし） |
| 中央の白い十字 | 有効画像の中心にある |
| 黄色い棒（継ぎ目の後ろ） | 基準眼位置（既定は面Aの中心の正面80cm）から見ると、2つの画面にまたがって一直線につながる |

すべて合えば `calibration_status` を `calibrated` に変える（`--status calibrated` で作り直す）。
目で合わせただけの段階は `approximate` のままにする。基準眼位置から片目で見た継ぎ目の確認は、
GPU描画と実際の追跡が入った後（M3以降）にもう一度行う。

## 4. 注意

- 世界座標の原点は面Aの有効画像の中心に固定する。面Aを測り直しても、他の面の測り方（Aの縁からの距離）は変わらない。
- 画面の解像度・拡大縮小・全画面の状態を変えたら、`output_size_px` と見え方を確かめ直す（SPEC 8.5）。
- 実寸の誤差は、窓の継ぎ目のずれとして直接見える。受入値は基準眼位置で既知格子・継ぎ目の位置誤差p95が3mm以内（SPEC 18.3）。
