# M15 トリックアートの判定・パックの検査・クリアの演出のきっかけ（2026-10-23）

SPEC 6.7節・6.8節・6.10節・18.2節（T63）・19章のM15のうち、判定（TrickJudge）・パックの検査・クリアの演出のきっかけの記録。
浮島と図形の生成は [stereo-island.md](stereo-island.md)、スマートフォンの姿勢は [phone-markers.md](phone-markers.md)。
Windowの巡回への組み込みは、M14（眼の出所 `phone`）のマージ後にする（5節に差し込み口）。食い違ったらSPECが正しい。

## 1. 判定（`include/madoverse/trick_judge.hpp`）

巡回ごとに `TrickView` を受け取る。

| 項目 | 内容 |
|---|---|
| `timeNs` | 巡回の時刻（`RenderEye::renderNs`。単調、眼のログで記録・再生される）。`hold_s` はこれで数える |
| `motionTimeNs` | 巡回の動きの時刻（`ViewFamily::motionTimeNs`）。クリアの効果はここから始まる |
| `tracking` | スマートフォンの姿勢が追跡中（`phone_stale`・`phone_lost`・`phone_disconnected` ではない、SPEC 10.7節） |
| `worldFromCamera` | OpenCVのカメラの軸（x右・y下・z前）からWへ。`t` は描画に使った眼（光学中心）、`r` は別に平滑化した向き |
| `intrinsics` | センサーの画像（印の角を測った画像）の画素の内部。歪みは無視する |
| `displayRotationDeg` | センサーの画像をスマートフォンの画面で時計回りに回す角度（0・90・180・270）。90なら画像の左端が画面の上 |
| `shown` | 画面に見せている部分（aspect fill の切り取り）をセンサーの画素で。空なら画像の全体 |

条件（SPEC 6.10節）：
1. 向きと距離：中心から光学中心への向きと `view_direction` の角度が `tolerance_deg` 以内、距離が `distance_m` の範囲。
2. 回転：図形の上を、中心の位置で画像へ投影した向き（中心と、中心から少し上の点の像）と、画面のいちばん近い辺（画面の上を回転を反映して求め、そこから90°ずつ）との角度が `roll_tolerance_deg` 以内。縦持ち・横持ち・逆さのどれでもよい（2026-10-26、11節）。符号は画面で時計回りが＋。
3. 照準：中心の像と、見せている部分の中心との距離／見せている部分の短辺 が `aim_tolerance_ratio` 以内。
4. 画角：外接球（部品の全頂点の中心からの最大距離）が、光学中心と「見せている部分を短辺の `margin_ratio` だけ内側へ寄せた4辺」が作る4平面の内側に、半径以上入っている（ピンホールでは厳密）。
   かつ、外接球の像の直径（2 f tan(asin(r/d))、f は短辺の向きの焦点距離）／短辺 が `min_size_ratio` 以上。
5. 追跡中。

- 状態は図形ごとの「条件を満たし始めた時刻」と「クリアした図形」だけ。全部の条件を満たす巡回が続き、`timeNs − 満たし始めた時刻 ≥ hold_s` になった巡回でクリア。
  外れてから `kTrickHoldGraceNs`（0.3秒）までに戻れば続けて数え、それより長く外れたら数え直す（2026-10-26、11節）。時刻が戻れば（記録再生のシーク）その時刻から数え直す。`hold_s` 0 は最初に満たした巡回でクリア。
- `order: sequential` は最初の未クリアの図形だけを判定し、ヒントもその図形だけ。`free` はクリアしていない全図形。
- ヒント（`hint: soft`）：向きの差 θ に対して clamp((4·tol − θ) / (3·tol), 0, 1)。許容の4倍で0、許容で1、追跡中でなければ0。方向は示さない。
  3画面の光は部品に淡い金色（sRGB [1, 0.93, 0.72]）で最大 0.12（線形で足す量）× 強さ（`trickHintGlows`、`ViewFamily::glows` で描く）。
- クリアは巡回の時刻と動きの時刻を持つ。`trickClearCues` が `effect.motion_ids`・`sound_ids` をその動きの時刻のきっかけにする。
- 状態の形（`trickGameJson`、`/api/v1/status` の `experience.game` とスマートフォンの `game`）：`order`・`hint_mode`・`found`・`total`・`complete`・
  `figures`（`id`・`title`・`found`・`in_play`）・`hint`（`figure`・`strength`）・`holding`（`figure`・`held_s`・`hold_s`、なければ null）・`cleared_now`。
