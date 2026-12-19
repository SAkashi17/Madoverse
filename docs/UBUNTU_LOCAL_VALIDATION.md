# Macの通信を待たずに進めるUbuntu単体の検証

対象：`scripts/benchmark-surfaces.py` の `--renderer hardware` があるチェックアウト。
Python標準ライブラリと既存の `build/portal` を使う。GPU測定は**Ubuntuの通常端末**で実行する。
この変更の1〜4面比較とCPU描画拒否はDebianクラウドで検証済み。
1・2面を960px・300巡で測定した通常端末の完了出力が共有され、2面139.47組/s、開始間隔p95 8.213msだった。
これは報告されたオフスクリーン生成性能であり、HTTP送達・物理表示の受入ではない。
生のreport.jsonはこのクラウドへ未転送。3・4面のGPU測定手順はまだ未検証。
Ubuntuから報告済みのGPU選択・verify成功は [ubuntu-reported-results.md](ubuntu-reported-results.md) に分離する。

## 1. Ubuntuだけで作品シーンを表示する

既に8080番で動いている本アプリがあれば、その起動端末でCtrl+Cを押して正常停止する。
UbuntuのBashで次を実行する。チェックアウトの場所は実際の場所に合わせる。

```bash
cd <ãªãã¸ããª>
unset LIBGL_ALWAYS_SOFTWARE
mkdir -p local
PORTAL_SHOWCASE_RUN="$(mktemp -d "$PWD/local/ubuntu-showcase.XXXXXXXX")"
printf '保存先: %s\n' "$PORTAL_SHOWCASE_RUN"
./scripts/run.sh --config config/sample/one_screen.json \
  --mode mouse --scene portal_showcase --render-mode pt_realtime \
  --output-width 640 --internal-scale .5 --spp 1 --seed 7 \
  --frames 0 --serve --port 8080 --output "$PORTAL_SHOWCASE_RUN"
```

Ubuntuのブラウザで `http://127.0.0.1:8080/view/A` を開き、開始・全画面、マウス入力を有効にする。
色付きの部屋、球・箱、鏡面反射が表示され、マウスで視点が変わるかを確認する。
頭を動かすだけでは追従しない。実カメラはこの手順で使わない。
リサイズ・全画面の出入り・ページ再読込後の復旧と、表示内容を現場記録へ残す。
未校正サンプルでの作品表示なので、実寸・継ぎ目の受入とは分ける。

起動端末でCtrl+C、直後の `echo $?` が0か確認する。
正常終了時に出力先へ環境・metrics・cycles・PNG/PFMが残る。

## 2. 1面→2面のパストレーサ生成性能を採取する

作品表示のプロセスを停止してから実行する。他の描画処理との競合を避けるため、ブラウザも閉じる。
これは**HTTP・SSH・カメラを使わないオフスクリーン測定**で、Mac接続を必要としない。
ソケット制限を解除する処理も含まない。ただしGPUアクセスが必要なので、通常端末で実行する。

```bash
python3 scripts/benchmark-surfaces.py \
  --renderer hardware --surfaces 1 2 --policies fixed_per_surface \
  --width 960 --frames 300 --warmup 30 --spp 1 --seed 7 --timeout 600
```

毎回新しい `local/surface-benchmark-*/` を作成し、開始時と終了時に保存先を表示する。
`--output PATH` も使えるが、既存のJSONや対応するcaseディレクトリがある場合は拒否する。
最初の小さな1巡でデバイスを確認し、llvmpipe等ならGPU測定を拒否して終了1にする。
GPUで本計測を行えなかった場合も、理由・probe出力を残す。GPU名・OSは実行時に採取する。

条件は静的 `portal_showcase`、固定サンプル眼位置、5相互作用、1spp、内部scale 0.5。
出力は各面960×640px、内部480×320px。1面と2面で同じ面あたり解像度を保つ。
`--benchmark` はアプリの30Hz待機を外す。既存の実寸設定や入力ログは変更しない。

保存されるもの：

- `report.json`：OS、GPU probe、バイナリ/測定スクリプト/シェーダーhash、条件、各caseの統計と生metrics。
- `report-cases/fixed_per_surface-{1,2}/`：実行用設定、標準出力/エラー、
  `environment.json`、`metrics.json`、`cycles.jsonl`、面別PNG/PFM。
- probe失敗時：`report-cases/renderer-probe/` の環境とログ、`report.json` の `ok: false` と理由。

`generation_hz_after_warmup` は先頭30巡を除外した**受理済み巡回の開始間隔**から計算する。
面数を掛けた画像枚数/sではなく、全対象面を1組とする巡回/s。
300巡では、除外後270開始時刻から269区間を測る。
全巡に全対象IDが1件ずつあり、眼番号・眼座標・シーン時刻・開始ns・layout revisionが一致することを検査する。
別々のsnapshotや欠けたログから生成率を出さない。

2面の同条件で30組/s、開始間隔p95約33.3msを目標と比較する。低ければ実測値を残す。
`ok: true` は測定と整合性検査の成功であり、30Hz達成を意味しない。
raw_metricsのGPU各パス・CPU submit・JPEGの分位点はウォームアップを含む全巡の有界窓。
開始間隔のウォームアップ除外と混同しない。
PBO読み戻し数・JPEG公開数・置換数も確認する。受理済み巡回の生成率は、
JPEG全フレームの送達率・ブラウザ更新率・物理画面のリフレッシュレートではない。
プロセス総時間は初期化・最終画像保存を含むので、その値だけで描画FPSを計算しない。

## 3. 必要に応じて2・3・4面の予算を比較する

```bash
python3 scripts/benchmark-surfaces.py \
  --renderer hardware --surfaces 2 3 4 \
  --width 960 --frames 300 --warmup 30 --spp 1 --seed 7 --timeout 600
```

面あたりscale 0.5と、2面を基準とする同じ合計内部画素予算の両方で比較する。
床は正方形の元アスペクトを維持する。丸め後の画素数も保存・検査する。
GPU資源量はアプリの見積もりであり、ドライバーの全消費量ではない。
これだけで3・4台への物理配信を受入済みとはしない。

クラウドでの機能確認は次の**別条件**。GPU性能との比較値として使わない。

```bash
python3 scripts/benchmark-surfaces.py \
  --renderer software --surfaces 1 2 3 4 --width 48 --frames 8 --warmup 2
```

## 残す判定と次の作業

Ubuntu通常端末で測定後、reportとPNGを確認し、実行コマンド・GPU名・生成率とp95・
エラー・表示復旧結果を `docs/ubuntu-validation-report.md` へ追記する。
ローカルの既存報告を上書きせず、今回の節と新しい出力先を追加する。
実行ログは `local/` に保持し、公開してよいサンプル画像・非個人の測定要約だけをコミットする。

次に固定YuNet実体の明示取得・SHA検査・`make model-test` を別工程で進められる
（[UBUNTU_HANDOFF.md](UBUNTU_HANDOFF.md) §6）。この性能測定がモデルを取得したりカメラを開くことはない。
実寸・本人・実カメラ、Mac表示、物理継ぎ目、総遅延、面間差、実カメラ＋2面の10分試験は保留。
旧水槽ソースは未提供のままで、状態を実機受入完了へ変更しない。
