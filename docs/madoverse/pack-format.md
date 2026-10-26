# 風景パック形式（manifest v2・v3・v4）

WindowとStudioの唯一のデータ契約（SPEC 第6章）。手作り・取込・生成のどのパックも同じ規則で読み、検査し、表示する。
この文書は表示コア（`madoverse-window`）が実装している規則そのもので、JSON Schemaは [schemas/manifest-v2.schema.json](../../schemas/manifest-v2.schema.json)
と [schemas/manifest-v3.schema.json](../../schemas/manifest-v3.schema.json)（v3で増えたものは2.5節）、
[schemas/manifest-v4.schema.json](../../schemas/manifest-v4.schema.json)（v4で増えたものは2.6節）、動きは [schemas/motion.schema.json](../../schemas/motion.schema.json)（9章）、
音は [schemas/sound.schema.json](../../schemas/sound.schema.json)（10章）、立体視モードのゲームは [schemas/trick.schema.json](../../schemas/trick.schema.json)（11章）。
読込の実装は `src/madoverse/pack.cpp`（`parsePackManifest`、`checkPackContent`）と `motion.cpp`、描画は `src/madoverse/scene.cpp`・`scene_gl.cpp`。
Windowはv2・v3・v4を読む。動画起点の取込はv2、写真・パノラマの取込（M9）はv3、手続き生成のミニチュアと扉（`madoverse-make-miniature`）と
立体視モードの浮島（`madoverse-make-island`、12章）はv4を書く。

## 1. ライブラリの配置（SPEC 7.2）

```text
<library_dir>/                       既定 ~/.local/share/madoverse/library（runtime.json の library_dir）
  .staging/<jobId>/                  書きかけ。Windowは読まない
  <packId>/
    library.json                     タグ・お気に入り・ゴミ箱・表示順（書き手はStudioだけ。任意）
    <version>/                       1以上の整数。検査・承認後に .staging から rename で置く
      manifest.json
      provenance.json
      media/…  layers/…
```

- Windowは各パックの最新版を一覧し（`GET /api/v1/scenes`）、古い版も版を指定すれば切り替えられる。
- `library.json`：`{"favorite": true, "tags": ["海"], "order": 2, "trashed_at": "2026-10-01T00:00:00Z", "switches": {"birds": false, "bird_calls": false}, "items": {"birds": false}}`。
  `trashed_at` が `null` 以外のパックは一覧から外す（実ファイルの削除はStudioが30日後に行う。コントロールページの「ゴミ箱を空にする」で今すぐも消せる。
  表示中のパックは消さない）。`switches` は要素の一覧のOn／Off（SPEC 5.9）で、効果（`motion.json`）と音源（`sound.json`）の `id` ごとの
  有効・無効。Windowはそのパックを表示するときに上書きし、パック自体は変えない（状態の `scene.switches`）。`items` は一覧の行ごとの状態（Studioの表示用）。
  読めない `library.json` は無視する（何も隠さず、何も切り替えない）。契約は `schemas/library.schema.json`。
- `place`（2026-10-26、アプリのライブラリの地球儀、ui-design-brief.md 6章のC）：`{"lat": 35.41, "lon": 138.73, "source": "manual"}`（緯度 −90〜90・経度 −180〜180、0.01°に丸めて保存）は利用者が地球儀で手で置いた場所。
  `null` は利用者が消したこと。キーがなければ、パックの版の `provenance.json` の `place`（`source: "authored"`、第5章）が既定になる。読めない `place` はキーがないのと同じ。
  写真の位置情報（EXIF）は読まない。場所は個人の情報なので、ログに出さず、外へ送らない。書き手はStudio（`POST /studio/api/v1/library/{pack_id}/meta {"place": {"lat", "lon"} | null}`）、
  Windowは `GET /api/v1/scenes` の各パックの `place`（`{"lat", "lon", "source"}` か `null`）に出す。
- manifestの `id`・`version` はディレクトリ名と一致しなければならない（違えば一覧に理由付きで出し、切り替えない）。

## 2. manifest.json

JSON（UTF-8）。重複キー・コメント・`NaN` は不可、未知のキーは拒否する。64ビット整数になり得るns値は数字の文字列で書く
（`"duration_ns": "7958333333"`）。4 MiBまで。

