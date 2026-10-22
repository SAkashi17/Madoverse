# 体験モード（設計案、2026-10-23）

利用者「madoverseで選べるモードを整備しよう」。今あるもの・考えているものは、どこでもドアモード（風景）、ミニチュアモード（机の上のミニチュアを覗く）、
立体視モード（複数の画面で物をまわり込んで見る）、トリックアートモード（ミニチュアを手で動かしてトリックアートを見る）。
この文書は、モードを「見せ方の軸の組み合わせ」として定義し直し、パック・実行設定・UIのどこに何を置くかの案である。SPECへの反映は利用者の承認後に行う。
→ 実装済みの7章の1（モードの定義、manifest v4の `experience`、`viewpoint_profiles`）をSPECの6.9節・10.6節・16.2節に反映した（利用者「1からやって」、2026-10-23）。
8章の決めることはSPEC 20.2節に載せ、未決のまま。

## 1. 今の状態と困っていること

モードという概念はまだコードにない。実際の振る舞いは次の場所にばらばらにあり、パックを作る道具（`madoverse-make-miniature --kind`）が組み合わせを焼き込んでいる。

| 振る舞い | 今の置き場所 | どこでもドア（door_fuji など） | ミニチュア（miniature_island など） |
|---|---|---|---|
| 奥行き軸の扱い | manifest `eye_z_mode` | `tracked`（生成ツールの既定） | `tracked` |
| 蓋の角度で景色を回すか | manifest `turn_with_lid`・`screen_tilt_deg` | 回さない（false） | 回す（作ったときの傾き23°） |
| 手で掴めるか | ノードの `grabbable` | なし | 宇宙の小さな惑星だけ |
| 箱が画面の手前まで続くか | ノードの `screen_clipped` | なし | 箱の壁・床 |
| 視点の平滑化・ゲイン | 実行設定 `viewpoint`（**全パック共通**） | 同じ値 | 同じ値 |

困っていること：

- 実行設定 `viewpoint` は全パック共通なので、ミニチュアに合わせた値（`eye_z_mode: smoothed`、`z_smoothed_gain: 1`、0.5 Hz、`runtime-present.json`）が、どこでもドアの風景にもかかる。
  SPEC 10.6の考え方（遠景はzを固定、手前の物だけ追う）と合わない。実行設定の上書きがパックの値に勝つので、パックの `eye_z_mode` も効いていない。
- 「どのモードのパックか」をパックから読めない。ライブラリをモード別に並べられず、UIで「ミニチュアモードにする」が作れない。
- 新しい体験（手で窓を拭く、覗き込んで探す、など）を足すたびに、manifestに個別の真偽値が増える。

## 2. 考え方：モード＝見せ方の軸の組み合わせ

モードは次の軸の値の組（プリセット）とする。パックは「どのモードで見るものか」を名指しし、必要な軸だけ上書きする。

| 軸 | 値 | 何が変わるか |
|---|---|---|
| 枠（frame） | `window`（窓）・`box`（箱）・`hole`（床の穴）・`glass`（ガラス面そのもの）・`mirror`（鏡） | 内容が画面のどこにあるか。箱は壁・床を `screen_clipped` で手前まで延ばす |
| 奥行き（depth） | `far`（1.5 m〜無限遠）・`near`（画面の奥数cm〜80 cm）・`mixed`（遠景＋手前の物） | `eye_z_mode` の既定、範囲の検査（6.3節） |
| 大きさ（scale） | `life`（原寸）・`miniature`（縮小） | 生成ツールの作り方。Windowの描画は変えない（記録して並べるのに使う） |
| 画面の向き（orientation） | `upright`（立てた窓、地平線を眼の高さに）・`gravity`（重力に対して水平に保つ）・`flat`（机に平置き） | `turn_with_lid` と蓋の角度の使い方（10.5.1節） |
| 入力（inputs） | `head`（いつも）・`hand`・`face` の組 | 手・顔の特徴点のモデルを使うか。使わないモードでは手の検出を止めて負荷を減らす |
| 面の数（surfaces） | 最小・推奨の面数 | 1面で選べないモードはUIで灰色にする |
| 視点の調整（viewpoint profile） | `far`・`near`・`exact` | 平滑化・zのゲイン・Kalmanの雑音など、今は全体に1つの `viewpoint` の値 |

今のモードをこの軸で書くと次のようになる。

