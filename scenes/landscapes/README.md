# 手続き生成の風景（窓モードの遠景）

GLSLのフラグメントシェーダー1枚で描く風景。外部のデータ・素材は使わない。`madoverse-render-landscape` が
GPUで（窓と同じヘッドレスのGLコンテキスト、macOSはCGL、LinuxはEGL）透視の絵と360度の空を描き、
`madoverse-make-miniature --kind door-*` がそれを窓モードのパック（manifest v4 `experience: window`、SPEC 2.4・6.9）の遠景にする。
2026-10-22・23の「どこでもドアモード」の試作を窓モードの風景の作り方として引き継いだ（M13で雨の風景を足して3つ）。

| 名前 | 中身 | 眼（`--eye`、m） | 出所・ライセンス |
|---|---|---|---|
| `fuji-like/` | 夜明けの富士のような山と谷（森、町、川、雲、谷の霧） | (0, 110, -250)、方位16°・仰角2°を向く | Ubuntu側で作ったもの（`~/madoverse-scenes/fuji-like`、2026-10-22、CC0）。macOS向けに `#version 410`、眼をuniformに |
| `mediterranean/` | 夕暮れの地中海の港町（海と太陽の光の道、右手の岬の白い町と窓の灯り、港の小舟、糸杉、遠くの島） | (0, 45, 0)、方位-2°を向く | このリポジトリで作成（2026-10-23、CC0）。ノイズ・大気・雲・トーンカーブは `fuji-like` から |
| `rainy-valley/` | 雨の山里（水を張った田んぼと苗の列、杉の山、山すその瓦屋根の集落と窓の灯り、尾根にかかる低い雲、田の上の霧、曇天）。太陽はなく、光は曇り空から | (0, 14, 0)、方位0°・仰角-3°を向く | このリポジトリで作成（2026-10-23、M13、CC0）。ノイズとトーンカーブは `fuji-like` から |

座標はm、+yが上、方位0が-z（奥）、+xが右。`fullscreen.vert` は共通の頂点シェーダー。

## 描き方（MacBook Pro 14インチの窓、2026-10-23の値）

```sh
make build/madoverse-render-landscape build/madoverse-make-miniature
build/madoverse-render-landscape --scene scenes/landscapes/fuji-like --out OUT --name fuji \
    --equirect-width 4096 --view-width 7680 --view-height 4320 --view-hfov 80 --view-turn 16,2 --eye 0,110,-250 --spp 8
build/madoverse-make-miniature --screens config/sample/madoverse/screens-mbp14-full.json --library local/mac-library \
    --kind door-fuji --far OUT/fuji_view_hfov80_7680x4320.png --far-hfov 80 --far-turn 16,2 \
    --sky OUT/fuji_equirect_4096x2048.png --horizon-drop 6 --landscape fuji-like
```

地中海は `--scene scenes/landscapes/mediterranean --name med --view-turn -2,0 --eye 0,45,0`、
パックは `--kind door-sea --far-turn -2,0 --horizon-drop 1 --landscape mediterranean`。

雨の山里は `--scene scenes/landscapes/rainy-valley --name rain --view-turn 0,-3 --eye 0,14,0`、
パックは `--kind door-rain --far-turn 0,-3 --horizon-drop 4 --landscape rainy-valley`（id `door_rain`）。
雨のパックは `motion.json`（雨の粒子260、ガラスの雨粒 `glass_drops`：強さ0.85・0.5〜4.5 mm・面ごとに450まで、明るさのゆらぎ）と
`sound.json`（雨音の土台 `rain_bed`）を持ち、`rain_link` で雨の粒子・雨粒・雨音の強さをそろえる（SPEC 6.7・12.8）。雨音は
`madoverse-make-sounds` の合成音（CC0）。`--sounds DIR` を付けるとそのライブラリ（`library.json`、録音を優先）の雨の土台を使う。

- 遠景の絵は横80°・7680×4320（約96画素／度。14インチの画面は60 cmで約108画素／度）。Apple M3で富士は約1分、地中海は数分。
- `--view-turn` と `--far-turn` は同じ値にする（絵の中心が窓の正面に来る。空も同じ方位を中心に描く）。
- 手前の手すり・植物は `madoverse-make-miniature` が作り、風景の太陽の向き（シェーダーの `SUN_AZ`・`SUN_EL` から `--far-turn` の方位を引いたもの）と空の色で焼き込む。
  太陽を動かしたら `buildDoor` の値も合わせる。雨の山里は曇天の光（上から少し強い、全体に暗め）で、濡れた木の縁側の手すり・紫陽花・青もみじ。
- 雨の山里の描画時間（Apple M3）：1920×1080・4 spp・2048の空で数秒、7680×4320・8 spp・4096の空で3分13秒（2026-10-23）。