| キー | 型 | 必須 | 内容 |
|---|---|---|---|
| `schema_version` | 整数 | ○ | `2`、`3` か `4`（v3だけのキー・値は2.5節、v4の `experience` は2.6節。古い版に書けば拒否） |
| `id` | 文字列 | ○ | `[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}` |
| `version` | 整数 | ○ | 1以上 |
| `title` | 文字列 | | 表示名 |
| `representation` / `depth_level` | 文字列 | ○ | `planar_video`/`D0`、`planar_image`/`D0`、`panorama_video`/`D1`、`layered_scene_video`/`D2`、`world_scene`/`D3`（組は固定）。D0は動画の平面1枚以上とGLBなし（方向背景を添えてよい。取込で静止区間がない動画を残すとき、M11）。`planar_image` はschema_version 4だけ：静止画の平面ちょうど1枚と方向背景だけ（写真を奥行きの推定なしでそのまま遠景として見せる取込、2026-10-26） |
| `origin` | 文字列 | ○ | `authored`、`imported`、`generated` |
| `world_units` | 文字列 | ○ | `meters` |
| `T_W_S` | 4×4数値 | | 行優先。素材座標SからWへ。回転×一様な縮尺＋平行移動、最終行 `[0,0,0,1]`、鏡像不可。既定は単位行列 |
| `turn_with_lid` | 真偽 | | 既定true。falseは、蓋の角度（実行設定 `screen_tilt`）で景色を回さない。どこでもドアモードの遠い風景は、立てた窓から見るように描く（地平線を眼の高さに。2026-10-22） |
| `screen_tilt_deg` | 数値 | | `T_W_S` を作ったときに基準の画面が後ろへ傾いていた角度（垂直から、−30〜60°）。既定0＝垂直。実行設定 `screen_tilt` が `lid_sensor`（または数値）のとき、Windowはその差だけ景色を基準の画面の水平な中心線のまわりに回す（水平な景色を、蓋を動かしても水平に保つ、2026-10-22） |
| `source_camera` | オブジェクト | | `hfov_deg`（0〜180）、`hfov_source`（`metadata`・`user`・`specified`・`estimated`・`measured`） |
| `supported_eye_volume` | オブジェクト | ○ | `min_m`・`max_m`（Wの直方体、各軸 min < max） |
| `timeline` | オブジェクト | 動画・音があれば○ | `duration_ns`（正）、`loop`（真偽）、`loop_trim_last_frame`（真偽、既定false）、`loop_crossfade_ns`（`"0"` のみ。継ぎ目はパック作成時に作る） |
| `assets` | 配列 | ○ | 2.1節 |
| `nodes` | 配列（1件以上） | ○ | 2.2節 |
| `quality` | オブジェクト | | `coverage_ratio`・`inpainted_ratio`・`outpainted_ratio`（0〜1）、`scale_source`（`measured`・`estimated`・`authored`・`unknown`）、`approximations`（文字列の配列） |
| `provenance_file` | 文字列 | 取込・生成は○ | パック内の相対パス（第4章） |

パスはすべてパック内の相対パス（絶対パス・`..` は拒否）。

### 2.1 assets

| キー | 内容 |
|---|---|
| `id` | 識別子（assets内で重複不可） |
| `kind` | `video`、`audio`（`sound_file` がなければパックに1件まで、タイムラインに沿う環境音）、`image` |
| `path` | ファイル |
| `sha256` | 任意。64桁の小文字16進。あれば検査で照合 |
| `timeline_offset_ns` | 動画・音声のみ。この版では `"0"` のみ |
| `alpha` | 画像：`none`（既定）、`straight`、`premultiplied`。動画は `none` のみ（透過はマット動画で表す） |
| `transfer` | 画像：`srgb`（既定）、`linear`。動画：書けばストリームのタグと照合 |
| `projection` | `planar`（既定）、`equirectangular_360x180`（方向背景。2:1でなければ拒否。2:1でも宣言しない限り360度とみなさない） |
| `matrix`・`range`・`color_primaries` | 動画のみ。書けばストリームのタグと照合（`range` は `limited`・`full`） |

画像はOpenCVで読める8・16bitのPNG等。読込時にlinear lightへ変換し、straightは乗算済みにする。premultipliedは、
符号化空間で乗算済みとして、除算→linear化→乗算する（SPEC 12.3）。マスクは1チャンネルで、値をそのまま被覆率とする（伝達関数なし）。

### 2.2 nodes

| `geometry` | 必須キー | 内容 |
|---|---|---|
| `infinite_direction_background` | `asset_id`（`equirectangular_360x180` の画像か動画） | 無限遠の方向背景。パックに1件まで |
| `plane` | `asset_id`、`corners_m` | 長方形。`corners_m` は `bottom_left`・`bottom_right`・`top_left`（S、m）。表は `right × up` の向き |
| `mesh` | `mesh` | `.mesh`（3章）なら `asset_id` 必須。`.glb` なら色はGLBのもの（`asset_id` 等は書かない） |

共通の任意キー：

| キー | 内容 |
|---|---|
| `opaque` | 既定true。falseは透過レイヤー（奥から手前の順、深度書込なし） |
| `grabbable` | 既定false。trueは、見る人が手で掴んで動かせる部品（`mesh` のみ、2026-10-22。Windowの手の操作、SPEC 10.5.2） |
| `screen_clipped` | 既定false。trueは、わざと画面より手前まで続き、画面の面で切られる部品（ミニチュアの箱：蓋の角度に合わせて景色を回しても画面のふちまで届くよう、2026-10-22）。画面より手前の形の検査から外す |
| `uv_space` | `unit`（既定。主素材の0〜1、左上原点）か `video`（基準動画の表示画素。`asset_id` か `dynamic_asset_id` が動画であること） |
| `uv_rect` | 平面のみ。`[u0, v0, u1, v1]`。左上が (u0, v0)、右下が (u1, v1)。既定 `[0,0,1,1]` |
| `plate_rect_px` | `uv_space: video` で主素材が画像のとき、その画像が動画画素空間のどの長方形を覆うか（外挿で動画より広くてよい）。既定は動画全体 |
| `dynamic_mask`、`dynamic_asset_id` | 対で使う。画像プレートの上で、マスク（被覆率）の分だけ動画を混ぜる（linear lightで `mix(plate, video, mask)`）。マスクはプレートと同じ長方形 |
| `matte_asset_id` | 主素材が動画のとき、その被覆率（マット動画の輝度、伝達関数なし）。同じフレーム時刻でなければ拒否 |
| `inpaint_mask`、`outpaint_mask` | 補完・外挿した画素（プレートと同じ長方形・大きさ）。品質値の照合に使う。`inpainted_ratio`・`outpainted_ratio` は、マスクの被覆率の和を、プレートの見える画素（alphaが0より大きい画素。alphaのないプレートは全画素）の数で割った値（全層の合計） |

