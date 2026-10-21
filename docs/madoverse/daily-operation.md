# 日常の起動・停止と障害時の振る舞い（M11）

窓（`madoverse-window`）と取込（Studio）を毎日使うための手順。SPEC 14章・19章のM11。
表示経路（各画面のブラウザを全画面で開く方法）の確定と実画面での確認はM12で行う。

## 1. 一度だけ：サービスとして登録する

```bash
make                                   # build/madoverse-window ほか
bin/madoverse install                  # ~/.config/systemd/user/ に madoverse-window.service と madoverse-studio.service
bin/madoverse enable                   # ログイン時に自動で起動する（任意）
```

- 設定は `~/.config/madoverse/` の `screens.json`（画面の実寸、[screen-measurement.md](screen-measurement.md)）、`runtime.json`（任意）、
  `cameras.json`（あればカメラで頭を追う。なければマウス）。別の場所なら `install --screens P --runtime P --cameras P --library DIR`。
- 窓のサービスは異常終了したら3秒後に起動し直し、停止（SIGTERM）ではカメラ・デコーダ・音声・接続を15秒以内に閉じる。
  Studioは `nice 10` で動き（窓を優先）、異常終了したら5秒後に起動し直す。
- 登録を消すには `bin/madoverse uninstall`（ライブラリと設定はそのまま残る）。

## 2. 毎日

```bash
bin/madoverse start                    # 窓とStudio（start window／start studio で片方だけ）
bin/madoverse urls                     # コントロールページと各画面の表示ページのURL
bin/madoverse status                   # サービスの状態、表示中の風景、眼の状態、カメラ、Studio、通知
bin/madoverse stop                     # Studio、窓の順に止める
bin/madoverse logs window              # 窓のログ（journalctl、Ctrl-Cで抜ける）
```

各画面のブラウザで表示ページ（`/view/A` など）を開き「全画面で開始」を押す。操作はコントロールページ（`/control`）から：
風景の選択（「前の風景」「次の風景」）・再生・音量・追跡・取込・ライブラリの整理・要素のOn／Off。

## 3. 障害のとき（SPEC 14.5）

窓は風景を映し続け、短い通知（数秒）を画面の端に出す。理由と操作はコントロールページに出る。

| 起きたこと | 窓 | コントロールページ・状態 |
|---|---|---|
| カメラが外れた・起動時にない | 直前の眼を保ち、追跡待ちになる。「カメラが切断されました。再接続しています」（起動時は「カメラが見つかりません」） | 3秒ごとに開き直す（状態の `camera.state` が `reconnecting`、`attempts`・`last_error`）。戻ると「カメラにつながりました」 |
| 風景を開けない（壊れたパック） | 今の風景を続け「風景を開けませんでした」 | 理由（`scene.transition.last_error`） |
| 取込が終わった・確認が要る | 「取込が終わりました」「取込で確認が必要です」（1件につき1回） | ジョブの欄でプレビュー・判断 |
| 取込素材に静止区間がない | 変化なし | 「平面の動画として残す（D0、奥行きなし）」「開始位置を選び直す」「取消」から選ぶ（自動承認では理由付きで失敗） |
| ディスクの空きが足りない | 変化なし | 取込を始めず、ゴミ箱の大きさを示す。「ゴミ箱を空にする」で今すぐ消せる（表示中の風景は消さない。窓に聞けないときは何も消さない） |
| Studioが止まった | 変化なし | 取込・ライブラリの整理だけが隠れる。再生・切替・追跡は使える |
| 表示ページの接続が切れた | ページが自動で再接続し、組の取り違えはしない | — |

## 4. 要素のOn／Off（写真から作った風景）

取込のプレビューでは、要素ごとのOn／Offがステージのパック（`motion.json`・`sound.json`）に直接入る。
登録した後は、ライブラリの「要素」から切り替える。パックは変えず、`library.json` の `switches` に入り、窓がその風景を
表示するときに上書きする。表示中の風景なら0.5秒の暗転で表示し直して反映する。

## 5. データの場所

| もの | 場所 |
|---|---|
| ライブラリ（パック、`library.json`） | `~/.local/share/madoverse/library/`（`runtime.json` の `library_dir`、`studio.json` の `library_dir`） |
| 環境音のライブラリ | `~/.local/share/madoverse/sounds/`（初回の写真の取込で合成） |
| 取込の作業領域 | `~/.cache/madoverse/work/<job>/`（承認・破棄で消える。プレビューは残る） |
| Studioの状態（ジョブ） | `~/.local/state/madoverse/studio/jobs.sqlite3` |
| 窓の最後の風景 | `~/.local/state/madoverse/window-state.json` |
| 実測の記録 | `local/measurements/`（git管理外） |

## 6. 性能の事前計測（18.3）

```bash
python3 tests/madoverse_soak_measure.py --minutes 30   # このGPUで30分：公開の間隔、動画の更新、メモリ、表示ページ、取込1件
```

カメラと人を使う項目（眼の位置・揺れ・遅延・面間のずれ・覗き込み）はM12の実機受入で測る。