- 進み具合（`TrickProgressStore`）：`<XDG_STATE_HOME または ~/.local/state>/madoverse/trick-progress.json`（`window-state.json` の隣、macOSのアプリは
  XDG_STATE_HOME で Application Support）。`{"schema_version":1,"packs":{"<pack id>":{"<版>":{"found":["drop",...]}}}}`。厳密に読み（形の違いは誤り）、
  原子的に書く。やり直しは `reset(pack, 版)`。判定は見つけた図形から始める（今の trick.json にない id は忘れる）。

## 2. きっかけで始まる効果（SPEC 6.7節・6.8節の拡張、形は利用者の確認待ち）

`motion.json`（`schemas/motion.schema.json`、`src/madoverse/motion.cpp`）：

```json
{"id": "drop_glow", "type": "glow", "nodes": ["drop_01", "drop_02"], "colour": [1.0, 0.85, 0.45], "strength": 0.8,
 "pulse_hz": 0, "cue": {"duration_s": 3, "fade_in_s": 0.2, "fade_out_s": 1}}
```

- `glow`：ノード（メッシュ・レイヤー、方向の背景は不可）全体に光を足す。シェーダーで `c.rgb += glowAdd * c.a`（覆いに比例、`colour` は線形へ直す）。
- `cue` があれば、きっかけ（`EffectCue {id, startNs}`）の後だけ、きっかけからの時間 s の関数として動く：0〜`fade_in_s` で滑らかに上がり、最後の `fade_out_s` で下がり、
  `duration_s` で終わる。後のきっかけは始め直す。`cue` がなければ常に一定（`pulse_hz` > 0 なら 0.75〜1倍で脈打つ）。今の版で `cue` を持てるのは `glow` だけ
  （ほかの型に書けば誤り）。`evaluateMotion(..., cues)` は動きの時刻ときっかけだけの関数。
- `sound.json`（`schemas/sound.schema.json`、`src/madoverse/sound.cpp`）：`cues`（最大16）の各音は、きっかけごとに `delay_s` 後に1回鳴る。
  キーは `id`・`asset_ids`・`azimuth_deg`（既定0）・`elevation_deg`・`distance_m`（既定1）・`gain_db`（既定−12）・`delay_s`（既定0）・`enabled`。
  素材は種・id・きっかけの時刻で選ぶ。定位・高域・両端10 msのフェードは点音源と同じ。`SoundScene::setCues` はどのスレッドからでもよく、`render()` は
  始めた時のきっかけを使う。idは土台の音・点音源と重ならない。`--validate-pack` は素材が30秒以下かを見る。
- 描画：`ViewFamily::cues`（そこまでのきっかけ）と `ViewFamily::glows`（その巡回のゲームの光＝ヒント）。巡回で1回評価し、全面に同じものを渡す。
  プレビューは `madoverse-window --render-preview ... --cue ID@TIME_NS`（何度でも）。
- 音のきっかけは、音の出力がすでに描いた先の分（コールバック1回分、約10〜20 ms）を落とすことがある。音はきっかけの時刻の関数なので、残りは正しい時刻に鳴る。

## 3. パックの検査（`include/madoverse/trick_pack.hpp`、`--validate-pack` の `game`）

- trick.json を読み（スキーマと同じ厳しさ）、各図形の部品が manifest のノード（メッシュ・レイヤー、方向の背景でない）か。
- `effect.motion_ids` が motion.json の `cue` 付きの `glow`、`effect.sound_ids` が sound.json の `cues` にあるか（クリアで始められないものは誤り）。
- `--screens` があれば、trick.json を T_W_S でWへ直し、全メッシュ（GLB・.mesh）とレイヤー（2つの三角形）をWで読み、`checkTrickGeometry` の (a)〜(e) と
  生成ツールと同じ追加の検査（許容の半分で形が崩れない、iPhoneの広角で収まる）。問題はすべて誤り。`--screens` がなければ幾何は `not_run`（警告）。
- 立体視のパックで必須面が3でない面の設定には警告。

## 4. 試験と結果（2026-10-23、macOS、MacBook Pro）