代表と内容の対応（SPEC 6.1）：D0は有限の平面に動画（メッシュなし）、D1は方向背景だけ、D2は有限のレイヤー2件以上、D3はGLBのメッシュを含む。
D0・D1は表示できるが、状態とコントロールページで「奥行きなし」と示し、奥行き付きの窓の根拠にしない（F14）。

### 2.3 座標と向きの約束

- S・Wとも右手系、+Yが上、m。`T_W_S` を一度だけ適用してWに固定する。形状は、通して見る画面の画面面より奥に置く（手前は投影のnear面で切れる）。
- 方向背景：方位0（u = 0.5）が −Z_S（正面）、方位が増えると右（+X_S、u = 0.75）。v = 0 が天頂、v = 1 が天底。
- 画像・動画の行0は上。動画の回転・SARはデコード時の表示の向き・縦横比で扱い、`uv_space: video` は表示画素（回転後）。

### 2.4 タイムライン

- 動画のフレーム表はPTSから作る（SPEC 11.1の規則）。全動画のループ長（`loop_trim_last_frame` を反映）は `duration_ns` と1ms以内で一致すること。
- RGBとマットなど対で使う動画は、フレームの開始・終了時刻（共通の時刻）が全フレームで一致すること。生のPTSが同じだけでは一致とみなさない。
- 1つの巡回では、全動画が同じ時刻の新しい画像にそろって変わるか、そろって前の画像のまま（SPEC 11.2）。
- 音声は48kHzステレオへ変換して再生する。`duration_ns` より短ければループの終わりまで無音（警告）。
- 動画も音もないパック（写真起点のv3）にもWindowの時計がある（100日の時間軸で進み、一時停止・再開できる。`status` の `playback.clock_only`）。
  動きは「ループ番号×ループ長＋素材時刻」の連続した時刻 `motion_time_ns` の関数なので、部分動画がループしても動きに継ぎ目がない。

### 2.5 manifest v3（SPEC 6.4、M9）

v2のすべてに加えて：

| キー・値 | 内容 |
|---|---|
| `representation: layered_scene_image` | 画像起点のD2（`depth_level: D2`）。レイヤーは画像（部分動画は `video_patch` の動きとして載せる） |
| `motion_file` | `motion.json`（9章）。手続き的な動き |
| `sound_file` | `sound.json`（10章）。あれば音声の資産は何件でもよく、すべて `sound.json` から使われていること。タイムラインは要らない（Windowの時計で鳴る） |
| `source_camera.hfov_deg` | 0〜360（円筒パノラマの素材も書ける。v2は0〜180） |
| asset `projection: cylindrical` | 画像だけ。`hfov_deg`（0〜360）と `vfov_deg`（0〜180）が必須。xが方位に、yが仰角の正接に比例する。縦横比が画角と合わなければ警告 |
| node `alpha_mask` | 主素材（画像）の被覆率を別のマスクで与える（1枚の画像を層に切り分ける）。`opaque: false` であること |
| GLBの `asset_id` | `.glb` のレイヤーが画像を貼る（UVは `TEXCOORD_0`、`uv_space: unit`）。v2ではGLBは自分の色だけ |

取込（`madoverse-import reconstruct --image`）は写真をv3で書く：各層 `layers/layerK.glb`（UV付き）とその画像プレート、
空・水・植物のマスク（`layers/layerK_water.png`・`_foliage.png`、方向背景の空 `media/background_sky.png`）と `motion.json`。

### 2.6 manifest v4（体験モード、SPEC 6.9、2026-10-23に2つへ改めた、[modes.md](modes.md)）

v3のすべてに加えて、`experience`（v4では必須、v2・v3には書けない）。モードはWindowに組み込みの2つだけ（`src/madoverse/mode.cpp`）：

```json
"experience": {"mode": "window"}
"experience": {"mode": "stereo", "game_file": "trick.json"}
```

| キー | 内容 |
|---|---|
| `mode` | `window`（窓モード：1面、顔の追跡、CGの風景・取込のパック）か `stereo`（立体視モード：前・横・上の3面、スマートフォンのカメラを眼にする、浮島） |
| `game_file` | 立体視モードだけ。トリックアートのゲームの定義（`trick.json`、11章、SPEC 6.10、M15）。パックの中の相対パス。ゲームのない展示用なら省く |

- 窓モードのパックは、`turn_with_lid` を書かなければ蓋の角度で回さない（false。立てた窓から見るように地平線を眼の高さから数度下に置く）。
  水平に作ったミニチュアは `"turn_with_lid": true` と書く（`madoverse-make-miniature` の island・space・aquarium）。
- 立体視モードのパックは蓋の角度で回さず（`turn_with_lid: true` は拒否）、`eye_z_mode` を持たない（スマートフォンの位置をそのまま使う、SPEC 10.7）。
  書き方は12章。
- v2・v3のパックはすべて窓モード（`source: schema`）。v2・v3の `turn_with_lid` の既定はtrueのまま（今までどおりに見える）。
- 2026-10-23の試作の値（`door`・`peek`・`surround`・`trick`）と `overrides` は拒否する（作り直す。配布したものはない）。
- 視点の調整は実行設定 `viewpoint_profiles` のモードのid（`window`・`stereo`）。窓モードのプロファイルの `eye_z_mode` は、manifestに `eye_z_mode` がないときの既定
  （形状からの判定より先、SPEC 10.6）。
- ライブラリの一覧（`/api/v1/scenes`）とN・Pは、Windowの今のモードのパックだけを並べる（`?all=1` で全部）。別のモードのパックへの切替は409。
- 状態は `/api/v1/status` の `experience`（今のモード、面の数、眼の出所、各モードを選べるかと理由）と `scene.experience`（パックのモード・`source`：`pack`／`schema`・`game_file`）、
  `madoverse-window --validate-pack` の `experience`・`turn_with_lid`。

