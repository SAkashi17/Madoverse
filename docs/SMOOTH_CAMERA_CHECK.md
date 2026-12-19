# カメラ追従の段差と前後方向を確認する

背景・物体自体をもっと奥へ置きたい場合は[SCENE_DEPTH.md](SCENE_DEPTH.md)を使う。
画面と眼位置を保ったまま配置を変更する設定で、以下の前後入力の符号検査とは別の操作。

Ubuntuから、強いカクつきと、顔を近づけると奥の背景が小さく見えるとの報告があった。
前回追加した追跡やり直しボタンは表示されているとの回答がある。
現行コードは次の改善を含む。実機での滑らかさ・速度・精度はまだ検証していない。

- 検出だけを最大横640pxへ縮小する。1280×720の取得なら640×360となり、検出入力画素数は1/4。
  検出点を元の画素座標へ戻し、元のK・歪みでPnPを解く。取得条件・校正ファイルは変更しない。
- 新しい採用位置へ表示を50msで接続する。新入力がなければ50ms以降の最初の描画で到達し、先へ予測しない。
  棄却時は現在の表示で停止する。追加の表示遅延があり、総遅延100msの達成を意味しない。
- 確立した同じ顔の有効な取得が0.20秒以内に戻った場合、毎回3件の再取得を開始せず追跡を再開する。
  曖昧な顔・長い欠測・復帰確認の途中では、従来の3件確認と0.25秒の接続を維持する。
- 格子線に画素幅を使ったアンチエイリアスを加える。幾何の位置・間隔は変更しない。

信頼度・再投影RMS上限5px・対象の距離・速度のゲートは変更しない。
ユーザー共有の3回の状態は`tracking`→`waiting`→`recovering`で、候補RMSが5pxの上下にあった。
起動後平均の推論は約17.5Hz、採用は約11.5Hzだったが、直近4秒程度の差では採用は27件、約6.75Hz。
この差と喪失/復帰もカクつきの要因であり、描画30fpsだけで追跡30Hzとは扱わない。
個人の実際のRMS値と単調時計の生出力はGit除外の`local/`へ保持する。

## 適用後の最初の起動

カメラを使う旧プロセスをCtrl+Cで終了してから、通常のUbuntu端末で実行する。
既存の近似設定は再作成しない。前の準備で設定した`PORTAL_CAMERA_SESSION`を使う。

```bash
cd <ãªãã¸ããª>
make -j2 all
make model-test
: "${PORTAL_CAMERA_SESSION:?既存のlocal/ubuntu-camera-check....のディレクトリを設定}"
bash "$PORTAL_CAMERA_SESSION/ready/launch.sh"
```

`make model-test`は固定モデルとOpenCV 4.6.0で320×320・640×360・1280×720の黒画像を試す。
カメラ・GUIは開かず、実際の顔の検出精度や速度を証明しない。この拡張したモデル試験はクラウドでは実体がなく未実行。
モデルの読み直し・互換性試験だけで、新しいモデルの取得は行わない。

Ubuntuブラウザで<http://127.0.0.1:8081/view/A>を再読み込みし「開始・全画面」を押す。
顔全体を正面に入れて、ゆっくり左右・前後に動く。待機状態なら理由を読み、必要な場合だけ
「顔追跡をやり直す」を押す。起動ごとに新しい`run.XXXXXXXX`へ保存する。