| 試験 | 内容 | 結果 |
|---|---|---|
| `build/madoverse-trick-judge-test`（`make madoverse-test`） | T63の判定：合成のカメラで、範囲の中心で全条件が成り立ち、向き・距離（遠・近）・回転（±40°）・照準（短辺の0.12）・画角（小さすぎ・はみ出し）・追跡を1つずつ外すとその条件だけが外れる。許容の内側では成り立つ。60 Hzの軌跡で、0.5 s保った最初の巡回でクリア、0.4 sでは不可、1つ外した1秒は不可、1巡回の追跡の途切れ・時刻の戻りで数え直し、`hold_s` 0。記録再生：揺れる軌跡（追跡の途切れを含む）を17桁の文字で書いて読み直し、同じ図形が同じ時刻・同じ動きの時刻にクリアし、全巡回のヒントが一致。縦持ち（回転90°だけが合う）、切り取りの短辺・狭すぎる切り取り・ずれた切り取りの照準。ヒントの値・none・追跡なし、sequential・free・やり直し・進み具合からの開始、状態のJSON、クリアのきっかけ、進み具合のファイル（版・パック別、やり直し、壊れたファイルの拒否、既定の場所）。`glow` の読込と8つの拒否、きっかけの前・中（色と強さ）・フェード・後、全ノード同じ、評価の順・並びに依らない、後のきっかけで始め直し。きっかけの音の読込と4つの拒否、きっかけなしは無音、`delay_s` 後の標本で始まる、区切り方を変えても同じ標本、定位、2回のきっかけで2回、別のシーンでも同じ標本。合成のパック（GLB・T_W_S が平行移動）で `checkTrickPack` が合格し、存在しない部品・届かない視点・箱の縁で切れる・外れた方向でも形になる・範囲の重なる・`cue` のない効果・未知の動き・未知の音・壊れた trick.json をそれぞれ不合格 | pass（156件） |
| `tests/madoverse_trick_check.py`（同） | 生成した島（v4）が `--validate-pack --screens screens-stereo.json` の `game` で3図形とも合格、`--screens` なしは `not_run`。存在しない部品・届かない視点・範囲の重なる図形・`cue` のない glow・未知の音で終了コード2。部品に `cue` 付きの glow を付けた島で、`--render-preview --cue` が同じ時刻・きっかけで同じ画（全面）、きっかけの前・効果の後・`cue` のない効果のきっかけ・未知のidはきっかけなしと同じ画、光る間は面Aで明るくなるだけ・暖色。スキーマが `glow`・`cues` を表す | pass（4件、15秒） |
| `make madoverse-test` 全体 | 既存の試験と合わせて | pass（6節） |
| クリアの演出の見た目（光の色・強さ・長さ）と音 | 利用者が見て決める | not_run（確認待ち） |
| `tests/madoverse_game_check.py`（`make madoverse-test`、2026-10-24） | 立体視の Window（ループバックの待受、TLS、模擬スマートフォン）で、島の図形の視点へ15°外から近づいて保つ合成の軌跡の印の角を送り、スマートフォンが `game`（ヒントが上がる、保つ割合）と `cleared` を受け、`experience.game` が見つけた図形を数え、glow のきっかけがクリアの動きの時刻から始まり、進み具合のファイルに残り、やり直しで消える。記録の `game.jsonl` を `--game-replay` で再生すると、同じ図形が同じ描画の時刻・動きの時刻にクリアし、進み具合のファイルは書かれない。進み具合のファイルから始める、スマートフォンでない眼ではクリアしない、窓モードはゲームなし・やり直しは409 | pass（2件） |
| 実機（iPhone・3画面）での判定 | stereo_mode_validated | not_run |

いずれも合成の軌跡・合成のパック・ソフトの描画で、実機・実際のスマートフォンの合格ではない（SPEC 0.5節）。

## 5. Windowへの組み込み（2026-10-24、`src/madoverse/window_app.cpp`）

- **シーンの準備**（準備のスレッド）：立体視のパックに `game_file` があれば `loadTrickPack`（trick.json を T_W_S でWへ、メッシュをWで、外接球の半径）。
  読めなければ警告にして、島は見られる（`experience.game.state` が `error`）。`sound.json` の混合（`SoundScene`）は、きっかけを渡すために持っておく。
- **シーンの切替**（`commit` の `startGame`）：判定（`TrickJudge`）を、進み具合のファイル（`trick-progress.json`）のそのパック・版の見つけた図形から始める。
  きっかけは捨てる。記録再生では、進み具合のファイルを読まず書かず、記録の `start` 行の見つけた図形から始める。
