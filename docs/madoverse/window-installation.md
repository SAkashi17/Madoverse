# 実機での窓の確認手順（パック・動画・音）

[foundation-installation.md](foundation-installation.md) の基盤の確認（実寸の画面設定、表示経路、外部カメラ、追跡）が済んでから行う。
ここでの確認は、installation_validated（SPEC 18.5）の「見え方」と、動画・音の実機項目の一部である。結果は pass／fail／not_run で記録し、
ソフトウェア試験の合格を実機の合格に読み替えない。

## 準備

```bash
make window-lab
./build/madoverse-window --validate-pack build/library/window_lab/1 --screens local/screens.json   # 実寸の画面設定で検査
./build/madoverse-window --run --screens local/screens.json --runtime local/runtime.json --serve --library build/library --scene window_lab --mode camera ...
```

- AC電源、電源プロファイル「パフォーマンス」、ほかの重い処理なし（公開間隔はCPUの状態で変わる。M5の計測で確認）。
- コントロールページ `http://127.0.0.1:8765/control` で、風景・再生・音量・追跡を操作する。

## 確認項目

| 項目 | 方法 | 合格の目安 |
|---|---|---|
| 近景と遠景の視差 | 頭を左右に20cm動かし、外部カメラで画面を撮る。柱（z −0.3m）と木（z −2m）、遠景の動画（z −6m）の画面上の動き | 遠景ほど画面上で大きく動き（窓の見え方）、近景は奥の物に対して動く。`--render-preview` の同じ眼の画像と一致 |
| 継ぎ目 | 面の境目をまたぐ水平線・水面・遠景の動画 | 境目で折れ・段差・時刻のずれがない（外部カメラの同じフレームで） |
| 遮蔽解除 | 柱の後ろが見える位置まで頭を動かす | 木・水面・空が現れ、黒穴や板の端が見えない |
| 色 | 枠の色パッチ（25／50／75%の灰、赤、緑、青）を色の分かる条件で見る | 灰が中間の明るさに見え、色かぶりがない。`video_transfer_policy`（bt1886／as_srgb）を変えて比べ、既定を決める |
| 動画の時刻 | 遠景の時刻コード（白黒の12個の四角）を外部カメラで | 全面で同じ番号。新規フレーム 24fps の95%以上 |
| 環境音 | 2 kHzの時刻コード音を外部マイクで録り、時刻コードの映像と比べる。ループ点・一時停止・再開・切替でのクリック | ずれのp95が±40ms以内、クリックなし |
| 切替 | コントロールページで foundation_lab ⇔ window_lab | 0.5秒の暗転で切り替わり、その間も頭の追従が続く。失敗するパックでは元の風景のまま |
| 範囲外 | 観察範囲の外へ出る | 全面が同じ視点で止まり、表示ページに「観察範囲の外」 |

外部カメラの撮影fpsが時間差の分解能になる（SPEC 17.4）。測った値には撮影条件と分解能を併記する。