## 3. `.mesh`（簡単なメッシュ）

リトルエンディアンの二進形式。Studioがnumpy等で直接書ける。

```text
char[8]  "MDVMESH1"
uint32   頂点数 V（1〜4,194,304）
uint32   添字数 I（3の倍数、1〜25,165,824）
float32  位置 [V][3]（S、m）
float32  UV   [V][2]（ノードの uv_space）
uint32   添字 [I]（三角形。表は反時計回り）
```

ファイルの大きさが数と合わない、非有限値、範囲外の添字は拒否する。深度の不連続をまたぐ三角形を張らない（SPEC 5.5）のは作る側の規則。

## 4. GLB（最小）

- 二進glTF 2.0（`.glb`）。三角形のプリミティブだけ。`POSITION`、任意で `TEXCOORD_0`、`COLOR_0`、`baseColorFactor` と、GLBに埋め込んだ基本色テクスチャ。
  v3でノードが `asset_id` を持てば、その画像を `TEXCOORD_0` で貼る（色・埋め込みテクスチャより優先）。
- ノードの変換は合成して頂点に適用し、その後 `T_W_S`。色は照明なしの自発光（SPEC 12.4）。供給元の衝突用メッシュは表示に使わない。
- 読込は cgltf 1.15（[third_party/cgltf](../../third_party/cgltf/SOURCE.md)）。

## 5. provenance.json（SPEC 15.5、F47）

```json
{
  "schema_version": 1,
  "origin": "imported",
  "sources": [
    {"origin": "imported", "author": "撮影者名", "url": "（あれば）", "license": "own / 許諾条件",
     "rights_confirmed": true, "rights_confirmed_on": "2026-10-20", "sha256": "元ファイルのSHA-256",
     "segment_ns": ["12000000000", "42000000000"]}
  ]
}
```

- `imported`：各ソースに `origin`・`rights_confirmed`（true）・`rights_confirmed_on`・`license`・`sha256` と、`author` か `url`。
- `generated`（フェーズ2）：各ソースに `origin`・`provider`・`model_id`・`created_at`（プロンプト・seed・透かし・規約版は生成段で追加する）。
- `authored`：任意。
- `place`（任意、2026-10-26）：作った風景の既定の場所 `{"lat", "lon", "source": "authored"}`（アプリのライブラリの地球儀。`library.json` の `place` が上書きする、第1章）。
  `madoverse-make-miniature --kind door-*` が書く（`--place LAT,LON` か `none`。既定は風景に似た場所：door-fuji は河口湖のあたり、door-sea はサントリーニの白い町、door-rain は明日香の棚田）。

## 6. 検査（validate-content、SPEC 6.5）

```bash
./build/madoverse-window --validate-pack <pack-dir> --screens config/sample/madoverse/screens-l2.json --output <dir>
```

- 静的な検査：manifestの規則（2章）、ファイルの有無とハッシュ、画像の寸法と2:1、premultipliedで色がalphaを超える画素（縁の白・黒）、
  不透明なレイヤーの透過画素（警告）、動画のフレーム表とループ長、タグの照合、RGBとマットの時刻の一致、メッシュとUVの範囲、
  縮退三角形（警告）、画面面より手前の形状、品質値とマスクの画素数、来歴の必須項目。
- 描画による検査（`--screens` があるとき）：パックの観察範囲と画面の観察範囲の共通部分のP15から、全描画可能面を同じ描画器の被覆モードで描き、
  何も定義されていない画素（穴）、見えている硬いレイヤー端（不透明部分が素材の縁で切れている）、見えている裏面を数える。
  黒い素材は穴に数えない（形の被覆で判定するため）。問題のある視点・面は `<dir>/coverage/` に画像で残す（赤＝被覆、緑＝端、青＝裏面）。
- JSONを標準出力に出し、合格なら終了0、不合格なら2。

## 7. プレビュー（F50）

```bash
./build/madoverse-window --render-preview --screens S --pack DIR --output OUT [--points p7|p15 | --eye X,Y,Z ...] [--time-ms T]
```

Windowと同じ投影・描画器で、P7（既定）か指定した眼から全面をPNGで書く（JPEG化の前と同じ値。組番号の表示は描かない）。
同じGPU・設定で、実表示の画像と画素ごとに1/255以内で一致することを試験している（`tests/madoverse_scene_app_check.py`）。

## 8. 基準パック window_lab

`make window-lab` で `build/library/window_lab/1/` を作る（`build/madoverse-make-window-lab LIB`）。すべて合成で、配置と時刻が既知：

| ノード | 内容 |
|---|---|
| `sky` | 2048×1024の正距円筒。水平線と30度ごとの方位の印（正面0度は赤、右90度は青） |
| `far` | z = −6 m、12.8×7.2 m。時刻コード動画（640×360、24fps、4秒、フレーム番号の白黒ブロック）とマット動画（縁で0へ） |
| `mid` | z = −2 m。木の形と水面の画像プレート（straight alpha、縁で0へ）。水面の一部に動的マスクで動画を混ぜる |
| `near` | z = −0.3 m。柱と梁の枠と色パッチ（straight alpha） |
| `marker` | GLBの四角錐（頂点色）、(−0.12, −0.1, −0.9) |
| `ambience` | 221.3 Hzの連続音と各秒＋0.5秒の2 kHzの時刻コード音（48 kHz） |

L字2面・正面左右の3面・床を含む4面のサンプル配置で、P15からの穴・端・裏面が0件。

`make window-lab` は動きの基準パック `motion_lab`（v3、動画なし）も作る：

