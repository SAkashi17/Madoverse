# Madoverse M13 記録：窓モード

2026-10-23、ブランチ `claude/m13-window-mode-d1b939`（`madoverse-phase1` の a4981b6 から）、macOS（MacBook Pro 14インチ、Apple M3）。
SPEC v2.4 の19章 M13：体験モードを2つにする（6.9節）、ガラスの雨粒（6.7節・12.8節、F58）、CGの風景を増やす（F57）。
設計の考え方と試作からの置き換えの一覧は [modes.md](modes.md) の4章。

## 1. 作ったもの

| 対象 | ファイル | 内容 |
|---|---|---|
| 2つのモード | `include/madoverse/mode.hpp`、`src/madoverse/mode.cpp` | `window`（窓モード：必須面1、眼は顔、視点の設定 `window`、ゲームなし）と `stereo`（立体視モード：必須面3、眼はスマートフォン、視点の設定 `stereo`、ゲームあり）。試作の4つのプリセットと7つの軸は削除 |
| manifest v4 の `experience` | `src/madoverse/pack.cpp`、`schemas/manifest-v4.schema.json`、`pack-format.md` 2.6節 | `{"mode":"window"}` か `{"mode":"stereo","game_file":"trick.json"}`。試作の値（door・peek・surround・trick）と `overrides` は理由付きで拒否。v2・v3は窓モード（`source: schema`）。窓モードの `turn_with_lid` の既定はfalse、立体視モードは蓋で回さず `eye_z_mode` を持たない。ライブラリの一覧に各パックのモード |
| 実行設定 | `src/madoverse/runtime.cpp`、`include/madoverse/runtime.hpp` | `viewpoint_profiles` のキーを `window`・`stereo` に（試作の `far`・`near`・`exact` は拒否）。`experience`（起動時のモード）、`experience_screens`（モードごとの面の設定、実行設定のファイルからの相対パス）、`phone`（SPEC 16.2の7つのキー、読んで検査するだけ）。立体視のプロファイルは `eye_z_mode`・`gain` を書けない |
| モードの切替 | `src/madoverse/window_app.cpp`、`window_main.cpp`（`--experience`） | `POST /api/v1/experience`。選べるか（面の設定がある、面の数が足りる、立体視は `phone.enabled` と `phone.interface`）を確かめ、だめなら409と理由。選べれば、そのモードの最後の風景（なければ最初のパック、なければ基準シーン）への切替として準備し、暗転の中で面を入れ替え（新しい面の世代）、眼の出所を替える。顔のカメラは立体視モードの間閉じる。立体視モードの眼はM14まで立体視の面の基準眼（`phone_disconnected`）。視点の増幅と奥行き軸のモードは立体視モードで通さない |
| ライブラリの絞り込み | 同上 | `/api/v1/scenes` とN・Pは今のモードのパックだけ（`?all=1` で全部）。別のモードのパックへの切替は409。最後の風景はモードごとに `window-state.json` の `last_scenes`（`last_scene` は窓モードのものを書き続ける） |
| 状態 | 同上 | `/api/v1/status` の `experience`：`mode`・`title`・`surfaces_required`・`surfaces`・`surfaces_ok`・`screens`・`eye_source`・`eye_input`・`switching`・`pending`・`switches`・`last_error`・`phone`・`game`・`modes`（各モードの `available`・`reason_code`・`reason`）。`scene.experience` はパックのモード。試作の `experience_modes` は削除 |
| ガラスの雨粒 | `include/madoverse/glass_drops.hpp`、`src/madoverse/glass_drops.cpp`、`src/madoverse/raster.cpp`、`src/madoverse/motion.cpp`、`schemas/motion.schema.json` | `motion.json` の `glass_drops`（`intensity`・`size_mm`・`max_drops`・`flow`・`rain_link`）。粒は `contentTimeNs`・種・雨の強さだけの関数（0.5秒の区間ごとに種から決め、状態を持たない）。面に固定、重力の向きに流れ（水平な面では流れない）、通り道の粒を取り込み、跡に小さな粒を残す。描画は各面の後処理：面の絵を写し取り、粒の中に屈折した景色を読む（縁60°の水の球冠、仮の奥行き40 mm）。`max_drops` を超えた分は減らして状態に出す。費用は動きの費用に含まれ、`--validate-pack` が雨の定常（10分）で測る |
| 雨の連動 | `motion.cpp`（`rainStrength`・`rainLinkScale`）、`sound.cpp` | 雨の強さは `intensity` の0.55〜1倍で数分かけて変わる。`rain_link` の雨の粒子は強さに応じて間引き、音（土台・点音源）は強さに応じて小さくなる（最大−5.2 dB）。参照の検査（`rain_link` のidは雨の粒子か音） |
| CGの風景 | `scenes/landscapes/rainy-valley/scene.frag`（CC0）、`madoverse-make-miniature --kind door-rain` | 雨の山里（水を張った田んぼと苗、杉の山、瓦屋根の集落、尾根の低い雲、田の上の霧、曇天）。手前は濡れた木の縁側の手すり・紫陽花・青もみじ。`motion.json`（雨の粒子260、雨粒、明るさのゆらぎ）と `sound.json`（雨の土台、`madoverse-make-sounds` の合成音CC0、`--sounds` でライブラリを選べる）を `rain_link` でつなぐ。これで door_fuji・door_sea・door_rain の3つ |
| ミニチュアの生成 | `src/madoverse/miniature_main.cpp` | 全種類で `experience: window`。水平に作ったミニチュア（island・space・aquarium）は `"turn_with_lid": true` を書き、今までどおり蓋の角度で回る。door-* の題名から試作の名前（どこでもドア）を外した |
| 基準パック | `madoverse-make-window-lab LIB rain_lab` | motion_lab に雨の粒子・`glass_drops`・雨音（`rain_link`）を足した `rain_lab`（T59、T56の再実行） |
| アプリのメニュー | `src/madoverse/app_ui_macos.mm` | メニューバーとアプリの「操作」メニューに「モード」（窓モード・立体視モード）。今のモードに印、選べないモードは無効にして理由を下に添える。切替は `POST /api/v1/experience` を呼ぶだけ。モードが変わったら風景の一覧とライブラリの窓を読み直す（どちらもWindowが今のモードで絞る） |

