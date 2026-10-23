# Madoverse の画面配置サンプル（未校正）

SPEC 16.1節の配置をJSONにしたもの。実寸・利用者の画面ではない（`calibration_status: sample`）。

| ファイル | 面 | 内容 |
|---|---|---|
| `screens-one.json` | A | 正面1面 |
| `screens-l2.json` | A、B | 正面＋右の横窓（L字2面）。最初の実機構成の形 |
| `screens-flr.json` | A、B、C | 正面＋左右 |
| `screens-flrf.json` | A、B、C、D | 正面＋左右＋床 |
| `screens-stereo.json` | A、B、C | 立体視モード（SPEC 2.4節・6.9節・10.7節）の箱：前（A、立てる、法線+Z、原点はAの中心）・右の横（B、立てる、法線+X）・上（C、水平、法線+Y）が角で接する1辺30 cmの箱（実機の寸法は未定）。箱の中（Aの奥・Bの左・Cの下）が浮島の空間。有効画像はそれぞれ箱の角から1 cm内側にあり、隣接辺の隙間は約1.41 cm。観察範囲は箱のまわり（机の高さから上、箱の外でスマートフォンを持てる範囲。SPEC 6.10節(c)・10.7節）。眼の基準は3面が同時に見える箱の斜め上の45 cm先。今のWindowは全必須面の表側にない眼を範囲外として保持するので、前だけ・横だけ・上だけが見える位置を使うには、M14で立体視モードの決まりを改める（裏から見える面は描かない） |
| `screens-mbp14.json` | A | MacBook Pro 14インチ（Mac15,3など、3024×1964・254 ppi＝0.1 mm/画素）の1画面（macOS移植、[macos-port.md](../../../docs/madoverse/macos-port.md)）。ブラウザの全画面が使うノッチの下の 1512×950 pt＝302.4×190.0 mm（仕様の値。ノッチの高さ32 ptはOSの `safeAreaInsets`）。目の基準は50 cm |
| `screens-mbp14-full.json` | A | 同じMacBook Pro 14インチの画面全体（ノッチの帯32 ptを含む 1512×982 pt＝302.4×196.4 mm）。窓の全画面表示（`--present`、Madoverse.app）用（2026-10-22、利用者「余白が残らない全画面に。ノッチは気にしなくていい」）。中心が `screens-mbp14.json` より3.2 mm上なので、カメラの位置（`T_W_C`）は3.2 mm下になる |

面Aの有効画像領域の中心が世界座標の原点（右+X、上+Y、観察者側+Z）。`observation_volume_m` は設置で想定する観察範囲で、
素材の対応範囲・追跡範囲と重ねて有効範囲を決める（SPEC 6.3）。隣接辺の `gap_m` は向かい合う有効画像の辺の端点間の距離で、
読込時に3隅から計算した距離と `adjacency_tolerance_m` 以内で一致するか検査する。実寸の入れ方は
[docs/madoverse/screen-measurement.md](../../../docs/madoverse/screen-measurement.md) を参照。

面には、Windowが自分の全画面の窓（`--present`、Madoverse.app）でその面を出すmacOSのディスプレイを `display` で書ける
（2026-10-23、[docs/madoverse/stereo-displays.md](../../../docs/madoverse/stereo-displays.md)）：`{"builtin": true}`（内蔵画面）、
`{"name": "..."}`（`madoverse-window --list-displays` の `name`）、`{"uuid": "..."}`（同じく `uuid`）のどれか1つ。
どの面にも書かなければ、今までどおりアンカー面を内蔵画面に出す。サンプルには書いていない（ディスプレイの名前は機材ごと）。
立体視モードの実機の3面（MacBookの内蔵画面・AirPlayの受信側のMacBook・SidecarのiPad）の設定は `scripts/make-stereo-screens.py` で
`local/` に作る。3面を目で確かめるときと時刻コードを撮るときは、基準の場面（foundation_lab）で始める実行設定 `runtime-display-check.json` を使う。
