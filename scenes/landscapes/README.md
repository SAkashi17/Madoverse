# 手続き生成の風景（どこでもドアモードの遠景）

GLSLのフラグメントシェーダー1枚で描く風景。外部のデータ・素材は使わない。`madoverse-render-landscape` が
GPUで（窓と同じヘッドレスのGLコンテキスト、macOSはCGL、LinuxはEGL）透視の絵と360度の空を描き、
`madoverse-make-miniature --kind door-*` がそれをパックの遠景にする（SPEC 20.2「表示のモード」、2026-10-23）。

| 名前 | 中身 | 眼（`--eye`、m） | 出所・ライセンス |
|---|---|---|---|
| `fuji-like/` | 夜明けの富士のような山と谷（森、町、川、雲、谷の霧） | (0, 110, -250)、方位16°・仰角2°を向く | Ubuntu側で作ったもの（`~/madoverse-scenes/fuji-like`、2026-10-22、CC0）。macOS向けに `#version 410`、眼をuniformに |
| `mediterranean/` | 夕暮れの地中海の港町（海と太陽の光の道、右手の岬の白い町と窓の灯り、港の小舟、糸杉、遠くの島） | (0, 45, 0)、方位-2°を向く | このリポジトリで作成（2026-10-23、CC0）。ノイズ・大気・雲・トーンカーブは `fuji-like` から |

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

- 遠景の絵は横80°・7680×4320（約96画素／度。14インチの画面は60 cmで約108画素／度）。Apple M3で富士は約1分、地中海は数分。
- `--view-turn` と `--far-turn` は同じ値にする（絵の中心が窓の正面に来る。空も同じ方位を中心に描く）。
- 手前の手すり・植物は `madoverse-make-miniature` が作り、風景の太陽の向き（シェーダーの `SUN_AZ`・`SUN_EL` から `--far-turn` の方位を引いたもの）と空の色で焼き込む。
  太陽を動かしたら `buildDoor` の値も合わせる。