## 2. 試験と結果

macOS（Apple M3、GPU描画。SPEC 0.5により実機の合格には数えない）。手で動かしたWindowは窓・カメラ・ブラウザを開かず、専用の `--library`・`XDG_STATE_HOME`、音は null／none。

| 試験 | 中身 | 結果 |
|---|---|---|
| `./build/madoverse-pack-test`（217件） | 2つのモードの定義、v2・v3は窓モード、v4の `window`／`stereo`（`game_file`）、試作の値・`overrides`・未知のモード・窓の `game_file`・パックの外の `game_file`・立体視の `turn_with_lid` と `eye_z_mode` の拒否。実行設定の `experience`・`experience_screens`（相対パス）・`phone`（既定値と範囲）・`viewpoint_profiles`（`window`・`stereo`、試作の名前の拒否、立体視の `gain`・`eye_z_mode` の拒否）、書き戻しと読み直し。`glass_drops` の既定値・範囲・場面に1つ・`rain_link` の参照 | pass |
| `./build/madoverse-scene-test`（T59、1498件の一部） | 同じ時刻・種・強さで同じ粒、粒は面ごとに別、立てた面では大きい粒が流れ残りは止まる、水平な面では流れず20秒後も同じ位置、大きな面では `max_drops` で切って数える、雨なしで粒なし、雨の強さが0.55〜1倍でゆっくり変わり `rain_link` の粒子が間引かれる、屈折の式（反転・対称・縁ほど強い）。GPU：同じ時刻で同じ画素、**粒の外の画素は変わらない**、**粒の中は屈折の式どおりの位置の景色**（縞の背景、照合した画素0件の誤り）、**別の眼から見ても粒の画素は同じ**（面に固定） | pass |
| `./build/madoverse-sound-test`（902件の一部） | `rain_link` の雨音は雨の強さに従い（−14 dB＋20 log10(割合)、最も小さくて約−5 dB）、つながっていない音は変わらない。どこにもない `rain_link` を拒否 | pass |
| `python3 tests/madoverse_modes_check.py`（3件） | 窓モードで起動、状態の `experience`（面1、顔、入力mouse、`modes` の立体視は `no_screens` で理由付き）、`experience_modes` がないこと。一覧とN・Pは窓モードのパックだけ（`?all=1` で全部）、立体視のパックへの切替は409。選べない立体視への切替は409（`no_screens`・`no_phone_settings`・`too_few_surfaces`）、同じモードは200、不正な本文は400。**Host・Origin・トークンのない要求は403**。立体視へ切り替えると3面（新しい面の世代）、そのモードの最初のパック、眼は立体視の面の基準眼、増幅なし、`phone_disconnected`、完全なFrameSet3面。窓へ戻ると1面、最後の風景（door_fuji）、窓の増幅。モードごとの最後の風景を覚え、起動時のモード（runtime `experience`）、選べない起動モードは窓モードと理由、`--experience` で選べないなら終了、別のモードのパックを `--scene` で指定すると終了。視点の設定はモードのプロファイル（`window`）、利用者の変更はプロファイルへ保存、`eye_z_mode` の上書きが勝つ、試作のプロファイル名で起動しない | pass |
| `python3 tests/madoverse_motion_check.py`（6件、T56の再実行＋T59） | 型の一覧（`glass_drops` を含む）とスキーマ。`--validate-pack`：motion_lab・motion_loop・**rain_lab** でP15と8方向の変位、動きの費用が上限以内（GPUで判定）。プレビューと実表示の画素が1/255以内（**rain_lab の2面の雨粒を含む**）、1時間後のプレビューに雨粒。記録再生で各巡回の動きの時刻（よって雨粒）が一致。状態の `glass_drops`（描いた数、強さの範囲、指標）、**一時停止で止まる**、ライブラリの `switches` でOff | pass |
| `python3 tests/madoverse_miniature_check.py`（4件） | 全種類 `experience: window`、ミニチュアは `turn_with_lid: true`、door-fuji・door-sea・**door-rain**（`motion.json` の雨の粒子と `glass_drops`、`rain_link`、`sound.json` の雨の土台、雨音の資産、来歴のCC0とSHA-256）、すべて `--validate-pack` に合格 | pass |
| `make madoverse-test`（全体） | 上を含む全部（幾何・追跡・FrameSet・メディア・音声・音・パック・操作帯・描画・シーン・JSクライアント・Windowの各Python試験・取込・Studio・中継） | **pass**（終了0、10分49秒）。skip 3件は既存の条件：GPUが速く巡回が周期を超えない、YuNetモデル・深度モデルがこのworktreeにない（not_run） |