| ノード | 内容 |
|---|---|
| `sky` | 正距円筒の空。`clouds`（`sky_drift`、空のマスク） |
| `far` | z = −30 m の平面画像。海のマスクに `sea`（`water_ripple`）、陸のマスクに `hill_shade`（`cloud_shadow`） |
| `mid` | z = −6 m、木の形のGLB（UV付き）に画像を貼る。根元0〜梢1の重みで `trees`（`foliage_sway`） |
| `near` | z = −1.2 m の枠。1枚の画像を `alpha_mask` で切り抜く |
| 全体 | `far` と `mid` の間の `haze`（`mist`）、`gulls`（`particles`、鳥8羽）、`day`（`light_drift`、2分周期） |

`--validate-pack` は動きのあるパックで、P15を通常の時刻と、全変位を振幅いっぱいに8方向へ強制した場合で描き、穴・端・裏面が0件であることを確かめる
（T56）。動きの費用（動きあり・なしの描画時間の差の中央値）を `motion_cost` に出し、実機GPUでだけ `runtime.json` の `motion.max_cost_ms`（既定4 ms）と比べる。

## 9. motion.json（SPEC 6.7、F55）

どの領域がどう動くかの宣言。Windowが描画時に時刻・風・乱数の種だけから計算する（状態を持たないので、全画面・記録再生・プレビューで同じ絵になる）。
JSON Schemaは [schemas/motion.schema.json](../../schemas/motion.schema.json)、読込は `src/madoverse/motion.cpp`。未知の種類・キーは誤りとして拒否する（黙って無視しない）。

```json
{"schema_version": 1,
 "wind": {"direction_deg": 90, "speed": 0.3, "gust_strength": 0.2, "seed": 1},
 "effects": [
  {"id": "clouds", "type": "sky_drift", "node": "background", "mask": "media/background_sky.png", "speed_deg_per_min": 1.5},
  {"id": "water1", "type": "water_ripple", "node": "layer1", "mask": "layers/layer1_water.png", "amplitude_px": 1.5, "wavelength_px": 24, "glint": 0.5},
  {"id": "sway0", "type": "foliage_sway", "node": "layer0", "mask": "layers/layer0_foliage.png", "amplitude_px": 3, "frequency_hz": 0.4}]}
```

- `wind`：`direction_deg`（風の行き先。0がWの奥 −Z、90が右 +X）、`speed`（0〜1）、`gust_strength`（0〜1）、`seed`（0以上10^15未満の整数）。
  突風はすべての動きで共通（揺れの振幅と粒子に効く）。
- 各効果の共通キー：`id`（重複不可）、`type`、`enabled`（既定true）。`mask` はそのノードの画像と同じ大きさの1チャンネル画像で、値が効き方の重み。

| `type` | 必須 | 任意（範囲、既定） | 動き |
|---|---|---|---|
| `sky_drift` | `node`、`mask` | `speed_deg_per_min`（0〜30、1.5）、`amplitude_px`（0〜16、2） | 方向背景なら空のマスクの部分が風の横成分の向きへ方位でゆっくり流れ、雲の形がわずかにゆらぐ。有限の層ならUVのゆらぎ |
| `cloud_shadow` | `node` | `mask`、`strength`（0〜0.5、0.15） | 雲の影が風で流れ、明るさを最大 `strength` だけ下げる |
| `water_ripple` | `node`、`mask` | `amplitude_px`（0〜8、1.5）、`wavelength_px`（4〜256、24）、`glint`（0〜1、0.5）、`flow_deg`（画像内の流れの向き。既定は風） | 水面の波（UVの変位）ときらめき |
| `foliage_sway` | `node`、`mask` | `amplitude_px`（0〜12、3）、`frequency_hz`（0.05〜3、0.4） | 葉・枝の揺れ。マスクは根元0〜先端1の重み。突風で大きくなる |
| `mist` | `between`（[奥の層, 手前の層]） | `density`（0〜0.5、0.12） | 2層の間（平均の深さ、±70°×±40°）に流れる霧の板 |
| `particles` | `kind`（`birds`・`snow`・`rain`・`petals`・`fireflies`）、`depth_m`（[近, 遠]、0.5〜1000） | `count`（1〜500、6）、`path`（鳥は `soaring`・`gliding`、他は `falling`・`drifting`） | 眼の基準位置の周りの粒子（ビルボード）。不透明な層の後に描く |
| `light_drift` | なし | `period_min`（1〜240、30）、`amplitude`（0〜0.2、0.05） | 全体の明るさ・色温度のゆっくりした変化（場面に1つまで） |
| `video_patch` | `node`、`mask`、`asset_id`（動画）、`rect_px`（[x0, y0, x1, y1]、プレートの画素） | なし | 画像プレートの一部に部分動画をマスクで混ぜる（滝・焚き火など）。ノードに1つまで |
| `glass_drops` | なし（`node` は持たない） | `intensity`（0〜1、0.5）、`size_mm`（[最小, 最大] の直径、0.2〜10、[0.5, 4]）、`max_drops`（面ごと、1〜2000、400）、`flow`（true）、`rain_link`（idの配列） | ガラスの雨粒（SPEC 12.8、窓モード、M13）。各面のガラスに付き、眼を動かしても動かない。粒の中に背後の景色が小さく逆さに映る。大きい粒は重力（Wの−Yを面に投影）の向きに流れ、途中の粒を取り込み、跡に小さな粒を残す（水平な面では流れない）。場面に1つまで |
| `glow` | `nodes`（メッシュ・層のノードのid、1〜64件、方向背景は不可） | `colour`（sRGBの0〜1、[1, 0.85, 0.45]）、`strength`（0〜1、0.6）、`pulse_hz`（0〜4、0）、`cue`（`{duration_s: 0.1〜60, fade_in_s: 0〜10（0.15）, fade_out_s: 0〜30（1.5）}`、フェードの合計は `duration_s` 以下） | ノード全体に光を足す（線形の色×強さを、覆いに比例して加える。M15）。`pulse_hz` > 0 なら強さの0.75〜1倍で脈打つ。`cue` がなければ常に、あれば下の「きっかけ」の後だけ |

