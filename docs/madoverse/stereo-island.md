# 立体視モードの浮島とトリックアート（M15のCG、2026-10-23）

SPEC 2.4節・6.9節・6.10節・10.7節・19章のM15のうち、**CG（浮島と図形の生成、3面の配置のサンプル、`trick.json` の形式）だけ**を作った記録。
判定（TrickJudge）、スマートフォンとの接続、眼の出所 `phone`（M14・M15の残り）は作っていない。M13（窓モード、ブランチ `m13-window-mode`）と同時に
進めたので、M13が書き換えるファイル（`mode.cpp`・`pack.cpp`・`runtime.cpp`・`window_app.cpp`・`motion.cpp`・`miniature_main.cpp`・
`app_ui_macos.mm`・`schemas/manifest-v4.schema.json`・`schemas/motion.schema.json`・`docs/madoverse/pack-format.md` など）には触れていない。
食い違ったらSPECが正しい。

## 1. 3面の配置のサンプル（`config/sample/madoverse/screens-stereo.json`）

| 面 | 向き | 左下a [m] | 右下b [m] | 左上c [m] | 法線 |
|---|---|---|---|---|---|
| A（前） | 立てる | [−0.15, −0.15, 0] | [0.15, −0.15, 0] | [−0.15, 0.15, 0] | +Z |
| B（右の横） | 立てる | [0.16, −0.15, −0.01] | [0.16, −0.15, −0.31] | [0.16, 0.15, −0.01] | +X |
| C（上） | 水平 | [−0.15, 0.16, −0.01] | [0.15, 0.16, −0.01] | [−0.15, 0.16, −0.31] | +Y |

- 1辺30 cm の箱（利用者の決定、2026-10-23「箱は30 cmのままで進めてください」）。実機は前と横がMacBook 1台ずつ、上がiPadの予定
  （利用者、2026-10-23）なので、機種が決まったら面の実寸でこのファイルを作り直す（生成ツールは面の配置から箱を求める）。原点はAの中心。有効画像は箱の角から1 cm内側にあり、隣接辺（A右–B左、A上–C下、B上–C右）の
  `gap_m` は約1.41 cm。3面とも必須面、出力は各960×960。
- 箱の中（Aの奥・Bの左・Cの下）が島の空間。
- **観察範囲は箱のまわり**（x −0.45〜0.85、y −0.15〜0.75、z −0.60〜0.85 m。机の高さから上で、箱の外）。SPEC 6.10節(c)・10.7節の通り、
  図形の視点は「観察範囲の中で箱の外」にあり、その図形を通して見る面の表側にあればよい（ほかの面は裏から見えて使わない）。
  最初の版（コミット 96d6c4e）は、今のWindowの決まり（眼が**すべての必須面の表側**、`checkObservation`、SPEC 6.3節）に合わせて、3面が同時に
  見える箱の角の象限だけを観察範囲にしていた。そのため視点がどれも箱の斜め上に寄り、図形は半画角4〜6°と小さかった（利用者「図形が小さい」、
  2026-10-23）。範囲を箱のまわりに広げると、図形は真正面・真横・真上から見えて、半画角7.5〜9.5°（約2倍）になった。
  **Windowで実際に使うには、M14で立体視モードの眼の決まりを改める**（裏から見える面は描かない、箱の中は範囲外、SPEC 10.7節）。
- `madoverse-window --diagnose-geometry config/sample/madoverse/screens-stereo.json --eye 0.45,0.42,0.45 --output DIR` で、基準の眼から3面とも描画可能。

## 2. 生成ツール `madoverse-make-island`

```bash
make build/madoverse-make-island
./build/madoverse-make-island --screens config/sample/madoverse/screens-stereo.json --output build/stereo-island/pack \
    --v3-copy build/stereo-island/pack-v3 --report build/stereo-island/report.json [--seed 1] [--figures drop,star,key] [--tolerance-deg 4]
```

- 出力（`--output`、または `--library DIR` で `DIR/stereo_island/1`）：manifest **v4**（`experience: {"mode":"stereo","game_file":"trick.json"}`、
  SPEC 6.9節）、`trick.json`、`motion.json`（空の雲の `sky_drift` だけ）、`provenance.json`（`authored`、ツール・種・図形・試行・CC0）、
  `media/sky.png`（2048×1024の正距円筒）と `media/sky_mask.png`、`meshes/*.glb`（頂点色の低ポリゴン）。staging に書いてから rename する。