## 3. 実行したコマンドと結果

| コマンド | 結果 |
|---|---|
| `make -j8 all` | pass（33秒。警告はM13で触っていない `normalize.cpp` の既存の1件） |
| `make madoverse-test` | pass（終了0、10分49秒。警告は既存の `normalize.cpp`・`madoverse_import_test.cpp` の2件） |
| `./build/madoverse-window --validate-pack <rain_lab> --screens config/sample/madoverse/screens-l2.json` | pass。動きの費用（雨の定常） 0.67 ms／上限4 ms（Apple M3、`judged: true`、実機の受入ではない） |
| `./build/madoverse-render-landscape --scene scenes/landscapes/rainy-valley ... --view-width 1920 --view-height 1080 --spp 4 --equirect-width 2048` → `madoverse-make-miniature --screens config/sample/madoverse/screens-mbp14-full.json --kind door-rain ...` → `--validate-pack` | pass（問題0件、被覆の穴・硬い端・裏面0、動きの費用0.86 ms） |

`./build/madoverse-render-landscape --scene scenes/landscapes/rainy-valley --equirect-width 4096 --view-width 7680 --view-height 4320 --view-hfov 80 --view-turn 0,-3 --eye 0,14,0 --spp 8`（本番の大きさ、作業用の一時フォルダへ）：pass、3分13秒。

`python3 tests/madoverse_studio_check.py` は固定のポートを使う。今回は他のセッションと重ならず1回で通った。

### 3.1 madoverse-phase1（4e6b2fb、アプリのUI）の取り込み

4e6b2fb（テーマ・操作帯・メニューバー・ライブラリと取込の窓・顔合わせの重ね・Home・奥行きのライブラリ・アイコン・`startup_alignment` の "on_request"）を
このブランチにマージした。衝突は2つ：`app_ui_macos.mm`（4e6b2fb の新しいメニューの形を保ち、その上に「モード」を、メニューバーの項目と「操作」メニューの両方へ
`modeMenuItem` として載せた）と `madoverse_pack_test.cpp`（M13の実行設定の試験と on_request の試験の両方を残し、試作のプロファイル名 `near` の行を `window` に）。
ライブラリの窓は別のファイル（`library_window_macos.mm`）に移ったので、モードが変わった時の読み直しのために `MVLibraryController` に `refresh` の宣言を足した
（`app_ui_shared_macos.h`）。`runtime.cpp`・`window_app.cpp` は自動で合わさり、on_request と M13 の設定が並ぶ（立体視モードでは眼が顔合わせの前に決まるので、R は窓モードに戻るまで待つ）。
4e6b2fb の `library_window_macos.mm` は試作の `experience_mode`（peek・door）を読む箇所を残している（今のWindowは返さないので、種類は表現から決まる）。