- 参照の規則（`checkPackContent`）：ノードと資産があること、変位する効果は画像の層（`sky_drift` は方向背景にも）、ノードあたり4効果まで、
  粒子は全体で500まで、マスクはプレートと同じ大きさ、`rect_px` はプレートの中。
- 時刻に依存する値はCPUで倍精度で計算し、それぞれの周期（ノイズの格子は256単位）で巻き戻してからシェーダーへ渡す。100日以上動かしても精度が落ちない。
- 変位の最大値（`amplitude_px`）は、取込の補完が手前の層の裏をその分だけ広く埋める量でもある（SPEC 6.5、T42）。
- `glass_drops`（M13）：粒は `contentTimeNs`・種（風の `seed` と効果のidと面のid）・雨の強さだけで決まる（0.5秒の区間ごとに種から位置・大きさ・寿命・流れ方を決め、
  状態を持たない）。雨の強さは `intensity` の0.55〜1倍で数分かけて変わり、`rain_link` に挙げた雨の粒子（`particles` の `rain`、強さに応じて間引く）と
  `sound.json` の土台の音・点音源（強さに応じて小さくなる、最大−5.2 dB）と共有する。`rain_link` のidは `motion.json` の雨の粒子か `sound.json` の音でなければならない。
  粒が `max_drops` を超えたら流れる粒・大きい粒を残して減らし、`/api/v1/status` の `glass_drops`（`drawn`・`dropped`・`strength`）に出す。
  描画費用は動きの費用に含まれ、`--validate-pack` が雨の定常（動きの時刻10分）で測る。利用者のOn／Offは他の効果と同じ（ライブラリの `switches`）。
  基準パック `rain_lab`（`madoverse-make-window-lab LIB rain_lab`）は motion_lab に雨の粒子・`glass_drops`・雨音を足したもの（T59）。
- きっかけ（`cue`、M15、SPEC 6.7節。形は利用者の確認待ち）：`cue` を持つ効果は、きっかけ（効果のidと動きの時刻。トリックアートのクリア、11章の `effect.motion_ids`）が来るまで何もせず、来たらきっかけからの時間の関数として `duration_s` だけ動く（滑らかに上がり、最後の `fade_out_s` で下がる。後のきっかけは始め直す）。動きの時刻とそれまでのきっかけだけで決まり、全面・記録再生・プレビューで同じ。今の版で `cue` を持てるのは `glow` だけ（ほかの型に書けば拒否）。プレビューは `madoverse-window --render-preview ... --cue ID@TIME_NS`。

## 10. sound.json（SPEC 6.8、F56）

環境音を完成した1本に混ぜず、素材と配置の定義として持つ。Windowが共通再生時計の時刻（ループ番号×ループ長＋素材時刻）で混ぜる。
JSON Schemaは [schemas/sound.schema.json](../../schemas/sound.schema.json)、読込と混合は `src/madoverse/sound.cpp`。未知のキーは拒否する。

```json
{"schema_version": 1, "seed": 1,
 "beds": [{"id": "sea_bed", "asset_id": "sea_waves", "gain_db": -14, "wind_gain_db": 3}],
 "point_sources": [
  {"id": "waves", "asset_ids": ["wave_crash_1", "wave_crash_2"], "azimuth_deg": -10, "elevation_deg": -5, "distance_m": 80,
   "gain_db": -22, "interval_s": [7, 16]},
  {"id": "bird_calls", "asset_ids": ["gull_1", "gull_2", "gull_3"], "link": {"effect": "birds"}, "gain_db": -24, "interval_s": [6, 18], "enabled": false}]}
```

| キー | 内容 |
|---|---|
| `seed` | 0以上10^15未満の整数（既定1）。点音源の鳴る時刻と選ぶ素材を決める |
| `beds[]` | 土台の音（4件まで）：`id`、`asset_id`、`gain_db`（−60〜6、既定−12）、`wind_gain_db`（0〜12、既定0：`motion.json` の風の突風が最も強いときに足す量）、`enabled` |
| `point_sources[]` | 点音源（16件まで）：`id`、`asset_ids`（1〜16件。鳴るたびに1つ選ぶ）、`azimuth_deg`（−180〜180。Wの−Zが0、+Xが+90）、`elevation_deg`（−90〜90、既定0）、`distance_m`（0.5〜100000、既定30）、`gain_db`（−60〜6、既定−18）、`interval_s`（[最短, 最長]、0.5〜3600 s、既定[8, 25]）、`link`（`{"effect": 粒子の効果}`）、`enabled` |
| `cues[]` | きっかけで鳴る音（16件まで、M15）：`id`、`asset_ids`（1〜16件）、`azimuth_deg`（−180〜180、既定0）、`elevation_deg`（−90〜90、既定0）、`distance_m`（0.1〜100000、既定1）、`gain_db`（−60〜6、既定−12）、`delay_s`（0〜10、既定0）、`enabled` |