`/api/v1/status`の`camera.detector_width_px/height_px`で検出入力寸法、
`eye_transition_ms`で表示補間設定を確認する。実際の採用率はカウンタの時間差から読む。
棄却理由・候補RMSの採取は[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md#画角外から戻っても視点が動かない場合)の3回採取を使う。

## 縮小・補間を個別に比較する

既存`launch.sh`には追加引数を渡す仕組みがないため、比較時は実装済みCLIを直接指定する。
各試験をCtrl+Cで終了してから次を起動する。`PORTAL_CAMERA_SESSION`は上記と同じ準備ディレクトリ。
次の2変数を順に`0/0`、`640/0`、`640/50`にして、毎回このブロック全体を再実行する。
短期継続の修正と格子のアンチエイリアスは3条件とも有効。

```bash
PORTAL_DETECTOR_WIDTH=0
PORTAL_EYE_TRANSITION_MS=0
: "${PORTAL_CAMERA_SESSION:?既存の準備ディレクトリを設定}"
PORTAL_SMOOTH_RUN="$(mktemp -d "$PWD/local/ubuntu-smooth.XXXXXXXX")"
./scripts/run.sh --config "$PORTAL_CAMERA_SESSION/ready/screens.json" \
  --mode camera --device /dev/video0 --capture-fps 30 \
  --model local/models/face_detection_yunet_2022mar.onnx \
  --model-manifest local/models/yunet.manifest \
  --camera-calibration "$PORTAL_CAMERA_SESSION/ready/tracking.yml" \
  --scene calibration_grid --render-mode preview --frames 0 --serve --port 8081 \
  --detector-width "$PORTAL_DETECTOR_WIDTH" --eye-transition-ms "$PORTAL_EYE_TRANSITION_MS" \
  --record "$PORTAL_SMOOTH_RUN/eye.csv" --output "$PORTAL_SMOOTH_RUN"
PORTAL_SMOOTH_EXIT=$?
printf '終了コード: %s\n保存先: %s\n' "$PORTAL_SMOOTH_EXIT" "$PORTAL_SMOOTH_RUN"
```

静止、ゆっくり移動、急停止、画角外からの復帰を同じ照明で比較する。
採用Hz・候補RMS・waiting/recoveringの頻度・CPU/GPU選択・外部動画の追従遅れを残す。
縮小で顔が小さすぎて検出精度が落ちる場合は`--detector-width 0`へ戻せる。
補間は`--eye-transition-ms 0`で無効化する。0〜100msのみ許可し、未来予測は行わない。

## 前後移動の見え方と実測入力の符号

画面の位置を固定した窓として扱う。近づくと、奥の格子が画面上では小さくなり、見える範囲が広がる。
画面上の模様の大きさだけで前後の符号を判定しない。
画面上の点は固定され、奥の世界も固定したまま、観察位置に応じて窓を通る光線を変える。
画面z=0、眼z=e>0、奥の点(x,0,-d)なら、画面での交点は`x_screen=x*e/(e+d)`。
eが小さくなるほど画面上の値は小さくなる一方、その点への視角は大きくなる。
この関係をCPU投影・GPU一次光線で検証し、Zの反転は行わない。
一般顔モデル・手測定の外部姿勢を使った実際の深さ推定が正しいかは別に確認する。

カメラを起動したまま別のUbuntu端末で実行する。現在のカメラプロセスが記録しているCSVを読むだけで、
2台目のカメラ処理やブラウザを起動しない。画面法線とカメラ光軸の仮定があるこの1面用の診断。

```bash
cd <ãªãã¸ããª>
python3 scripts/check-camera-depth.py --port 8081 --assume-screen-normal
```

表示される指示に従い、顔を正面に保ったまま、近い位置とそこから少し離れた位置で静止する。
各3秒の準備後、5秒を採取する。移動は小さくし、顔全体が画角に入る範囲を使う。
自動でログが見つからない場合は`--eye-log`で現在の`eye.csv`を明示できる。
私有の結果を`local/ubuntu-depth-sign-*/result.json`へ保存する。
端末へ表示するのは判定と件数で、実測の眼座標中央値は私有JSONへ残す。

- `expected_direction`：近い位置の生の世界Zが、離れた位置より小さい。同じ対象・校正で各5件以上を採用し、差が1cm以上。
- `opposite_direction`：その条件を満たしてZの大小が逆。本人スケール・顔姿勢・外部変換を調べる。符号を自動変更しない。
- `inconclusive`：採用不足、対象/校正の変化、移動差が小さい等。精度や符号を合格にしない。

終了0は`expected_direction`のみ。他は終了1。これは符号の観察であり、実距離校正や精度・遅延の受入ではない。
クラウドでこの実機手順は未実行。模擬の集計で順方向・逆方向・不足・セッション変更の分岐だけを確認した。