- M13のマージまでWindowは `experience.mode: stereo` を読まないので、`--v3-copy` で **experience を除いたv3の写し**（`trick.json` なし）も書く。
  書き出しの前に、v3の形でmanifestを読み、`checkPackContent`（静的な検査）に通らなければ書かない。
- `--report`（標準出力にも同じJSON）：島の中心と半径、図形ごとの視点・中心・向き・上・距離の範囲・半画角・面・検査 (a)〜(e) の結果と数値、探索の記録。
- 終了コード：0 書いて全図形が合格、3 書いたが検査に落ちた図形がある、1 誤り（何も公開しない）。
- 決定的：同じ種・同じ引数なら同じファイル（8回の生成で全ファイルのSHA-256が一致）。ネットから何も取らない。新しい依存なし（C++17・OpenCV・cgltf）。
- 大きさ：種1で三角形 約3.3万（上限15万）、メッシュのノード41、パック約3.9 MB。生成は約1秒。

### 2.1 島

- 箱の最短辺の0.22倍の半径（30 cmの箱で約6.8 cm、縁の波打ちを含めて直径約14〜16 cm。依頼の15〜20 cmの下の端で、図形の置き場所との兼ね合い、6節）。見る人の側（+X・+Z）から少し奥へ、少し下へ寄せて置き、
  島の上と手前に、図形が空を背にして浮かぶ場所を空ける。
- 上：草地（濃淡・乾いた所）、小道、池と小川、丘の上の小さな塔（白い石の円筒、青緑の銅のドーム、金の飾り、扉と窓）、金色の木（目印）、
  広葉樹と針葉樹（約17本）、縁の岩。石の遺跡：円形の床、8本の柱（1本欠け、2本折れ、上に梁）、倒れた柱、池への道の石の門。
- 縁から落ちる滝（閉じた帯、下で霧の玉）。下は縞の砂岩の塊が中央の尖りと4〜6本の小さな尖りへ細くなる（下の面は高さの場で、裏面が見えない閉じた形）。
- 形・色・配置はMadoverseのもの（題材の着想はSPEC 0.1節の通り）。ゲームの素材・画像・音・意匠は使っていない。

### 2.2 空と光

- 空：上は青のグラデーションと晴天の雲（遠ざかるほど霞む）、下は青い空気の先に雲海（切れ間から深い海）。太陽は見る人の後ろ寄りの高い所
  （W の向き [−0.25, 0.80, 0.55]）。全面で方向が一致する `infinite_direction_background`。
- 雲の流れ：既存の `sky_drift`（`speed_deg_per_min` 1.0）。マスクは地平線より上、太陽のまわり（約25°）を除く（太陽は流れない）。新しい動きの種類は足していない。
- 光の焼き込み（描画器に照明はない、SPEC 12.4節）：面ごとに、太陽の拡散（地面・遺跡は木の冠と建物の影を受ける）、上の空の光、下の雲海からの照り返し、
  幹・柱・建物のまわりの接地の暗さ、物の根元の暗さ。

### 2.3 図形（トリックアート）の作り方

1. 図形の輪郭を凸のセルに分ける（`--figures` の表）：**雫**（凸包をボロノイで9つ）、**星**（中央の五角形3つ＋5本の先を根元と先に分けて10）、
   **鍵**（輪8・軸3・歯2）、**ハート**（左右を5つずつ）、**三日月**（7本の帯）。セルの間に細い割れ目（図形の大きさの約2%）を残す。
2. 図形 k は必須面 k（A・B・C の順）を通して見る。視点と向きを探す：観察範囲の中で箱の外（5 cm以上）、その面から12 cm以上前の眼
   （9×9×9の格子）と、その面の上の点（11×11）の組ごとに、半画角（9.5°から4.0°まで、大きいものから）の円錐が
   - その面をいちばん正面から見ていて（3面のうち法線がいちばん眼を向く）、面の縁から1.5 cm以上内側を通り、
   - 全部の面の奥（箱の中、開いた側は箱の外へ箱の0.5倍まで）に十分な奥行き（12 cm以上）があり、
   - 島（1.2 cm の格子の球）と先に置いた図形に当たらず（前にも後ろにもない＝空を背にする）、先の図形の視線もふさがず、
   - 視点の範囲が先の図形と重ならず、ふだん立つ位置（3面が同時に見える眼の基準 `reference_eye_world_m`）から見た向きと先の図形の向きから
     16°（許容の4倍）以上離れる
   ものを、奥行きの比・正面らしさ・島からの余裕・向きの散らばりで点を付けて選ぶ。