| モード | 枠 | 奥行き | 大きさ | 向き | 入力 | 面 |
|---|---|---|---|---|---|---|
| どこでもドア | window | mixed（遠景＋手すり） | life | upright | head | 1〜 |
| ミニチュア | box | near | miniature | gravity | head＋hand | 1〜 |
| 立体視（まわり込み） | box | near | miniature | gravity | head | 2〜（推奨L字・3面） |
| トリックアート | box | near | miniature | gravity | head＋hand | 1〜 |

注意：SPEC 0章は「左右眼別の立体視は対象外」としている。立体視モードは両眼視差ではなく、**複数の面を通した運動視差で物をまわり込んで見る**モードと定義する。
名前は誤解を避けて「まわり込みモード」などを候補にする（利用者が決める）。

## 3. 定義の置き場所

### 3.1 モードのプリセット（Window組み込み、`src/madoverse/mode.cpp`）

```json
{
  "schema_version": 1,
  "id": "door",
  "title": "どこでもドア",
  "frame": "window",
  "depth": "mixed",
  "scale": "life",
  "orientation": "upright",
  "inputs": ["head"],
  "surfaces": {"min": 1, "recommended": 1},
  "viewpoint_profile": "far",
  "interactions": []
}
```

- 上の形は `/api/v1/status` の `experience_modes` に出す形（実装ではプリセットをコードに持ち、設定ファイルは読まない。起動時にファイルを探さずに済み、パックの検査と同じ所で値が決まる）。
- プリセットはWindowと一緒に配る固定のもの。利用者が増やすのは当面パック側だけにする（モードの数を、作る道具と検査が追える範囲に保つ）。
- 軸の値のうち実装があるものだけを受け付ける（`frame` は `window`・`box`、`orientation` は `upright`・`gravity`）。`hole`・`glass`・`mirror`・`flat` は、そのモードを作るときに足す。

### 3.2 パック側（manifest schema_version 4）

```json
{
  "schema_version": 4,
  "experience": {"mode": "peek", "overrides": {"orientation": "gravity"}},
  "interaction_file": "interaction.json"
}
```

- `experience.mode` はプリセットのid。`overrides` で軸の一部だけ変えてよい。
- 既存の `eye_z_mode`・`turn_with_lid`・`screen_tilt_deg` は残し、軸から既定値を出す：例えば `orientation: upright` → `turn_with_lid: false`。両方あれば個別の項目が勝つ（今のパックがそのまま動く）。
- schema_version 2・3のパックにはモードがないので、Windowが形から推定する：`turn_with_lid: false` かつ遠景あり → door、`screen_clipped` の箱あり → peek、それ以外 → door。Studioの取込（写真・動画・パノラマ）は door を書く。
- `interaction.json`（6.9節として新設）は、手・顔で起きることの定義（4章）。`motion.json`（6.7節）・`sound.json`（6.8節）と同じく別ファイルにし、パーサ（`src/madoverse/interaction.cpp`）と `schemas/interaction.schema.json` を対で保つ。

### 3.3 視点の調整値をモードごとに（実行設定）

```json
{
  "viewpoint": {"estimator": "kalman", "prediction": "display"},
  "viewpoint_profiles": {
    "far":   {"eye_z_mode": "fixed"},
    "near":  {"eye_z_mode": "smoothed", "z_smoothed_gain": 1, "z_smoothing_hz": 0.5, "z_smoothing": "kalman"},
    "exact": {"eye_z_mode": "tracked", "gain": [1, 1, 1]}
  }
}
```

- 値の決まり方（実装、2026-10-23）：
  - 調整値（平滑化・ゲイン・Kalmanなど）は `viewpoint` の上に、そのモードのプロファイルが書いたキーだけを重ねる。プロファイルがなければ `viewpoint` のまま（組み込みの既定のプロファイルは空）。
  - `eye_z_mode` は、`viewpoint.eye_z_mode`（auto以外＝利用者の上書き、SPEC 10.6）→ パックの `eye_z_mode` → プロファイルの `eye_z_mode` → 形状からの判定、の順で最初に決まったもの。
  - 利用者の変更（`POST /api/v1/viewpoint` の `gain`・`edge_dim`）は `viewpoint` に入り、表示中のモードのプロファイルがそのキーを書いていればプロファイルにも入る（保存も同じ）。