- **巡回ごと**（`cycle` の `updateGame`、眼と動きの時刻が決まった後、`ViewFamily` を描画へ渡す前）：
  - `TrickView`：`timeNs` は描画の眼の `renderNs`、`motionTimeNs` は巡回の動きの時刻。眼の出所が `phone` のときだけ、`PhoneEye::view()`（描画の眼＋平滑化した向き、
    内部、`orientation_deg`）を使い、`tracking` は `view.valid` かつ姿勢の状態が `tracking`。ほかの入力（`--mode fixed`・`trajectory`）は追跡なしとして判定する（クリアしない）。
  - 判定（`judge.update`）。クリアごとに：効果のきっかけ（動きは以後の `ViewFamily::cues`、音は `SoundScene::setCues`）、進み具合のファイル、3画面の知らせ
    （仮の文：「雫を見つけました（1／3）」、全部で「…全部の図形を見つけました」）、スマートフォンへ `cleared`（`figure_id`・`label`・`figures_cleared`・`figures_total`）。
  - 全面に同じ `cues`（クリアの効果）と `glows`（ヒントの光）を渡す。
  - スマートフォンへ `game`（`figures_total`・`figures_cleared`・`figure_id`（保っている図形、なければヒントの図形）・`hold`（`held_s / hold_s`）・`hint`）を
    10 Hzまでと、クリア・やり直しの直後に送る（形は phone-protocol-v1）。
- **状態**：`/api/v1/status` の `experience.game`。`trickGameJson` の項目（`order`・`hint_mode`・`found`・`total`・`complete`・`figures`・`hint`・`holding`・`cleared_now`）に、
  `cues`（`motion`・`sound`：始まった効果のidとその動きの時刻）・`state`（`playing`・`complete`）・`pack_id`・`version`・`clears`・`replay`・`progress_file`・`error`。
  ゲームのない立体視のパックは `{"state":"none"}`（読めなければ `error`）、窓モードは `null`。
- **やり直し**：`POST /api/v1/experience/game {"action":"reset"}`（ループバックのAPI、セッショントークン・Host・Originの検査は他の操作と同じ）。202。
  ゲームがなければ409、記録再生中も409。次の巡回で判定・きっかけ・そのパックの版の進み具合を消し、知らせ（仮：「図形をはじめから探します」）。
- **記録と記録再生**：`--record DIR` の立体視では `DIR/game.jsonl` も書く（版付きのJSON行：`start`（パック・版・見つけた図形）、巡回ごとの `view`（`render_ns`・`motion_ns`・
  `tracking`・向き `r`・眼 `t`・内部 `k`・`rotation_deg`、17桁）、`clear`、`reset`）。`--mode replay --game-replay DIR/game.jsonl` は、描画の眼の記録の時刻
  （`renderNs`）までの記録の `view` を順に全部判定へ入れる（巡回が飛んでも同じ巡回でクリアする）。クリアの時刻と動きの時刻は記録と同じで、効果も同じ動きの時刻から始まる。
- 一時停止の間も判定は続き、効果は動きの時刻とともに止まる（再開で続く）。シーン・モードの切替でゲームは新しく始まる。
- 模擬スマートフォン `madoverse-phone-mock` に `--path`（`t,ex,ey,ez,tx,ty,tz` の行、区分線形）・`--up`・`--orientation-deg` を足した（どれもなければ今までのカメラ）。

### 5.1 M14・スマホのアプリと合わせること

- 画面の回転：`markers` の `image.orientation_deg`（時計回り）をそのまま `displayRotationDeg` に使う（同じ向きの決まり）。
- 画面に見せている部分（aspect fill の切り取り）は、今の通信の形（v1）にない。今は画像の全体で照準と画角を判定する。縦持ちの全画面（9:19.5）では、
  見えている短辺は約890画素で、全体（1440画素）で判定すると、画面からはみ出す図形もクリアになりうる。送るなら `markers.image` に
  `shown: [x, y, w, h]`（センサーの画素）を足す案（利用者・スマホのアプリのセッションと決める）。

## 6. 全体の試験（2026-10-23、macOS、ほかのセッションも同じMacでビルド・試験をしていた）

- `XDG_STATE_HOME=<専用> make -j4 madoverse-test`：`madoverse_motion_check.py` の手前まで全部合格（C++の試験・JS・Pythonの6本）。
  `madoverse_motion_check.py` の `test_t56_validate_with_motion_phases` だけが、`rain_lab` の動きの描画費用 4.77 ms（上限4 ms）で落ちた（穴・層の端・裏面は0）。
  そのときの負荷平均は16〜18。