3. セルを近い層と遠い層に分け（隣どうしは別の層）、各セルを「視点からそのセルを通る光線の上に前面を持つ岩」にする。前面は光線に沿ってでこぼこし、
   後ろは細くなって尖る。遠い岩ほど大きいので、視点からは大きさがそろい、セルをちょうど覆う。中心（照準の点）は近い層と遠い層の奥行きの調和平均の点。
4. 作った図形を検査 (a)〜(e)（3節）にかけ、落ちたら次の候補へ。どの順でも置けなければ、図形を置く順を替え、それでもだめなら島を種と試行番号から
   作り直す（決定的。試行番号は来歴に残る）。
5. 図形のほかに、どの図形の視線にもかからない所へ、草の載った小さな浮き岩を7つ置く。

`trick.json` の値：`tolerance_deg` 4、`distance_m` は中心までの距離の0.86〜1.14倍、`up` は視線に直交する上、`roll_tolerance_deg` 30、
`aim_tolerance_ratio` 0.08、`framing` は `margin_ratio` 0.03 と、図形の外接球が最も遠い距離で短辺に占める割合の0.9倍（最大0.2）を `min_size_ratio`、
`hold_s` 0.5。`effect` は書いていない（クリアの演出の動き・音は未定、6節）。

## 3. `trick.json` の形式と検査（SPEC 6.10節）

- 形式：SPEC 6.10節の通り。JSON Schemaは [schemas/trick.schema.json](../../schemas/trick.schema.json)、読み書きは `src/madoverse/trick.cpp`
  （`trickJson`・`parseTrickJson`。未知のキー、`view_direction`・`up` が単位ベクトルでない・平行、`distance_m` の大小の逆転、図形idと部品の重複を拒否）。
  省略時の値：`order` free、`hint` soft、`up` [0,1,0]、`roll_tolerance_deg` 30、`aim_tolerance_ratio` 0.08、`framing` {0.2, 0.03}、`hold_s` 0.5。
  pack-format.md へは M13 のマージ後に移す。
- 幾何の検査 `checkTrickGeometry`（`include/madoverse/trick.hpp`、W の座標で、パックの全メッシュのノードを渡す）。範囲の中心の視点＝中心から
  `view_direction` へ距離の範囲の中央。
  - (a) `pieces` がすべて三角形のあるメッシュのノード。
  - (b) その視点から、全部の部品の全頂点が全必須面の奥にあり、**同じ1つの面**を通して見え（継ぎ目で切れない）、面の縁から5 mm以上内側。
    部品の頂点と三角形の中心へ向かう線分を、ほかの全ノードと交差判定し、何も前にない。
  - (c) 視点が `screens` の観察範囲の中で、箱（必須面の隅の範囲）の外（`min_eye_distance_m` 以上）。通して見る面の表側にあることは (b) で確かめる。
    Windowの一般の決まり（全必須面の表側、`checkObservation`）より緩く、M14で立体視モードにこの決まりを入れる。
  - (d) `tolerance_deg` の3倍ずれた8方向（中心のまわり、同じ距離、中心へ向ける）から、部品の影（256×256の画）と範囲の中心から見た影の
    **重なりの割合（共通部分÷和集合、IoU）が0.5未満**。
  - (e) 図形どうしの視点の範囲（向きの円錐×距離）が重ならない（両方の範囲を中心・2つの輪×12方向・3つの距離で標本化して判定）。
  - SPEC 6.10節に加えて：許容の半分（2°）の8方向と距離の両端で重なりが0.6以上（図形が範囲の中ほどで崩れない）、iPhoneの広角（水平67°、4:3）を
    仮定して、外接球が最も近い距離で余白付きで画像に収まり、最も遠い距離で `min_size_ratio` 以上（判定の条件4を満たせる）。
    許容いっぱい（4°）の重なりは報告だけする（近い層と遠い層が少しずれる）。
- 生成ツールは全図形をそろえてからもう一度全体を検査し、結果を `--report` に出す。M15のパックの検査（`--validate-pack`）は同じ関数をGLBから使える。