- 土台の音は自分の長さで繰り返す。末尾0.5秒（短い素材は長さの1/4）を先頭へ等電力で重ねてつなぐので、録音した素材も継ぎ目なくループする（2秒以上必要）。
- 点音源の時刻：枠 k（平均間隔 (a+b)/2 ごと）に1回、枠の中央から ±(b−a)/4 ずらして鳴る。隣り合う音の間隔は必ず a〜b。時刻・素材・音量の揺らぎ（±2 dB）は
  `seed`・`id`・枠番号だけで決まる（シーク・記録再生・別の起動で同じ）。点音源の素材は1回鳴るもの（30秒まで）。
- `link` 付きの点音源は、その粒子（鳥など）のどれかが窓に見えている時だけ鳴り、最も近い粒子の方位・距離から聞こえる（`azimuth_deg` 等は不要）。
  粒子の効果がOffなら鳴らない。
- 定位：方位を左右へ等電力で振り分ける（正面は左右同じ、+90は右だけ）。正面から60°を超えると小さく（真後ろで−6 dB）、45°・90°・135°を超えるごとに、
  また300 mより遠いと、高域を落とした版（8・4.5・2.5 kHz）を使う。
- 土台の音の音量は10 msの格子で突風に追従し、点音源は両端10 msでフェードする。一時停止・シーク・風景の切替は環境音と同じフェード（SPEC 11.3）。
- きっかけで鳴る音（`cues`、M15、SPEC 6.8節。形は利用者の確認待ち）：きっかけ（音のidと動きの時刻。11章の `effect.sound_ids`）ごとに `delay_s` 後に1回鳴る。素材は `seed`・id・きっかけの時刻で選ぶ。定位・高域・フェードは点音源と同じ。idは土台の音・点音源と重ならない。素材は30秒まで。
- 状態（`/api/v1/status` の `playback.audio.mix`）：その時の動きの時刻、土台の音の現在の音量、直近30秒と次の1秒の点音源の出来事。
- `madoverse-make-window-lab LIB sound_lab`（`make window-lab`）は、motion_labに土台の音（220＋330 Hz）、方位+60の点音源、カモメに連動する点音源を加えた
  `sound_lab` を作る（T58）。

## 11. trick.json（トリックアートのゲーム、SPEC 6.10、F61）

立体視モードのパックの `experience.game_file`（2.6節）。島のまわりに浮かぶ部品（メッシュのノード）が、決まった向きと距離から見たときだけ重なって図形になる。
JSON Schemaは [schemas/trick.schema.json](../../schemas/trick.schema.json)、読み書きは `src/madoverse/trick.cpp`（`parseTrickJson`・`trickJson`）。
座標は素材座標S（m）、向きは単位ベクトル。未知のキーは拒否する。

```json
{"schema_version": 1, "order": "free", "hint": "soft", "clear": "shoot",
 "figures": [
  {"id": "drop", "title": "雫", "pieces": ["drop_01", "drop_02", "drop_03"],
   "center_m": [0.02, 0.06, -0.14], "view_direction": [-0.55, 0.30, 0.78], "distance_m": [0.35, 0.45], "tolerance_deg": 4,
   "up": [0, 1, 0], "roll_tolerance_deg": 30, "aim_tolerance_ratio": 0.08,
   "framing": {"min_size_ratio": 0.2, "margin_ratio": 0.03}, "hold_s": 0.5,
   "effect": {"motion_ids": ["drop_glow"], "sound_ids": ["chime"], "reveal": ["island_water", "island_waterfall"]}},
  {"id": "heart", "title": "ハート", "pieces": ["heart_01", "heart_02"], "after": ["drop"], "...": "..."}]}
```

| キー | 内容 |
|---|---|
| `order` | `free`（どれからでも、既定）か `sequential`（並んだ順） |
| `clear` | `hold`（既定。条件を `hold_s` 保つとクリア）か `shoot`（2026-10-26、光の矢：条件を満たしている間にスマートフォンで射るとクリア。保つだけではクリアにならない）。`hold` は書かない |
| `stage` | 省略可（2026-10-26）。`{"number": n, "count": m, "next": "パックid"}`、1 ≤ n ≤ m ≤ 99。島がステージの並びのn番目で、全部の図形を見つけるとWindowが6秒後にライブラリの `next`（最新の版）へ進む。最後（n = m）は `next` を書かない（書けば誤り）。`madoverse-make-island --stage-number n/m --next ID` が書く |
| `hint` | `soft`（既定。向きの差が許容の4倍以内に入ると、近いほど部品がわずかに光り、スマートフォンの音が高くなる。動く向きは示さない）か `none` |
| `figures[]` | 1〜16件。`id`（識別子、重複不可）、`title`（利用者に見せる名前、200文字まで） |
| `pieces` | 図形を作る、manifestのメッシュのノードのid（1〜64件、重複不可） |
| `center_m` | 図形の中心（照準を合わせる点） |
| `view_direction` | 中心から見る人へ向かう単位ベクトル（誤差1e-3まで） |
| `distance_m` | [最短, 最長]：中心からカメラの光学中心まで（0より大きく10 m以下、最短＜最長） |
| `tolerance_deg` | 向きの許容（0より大きく30°以下） |
| `up` | 図形の上（スマートフォンの画像の上）。単位ベクトルで、`view_direction` と平行でない。既定 [0, 1, 0] |
| `roll_tolerance_deg` | 画像の上と図形の上の角度の許容（0より大きく180°以下、既定30） |
| `aim_tolerance_ratio` | 照準（画像の中心）から図形の中心の投影までの距離÷画像の短辺（0より大きく0.5以下、既定0.08） |
| `framing` | `min_size_ratio`（図形の外接球が短辺に占める割合の下限、0〜1、既定0.2）と `margin_ratio`（画像の縁からの余白、0〜0.25、既定0.03） |
| `hold_s` | すべての条件を続けて満たす時間（0〜10 s、既定0.5） |
| `effect` | クリアで始める `motion.json` の効果のid（`motion_ids`、`cue` 付きの `glow`）と `sound.json` のきっかけの音のid（`sound_ids`、`cues`）、それぞれ16件まで。島の変化（2026-10-26）：`reveal`（クリアで現れるメッシュのノード）と `conceal`（クリアで消えるメッシュのノード）、それぞれ32件まで |
| `after` | 隠し図形（2026-10-26）：先に見つける図形のid（1〜15件、自分を含まず、輪にならない）。すべて見つけるまで判定せず部品も描かない |