- その試験を単独で走らせ直して合格。`rain_lab` の費用を、このビルドと変更前のビルド（同じMacの本体の作業コピー、M14のマージ前）で交互に3回ずつ測ると、
  このビルド 2.47・2.19・1.63 ms、変更前 2.04・2.26・1.74 ms で差はない（シェーダーに足したのは `glowAdd` の積和1つ）。混雑による落ちと判断した。
- `make` は最初の失敗で止まるので、`madoverse_motion_check.py` から後の行（`make -n madoverse-test` の残り）を続けて走らせ、全部合格
  （motion・sound・miniature・island・trick・modes・markers・operations・launcher・icon・import・import client・studio・studio relay。スキップはもとからの1件ずつ）。
- 結果：**pass**（上の1件は負荷による時間の超過で、単独の再実行で合格）。

### 6.1 Windowへの組み込みの後（2026-10-24）

- 組み込み（9375916）の後の `make madoverse-test`：`madoverse_modes_check.py` が M13 の仮の値 `"not_started"` を期待して落ちたので、ゲームのない立体視のパックの
  `none` に直した。`madoverse_studio_check.py` は、別のセッションの Studio の試験と同じ時刻に走ってポートが取り合いになり（Address already in use）、
  それが終わってから単独で走らせ直して合格。
- M14の直し 9dfd8b6 を含む madoverse-phase1（2b71d8b）を取り込んだ後（f31b59f）：`make`・`make app`（`build/Madoverse.app`、入れてはいない）・
  `make madoverse-test` がすべて1回で合格（失敗0）。

## 7. 提案だけ（生成ツールの担当へ）

- `madoverse-make-island` の出力に、図形ごとの `glow`（`cue` 付き、部品を光らせる。例：`{"id":"drop_glow","type":"glow","nodes":[部品],"colour":[1,0.85,0.45],
  "strength":0.8,"cue":{"duration_s":3,"fade_in_s":0.2,"fade_out_s":1}}`）と、trick.json の `effect.motion_ids` を足すと、クリアで部品が光る
  （`tests/madoverse_trick_check.py` で同じ形を確かめた）。音は sound.json の `cues` と、合成のチャイムの素材（`madoverse-make-sounds` に足す、CC0）が要る。
- `docs/madoverse/pack-format.md` の9章（motion.json）・10章（sound.json）・11章（trick.json）は、`madoverse-phase1` へのマージのときに `glow`・`cue`・`cues`・`game` の検査を書き足した。
- 光り方・音・長さは利用者の確認待ち。
- 2026-10-26：生成ツールが図形ごとの `glow`（強さ0.7、1.5 Hz、3秒）と `effect`、`sound.json` の `cues`（合成の `bell_1` を `chime` と `fanfare` に）を
  出すようになった。島の変化（`reveal`・`conceal`・`after`）も足した（[stereo-island.md](stereo-island.md) 2.5節・9節）。

## 8. 利用者に決めてもらうこと（仮の値で進めている、2026-10-24）

| 項目 | 今の仮の値 | 決めること |
|---|---|---|
| クリアの光 | 試験と提案では部品に `glow`：色 [1, 0.85, 0.45]、強さ0.8、3秒（0.2秒で上がり、最後の1秒で下がる）。生成ツールはまだ `glow` と `effect` を出さない | 色・強さ・長さ、脈打たせるか。生成ツールに出させるか（7節） |
| クリアの音 | なし（`sound.json` の `cues` の形だけある） | チャイムを合成して入れるか（`madoverse-make-sounds`、CC0）、音の高さ・長さ |
| ヒントの光 | 部品に淡い金色、最大0.12（線形で足す量）、許容の4倍で0から許容で1まで直線 | 強さ・色・近づき方の曲線 |
| 3画面の知らせの文 | 「雫を見つけました（1／3）」、全部で「雫を見つけました。全部の図形を見つけました」、やり直しで「図形をはじめから探します」 | 文と出し方（知らせの帯か、別の演出か） |
| スマートフォンに見せている部分 | 通信の形（v1）にないので、画像の全体で照準・画角を判定 | `markers.image` に `shown`（切り取りの長方形）を足すか（5.1節）。縦持ちの全画面では、画面からはみ出す図形もクリアになりうる |
| 進み具合の単位 | パックidと版ごと（版が上がると、はじめから） | 版をまたいで同じ図形のidを引き継ぐか |
| `motion.json` の `glow`・`cue`、`sound.json` の `cues` の形 | SPEC 6.7・6.8節に提案として追記 | この形でよいか |
| 立体視でスマートフォン以外の眼（`--mode fixed`・`trajectory`） | 追跡なしとして判定（クリアしない） | 試しのために、固定の眼でも判定する入力を作るか |