## 4. 見た目の確認

```bash
make build/madoverse-make-island build/madoverse-phone-view build/madoverse-window
python3 scripts/stereo-island-preview.py      # build/stereo-island/ に書く
```

- 図形ごとに、視点（形になる）と、15°ずれた2つの視点（観察範囲に深く入る方位）、島の全景の視点から、`madoverse-window --render-preview` で
  v3の写しの3面を描き、`madoverse-phone-view` でその視点の仮のカメラ（向きは図形の中心、水平画角67°、1440×1080、照準付き）の画へ、面ごとの
  射影変換で貼り合わせる（暗い部屋と面の縁。面の一部がカメラの後ろにあるときは、カメラの前の部分だけを貼る）。`build/stereo-island/phone/*.png` と一覧 `contact-sheet.png`。
- 合成の画であり、実機・実際のスマートフォンの合格ではない（SPEC 0.5節）。見た目は利用者の確認待ち（not_run）。

## 5. 試験

| 試験 | 内容 |
|---|---|
| `build/madoverse-trick-test`（`make madoverse-test`） | `trick.json` の往復と拒否（16の誤り）、補助（傾け・重なり・線分と三角形・カメラ）、手で作った3×3の格子の図形（このツールと独立の作り方）が (a)〜(e) に合格し、部品の欠け・Bを通る部品（継ぎ目）・前をふさぐノード・縁の余裕・観察範囲の外・平らな図形（どこからでも形になる）・範囲の重なる2図形をそれぞれ不合格にする（T63のパックの検査の部分、生成側） |
| `tests/madoverse_island_check.py`（同） | 同じ種で全ファイル一致・別の種で別の島と空、v3の写しが `--validate-pack --screens screens-stereo.json` に合格（穴・層の端・裏面0、問題0）、v4のmanifestがSPEC 6.9節の形（`experience`、v3のキーだけ、写しとの差は版と `experience`）、来歴、三角形15万以下、`trick.json` がスキーマに合う、全図形が (a)〜(e) に合格し (d) の重なりが0.5未満、(a)(b)(c) をGLBから独立にもう一度確かめる、図形がA・B・Cを1つずつ通る、ほかの題材（ハート・三日月・雫）、誤った引数の拒否 |

試験は専用の一時ディレクトリと `XDG_STATE_HOME` を使い、利用者のライブラリ・設定に触れず、窓・カメラ・ブラウザを開かない。
`--validate-pack` は雲の流れの描画費用をこのホストのGPUで測る（4 ms）。混んでいると超えることがあるので、試験はその時間だけでは落とさない（メモを出す）。

## 6. 既知の制約と、利用者に決めてもらうこと

- **図形の大きさ**：半画角7.5〜9.5°（幅15〜19°、スマートフォンの画の幅の約22〜28%）。スマートフォンは図形を通して見る面から12〜28 cm、
  図形の中心から0.22〜0.5 m。種1〜10、既定の雫・星・鍵とハート・三日月・雫と鍵・星・ハートの順はすべて1回目の試行で置ける（題材と順によっては5〜6.5°）。
  最初の版（3面が同時に見える象限だけ）は4〜6°だった。島を直径約10 cmに小さくしても4.6〜5.8°で、効いたのは観察範囲の決まりだった（1節）。
- 図形の視点は、今のWindowでは範囲外になる（1節、M14で決まりを改める）。
- 図形の部品は漂わない（動きの種類を足していない）。滝は静止（頂点色のメッシュに水の動きの種類がない）。環境音（`sound.json`）はない。
- クリアの演出（`effect` の動き・音）、ヒントの光り方、進み具合の保存は TrickJudge（M15の残り）で決める。

利用者に決めてもらうこと：図形の題材（今は雫・星・鍵。表にハート・三日月もある）と数、MacBook 2台とiPadの機種（面の実寸）、島の雰囲気（色・建物・木の量）、
図形の大きさと見つけやすさ（許容4°・ずれた所でのばらけ方）、クリアの演出。

## 7. M13のマージ後にすること

### 7.0 進み具合（2026-10-23、ブランチ `claude/stereo-cg-cleanup-4fde48`、利用者の外出で途中まで）

