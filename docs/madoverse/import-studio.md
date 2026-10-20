# 取込経路とStudioの使い方（M6）

手持ちの動画・写真を、外部のサービスを使わずに奥行き付きの風景パック（D2）にして窓へ出す手順。
仕様は [SPEC.md](../../SPEC.md) 2.1節・5.0〜5.6節・7.2節・16.3節。

## 準備（一度だけ）

```bash
make                                  # madoverse-window と madoverse-import（取込の道具）
scripts/fetch-depth-model.sh          # MiDaS v2.1 small（67MB、MIT）を local/models へ。ハッシュを確かめる
make studio-venv                      # Studio用の仮想環境 local/studio-venv（標準ライブラリのみ。pip不要）
```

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
   （16:9等、または2:1の正距円筒360度）か写真。
2. コントロールページ（`http://127.0.0.1:8765/control`）の「取込」に候補が出る。「取り込む」を押し、
   自分で撮影した／利用が許諾されていることを確かめ、撮影者か出典URLと利用条件を入れて始める。
   画角が分かれば入れる（メタデータがあればそれが優先される）。
3. 進み具合はジョブの欄に出る（調査→区間選択→正規化→画角と向き→奥行き化・補完→検査・プレビュー）。
   - 静止区間がループの長さ（既定30秒）に足りないときは「確認が必要」になり、長さと開始位置を聞かれる。
   - 360度動画では正面の方位（素材の中央が0°、右が+、±120°以内）を聞かれる。水平線は水平とみなす。
4. 「プレビュー」で、P7の各視点から見た全面の静止画と、眼を左右に動かした短い動画、品質表示（被覆率、補完・外挿の割合、
   近似の一覧、画角とその決め方、ループの継ぎ目）を確かめる。奥行きは推定で、物の裏側や画面の外は補った絵である。
5. 「承認して表示」でライブラリへ登録し（`<library>/<pack_id>/<版>/`、以後変更されない）、窓をその風景へ切り替える。

CLIからも同じことができる（任意のパスの素材を取り込める）：

```bash
bin/madoverse-studio import ~/Videos/shore.mp4 --author 自分 --license 自分で撮影 --loop-length 30
bin/madoverse-studio jobs
bin/madoverse-studio decide <job> loop_length_s=12
bin/madoverse-studio approve <job>
bin/madoverse-studio library ; bin/madoverse-studio trash <pack> ; bin/madoverse-studio restore <pack>
```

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

どれもJSONを1つ出す。失敗は `{"error": …}` と終了コード1。

## 試験と計測

```bash
make madoverse-test                        # 合成素材だけ。カメラ・画面・ブラウザは開かない
python3 tests/madoverse_import_load_measure.py   # 実機計測：取込中のWindowの巡回間隔（GPU、AC電源で）
```