## 9. 島の変化（2026-10-26、利用者「1（島が変わる）から始めて」）

SPEC 6.10節の「島の変化」。形式は [pack-format.md](pack-format.md) 11章、島の側（どのノードが何か）は [stereo-island.md](stereo-island.md) 2.5節。

- 判定：`TrickJudge::available(id)` は `after` の図形をすべて見つけた図形だけ真。判定（`inPlay`）は見つけていない、かつ `available` の図形だけを扱う
  （`order: sequential` の「最初の未クリア」もその中から）。`trickGameJson` は `available` でない図形を `hidden` に挙げる（`/api/v1/status` の `experience.game`）。
- 大きさ：`trickNodeScales(game, clearMotionNs, motionTimeNs)`（`include/madoverse/trick_judge.hpp`）がノードごとの大きさを返す。`reveal` は
  クリアから `kTrickRevealS`（1.5秒）で0から1へ（少し行き過ぎる曲線）、`conceal` は `kTrickConcealS`（1.0秒）で1から0へ（滑らか）、隠し図形の部品は
  最後の `after` のクリアから `kTrickRevealS` で現れる。初めから見つけていた図形は `kTrickFoundBefore`（ずっと前）にクリアしたとして扱う。
  Window は大きさ1のノードに変換を足さない。
- Window：`clearFigure` がクリアの動きの時刻を覚え（`gameClearTimes`）、`startGame` で進み具合から見つけていた図形を `kTrickFoundBefore` に、`resetGame` で
  空にする。巡回ごとに `ViewFamily::nodeTransforms` へ、ノードの外接箱の中心（`TrickPack::nodeCentres`、W）のまわりの拡大縮小を足す。全面に同じ値。
- プレビュー：`madoverse-window --render-preview --cleared FIGURE[@TIME_NS]`（くり返せる）。パックのゲームを読み、色の描画に同じ大きさを使う。
- パックの検査：`checkTrickPack` は `reveal`・`conceal` がmanifestのメッシュのノードであることも確かめる。読み込み（`parseTrickJson`）は、`after` が自分・
  知らない図形・輪を含むこと、2つの図形が同じノードを出し入れすること、隠し図形の部品をほかの図形と分けることを拒否する。
- 試験：`build/madoverse-trick-test`（往復と拒否）、`build/madoverse-trick-judge-test` の `islandChanges`、`tests/madoverse_island_check.py` の
  `test_the_island_changes_with_the_clears`（生成したパックで、描画が変わること）。すべて合成で、実機の合格ではない（SPEC 0.5節）。

## 10. 光の矢（2026-10-26、利用者「2（射抜く）を足してほしい」）

SPEC 6.10節の `clear: shoot` と13.6節の `shoot`・`shot`。島の側は [stereo-island.md](stereo-island.md) 2.7節、スマホのアプリは
[phone-app.md](phone-app.md) 7章。

- 判定：`TrickJudge::update` は `clear: shoot` では保ってもクリアにせず、条件を満たす図形を `holding`（射れば当たる図形）として返す。
  `TrickJudge::shoot(view)` は、遊べる図形（`available` を含む）のうち条件 (1)〜(5) をすべて満たすものを、照準にいちばん近いものから1つ当てる。
  当たった図形はすぐ見つけたことにし（二度は当たらない）、クリアの時刻は巡回の時刻と動きの時刻に `kTrickArrowS`（0.3秒）を足したもの。
  `clear: hold` では射撃を判定しない（`judged` が偽、Windowは数えるだけ）。
- 矢：`trickViewAim(view)` が照準（見せている部分の中心）を通る向きと画面の上をWで返し、`planTrickShot` が道を決める（照準が表から入る必須面の
  1 cm奥で、照準より約10°下から。当たりは目から図形の中心への線で最初に当たるメッシュの4 mm手前、外れは照準の先0.8 mまでの最初のメッシュか、
  そこで消える。島の変化で大きさが半分未満のノードは無視）。`trickArrowParticles(shot, 動きの時刻)` は、飛ぶ間（初め速く、終わりはゆっくり）の
  12個の光と頭の淡い光、止まった所での閃光と火花の輪（当たりは半径3 cm・14個、外れは1.2 cm・6個、`kTrickBurstS` 0.5秒）。粒子はスマートフォンの
  位置へ向く（`Particle::faceW`）。時刻の関数なので全面・再生で同じ。