- 今の `runtime-present.json` の値は `near` に移す。どこでもドアは `far`（fixed）になり、SPEC 10.6の本来の振る舞いに戻る。これは実機で見え方を確かめる（M12）。
- プロファイルが変わる切替では、新しい設定でEyeProviderを作り直す（フィルタはそこから始まる）。暗転の中で行い、暗転がないときは今と同じくzを0.5秒で補間する。全面で同じ眼（AGENTS.md）は変わらない。

## 4. 体験の部品（interaction.json）

新しいモードの多くは、少数の部品の組み合わせで作れる。部品はパックの中で名前を付けて置き、Windowの組み込みの処理が動かす（パックからコードは読まない）。

| 部品 | 入力 | 動き | 使うモード |
|---|---|---|---|
| `grab`（今の `grabbable`） | 手でつまむ | 部品を動かす。箱の中だけ、慣性と跳ね返り | ミニチュア・トリックアート |
| `rotate` | 手でつまんで回す | 部品・景色全体をその場で回す | トリックアート |
| `align_target` | 頭の位置、または `rotate` の角度 | 決めた眼の位置（許容の半径つき）・角度に入ると「そろった」とし、音・光で知らせる | 視点パズル・トリックアート |
| `hidden_object` | 頭の位置 | 眼から遮られずに見えている時間が一定を超えたら「見つけた」 | 覗き込み探し |
| `fog_wipe` | 手のひらの動き | ガラスの曇りの絵（面の画素の格子）を拭いて晴らし、時間で戻す | 曇りガラス |
| `ripple` | 手の位置 | 平らな水面に波紋を広げ、近くの魚を逃がす | 水面・アクアリウム |
| `hand_light` | 手のひらの位置 | 手の先を光源にして、暗い景色の一部を照らす | 影絵・光 |
| `react_to_viewer` | 眼の距離・速さ | 鳥が飛び立つ、魚が寄る・逃げる、動物が振り向く（`motion.json` の動きを切り替える） | 見られている窓・アクアリウム |

- 判定（「そろった」「見つけた」）は描画に使う眼で行い、1周期のすべての面で同じ結果にする（今の `nodeTransforms` と同じ扱い）。状態は `/api/v1/status` の `experience` に出す。
- 曇り・波紋の格子は面ごとの画素ではなく、景色の座標（Wの中のガラス面・水面）に持つ。面の数が変わっても同じ状態を共有する。
- 顔は眼の位置と距離だけを使う。顔の画像・特徴点は保存しない（AGENTS.md）。`mirror`（鏡）でカメラ映像を絵に使う場合も、その場で使うだけで保存しない。

## 5. モードの候補

軸と部品の組み合わせで書くと、それぞれに何が足りないかが分かる。「新規」は、まだ無い部品や軸の値。

| モード（仮称） | 軸 | 部品 | 新規に要るもの | 規模 |
|---|---|---|---|---|
| どこでもドア | window・mixed・life・upright | （`react_to_viewer` を足せる） | `far` の調整値 | 済み |
| ミニチュア | box・near・miniature・gravity | `grab` | — | 済み |
| まわり込み（立体視） | box・near・miniature・gravity、2面〜 | — | 2面以上の画面設定での実機の確認、まわり込んで見て楽しい内容（彫刻・模型） | 小 |
| トリックアート | box・near・miniature・gravity | `rotate`・`align_target` | ある角度でだけ成り立つ形（ペンローズの三角形、エイムズの部屋、浮かぶ文字）の生成 | 中 |
| 覗き込み探し | box か window・near | `hidden_object` | 遮蔽の判定、見つけたときの知らせ、隠し場所の生成 | 中 |
| 視点パズル | box・near | `align_target`（頭） | 破片の配置の生成（決めた眼から見て絵になる） | 中 |
| 曇りガラス | glass＋window・mixed | `fog_wipe` | ガラス面の層、手のひらの動きの検出 | 中 |
| 床の穴（井戸・崖・海底） | hole・far か near・flat | — | `flat` の向き（蓋を開ききった・平置きの判定、上から見下ろす眼の範囲）、真下を見る内容 | 中 |
| 水面 | hole・near・flat | `ripple` | 波紋の描画、`flat` | 中（床の穴の後） |
| アクアリウム | box・near | `react_to_viewer`・`ripple` | 魚の群れの動き（`motion.json` の拡張） | 中 |
| 見られている窓 | window・mixed | `react_to_viewer` | 動物の振り向き・飛び立ちの動き | 中 |
| 影絵・光 | box か window・near | `hand_light` | 暗い景色の照明（今の描画は焼き込みの色なので、手の光だけ足し算する） | 中 |
| 時を刻む窓 | window・far | — | 現実の時刻に合わせた空・光の切替（手続き生成の風景で朝・昼・夕・夜を描き分ける） | 中 |
| 集中・瞑想 | window・far | — | 呼吸の周期の動き、席を離れたら暗くする（追跡の見失いを使う） | 小 |
| 異世界の鏡 | mirror・far | — | カメラ映像から人を切り抜いて景色の前に置く（領域分割は人のクラスあり） | 大 |
| つながる窓（コーナー） | window・far、2〜4面 | — | 1つの風景を面にまたがって置くこと（今もできる）、面を渡る鳥・魚 | 小 |