| コマンド | 結果 |
|---|---|
| `make -j8` | pass（48秒。警告は既存の `normalize.cpp` の1件） |
| `make app` | pass（署名と検証まで） |
| `make madoverse-test` | pass（終了0、9分29秒。`madoverse_icon_check.py` を含む。skip 3件は1章の表と同じ既存の条件） |

## 4. ゲートと実機

| ゲート・項目 | 判定 |
|---|---|
| window_mode_software_complete（F57・F58、F54のモード別の設定。T59、T56の再実行、モードの切替） | **pass**（ソフトウェア。GPUはApple M3、合成の素材） |
| window_mode_validated（`window_1_macbook`：窓モードの描画と見え方、18.3節） | **accepted_by_experience**（2026-10-24、利用者の体験。8章）。18.3節の数値（窓モードの描画の更新）は測っていないので not_run のまま、数値の合格とは区別する |
| 立体視モード（M14・M15） | 対象外（この段ではモードを選べて状態が出るまで。スマートフォンの待受・3面の配置・`trick.json`・浮島は別の依頼） |

## 5. 残したこと・決めたこと

- 利用者の雨粒の**強さ**の調整（SPEC 2.4「On／Offと強さを変えられる」）：2026-10-24に足した（7章）。風景ごとのOn／Offはライブラリの `switches` のまま。
- モードの切替は実行設定に保存しない（起動時のモードは `experience` のまま）。最後の風景はモードごとに覚える。
- 雨の強さのゆらぎ（`intensity` の0.55〜1倍、約80秒の周期のノイズ）、雨粒の発生密度（0.8個/cm²×強さ、`max_drops` の1.5倍まで）、屈折の仮の奥行き40 mm は見え方を見て決めた初期値（[defaults.md](defaults.md)）。
- door-* の題名から試作の「どこでもドア：」を外した（新しく作るパックだけ。利用者のライブラリのパックは変えない）。
- 利用者のライブラリ（`local/mac-library`）はv2・v3のパックだけなので、移行なしで窓モードとして読める。実行設定（`local/mac-calibration/runtime-present.json`）に試作のプロファイル名はない。雨の山里（door_rain）は利用者の確認（2026-10-23）の後、下の手順で `local/mac-library/door_rain/1` に入れた（50 MB。風景は同じ引数で描いた本番の大きさの絵を `local/landscapes/` に置いて使った）。`--validate-pack`：pass（問題0件、被覆の穴・硬い端・裏面0、動きの費用0.46 ms）。いまインストールされているアプリ（a4981b6、M13の前）はv4の `window` と `glass_drops` を読めないので、M13を `madoverse-phase1` に入れてアプリを入れ直す（`make install-app`）まで、door_rain はライブラリに理由付きで並ぶだけで選べない。

## 6. 利用者に頼む確認（window_1_macbook）

雨の山里をライブラリに入れる（`local/mac-library` に書く。2026-10-23に利用者の確認の後に実行済み）：

```sh
make build/madoverse-render-landscape build/madoverse-make-miniature
build/madoverse-render-landscape --scene scenes/landscapes/rainy-valley --out local/landscapes --name rain \
    --equirect-width 4096 --view-width 7680 --view-height 4320 --view-hfov 80 --view-turn 0,-3 --eye 0,14,0 --spp 8
build/madoverse-make-miniature --screens config/sample/madoverse/screens-mbp14-full.json --library local/mac-library \
    --kind door-rain --far local/landscapes/rain_view_hfov80_7680x4320.png --far-hfov 80 --far-turn 0,-3 \
    --sky local/landscapes/rain_equirect_4096x2048.png --horizon-drop 4 --landscape rainy-valley
```

確かめてほしいこと：窓モードで door_fuji・door_sea・door_rain を切り替えて、遠景が遠くに、手すりや植物が手前に見え、頭の動きで絵が滑らないか。
雨の山里で、ガラスの雨粒が眼を動かしても画面に貼り付いて見えるか、粒の中に景色が逆さに映るか、大きな粒が流れ落ちるか、雨音と雨の強弱がそろっているか。
メニューの「モード」で窓モードに印が付き、立体視モードが理由付きで選べないこと。数値の受入値（18.3節の「窓モードの描画」）は not_run のまま。

