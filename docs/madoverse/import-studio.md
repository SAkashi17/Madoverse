# 取込経路とStudioの使い方（M6・M9・M10）

手持ちの動画・写真・パノラマを、外部のサービスを使わずに奥行き付きの風景パック（D2）にして窓へ出す手順。
写真とパノラマは、写っているもの（空・海・湖・川・滝・木・草花・火・町・山・砂浜・人や車）を見分けて、雲・水面・葉が動き（M9）、
波や葉ずれ・鳥の声などの環境音が鳴る（M10）パック（manifest v3）になる。
仕様は [SPEC.md](../../SPEC.md) 2.1節・5.0〜5.6節・6.7節・7.2節・16.3節。

## 準備（一度だけ）

```bash
make                                  # madoverse-window と madoverse-import（取込の道具）
scripts/fetch-depth-model.sh          # MiDaS v2.1 small（67MB、MIT）を local/models へ。ハッシュを確かめる
scripts/fetch-segmentation-model.sh   # 写真の動き用の領域分割（ADE20K、8MB）。個人利用に限る（下記）
make studio-venv                      # Studio用の仮想環境 local/studio-venv（標準ライブラリのみ。pip不要）
```

領域分割のモデルは、重み・コードはBSD-3-Clauseだが、学習データADE20Kの利用条件が非営利の研究・教育に限るため、
**個人利用に限って**使う（[dependencies.md](../dependencies.md)）。取得は明示のコマンドだけで、通常の起動では何も取得しない
（取得スクリプトは公開元から重みを取り、固定したSHA-256を確かめて、標準ライブラリだけでONNXに変換する。十数分かかる）。
モデルがなければ、写真は動きのない静止したD2になる。

`ffmpeg` コマンドと `python3-venv`（ensurepip）は要らない。動画の変換はWindowと同じFFmpegライブラリ
（libavcodec経由のlibx264）で行い、Studioは標準ライブラリだけで動く。

設定は `~/.config/madoverse/studio.json`（任意。16.3節のキー）。例：

```json
{"schema_version": 1, "listen": {"host": "127.0.0.1", "port": 8766}, "library_quota_gb": 8,
 "import_dir": "~/Madoverse/import", "min_free_disk_gb": 3, "trash_retention_days": 30,
 "screens_path": "~/.config/madoverse/screens.json", "library_dir": "~/.local/share/madoverse/library"}
```

`screens_path` はWindowに渡す画面設定と同じファイル、`library_dir` はWindowの `runtime.json` の `library_dir` と同じ場所にする。
Windowの `runtime.json` の `studio_port`（既定8766）がStudioの待受と一致していること。

## 起動

```bash
bin/madoverse-studio serve            # 127.0.0.1:8766。道具は nice 10 で動く
./build/madoverse-window --run --screens ~/.config/madoverse/screens.json --serve --runtime runtime.json
```

Studioは起動ごとに共有秘密（128ビット）を `$XDG_RUNTIME_DIR/madoverse/studio.secret`（0600）へ書く。
WindowはそれをStudioへの中継に付ける。Studioは、Windowの中継と同じ利用者のCLIからの要求だけを受ける。
Studioが止まっていても、窓の表示・切替・追跡・再生はそのまま使える（コントロールページの取込の欄が隠れる）。

## 取り込む

1. 素材を取込フォルダ（既定 `~/Madoverse/import/`）に置く。三脚等で固定して撮った、静止区間が10秒以上ある動画
   （16:9等、または2:1の正距円筒360度）か、写真・パノラマ（普通の写真、円筒パノラマ、2:1の360度パノラマ）。
2. コントロールページ（`http://127.0.0.1:8765/control`）の「取込」に候補が出る。「取り込む」を押し、
   自分で撮影した／利用が許諾されていることを確かめ、撮影者か出典URLと利用条件を入れて始める。
   画角が分かれば入れる（メタデータがあればそれが優先される）。