フェーズ2に回すもの（作らない）：声で景色を呼ぶ、AIで景色を作る、遠くの部屋とつなぐテレプレゼンス。

## 6. UI（app-ui.md への追加）

- メニューバー（B層）と窓の操作帯（A層）に「モード」を置く。モードを選ぶと、ライブラリのそのモードのパックだけを順に切り替える（N・P）。
  「すべて」を選べば今と同じ。
- モードの切替は風景交換と同じ暗転で行う（パックが変わるので）。同じパックをほかのモードで見ることは当面しない（パックはモードに合わせて作るため。8章の決めること）。
- 画面設定が足りないモード（まわり込みは2面以上、床の穴は平置きできる画面）は、理由を添えて灰色にする。
- ライブラリの窓（C層）では、サムネイルにモードの印を付け、モードで絞り込める。取込（写真・動画・パノラマ）は door として入る。

## 7. 実装の順番

フェーズ1の範囲で、M12の続きとして進める。それぞれの段で判定してから次へ進む。

1. **モードの定義と視点の調整値**（実装済み、2026-10-23。実機の見え方は未確認）：`mode.schema.json`・`mode.cpp`、組み込みプリセット（door・peek・surround・trick）、manifest v4 の `experience`、
   v2・v3からの推定、`viewpoint_profiles`。`madoverse-make-miniature` が `experience` を書く。
   試験：プリセットとパックの組み合わせから出る値（`eye_z_mode`・`turn_with_lid`・調整値）、v2・v3のパックが今と同じ値になること、1・2・3・4面で全面が同じ眼。
   実機：どこでもドアを `far` にしたときの見え方（Macの1面）。
   結果：`madoverse-pack-test`（v4の読込・推定・誤りの拒否・プロファイルの読み書き）、`madoverse-tracking-test`（`chooseZMode` の順序）、
   `tests/madoverse_modes_check.py`（ソフトウェア描画のWindowで、パックを切り替えるとプロファイルと `eye_z_mode` が変わる）は pass。
   実機の見え方は not_run。手の検出をモードの `inputs` で止めることは、まだしていない（状態に出すだけ）。
2. **UI**：`/api/v1/status` にモード、`POST /api/v1/experience`（モードの選択。7.2節の確認を通す）、メニューバーと操作帯、ライブラリの絞り込み。
3. **interaction.json と部品の枠組み**：今の `grabbable` を `grab` に移し（manifestの `grabbable` は読み続ける）、判定の結果を `/api/v1/status` に出す。
4. **新しいモードを1つずつ**：まず覗き込み探しと曇りガラス（今の追跡で作れて、体験がすぐ伝わる）、次に床の穴（`flat`。水面などに使い回せる）、その次が見られている窓。
   モードごとに：生成ツール（`madoverse-make-miniature --kind ...`、CC0の手続き生成）、ソフトウェアでの試験（記録した眼の軌跡を再生して判定が起きること）、実機の試行。
   結果は pass／fail／not_run／blocked で記録し、記録再生・ソフトウェア描画の結果を実機の合格に数えない（SPEC 0.5）。

## 8. 利用者に決めてもらうこと

- モードの名前（どこでもドア以外。特に「立体視」は両眼の立体視と誤解されやすい）。
- パックとモードの関係：パックが1つのモードに属する（この案）か、同じパックを複数のモードで見られるようにするか。
- 最初に作る新しいモード（この案では覗き込み探しと曇りガラス）。
- トリックアートで見せたい題材（不可能図形、エイムズの部屋、決めた角度で浮かぶ文字・絵など）。
- SPECへの反映：F番号の追加（モード、interaction.json）、14.1節（UI）、0章の「立体視」の書き分け。