| 項目 | 状態 |
|---|---|
| v3の写しをやめる（`--v3-copy`・`island_main.cpp` の v3 の形の検査・プレビューのスクリプトの写しの経路） | 済み。`loadPackManifest` で読み直して `checkPackContent` に通す。報告の `v3_copy` もなくした |
| `tests/madoverse_island_check.py` を v4 のパックで直接 `--validate-pack`（`experience` が stereo・`source` pack・`turn_with_lid` false）、manifestを `schemas/manifest-v4.schema.json` と照合（小さな検査器に allOf・anyOf・oneOf・not・if/then・minLength・booleanを足し、pattern は JSON Schema どおり先頭に固定しない形に直した。立体視で禁じる5つの変更を不合格にすることも確かめる） | 済み |
| 部品の一本化（`miniature_main.cpp` の Rng・ノイズ・Colour・向きを内側の点で決める三角形・prism・cone・ball・slab を `procedural_mesh.cpp` に。三角形は向きを決めた時の法線と接地の暗さ（contact）を持ち、光は部品ができてから焼く。塗った空は `painted`。扉の光は焼く時に選ぶ） | 済み。miniatureの `prism` の側面の接地の暗さ0.8は呼ぶ側で明示 |
| 出力が変わらないこと | 済み（下の表） |
| `docs/madoverse/pack-format.md` へ `trick.json` の章（3節）と立体視のパックの書き方を移し、ここから先を示す。2・4・5節の `--v3-copy`・写しの記述を直す | **残り** |
| `make madoverse-test` 全体 | **残り**（not_run） |

試験の結果（このMac、Apple clang 21、arm64）：

| 試験 | 結果 |
|---|---|
| `make`（全体） | pass（警告は `normalize.cpp` の既存の1件だけ） |
| `MADOVERSE_MINIATURE_REFERENCE=変更前のビルド python3 tests/madoverse_miniature_check.py`（新しい試験 `test_same_files_as_the_reference_build`：island・space・aquarium・door-fuji・door-sea・door-rain と、傾き20°・12°、別の種、奥行き0.5 m の10通りを、変更前のビルドと全ファイルのSHA-256で比べる） | pass（5件）。手で比べても6種43ファイル・別の条件28ファイルが一致 |
| `python3 tests/madoverse_island_check.py` | pass（7件。雲の流れの描画費用 7.6 ms は4 ms超えのメモ、判定しない） |
| `madoverse-make-island` の出力（種1、種3のハート・三日月・雫） | 変更前と85ファイルすべて一致、報告は `pack`・`v3_copy` 以外一致 |
| `build/madoverse-trick-test`・`make madoverse-test` の残り | not_run |
| `scripts/stereo-island-preview.py`（v4のパックを直接描く） | not_run（構文の確認だけ） |

再開するとき：(1) `make madoverse-test`（`tests/madoverse_studio_check.py` は固定のポートなので、ほかのセッションと重なって落ちたら単独で走らせ直す）、
(2) `python3 scripts/stereo-island-preview.py --out build/stereo-island` で v4 のパックを直接描けることを確かめる、(3) pack-format.md への移動と、この文書の2・4・5節の直し。


- manifest v4 の `experience: {"mode":"stereo","game_file":"trick.json"}` が読めるようになったら、v3の写しをやめ、v4のパックで直接
  `--validate-pack`・`--render-preview` する（`--v3-copy` と preview スクリプトの写しの経路を外す）。`island_main.cpp` の「v3の形で読む」検査も
  `loadPackManifest` に戻す。
- `schemas/manifest-v4.schema.json` の `experience` に `stereo` と `game_file` が入ったことを確かめ、`tests/madoverse_island_check.py` の
  「v3のキーだけ」の確認を v4 のスキーマとの照合に替える。
- `docs/madoverse/pack-format.md` に `trick.json` の章（3節の内容）と立体視のパックの書き方を移す。
- `src/madoverse/miniature_main.cpp` の私的な部品（Rng・ノイズ・Colour・向きを内側の点で決める三角形・prism・cone・ball）を
  `procedural_mesh.cpp` に一本化する（光を後で焼く形にそろえる）。
- `--validate-pack` に `trick.json` の検査（`checkTrickGeometry` をGLBから）を足す（SPEC 6.10節の「パックの検査（6.5節に加える）」、M15）。
- Makefile の `madoverse-test` の行（依存と試験の行）がM13の変更と衝突したら、両方の行を残してまとめる。