3. 進み具合はジョブの欄に出る（調査→区間選択→正規化→画角と向き→奥行き化・補完→検査・プレビュー）。
   - 静止区間がループの長さ（既定30秒）に足りないときは「確認が必要」になり、長さと開始位置を聞かれる。
   - 静止区間がない（カメラが動き続ける）動画は、「平面の動画として残す（D0、奥行きなし）」か開始位置の選び直しか取消を聞かれる（SPEC 14.5）。
     D0は、撮影の画角どおりに見える平面と、最初の画面を外へ延ばした方向背景で作り、奥行き付きの窓としては数えない。自動承認では理由付きで失敗する。
   - 360度動画では正面の方位（素材の中央が0°、右が+、±120°以内）を聞かれる。水平線は水平とみなす。
   - 写真では画像の検査（SPEC 5.4）を行う：水平1度あたりの画素数（25以上）、地平線の傾き（0.5°以内）、遠景・近景の鮮鋭度、
     白飛び・黒つぶれ、360度パノラマの左右端のつながり、領域分割のモデルがあれば近くの人物。地平線が傾いていれば自動で水平に回して
     （四隅が欠けない分だけ拡大、画角はその分狭くなる）検査し直す。それ以外の不合格は測定値と基準が示され、続けるか取消を選ぶ
     （続けた場合は品質表示と来歴に残る）。文字の検出は未採用。
   - 写真の「見せ方」（2026-10-26から、利用者の決定）：既定は「そのまま（遠くの景色として）」。奥行きを推定せず、写真を窓モードの
     1.5 km先の1枚の板に貼り、まわりは写真の縁から延ばした方向背景にする（D0の `planar_image`、動き・音なし。水平の補正と画像の検査は同じ）。
     「奥行きを推定して立体に」を選ぶと、これまでどおりD2になる（下の動きと音もこちら）。パノラマ（円筒・360度）は「そのまま」でも奥行き化する。
     コマンドラインは `madoverse-studio import ... --depth flat|estimated`（既定 flat）、APIは `params.photo_depth`。
   - 2:1や横長（2.5:1以上）の画像は、360度パノラマか円筒パノラマか普通の写真かを聞かれる（取込の欄の「写真の種類」で先に選べる）。
     円筒パノラマは水平・垂直の画角も要る。360度パノラマは正面の方位を選べる（±180°）。
   - 写真の動き：空は雲が流れて地面に雲の影が落ち、海は大きく・湖は小さく波打ち、川は流れの向きに、滝は下へ流れ、木と草花は根元を固定して揺れ、
     町は光がゆっくり変わる。海辺・森・山で空があれば鳥が飛ぶ（風は1つ）。要らなければ「写真に動きを付けない」。
     揺れる部分の裏は、揺れの振幅の分だけ広く補完する。人・動物・車は動かさない（部分動画の候補として示す）。
   - 写真の音：見つけたものから土台の音（海・湖・川・滝・葉ずれ・町・焚き火、何もなければ風）を2本まで、点音源（岩に寄せる波、鐘、
     鳥の声。鳥の声は飛んでいる鳥が窓に見える時だけ、その方向から）を選ぶ。音量は面積と距離から、方向は写っている位置から決める。
4. 「プレビュー」で、P7の各視点から見た全面の静止画と、眼を左右に動かした短い動画、品質表示（被覆率、補完・外挿の割合、
   近似の一覧、画角とその決め方、ループの継ぎ目、写真なら画像の検査と付けた動き）を確かめる。奥行きは推定で、物の裏側や画面の外は補った絵である。
   写真では、見つけた要素ごとに面積・確信度と付けた動き・音の一覧が出て、承認の前に個別にOn／Offできる（確信度0.6未満は最初からOff。
   かすみは候補として最初からOff）。登録した後も、コントロールページのライブラリの「要素」から切り替えられる（パックは変えず `library.json` に入り、
   表示中なら表示し直して反映する）。日常の起動・停止と障害時の振る舞いは [daily-operation.md](daily-operation.md)。
5. 「承認して表示」でライブラリへ登録し（`<library>/<pack_id>/<版>/`、以後変更されない）、窓をその風景へ切り替える。

CLIからも同じことができる（任意のパスの素材を取り込める）：

```bash
bin/madoverse-studio import ~/Videos/shore.mp4 --author 自分 --license 自分で撮影 --loop-length 30
bin/madoverse-studio jobs
bin/madoverse-studio decide <job> loop_length_s=12
bin/madoverse-studio import ~/Pictures/浜.jpg --author 自分 --license 自分で撮影 --hfov 70          # 写真（動き付き、v3）
bin/madoverse-studio import ~/Pictures/岬.jpg --author 自分 --license 自分で撮影 --projection cylindrical --hfov 180 --vfov 60
bin/madoverse-studio import ~/Pictures/IMG_0001.HEIC --author 自分 --license 自分で撮影 --depth flat  # iPhoneの写真（HEIC、macOSだけ）をそのまま遠くに
bin/madoverse-studio decide <job>                    # 画像の検査に不合格でも続ける（測定値は品質表示に残る）
bin/madoverse-studio items <job> birds=off sea=on    # 要素の一覧のOn／Off（承認の前。登録後はライブラリの「要素」から）
bin/madoverse-studio approve <job>
bin/madoverse-studio library ; bin/madoverse-studio trash <pack> ; bin/madoverse-studio restore <pack>
```

