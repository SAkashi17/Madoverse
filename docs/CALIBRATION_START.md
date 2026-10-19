# 校正データがない状態から始める

Ubuntuの固定YuNet取得・モデル互換性検証は終了0との報告がある。
開始時は実カメラの校正ファイル・チェッカーボードがないとの回答だった。
印刷が難しいとの回答を受け、まずボードなしで取得を確認する手順を追加した。
Ubuntuのボードなし取得probeは、MJPEGで297枚/約10秒、約29.69Hz、終了0との
[報告がある](ubuntu-reported-results.md#カメラ取得probeの成功報告)。
その後、Mac画面上の格子の横・縦の実測値が共有され、1マスの寸法が縦横で一致することを確認した。
値はGit管理外の`local/`へ保持する。その後12枚保存に続き、内部校正で12枚採用・既定RMS上限内・終了0との報告があった。
現在はUbuntuの表示領域とカメラの位置関係を測り、外部校正へ進む準備をする。
撮影・校正処理はUbuntuで行う。
**実測寸法・撮影・内部校正はユーザーの報告。画像と校正YAMLは未受領。外部校正と実顔追跡は未検証**。
合成の `tracking-calibration.sample.json` を実カメラの測定値として使わない。

## 0. 印刷せず、カメラの取得だけを確認する

前回の校正準備パッチを適用した状態へ、追加の `ubuntu-camera-probe.patch` を適用してから実行する。
通常のUbuntu端末で実行すると**カメラを開く**。同じカメラを使うアプリを終了しておく。
ボード・校正データ・YuNetは不要。画像や顔の検出結果は保存せず、テキストの取得情報だけを残す。

```bash
make -j2 all
make capture-test
mkdir -p local
PORTAL_PROBE_SESSION="$(mktemp -d "$PWD/local/ubuntu-camera-probe.XXXXXXXX")"
bash scripts/capture-board.sh --probe \
  --device /dev/video0 --width 1280 --height 720 --fps 30 --timeout-s 10 \
  --output "$PORTAL_PROBE_SESSION/acquisition" > "$PORTAL_PROBE_SESSION/probe.log" 2>&1
PORTAL_PROBE_EXIT="$?"
printf '%s\n' "$PORTAL_PROBE_EXIT" > "$PORTAL_PROBE_SESSION/exit-code.txt"
cat "$PORTAL_PROBE_SESSION/probe.log"
if [ -f "$PORTAL_PROBE_SESSION/acquisition/session.json" ]; then
  cat "$PORTAL_PROBE_SESSION/acquisition/session.json"
fi
printf '終了コード: %s\n保存先: %s\n' "$PORTAL_PROBE_EXIT" "$PORTAL_PROBE_SESSION"
```

これは取得ループを約10秒動かす。映像ウィンドウは開かない。
`/dev/video0`・1280×720・要求30fpsで今回の取得成功が報告された。
別のカメラやモードの対応を保証する値ではない。異なる寸法のネゴシエーションは拒否する。
終了0、`result: acquisition_ok`、`decoded_frames > 0`、画素形式MJPEG/YUYVを、今回の取得確認の合格条件とする。
`observed_dequeued_hz` は取り出したバッファ数/取得ループ秒数、`observed_decoded_hz` は復号した最新画像数/同秒数。
古いバッファを読み飛ばすため両者は異なる場合がある。要求30fpsやセンサー露光Hz、顔追跡の採用Hzとは区別する。
低い値でも取得自体は成功になり得るため、ログで別途性能を判断する。30Hz達成とは自動判定しない。
`calibrated: 0`、`saved_images: 0` のまま。映像の向き・画質、本人追跡・実寸精度の合格にはしない。
取得なし/中断は終了2、デバイス/IO等の失敗は終了1。再試行は新しい保存先で実行する。

## 1. ボードを用意して実測する

印刷用PDFはPython標準ライブラリだけで生成できる。

```bash
mkdir -p local
PORTAL_CAL_SESSION="$(mktemp -d "$PWD/local/ubuntu-calibration.XXXXXXXX")"
python3 scripts/make-calibration-board.py --output "$PORTAL_CAL_SESSION/board.pdf"
printf '準備・撮影先: %s\n' "$PORTAL_CAL_SESSION"
```

A4横、内側交点9列×6行、設計上のマス20mm、格子全体10×7マスのPDF。
PDFを**実際のサイズ/100%**で印刷し、用紙に合わせる拡大縮小を無効にする。
平らな硬い板へ貼り、反りを避ける。白い余白も残す。

印刷後に100mmの基準線と、格子全体（白マスも含む）の横10マス分・縦7マス分を定規で測り、mmで記録する。
用紙全体の寸法や内側交点間の長さと取り違えない。
横の長さ/10、縦の長さ/7を比較して1マスの実寸を確認する。
20mmは設計値であり、本人が測った校正値ではない。
縦横のマス寸法がそろわない場合は印刷設定・紙の状態を確認する。
実寸が得られるまで `--square-m` を未測定値で埋めない。
先にMac画面や別の未測定ボードで撮影していた場合は、その画像を今回の紙ボードの実寸と組み合わせない。
今回の紙ボードで新しい撮影先を作り、校正用画像を撮り直す。

### 印刷できない場合：Macの画面へ表示する代案（実機未検証）

現在はこちらの表示方法を選択。印刷が可能でも同じ手順で進められる。
同じPDFをMacへ移し、プレビュー等で表示する。静的PDFの表示にはUbuntuへのSSH接続は不要。
**ボード全体と白い余白が入る倍率へ固定**し、撮影中はズーム・ウィンドウ寸法・表示スケールを変更しない。
画面の反射を避け、ボードを静止させる。カメラに十分な大きさで映せない場合はこの代案で進めない。

画面の格子全体の横10マス分と縦7マス分を定規で測る。横の長さ/10と縦の長さ/7が同じマス寸法になるか確認し、
実測した1マスの長さ[m]を記録する。PDFの20mm、100%表示、OSの論理ピクセルだけでは実寸を決めない。
定規が今は使えない場合も、未校正ボードの交点検出・画像保存の確認までは実行できる。
寸法未測定の状態で`--square-m`を埋めたり、実寸校正・顔追跡精度の成功を宣言したりしない。
後から当時と同じ実寸を確かめられなければ、測定できる段階で校正用の画像を再撮影する。
縦横の寸法不一致や白い余白の欠けがある場合は、表示方法を見直す。

Mac画面をボードとして位置・距離・傾きを変えて撮影する。Ubuntuのカメラは固定し、
Macの開閉や移動は画面が平面で静止し、全体が見える姿勢で行う。
走査・ちらつき・モアレ・反射は検出や精度へ影響し得るため、画像と校正RMSを確認する。
この方法の実カメラ検出と精度はまだ試していない。検出・校正の失敗を合格へ読み替えない。

## 2. 明示的にカメラを開いて校正画像を保存する

```bash
make -j2 all
bash scripts/capture-board.sh --help
```

通常のUbuntu端末で次を実行すると**カメラを開く**。同じカメラを使うアプリを終了しておく。
`/dev/video0`、1280×720、要求30fpsは取得probeの成功報告と同じ設定。ボード撮影は未検証。
該当デバイスが違う場合は実際のカメラへ変更する。
V4L2が別寸法を返した場合は撮影を拒否し、Kを勝手に拡大縮小しない。

```bash
bash scripts/capture-board.sh \
  --device /dev/video0 --width 1280 --height 720 --fps 30 \
  --cols 9 --rows 6 --count 12 --interval-s 5 --timeout-s 180 \
  --output "$PORTAL_CAL_SESSION/images"
```

ツールは実際の追跡と同じ非ブロッキングV4L2/MJPEGまたはYUYV経路を使用する。
この時点ではモデル・PnP・画面座標を使わず、チェッカーボード画像を保存するだけ。
既定ではウィンドウを開かず、完全な9×6交点が検出された画像を約5秒以上の間隔で最大12枚保存する。
連続保存を避ける間隔であり、画像処理が遅い場合はさらに長くなる。

`Saved board-...` のたびにボードを移動し、中央・四隅寄り、近い/遠い、左右/上下の傾きを変える。
ボード全体が画角へ入り、ボードが静止しているときに撮る。
同じ姿勢の12枚では校正できない。ここでは検出を確認し、姿勢の十分な多様性は内部校正時にも検査する。
定規なしで実行した場合、この工程の結果は未測定ボードの検出・保存確認として記録する。

出力先は新規ディレクトリのみ受け付ける。ディレクトリ0700、写真・`session.json`は0600。
PNGは線や検出点を書き込まない元のBGR画像で、内部校正にそのまま渡す。
`session.json` は要求寸法、画素形式、保存枚数、取得数、所要時間、失敗理由を保存する。
要求fpsを実測fpsとしない。撮影成功も `calibrated: 0` であり、校正完了を示さない。

12枚保存で終了0。不足・中断は終了2、デバイス/IO等の失敗は終了1で、保存済み写真を残す。
Ctrl+Cはpoll間に停止要求を確認する。ドライバーioctl、復号、交点検出の強制中断は実装しておらず、
`--timeout-s` は取得ループの期限で、異常なドライバー等まで含む強制終了時間ではない。
再撮影時は新しい `PORTAL_CAL_SESSION` を作成し、前の写真を保持する。
写真は `local/` に保持し、共有するのはテキストの測定要約と終了状態にする。

### 検出できないとき：映像を見ながら撮影する（Ubuntu実機未検証）

「Complete board not detected」が続いたらCtrl+Cで止める。保存済み画像は保持する。
近づけたときだけ反応するという報告があり、ボードの画素数・ピント・反射等を実画像で確認する。
原因を距離だけと断定したり、元画像なしで検出条件を緩めたりしない。

追加の`ubuntu-capture-preview.patch`を、`ubuntu-camera-probe.patch`適用済みの状態へ適用してビルドする。
`--preview`は通常のUbuntuデスクトップで明示実行した場合だけ、カメラ像と最後の検出状態をウィンドウへ表示する。
格子検出時は交点も重ねるが、保存する校正PNGは元画像のまま。ESC/Q、窓を閉じる操作、Ctrl+Cで停止する。
交点検出は同期処理のため、その間は映像更新が止まる場合がある。
実カメラ・GUIバックエンドでの動作はクラウドでは試していない。

```bash
mkdir -p local
PORTAL_CAL_SESSION="$(mktemp -d "$PWD/local/ubuntu-board-preview.XXXXXXXX")"
bash scripts/capture-board.sh --preview \
  --device /dev/video0 --width 1280 --height 720 --fps 30 \
  --cols 9 --rows 6 --count 12 --interval-s 5 --timeout-s 180 \
  --output "$PORTAL_CAL_SESSION/images" \
  2>&1 | tee "$PORTAL_CAL_SESSION/capture.log"
PORTAL_CAPTURE_EXIT="${PIPESTATUS[0]}"
printf '%s\n' "$PORTAL_CAPTURE_EXIT" > "$PORTAL_CAL_SESSION/exit-code.txt"
printf '終了コード: %s\n保存先: %s\n' "$PORTAL_CAPTURE_EXIT" "$PORTAL_CAL_SESSION"
```

最初は正面に近い姿勢で、格子が大きく鮮明に映り、全体と白い余白が欠けない距離を探す。
Macの表示倍率は測定時のままにし、物理的な位置・距離で調整する。
反射や白飛びを避け、検出できる距離を保って位置・傾きを変える。
表示倍率を変えた場合は横10マス分・縦7マス分を再測定し、新しい実寸で新規撮影する。

表示窓が使えない場合は、ボード検出をせずカメラ像を1枚保存できる。これは校正用画像の成功判定ではない。
復号された最初の画像から1秒以上経過した画像を`frame.png`へ保存して終了する。
1秒は簡単な待ち時間で、露出・ピントの収束を保証しない。

```bash
PORTAL_SNAPSHOT_SESSION="$(mktemp -d "$PWD/local/ubuntu-board-snapshot.XXXXXXXX")"
bash scripts/capture-board.sh --snapshot \
  --device /dev/video0 --width 1280 --height 720 --fps 30 --timeout-s 10 \
  --output "$PORTAL_SNAPSHOT_SESSION/camera"
PORTAL_SNAPSHOT_EXIT="$?"
printf '%s\n' "$PORTAL_SNAPSHOT_EXIT" > "$PORTAL_SNAPSHOT_SESSION/exit-code.txt"
printf '終了コード: %s\n保存先: %s\n' "$PORTAL_SNAPSHOT_EXIT" "$PORTAL_SNAPSHOT_SESSION"
```

終了0ならUbuntuの「ファイル」アプリで保存先の`camera/frame.png`を開き、映り方を確認する。
1枚保存の成功は`result: snapshot_saved`、`calibrated: 0`。ボード検出・追跡・校正は行わない。
1秒待機後の画像を得られない/中断は終了2、デバイスやIO等の失敗は終了1。
画像と校正データはGit管理外の`local/`に保持する。

## 3. 保存画像を確認して内部校正する

必要なら、個別画像の交点検出だけをカメラなしで再確認できる。

```bash
bash scripts/capture-board.sh --check-image "$PORTAL_CAL_SESSION/images/board-001.png" --cols 9 --rows 6
```

`PORTAL_MEASURED_SQUARE_M` には実測した1マスの長さ[m]、`PORTAL_CAMERA_ID` には実カメラの識別子を設定する。
以下はそれらを設定してから使う。未入力ならBashが拒否する。

```bash
: "${PORTAL_CAL_SESSION:?撮影先を設定してください}"
: "${PORTAL_MEASURED_SQUARE_M:?実測した1マスの長さをメートルで設定してください}"
: "${PORTAL_CAMERA_ID:?撮影に使った実カメラの識別子を設定してください}"
if [ -f local/env.sh ]; then source local/env.sh; fi
build/portal-calibrate intrinsics \
  --images "$PORTAL_CAL_SESSION/images/*.png" \
  --cols 9 --rows 6 --square-m "$PORTAL_MEASURED_SQUARE_M" \
  --camera-id "$PORTAL_CAMERA_ID" --output "$PORTAL_CAL_SESSION/camera.yml"
```

最低6枚の有効で異なる観測が必要。RMSが閾値を超えた場合は、写真・ボード・撮影姿勢を見直す。
撮影時はSB検出器、オフライン校正時は従来の交点検出とサブピクセル補正を使うため、保存12枚でも校正で全画像が採用されるとは限らない。
採用枚数・画像寸法・RMSを実行出力で確認する。撮影完了だけで内部校正の合格にしない。
成功後も、世界座標に対するカメラ外部校正と本人スケールが必要。
[calibration.md](calibration.md) のboard-world → extrinsics → face-template → combineへ進む。
画像収集・内部校正だけで顔追跡の実空間精度や実機受入を合格にしない。

## 4. 内部校正後、外部校正の測定を準備する

現在はUbuntuノートPC画面上部の内蔵カメラを使っているとの回答がある。
まず作品を表示するUbuntu画面を使用時の角度に置き、表示部分の横幅・高さと、
表示部分の上端からカメラレンズ中心までの距離をmmで測る。左右中央からのずれも確認する。
画面のベゼルや筐体の大きさを有効表示領域へ混ぜない。

これらは画面座標の設定とカメラ位置の測定準備であり、レンズの前後位置・光軸の向きまで確定する値ではない。
外部校正は[calibration.md](calibration.md)の既知ボード姿勢に従い、未測定の`T_W_B`やサンプル変換を使わない。
手測定による近似と治具を使った測定は区別する。内部校正のRMSが低いことだけで外部変換や本人スケールを確定しない。
画面寸法と上端からレンズ中心までの距離の申告があり、距離の単位訂正と、レンズが左右中央にあることも確認した。
測定値自体は`local/`へ保持し、前後位置と光軸はまだ測定済みにしない。
近似を明示した初回動作確認は[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md)へ進む。

## カメラなしの自動検証

```bash
make capture-test
```

合成9×6交点、白紙の拒否、入力エラー、既存写真の保全、存在しないデバイスでの失敗記録と権限を検査する。
`--probe` のモード競合拒否、存在しないデバイスの失敗状態、画像を保存しないことも確認する。
プレビューのモード競合と表示先なしの拒否、1枚保存モードのデバイス失敗記録も検査する。
試験ではGUIウィンドウを開かない。実カメラでの画像保存とGUI表示はUbuntuで別途確認する。
`pdftoppm` があれば、PDFを独立した描画器でラスタライズし、同じOpenCV検出器で交点を確認する。
未導入の場合はPDFラスタライズだけskipとして明記する。この追加依存は撮影ツール自体には不要。
実カメラは開かない。この試験は `make verify` に含む。
