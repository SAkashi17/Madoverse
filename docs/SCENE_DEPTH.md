# 背景と物体を画面の奥へ置く

「焦点を遠くにしたい」という希望は、背景や物体が近すぎるため、配置をもっと奥へ移したいという意味と確認した。
`--scene-depth-offset-m M`でシーン全体を世界座標の−Zへ平行移動する。単位はm、既定は`0`、範囲は有限の`0`〜`10`。
`0.5`なら元の配置から50cm奥、`1.0`なら1m奥、`0`なら元の配置となる。
最初の正面画面に対して奥へ動く方向であり、傾斜面や側面にも同じ世界変換を適用する。

背景・物体・光源をまとめて移動する。物体同士の位置・陰影・反射の関係を保ち、
物理画面の3隅と実寸、追跡する眼位置、内部・外部校正は変更しない。
描画上の黄色の窓枠は物理画面に固定する。格子・色付きの棒はシーンと一緒に移動する。
単眼の通常画面のため、仮想物体を奥へ置いても眼のピント調節先は実画面のまま。
今回の設定は奥行き配置であり、ぼかしを加える操作ではない。

## Ubuntuの既存カメラ設定で試す

旧プロセスをCtrl+Cで終了する。パッチ適用後、通常のUbuntu端末で実行する。
以下は今回準備済みの`launch.sh`の場所を明示したコマンド。
別の準備ディレクトリを使っている場合は、最後の行のパスをその既存ファイルに合わせる。

```bash
cd <ãªãã¸ããª>
make -j2 all && make model-test && \
  PORTAL_SCENE_DEPTH_OFFSET_M=0.5 bash local/ubuntu-camera-check.7X9seO1H/ready/launch.sh
```

`make model-test`は滑らかさ修正で追加した検出寸法での実モデル互換性を確認する。
モデルを取得し直さず、カメラも開かない。この拡張試験はクラウドではモデル実体がなく未実行。

Ubuntuブラウザで<http://127.0.0.1:8081/view/A>を再読み込みし「開始・全画面」を押す。
今回は滑らかさの修正も含むが、その改善度と50cmの見え方はUbuntuでは未検証。
同じ姿勢で背景・棒が奥へ移るか、黄色の窓枠が画面に固定されているか、ゆっくり左右・前後に動いて確認する。
画角外へ出た後の復帰も確認し、`waiting`が続く場合は理由と候補RMSを採取する。

毎回Ctrl+Cで終了し、次のどちらかで比較する。起動ごとに新しい`run.XXXXXXXX`を作り、既存ログを保つ。

```bash
# さらに奥：元の配置から1m
PORTAL_SCENE_DEPTH_OFFSET_M=1.0 bash local/ubuntu-camera-check.7X9seO1H/ready/launch.sh
```

```bash
# 元の配置へ戻す
PORTAL_SCENE_DEPTH_OFFSET_M=0 bash local/ubuntu-camera-check.7X9seO1H/ready/launch.sh
```

設定は起動時に適用する。既存の`launch.sh`は追加引数を転送しないため、
その中が呼ぶ`scripts/run.sh`で環境変数を読み、CLI引数へ変換する。
環境変数を保存・exportする必要はない。CLIに`--scene-depth-offset-m`を直接書いた場合は、CLIの値を優先する。
直接起動する場合の例（未校正サンプル・カメラなし）は次のとおり。

```bash
./scripts/run.sh --config config/sample/one_screen.json \
  --mode mouse --scene calibration_grid --render-mode preview \
  --scene-depth-offset-m 0.5 --frames 0 --serve --port 8080
```

## 採取と判定

稼働中の別端末で適用値だけを確認できる。眼座標・実測校正は表示しない。

```bash
python3 - <<'PY'
import json
import urllib.request
with urllib.request.urlopen('http://127.0.0.1:8081/api/v1/status', timeout=5) as response:
    status = json.load(response)
print('奥行き移動[m]:', status['renderer']['scene_depth_offset_m'])
print('追跡状態:', status['tracking_state'])
PY
```

`status.renderer`、`environment.json`と`metrics.json`の`renderer`、各面の`cycles.jsonl`へ
`scene_depth_offset_m`を保存する。実際に描画した眼位置は従来どおり私有の`cycles.jsonl`へ記録する。
停止後の`exit-code.txt`、`app.log`、状態API、見え方と動きの所感を残す。
合格条件は、指定値の一致、全画面で窓枠が固定、破綻せず奥へ配置されること、正常停止である。
見た目が好みに合うか、滑らかさ・距離精度・総遅延の受入は別途判定する。
元の配置の継ぎ目や校正の基準試験には`0`を明示し、異なる設定の画像を混ぜて比較しない。

## クラウドで確認した範囲

`MESA_SHADER_CACHE_DISABLE=true make -j2 all verify`は終了0。
Debianのllvmpipe・合成眼位置・loopback HTTPで、実カメラ・GUI・ブラウザを開いていない。

- 固定画面・固定眼で`0`・`0.5`・`1`mを指定し、GPU交点が指定どおり奥へ移動する。
- G-bufferを世界座標へ戻す。シーンと観察側を同時移動する独立比較で、物体ID・深度・照明・鏡面が一致する。
  OpenGL 3.3の4出力経路も比較した。
- 全1〜4面の描画・圧縮・HTTPと2→3→4→2面再構成を`0.5`mで確認し、面ごとの記録・APIの値を確認した。
- 実際のラッパーの環境変数、CLI優先、他の作業ディレクトリ、無効値の拒否、画像の変化を確認した。

同じ合成レイアウト・固定眼による比較画像。Ubuntuの本人校正や実画面の写真ではない。

| 元の配置 | 50cm奥へ移動 |
|---|---|
| ![元の配置](validation/scene-depth-2026-10-19/preview-original.png) | ![50cm奥](validation/scene-depth-2026-10-19/preview-plus-50cm.png) |

証拠は[checks.json](validation/scene-depth-2026-10-19/checks.json)と
[verify.log](validation/scene-depth-2026-10-19/verify.log)。Ubuntuでの見え方・快適さ・滑らかさ・
実モデルの縮小入力互換性、Mac・物理2面の受入は未検証。
全体は`in_progress`、未提供の旧2面水槽は`blocked_missing_source`を維持する。
