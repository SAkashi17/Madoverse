# フェーズ1の実機受入（installation_validated、M12）

SPEC 18.3・18.5のゲート installation_validated（**フェーズ1の完成**）を、宣言した実機プロファイルで判定する手順の一覧。
個々の手順は既存の文書にあり、ここはその順番と、記録する項目をまとめる。合成・模擬・ソフトウェア描画の結果は数えない（SPEC 0.5）。

## 0. 決めること・用意するもの

| もの | 内容 | 状態（2026-10-21） |
|---|---|---|
| 表示経路とプロファイル名 | `baseline_l2_30_local`（このThinkPadの内蔵画面＋外部モニター）か `baseline_l2_30_mac`（Ubuntu＋Macのブラウザ、SSH転送）。結果は互いに転用しない | **`baseline_l2_30_mac`**（利用者の決定、2026-10-21）。つなぎ方は [mac-display.md](mac-display.md)。Mac↔Ubuntuの接続を同じLANで確かめるのが最初 |
| 実写の基準風景（scenic_reference） | 三脚で撮った16:9の動画（静止区間30秒以上）と、写真かパノラマ（できれば360度）。自分で撮ったか利用許諾のあるもの | 利用者の手持ちの素材を使う（2026-10-21）。取込フォルダ `~/Madoverse/import/` へ置く |
| 外部カメラ | 240 fps以上のスロー撮影（スマートフォン等）。両画面と頭が同時に写る位置に固定 | 未確認 |
| 本人の時間 | 校正・追跡の記録・見え方の評価で、合わせて半日程度 | — |
| 電源 | AC電源、電源プロファイル「パフォーマンス」、ほかの重い処理なし | — |

## 1. 画面と校正

1. 画面の実寸を測り、`~/.config/madoverse/screens.json` を作る（[screen-measurement.md](screen-measurement.md)。`calibration_status: calibrated`）。
2. カメラの内部・外部校正と `cameras.json`（[camera-calibration.md](camera-calibration.md) の1章）。取得条件（MJPG、露出、30 fps）は
   [viewpoint-tuning.md](viewpoint-tuning.md) の3章。
3. 日常の起動を登録する：`bin/madoverse install && bin/madoverse start`、`bin/madoverse urls` の表示ページを各画面で全画面に（[daily-operation.md](daily-operation.md)）。

## 2. 基盤（foundation_lab）

[foundation-installation.md](foundation-installation.md) の3章：実寸と継ぎ目（p95 3 mm）、新規有効眼観測（28.5 Hz）、眼の絶対位置と静止の揺れ、
公開（29.5組/s・p95 36.7 ms）、面間の表示時間差（p95 33 ms）、動作から表示まで（p95 100 ms）、観察範囲の外。

## 3. 視点（M7・M8）

1. 記録：静止15秒・ゆっくり・速め・静止（[viewpoint-tuning.md](viewpoint-tuning.md) の4章）。`madoverse-eye-tune` で比べ、One Euro の既定値を決めて
   [defaults.md](defaults.md) に根拠とともに書く。
2. 追跡可能範囲を測り `viewer.json` へ（同5章）。覗き込みの軌跡10回（0.2 m/s、途切れ0回）。
3. 奥行き軸のモードの見え方（固定・追う）、視点の増幅（1.3〜1.5）の見え方。

## 4. 窓（window_lab・motion_lab・sound_lab）

[window-installation.md](window-installation.md) の確認項目：視差、継ぎ目、遮蔽解除、色（`bt1886`／`as_srgb` の既定を決める）、動画の時刻、
環境音（外部マイク、OSの音声経路を通したずれ±40 ms・クリックなし）、切替、範囲外。motion_lab・sound_lab で動きと音（止まり・跳び・面ごとの食い違い、
左右の振り分け、鳥の声）。

## 5. 実写の基準風景（scenic_reference）

1. 動画をStudioで取り込む（[import-studio.md](import-studio.md)）。T41（動画）の深度の変動係数を記録し、import_software_complete を判定する。
2. 写真・パノラマを取り込む。画像の検査・要素の一覧・動きと音を確かめ、T41（画像）のしきい値を決める（今は記録のみ）。
3. 見え方（18.3）：宣言範囲で意図しない穴・板端・別時刻の継ぎ目・近景の不正な重なりがない。動きを30分見て止まり・跳び・食い違いがない（本人の評価と、
   記録再生での画像の一致）。
4. 要素の検出率（T57の実写20枚）は利用者の判断で後に回してある。測る場合は [M10-report.md](M10-report.md) の4章。

## 6. 連続運転（18.3）

実画面・表示ページ・カメラありで2時間：ループ・停止／再開・シーク・交換・表示ページの切断と復帰・取込1件を含め、停止・クラッシュ・メモリ増加・画像滞留がないこと。
画面なしの事前計測は `python3 tests/madoverse_soak_measure.py --minutes 120`（[M12-report.md](M12-report.md)）。

## 7. 記録

`docs/madoverse/M12-report.md` に、プロファイル名、日付、機材（画面の型番と実寸、カメラ、外部カメラのfps）、各項目の値・判定（pass／fail／not_run）と
撮影の分解能を書く。目標に合わせて範囲・解像度・しきい値を変えたときは、変更前の結果と理由も残す（SPEC 18.4の最後）。
全項目がpassで、scenic_reference（動画起点と画像起点）の見え方が合格したとき、installation_validated（フェーズ1の完成）とする。
