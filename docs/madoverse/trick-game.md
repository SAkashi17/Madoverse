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
2. 回転：図形の上を、中心の位置で画像へ投影した向き（中心と、中心から少し上の点の像）と、画面の上（回転を反映）との角度が `roll_tolerance_deg` 以内。符号は画面で時計回りが＋。
3. 照準：中心の像と、見せている部分の中心との距離／見せている部分の短辺 が `aim_tolerance_ratio` 以内。
4. 画角：外接球（部品の全頂点の中心からの最大距離）が、光学中心と「見せている部分を短辺の `margin_ratio` だけ内側へ寄せた4辺」が作る4平面の内側に、半径以上入っている（ピンホールでは厳密）。
   かつ、外接球の像の直径（2 f tan(asin(r/d))、f は短辺の向きの焦点距離）／短辺 が `min_size_ratio` 以上。
5. 追跡中。

- 状態は図形ごとの「条件を満たし始めた時刻」と「クリアした図形」だけ。全部の条件を満たす巡回が続き、`timeNs − 満たし始めた時刻 ≥ hold_s` になった巡回でクリア。
  1巡回でも外れれば数え直す。時刻が戻れば（記録再生のシーク）その時刻から数え直す。`hold_s` 0 は最初に満たした巡回でクリア。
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
| Windowの巡回での判定・`experience.game`・スマートフォンへの `game`・`cleared` | M14のマージ後 | not_run |
| 実機（iPhone・3画面）での判定 | stereo_mode_validated | not_run |

いずれも合成の軌跡・合成のパック・ソフトの描画で、実機・実際のスマートフォンの合格ではない（SPEC 0.5節）。

## 5. Windowへの組み込みの差し込み口（M14のマージ後）

```cpp
// 立体視のパックへ切り替えたとき（ゲームがあれば）
TrickPack tp = loadTrickPack(pack);
TrickProgressStore store(defaultTrickProgressPath());          // 記録再生では書かない
TrickJudge judge(tp.game, tp.boundingRadii, store.found(pack.id, pack.version)); // 記録再生は記録の始めの見つけた図形から
std::vector<EffectCue> motionCues, soundCues;                   // このパックを開いてからのきっかけ

// 巡回ごと（眼が決まった後、ViewFamily を作る前）
TrickView v;  // timeNs = eye.renderNs、motionTimeNs = family.motionTimeNs、tracking = 眼の状態が phone の追跡中、
              // worldFromCamera = {平滑化した向き, eye.renderEyeWorldM}、intrinsics・displayRotationDeg・shown = 最新の markers から
TrickCycle c = judge.update(v);
for (const TrickClear& k : c.cleared) {
    store.markFound(pack.id, pack.version, k.figureId);
    const TrickCues cues = trickClearCues(*judge.figure(k.figureId), k);
    motionCues += cues.motion; soundCues += cues.sound;
    soundScene->setCues(soundCues);                             // 音の混合へ
    phone.send(cleared{k.figureId});                            // スマートフォンの演出・振動
}
family.cues = motionCues;
if (!c.hintFigure.empty()) family.glows = trickHintGlows(*judge.figure(c.hintFigure), c.hint);
status.experience.game = trickGameJson(judge, c);               // スマートフォンの game も同じ形（10 Hzまで）
// やり直し：judge.reset(); store.reset(pack.id, pack.version); motionCues.clear(); soundCues.clear();
```

- 眼のログ（M14の担当）には、判定を再現するために、向き・内部・画面の回転・見せている部分・追跡の状態を残す。記録再生はこれから `TrickView` を作り直す。
- 切替（パック・モード）のときはきっかけを捨てる。一時停止の間も判定は続き、効果は動きの時刻とともに止まる（再開で続く）。
- **M14・スマホのアプリと合わせること**：画面の回転の向き（ここでは「センサーの画像を時計回りに回す角度」）と、見せている部分 `shown` をスマートフォンが送ること
  （`hello` か `markers`）。縦持ちの全画面（9:19.5）では短辺が1440から約890画素になり、画角の条件が大きく変わる。

## 6. 全体の試験（2026-10-23、macOS、ほかのセッションも同じMacでビルド・試験をしていた）

- `XDG_STATE_HOME=<専用> make -j4 madoverse-test`：`madoverse_motion_check.py` の手前まで全部合格（C++の試験・JS・Pythonの6本）。
  `madoverse_motion_check.py` の `test_t56_validate_with_motion_phases` だけが、`rain_lab` の動きの描画費用 4.77 ms（上限4 ms）で落ちた（穴・層の端・裏面は0）。
  そのときの負荷平均は16〜18。
- その試験を単独で走らせ直して合格。`rain_lab` の費用を、このビルドと変更前のビルド（同じMacの本体の作業コピー、M14のマージ前）で交互に3回ずつ測ると、
  このビルド 2.47・2.19・1.63 ms、変更前 2.04・2.26・1.74 ms で差はない（シェーダーに足したのは `glowAdd` の積和1つ）。混雑による落ちと判断した。
- `make` は最初の失敗で止まるので、`madoverse_motion_check.py` から後の行（`make -n madoverse-test` の残り）を続けて走らせ、全部合格
  （motion・sound・miniature・island・trick・modes・markers・operations・launcher・icon・import・import client・studio・studio relay。スキップはもとからの1件ずつ）。
- 結果：**pass**（上の1件は負荷による時間の超過で、単独の再実行で合格）。

## 7. 提案だけ（生成ツールの担当へ）

- `madoverse-make-island` の出力に、図形ごとの `glow`（`cue` 付き、部品を光らせる。例：`{"id":"drop_glow","type":"glow","nodes":[部品],"colour":[1,0.85,0.45],
  "strength":0.8,"cue":{"duration_s":3,"fade_in_s":0.2,"fade_out_s":1}}`）と、trick.json の `effect.motion_ids` を足すと、クリアで部品が光る
  （`tests/madoverse_trick_check.py` で同じ形を確かめた）。音は sound.json の `cues` と、合成のチャイムの素材（`madoverse-make-sounds` に足す、CC0）が要る。
- `docs/madoverse/pack-format.md` の9章（motion.json）・10章（sound.json）・11章（trick.json）は、`madoverse-phase1` へのマージのときに `glow`・`cue`・`cues`・`game` の検査を書き足した。
- 光り方・音・長さは利用者の確認待ち。