- Window：スマホの `shoot` は `phoneFrame` で眼の出来事から外し、その巡回の判定の姿勢（`updateGame` の live の view、再生では直前の view）で
  `shootOn`。`game.jsonl` の `shoot` 行（`seq`・`figure`・`render_ns`・`motion_ns`）、当たりは `clearFigure`（効果・進み具合・知らせ・`cleared`）、
  スマホへ `shot`。飛んでいる矢は16本まで覚え、終わったものから捨てる。`POST /api/v1/experience/game {"action":"shoot"}` も同じ経路（スマホへの
  `shot` はない）。`game` メッセージの `clear`・`ready`（`shoot` で `holding` があるとき）、`shoot` では `hold` は0。
- 状態：`experience.game.clear`、`experience.game.shots`（`count`・`hits`・`ignored`・`flying`）、`experience.phone.counts.shots`・`shots_ignored`。
- 試験（すべて合成・模擬で、実機の合格ではない、SPEC 0.5節）：`build/madoverse-trick-judge-test` の `shooting`（保ってもクリアしない、12°外れ、
  当たりと到着の時刻、二度当たらない、追跡なし、`clear: hold`、隠し図形の順、矢の光の始まり・途中・到着・弾け・終わり・向き・決定性、照準の向き）、
  `build/madoverse-trick-test`（`clear` の往復と拒否）、`build/madoverse-phone-test`（`shoot` の形・往復・拒否、`shot` の形、1秒に5件を超える分の無視）、
  `tests/madoverse_game_check.py` の `test_a_figure_shot_through_the_phone_and_replayed`（模擬スマホが15°外れで1回・視点で1回射る：外れと当たりの
  `shot`、`cleared` 1回、クリアは射撃の0.3秒後、`ready`、API の射撃、記録の再生で同じ射撃とクリア）、`phone/ios/InteropTests/run-window-game.py`
  （本物の `PhoneLink`、24/24）。

## 11. 実機で試して直したこと（2026-10-26の夜、MacBook Pro＋Air＋iPadの3画面、iPhone 17 Pro Max）

利用者：「図形の判定がシビアすぎて、クリアできない」。記録（`local/stereo-air3/record-1/game.jsonl`、判定に渡した巡回の眼・向き・内部）を判定に流し直して、条件ごとに数えた。

- 回転：3図形とも一度も合わなかった。カメラの向きから、利用者はiPhoneを横に持っていた（縦持ちの画面の上が水平、カメラの画像の上がほぼ真上）。アプリはカメラの映像を窓のように見せるので横持ちでも図形はまっすぐ見えるが、判定はアプリの画面の上と比べていたので、雫と星は約90°、鍵（上の面を見下ろす）は約−169°と判定されていた。直したこと：画面のいちばん近い辺と比べる（どの持ち方でもよい）。
- 保つ時間：回転を直しても、条件のそろいは0.46〜0.48秒で毎回途切れた。途切れた巡回で外れていたのはほぼ「追跡中」で、Wi-Fiで約520 msごとに約95 msスマホの姿勢が止まり（[phone-markers.md](phone-markers.md) 10.5節）、そのたびに `phone_stale` になって数え直していた。直したこと：0.3秒までの外れでは数え直さない。
- 距離：雫は中心から約0.77 m、星は約0.46〜0.70 mで見ていて、決まり（雫 0.25〜0.34 m、星 0.30〜0.39 m）より遠い。置き方の測り直しの案内（「少し離れて」）のまま遠くから見ていたとみられる。距離の範囲は変えていない（図形が形になる範囲として生成ツールが決めた値）。
- 直した判定に同じ記録を流すと、鍵はクリアになる（そろいが1.1秒続いた）。雫と星は距離で外れたまま。
- 2回目の試し（直した判定、記録 `record-2`）：鍵と星はクリア（そろいが0.51秒・1.3秒）。雫は向き・回転・照準・収まりはそろったが距離で外れた（中心から0.50〜0.84 m、決まり0.25〜0.34 m）。雫の向きで近づくと中心から約0.42 m（MacBook Proの画面の手前約21 cm）で毎回位置を見失っていた（158回、理由はほぼ「印が見えない」）。雫の視点は画面の手前13 cmで、画面の印だけの構成では届かない所だった。
- 直したこと：浮島の生成で、いちばん近い視点を覗く面から `--min-screen-distance`（既定0.25 m）以上離す（[stereo-island.md](stereo-island.md)）。0.30 mでは今夜の3面でAir越しの星を置けなかった。種1の新しい島：雫は画面の手前約45 cm（中心から0.51〜0.68 m）、星はAirの右約33 cm（0.43〜0.57 m）、鍵はiPadの上約36 cm（0.41〜0.54 m）。前の島は `local/stereo-air3/library-near-20261026`、Airでは `stereo3/library-near` に残した。図形のidが同じで進み具合が引き継がれたので、`POST /api/v1/experience/game {"action": "reset"}` で最初からにした。
- 試験：`madoverse-trick-judge-test`（160項目。どの持ち方でも回転が合うこと、45°傾けると外れること、0.1秒の追跡の途切れでは数え直さず0.35秒では数え直すこと、0.17秒外れても続くこと）、`madoverse_game_check.py`（模擬スマートフォン、3件）、`madoverse_trick_check.py`（4件、生成した島の検査）、`madoverse-remote-test`（85項目、島の絵）。実機：鍵と星のクリアは pass（2回目の試し、Windowの状態で2／3）。新しい島（3回目の試し、記録 `record-3`）で3図形ともクリア：pass（星→鍵→雫、Windowの状態で3／3・完了。利用者「新しい浮島で3つともクリアできた」）。