## 環境音のライブラリ

写真の音は、タグ付きの環境音ライブラリ（既定 `~/.local/share/madoverse/sounds/`、`studio.json` の `sound_library_dir`）から選び、パックへ写す。
最初の写真の取込で、Studioが `build/madoverse-make-sounds` で合成した初期ライブラリ（海の波・湖・せせらぎ・滝・風・葉ずれ・雨・町・焚き火の土台の音と、
カモメ・小鳥・鐘・岩に寄せる波。48 kHzのWAV、約57 MB、CC0）を作る。録音ではなく合成なので、聞き比べて物足りなければ自分の録音や
利用条件の確かな録音を足せる。`library.json` の `entries` に1件加える（録音は合成より優先される）：

```json
{"id":"my_waves","kind":"bed","file":"my_waves.flac","tags":["sea"],"origin":"recorded","license":"自分で録音","author":"自分","sha256":"…"}
```

`kind` は `bed`（継ぎ目なくループさせる2秒以上の音）か `point`（1回鳴る30秒までの音）、`tags` は要素の音の種類
（土台：`sea`・`lake`・`river`・`waterfall`・`leaves`・`town`・`fire`・`wind`、点：`wave_crash`・`gull`・`songbird`・`bell`）。
`sha256` はファイルのSHA-256（`sha256sum`）で、合わなければ読まない。使った音の出典・条件はパックの来歴（`import.sounds`）に残る。

## 層を手で直す

奥行きの推定が外れて層が崩れるとき（scenic_referenceの制作など）は、作業領域
（既定 `~/.cache/madoverse/work/<job>/I5/`）の `classes.png`（画素値＝層番号、手前が0、空は255）と
`classes_preview.png`（色分けを素材に重ねたもの）を見て、`classes.png` を画像編集ソフトで直し、道具を直接呼んで作り直す：

```bash
./build/madoverse-import reconstruct --clip work/<job>/I3/clip.mp4 --audio work/<job>/I3/ambience.wav \
  --class-map 直したclasses.png --output 新しいパック --id <pack_id> --version <版> \
  --screens ~/.config/madoverse/screens.json --hfov 65 --provenance 来歴.json
```

（品質表示には `manual_layers` が付く。パックの検査は `madoverse-window --validate-pack` で行う。）

## 道具（madoverse-import）

| コマンド | 内容 |
|---|---|
| `probe PATH` | I1：コンテナ・コーデック・fps・回転・色・音声・長さ・360度・焦点距離、取り込めない理由 |
| `motion PATH` | I2：カメラの動き（1080p換算px）、場面転換、静止区間、ループの継ぎ目候補 |
| `normalize --input … --output clip.mp4 [--audio-output a.wav] --start-ns --end-ns [--crossfade-ns] [--stabilize] [--equirect]` | I3 |
| `coverage --screens S --hfov 65 [--depths 3,10,40]` | 被覆計画（面ごとの方位・仰角、層ごとのプレート範囲、不足する面） |
| `reconstruct (--clip|--image) … --output DIR --id ID --screens S --hfov H` | I4〜I7の奥行き化・層・補完・外挿・メッシュ・方向背景・manifest |
| `reconstruct --image … [--segmentation-model M \| --element-map PNG [--element-confidence PNG]] [--sound-library DIR] [--no-motion] [--roll-deg D] [--cylindrical --vfov V [--view-hfov 100]] [--equirect]` | 写真（M9・M10）：v3・GLBの層・`motion.json`・`sound.json`と要素の一覧（`scene_items`）。要素の地図の画素値は1空・2海・3湖・4川・5滝・6木・7草花・8火・9町・10山・11砂浜・12人や車、確信度の地図は0〜255。横長の写真は重なりのある正方形のタイルで深度を推定し、重なりの食い違いを品質値 `depth_tile_disagreement` に残す |
| `inspect PATH --projection perspective\|cylindrical\|equirectangular --hfov H [--segmentation-model M] [--roll-deg D]` | 画像の検査（SPEC 5.4）。`--roll-deg` は水平に回した後の再検査 |
| `planar --clip P [--audio A] --output DIR --id ID --screens S --hfov H` | 平面の動画のパック（D0、SPEC 14.5） |

どれもJSONを1つ出す。失敗は `{"error": …}` と終了コード1。

## 試験と計測

```bash
make madoverse-test                        # 合成素材だけ。カメラ・画面・ブラウザは開かない
python3 tests/madoverse_import_load_measure.py   # 実機計測：取込中のWindowの巡回間隔（GPU、AC電源で）
```