## 7. 利用者の雨（2026-10-24、ブランチ `claude/m13-rain-strength`、madoverse-phase1 の 5b60306 から）

SPEC 2.4「雨粒は風景ごとの既定に加え、利用者がOn／Offと強さを変えられる」。

| 対象 | ファイル | 内容 |
|---|---|---|
| 強さの計算 | `motion.cpp`（`userIntensity`・`rainStrength`・`rainLinkScale`・`evaluateMotion` の `rainScale`）、`glass_drops.cpp` | 利用者の倍率（0〜2）を風景の `intensity` に掛ける（強さは1まで）。雨粒の数、`rain_link` の雨の粒子（倍率を下げると間引き、上げると最大で全部）が同じ関数でそろう |
| 雨音 | `sound.cpp`（`followRainScale`） | Windowの倍率を混ぜる時に読む（すぐ変わる）。土台の音と点音源（点音源は鳴る時に掛けるので、作り置きの出来事にも効く）。倍率0で無音、2で最大+6 dB |
| 描画 | `frame.hpp`（`glassDropsOn`・`rainScale`）、`raster.cpp`、`preview.cpp` | 巡回ごとの設定で描く。雨粒を消すと粒は描かない（雨と雨音は続く）。プレビューも同じ実行設定で描く（実表示と一致） |
| 設定とAPI | `runtime.cpp`（`glass_drops: {"enabled", "scale"}`）、`window_app.cpp`（`POST /api/v1/glass-drops`、状態の `glass_drops_setting` と `glass_drops.shown`・`user_intensity`） | 状態を変える要求なので7.2節のHost・Origin・トークンの検査を通る。実行設定に保存し、次の起動でも同じ |
| アプリ | `app_ui_macos.mm` | メニューバーの項目：風景に雨粒があるとき「ガラスの雨粒」のスイッチと「雨」のスライダー（0〜200、風景のまま100）。「操作」メニュー：「雨」（ガラスの雨粒のOn／Off、雨なし・弱い・ふつう・強い・とても強い）。どちらもAPIを呼ぶだけ |

**保存先を実行設定にした理由**：音量と同じく、風景をまたいで効く見る人の好み（11.3節の「通常の操作として実行設定に保存」）であり、Windowだけで保存でき、Studioが止まっていても変えられる。
`library.json` はStudioが書く（ライブラリの窓の要素のOn／Off）ので、Windowが同じファイルに書くと書き込みがぶつかる。風景ごとのOn／Offは今までどおり `library.json` の `switches`。
記録再生は描画時の設定を記録しない（再生時の設定で描く）。

| 試験 | 結果 |
|---|---|
| `./build/madoverse-pack-test`：実行設定の `glass_drops`（既定、読込、書き戻し、範囲外・未知のキー・型の拒否） | pass |
| `./build/madoverse-scene-test`：倍率と強さ・共有の割合・雨の粒子の数・雨粒の数（CPU）、GPUで雨粒を消すと・雨なしで粒のない絵と同じ、雨を弱めると描く粒が減る | pass |
| `./build/madoverse-sound-test`：倍率0.5で雨音−6 dB・つながった点音源も（作り置きでも）−6 dB、2で+6 dB、0で無音、つながっていない音は変わらない | pass |
| `python3 tests/madoverse_motion_check.py`（`test_t59_status_and_pause`）：一時停止中に倍率0.1と2で描く粒の数、強さの表示、0で雨なし、Offで粒なし、実行設定への保存と次の起動、不正な本文の400、トークン・Originのない要求の403 | pass |
| `make -j8`・`make app` | pass（警告は既存の `normalize.cpp` の1件。アプリは署名と検証まで） |
| `make madoverse-test` | pass（終了0、13分6秒。skip 4件はどれも既存の条件：GPUが速い、YuNet・深度モデルがこのworktreeにない、ミニチュアの参照の比較は `MADOVERSE_MINIATURE_REFERENCE` がないとき） |

アプリのメニューの見え方と操作、雨の見え方・聞こえ方（`window_1_macbook`）は利用者の確認待ち（not_run）。

madoverse-phase1（7e46935：M14 の PhoneGateway の直し、M15 の判定の Window への組み込み、スマホのアプリ）をこのブランチに取り込んだ。衝突は `window_app.cpp` の1か所
（音の場面を作る所：M15 は判定の合図を渡すために `in->sound` を持ち、こちらは利用者の雨の倍率をつなぐ。M15 の `in->sound` に `followRainScale` を足して両方残した）。
`make -j8`・`make app`：pass。`make madoverse-test`：pass（終了0、12分35秒、Pythonの試験21本すべてOK。skip は上と同じ既存の条件）。