## 12. ステージの自動の切り替えと、タップで射る（2026-10-26の夜）

利用者：「次のステージに自動的に進みたい」（ステージは新しい浮島と新しい図形、最後は全部クリアで止まる、5ステージ）、「光の矢を射る仕様もあるはずです。スマホの画面をタップして射ることができるようにして」。ステージと新しい図形・光の矢は `claude/stereo-island-cg-16a6a9` にあったので取り込んだ（`c9ee13e`）。

- `trick.json` の `stage`（`number`・`count`・`next`、[pack-format.md](pack-format.md) 11章）。`madoverse-make-island --stage-number N/M --next ID` が書く。
- Window：`clearFigure` で全部見つけたとき、`next` があれば知らせ（「…を見つけました。ステージNをクリア。まもなく次のステージへ」）、`kStageAdvanceNs`（6秒）後に巡回の境で `advanceStage` がライブラリの `next`（最新の版）を通常の場面の要求として出す。最後のステージは「全部のステージをクリアしました」で止まる。`startGame`（どの場面でも）が待ちを取り消す。記録再生では切り替えない。状態 `experience.game.stage`、スマホの `game` の `stage`。
- スマホのアプリ：「射る」のボタンをやめ、`clear: shoot` の間はカメラの映像のどこをタップしても射る（上下の帯のボタンは別）。下に「タップで射る」の札（図形ができている間は金色）と「ステージ n / m　図形 x / y」。
- 別のMacで描く面：ホストは登録済みの描く側への `pack_mismatch` に新しいパックのid・版・SHA-256を添え（[remote-surface.md](remote-surface.md) 9.11節）、`madoverse-remote-renderer --library DIR` はそれを読み直してつなぎ直す。
- 実機（2026-10-26の夜〜27日、MacBook Pro＋Air＋iPadの3画面、iPhone 17 Pro Max、記録 `local/stereo-air3/record-4`）：5ステージ（空・夕焼け・雪・砂漠・夜、どれも4図形・射抜く）を3画面の箱で作り、Airにも写した。ステージ1と2の8図形を射抜いてクリアし、そのたびにWindowが次のステージへ自分で進んだ（pass）。1回目の切り替えではAirの画面が閉じた：Airは夕焼けを読み直したが、つなぎ直しのhelloで面Bの出力の大きさに壊れた値を送り、ホストが `bad_message` で切った（置き方の補正で `screens` を置き換えた後も、前の面を指すポインタを使っていた）。大きさを値で持つように直し、`madoverse_remote_check.py` の `test_the_remote_follows_the_next_pack`（ループバックで同じ失敗を再現）が通るようになった。直した後、Airは雪のステージへの切り替えにもついていった（利用者「次のステージに進んでもAirは続けて描いている」）。
- 試験：`madoverse-trick-test`（94項目、`stage` の往復と拒否）、`madoverse_game_check.py` の `test_the_next_stage_after_the_last_figure`（図形1つの2ステージ。模擬スマホが1つ目を射抜くと、`game` に `stage`、状態の秒読み、6秒後に2つ目へ。2つ目は `next` なし）、`madoverse-remote-test`（89項目、名前付きの `pack_mismatch`、未登録には名前を出さない）、MadoversePhoneKit（24、`game` の `stage`）。実機は not_run。