- 判定（クリアの条件(1)〜(5)、ヒント、進み具合の保存）はSPEC 6.10節と `include/madoverse/trick_judge.hpp`（TrickJudge、M15。[trick-game.md](trick-game.md)）。
- 島の変化（SPEC 6.10節、2026-10-26）：`reveal` のノードは見つけるまで描かず、クリアから1.5秒で少し行き過ぎながら元の大きさへ、`conceal` のノードは
  1.0秒で縮んで消える（ノードの外接箱の中心のまわり、動きの時刻で）。隠し図形の部品は最後の `after` のクリアから1.5秒で現れる。あるノードを出し入れする
  図形は1つだけで、隠し図形の部品はほかの図形と分けない（読み込みで拒否する。ほかの図形どうしは部品を分けてよい）。
- 幾何の検査 `checkTrickGeometry`（`include/madoverse/trick.hpp`）。Wの座標で、パックの全メッシュのノードを渡す。範囲の中心の視点は、中心から
  `view_direction` へ距離の範囲の中央。
  - (a) `pieces` がすべて、三角形のあるメッシュのノード。
  - (b) その視点から、全部の部品の全頂点が全必須面の奥にあり、**同じ1つの面**を通して見え（継ぎ目で切れない）、面の縁から5 mm以上内側。
    部品の頂点と三角形の中心へ向かう線分を、ほかの全ノードと交差判定し、何も前にない。
  - (c) 視点が面の設定の観察範囲の中で、箱（必須面の隅の範囲）の外（`min_eye_distance_m` 以上）。通して見る面の表側にあることは (b) で確かめる。
  - (d) `tolerance_deg` の3倍ずれた8方向（中心のまわり、同じ距離、中心へ向ける）から、部品の影（256×256の画）と範囲の中心から見た影の
    重なりの割合（共通部分÷和集合、IoU）が0.5未満（図形にならない）。
  - (e) 図形どうしの視点の範囲（向きの円錐×距離）が重ならない（両方の範囲を中心・2つの輪×12方向・3つの距離で標本化して判定）。
  - SPEC 6.10節に加えて：許容の半分の8方向と距離の両端で重なりが0.6以上（範囲の中ほどで図形が崩れない）、iPhoneの広角（水平67°、4:3）を仮定して、
    外接球が最も近い距離で余白付きで画像に収まり、最も遠い距離で `min_size_ratio` 以上（判定の条件(4)を満たせる）。許容いっぱいの重なりは報告だけする。
- `--validate-pack` は結果の `game`（`checkTrickPack`、`include/madoverse/trick_pack.hpp`）で、trick.json、部品と `reveal`・`conceal` がmanifestの（メッシュの）ノードであること、`effect` がクリアで始められること（`motion_ids` は `cue` 付きの `glow`、`sound_ids` は `cues`）、`--screens` があれば trick.json を T_W_S でWへ直して (a)〜(e) を確かめる（なければ幾何は `not_run`）。生成ツール `madoverse-make-island` は、書いた
  `trick.json` を `parseTrickJson` で読み直し、全図形を `checkTrickGeometry` にかける（落ちた図形があれば終了コード3）。

## 12. 立体視モードのパック（SPEC 6.9・6.10）

面の設定は `screens-stereo.json`（前・横・上の3面の箱、`observation_volume_m` が要る。サンプルは `config/sample/madoverse/screens-stereo.json`）。
パックはその面と同じW（机に固定した箱）で作る。

- manifest v4（2.6節）：`experience: {"mode": "stereo", "game_file": "trick.json"}`。`turn_with_lid` は書かないかfalse、`eye_z_mode` は書かない。
  `T_W_S` は単位行列、`supported_eye_volume` は面の設定の観察範囲（スマートフォンを持つ所）。
- 空は `infinite_direction_background` の360度の画像（どの面からも同じ向き）。雲の流れは `motion.json` の `sky_drift`（9章）。
- 島・浮いた岩・図形の部品はメッシュのノード（GLB、頂点色。描画器に照明はないので光は焼き込む、SPEC 12.4）。図形の部品は1つずつ別のノードにし、
  `trick.json` の `pieces` がそのidを名指しする。
- 物は全必須面の奥（箱の中）に置く。図形の視点は観察範囲の中で箱の外にあり、その図形を通して見る面の表側にあればよい（ほかの面は裏から見えて使わない、
  SPEC 10.7）。Windowの一般の眼の決まり（全必須面の表側、`checkObservation`）より緩いので、立体視モードの眼の決まりはM14で改める。
- 来歴（5章）は `authored`。
- 検査は `madoverse-window --validate-pack DIR --screens config/sample/madoverse/screens-stereo.json`（6章。`experience` が `stereo`・`source` が `pack`、
  `turn_with_lid` がfalseと出る）。描画は7章の `--render-preview` に同じ面の設定と `--eye` を渡す。
- 手続き生成は `madoverse-make-island`（浮島と図形、[stereo-island.md](stereo-island.md) 2節）。部品・ノイズ・光の焼き込みは
  `madoverse-make-miniature` と共通（`src/madoverse/procedural_mesh.cpp`）。