## 8. 実機での確認（2026-10-24、`window_1_macbook`、利用者の体験）

Madoverse.app を `madoverse-phase1` の 6e6e2b5 で入れ直し（`make`・`make install-app`）、`app.json` の `--audio-backend none` を `default` に変えて
（`scripts/install-app.sh` も新しい `app.json` では `default`、f1f8c98）、利用者が窓モードを確かめた。利用者の言葉「全て大丈夫でした」。

| 確かめたこと | 結果 |
|---|---|
| 音が鳴る（雨の山里など、音の付いた風景） | pass（体験） |
| 雨の強さを変えられる（メニューバーの「雨」のスライダー） | pass（体験） |
| 富士・地中海・雨の山里で、遠景が遠くに、手すりや植物が手前に見え、頭の動きで絵が滑らない | pass（体験） |
| 雨粒が画面に貼り付いて見え、粒の中に景色が逆さに映り、大きな粒が流れ落ちる | pass（体験） |
| 雨音と雨の強弱がそろう（スライダーで変えたときも） | pass（体験） |
| メニューの「モード」で窓モードに印が付き、立体視モードが理由付きで選べない | pass（体験） |
| 18.3節の数値（描画の更新が巡回を割らない、雨粒の止まり・跳び） | not_run（測っていない） |

M12と同じく、体験による受け入れ（accepted_by_experience）として残し、数値の受入値による window_mode_validated の合格とは区別する（SPEC 0.5節）。

## 9. 処理の様子の表示（2026-10-26、ブランチ `claude/window-debug-view`）

利用者「窓モードについて、画面の左上とかに実際に途中にどのような処理をしているのかが分かる画像も同時に表示できるようにしておいてほしい」。
SPEC 14.1節の「処理の様子」。`src/madoverse/window_app.cpp` の `composeDebugInset`（カメラの推論のスレッドで最大15回／秒。カメラがない時は専用のスレッドで10回／秒）。
主面の左上、幅40%、不透明度0.94（線形の光で混ぜるので、暗い板に景色が少し透ける。利用者「透けて見えてるので大丈夫」「元に戻して」で、この透け方のまま）。顔合わせの間は顔合わせの絵が優先。

| 切り替え | 方法 |
|---|---|
| 画面 | D |
| アプリのメニュー | 「処理の様子を表示（D）」（メニューバーとアプリの「操作」）。四隅のキーの案内に「D 処理の様子」 |
| API | `POST /api/v1/debug-view {"enabled": true\|false}`、状態は `/api/v1/status` の `debug_view`（`enabled`・`available`：窓モード・`camera`：映像あり） |
| 起動 | `madoverse-window --run ... --debug-view` |

試験（このMac、ソフトの描画）：`tests/madoverse_scene_app_check.py` の `test_app_controls_api`（切り替えのAPI：トークンなしは403、不正な本文は400、状態）と
`test_processing_view_drawn_at_the_top_left`（`--debug-view` で主面の左上の50%以上の画素が変わり、残りは変わらない）：pass。
カメラの映像を重ねた絵（顔の枠・5点・解いた眼）は、このセッションのコマンドラインにカメラの許可がないため not_run（アプリで利用者が確認）。

### 9.1 立体視モード（2026-10-26）

利用者「アプリで試してみました。立体視モードでも同じようなものを実装して欲しい」。`composeStereoDebugInset`（専用のスレッドで10回／秒）。
スマートフォンは映像を送らない（SPEC 13.6）ので、①は届いた印の角（黄）と、Windowが解いた姿勢から描き戻した印（緑、スマホに向いている印だけ。
見えた印は太く、見えない印は細く）で、両方が重なれば姿勢が正しい。上の中央に出し（四隅の画面の印を隠さない）、主面がスマホから裏向きの時は
この巡回で描く最初の面に出す。状態の `debug_view` に `mode`。

試験：`tests/madoverse_game_check.py` の `test_processing_view_in_the_stereo_mode`（図形の視点の固定の眼、主面Aは裏向きで描かれない：
描く最初の面の上の中央の50%以上が変わり、四隅とほかの面は変わらない）：pass。模擬スマートフォン（`madoverse-phone-mock`、ループバック）で
描いた絵を目で確認：届いた角と描き戻した印は0.5 px以内で重なった（印0の4隅で比較）。実際のiPhoneでは not_run。

