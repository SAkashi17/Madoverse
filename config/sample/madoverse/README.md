# Madoverse の画面配置サンプル（未校正）

SPEC 16.1節の配置をJSONにしたもの。実寸・利用者の画面ではない（`calibration_status: sample`）。

| ファイル | 面 | 内容 |
|---|---|---|
| `screens-one.json` | A | 正面1面 |
| `screens-l2.json` | A、B | 正面＋右の横窓（L字2面）。最初の実機構成の形 |
| `screens-flr.json` | A、B、C | 正面＋左右 |
| `screens-flrf.json` | A、B、C、D | 正面＋左右＋床 |
| `screens-mbp14.json` | A | MacBook Pro 14インチ（Mac15,3など、3024×1964・254 ppi＝0.1 mm/画素）の1画面（macOS移植、[macos-port.md](../../../docs/madoverse/macos-port.md)）。ブラウザの全画面が使うノッチの下の 1512×950 pt＝302.4×190.0 mm（仕様の値。ノッチの高さ32 ptはOSの `safeAreaInsets`）。目の基準は50 cm |
| `screens-mbp14-full.json` | A | 同じMacBook Pro 14インチの画面全体（ノッチの帯32 ptを含む 1512×982 pt＝302.4×196.4 mm）。窓の全画面表示（`--present`、Madoverse.app）用（2026-10-22、利用者「余白が残らない全画面に。ノッチは気にしなくていい」）。中心が `screens-mbp14.json` より3.2 mm上なので、カメラの位置（`T_W_C`）は3.2 mm下になる |

面Aの有効画像領域の中心が世界座標の原点（右+X、上+Y、観察者側+Z）。`observation_volume_m` は設置で想定する観察範囲で、
素材の対応範囲・追跡範囲と重ねて有効範囲を決める（SPEC 6.3）。隣接辺の `gap_m` は向かい合う有効画像の辺の端点間の距離で、
読込時に3隅から計算した距離と `adjacency_tolerance_m` 以内で一致するか検査する。実寸の入れ方は
[docs/madoverse/screen-measurement.md](../../../docs/madoverse/screen-measurement.md) を参照。
