# オフライン校正

`portal-calibrate` は保存済み画像を使うC++17 / OpenCV 4.6.0のツールです。カメラやウィンドウを開きません。クラウドで行う合成画像の試験は、この手順をUbuntu実機・実寸ボード・本人で実施した結果とは区別します。

ボードも写真もない場合は [CALIBRATION_START.md](CALIBRATION_START.md) から開始する。
印刷PDFを生成し、別の明示的な撮影入口 `bash scripts/capture-board.sh` で校正用画像を保存できる。
撮影ツールはカメラを開くが、オフラインの `portal-calibrate` は引き続き保存画像だけを使う。

校正ファイル、本人の画像、追跡ログはGit除外済みの `local/` 配下へ保存してください。ツールは校正YAMLを権限0600の一時ファイルに書き、検証後に置換します。入力・検出・残差の失敗では既存の校正出力を置換しません。

```bash
make build/portal-calibrate
if [ -f local/env.sh ]; then source local/env.sh; fi
build/portal-calibrate --help
```

## 1. カメラ内部校正

実測したチェッカーボードを、実際の追跡と同じカメラ・解像度・クロップ・ピクセル形式で撮影します。`--cols` / `--rows` は升目の数ではなく**内側の交点数**、`--square-m` は隣接する交点間の実寸[m]です。

少なくとも6枚、推奨12枚以上を、画面中央・周辺・異なる距離・異なる傾きで用意してください。同じ画像の複製や、正面の同一姿勢だけでは校正できません。露光中の移動や強いブレを避けます。画像取得はUbuntu側の明示的な操作で行い、本ツールは `/dev/video0` を開きません。

```bash
build/portal-calibrate intrinsics \
  --images 'local/board-images/*.png' \
  --cols "$BOARD_COLS" --rows "$BOARD_ROWS" --square-m "$SQUARE_M" \
  --camera-id "$CAMERA_IDENTIFIER" --output local/camera.yml
```

上の環境変数には自分のボードとカメラの値を設定します。未入力の値を校正値として使う既定動作はありません。複数のファイル名または引用したglobを `--images` に渡せます。画像サイズの混在、不正値、6枚未満の検出、ほぼ同一の交点群を拒否します。ボードが見つからない画像は理由を出して除外します。

`camera.yml` には `schema_version: 1`、`calibrated: 1`、画像寸法、行優先の平坦な9要素 `camera_matrix`、`distortion`、全体・画像別の再投影RMS[pixel]、ボード寸法、撮影画像名、UTC作成日時、OpenCV版を保存します。全体RMSが既定1.5pxを超えると保存を拒否します。`--max-rms-px` で明示変更できますが、しきい値を上げる前に画像と交点対応を確認してください。低いRMSだけでは実空間の眼位置精度を証明できません。

## 2. ボードを世界座標に固定して外部校正

世界Wは画面の有効表示領域に対して固定した右手系です。画面Aの右+X、上+Y、観察者側+Z。OpenCVカメラCは右+X、下+Y、光軸前方+Zです。この差を推定後の左右反転で補正しないでください。

表示面の3隅の順序で法線が決まり、読み込み時に観察者へ向けて反転・並べ替えはしません。有限値・非零辺・長方形条件・ID等を構成全体として検証し、基準眼が裏面または最小距離以内にある面も設定へ登録できます。描画時に同じ共通眼位置から各面を個別判定し、その面だけを除外します。他の有効面は継続し、全対象面が無効なら最後の有効表示を保持して待機します。意図と逆の法線なら本人が実寸と隅の対応を確認して校正データを修正します。

```bash
build/portal-calibrate template --kind board-world --output local/board-world.yml
```

このテンプレートは `world_pose_measured: 0`、`approximate: 1`、`calibration_status: unmeasured` で、単位行列は未入力の印です。そのままの外部校正は拒否します。

ボードを治具などでWに対する位置・向きが分かる姿勢へ固定し、その実測値で `T_W_B_column_major` を編集してください。Bの原点は検出交点0、+Xは同じ行の次の交点、+Yは次の行、+Zはその外積です。列ベクトルの `p_W=T_W_B*p_B` となる回転・並進を保存します。平坦16要素の並びは `[R00,R10,R20,0,R01,R11,R21,0,R02,R12,R22,0,tx,ty,tz,1]`。並進単位はmです。回転が直交・右手系でない行列を拒否します。

実測入力後に `world_pose_measured: 1` とします。手測定・近似姿勢なら `approximate: 1` を維持し、その精度を実測校正と同一視しません。治具と測定方法で確認した姿勢のみ `approximate: 0` にできます。`origin_description` には実際の交点・軸・測定方法を記録してください。手持ちボードのPnPだけではWとの対応は決まりません。

```bash
build/portal-calibrate extrinsics \
  --camera local/camera.yml --image local/fixed-board.png \
  --board-world local/board-world.yml \
  --cols "$BOARD_COLS" --rows "$BOARD_ROWS" --square-m "$SQUARE_M" \
  --corners-output local/fixed-board-corners.png \
  --output local/extrinsics.yml
```

通常のチェッカーボードには180°の向きの曖昧さがあります。番号付きの交点画像を確認し、交点0とBの原点・軸が一致していることを確かめます。反対順なら `--reverse-corners` を付けて再実行します。低RMSでも原点を逆に対応させるとWへの変換は誤ります。

PnPの `T_C_B` から `T_W_C=T_W_B*inverse(T_C_B)` を計算し、`extrinsics.yml` へ列優先16要素、使用ボードと取得方法、残差、近似フラグを保存します。画像寸法の相違、未測定のボード姿勢、カメラ背後の点、不正な行列、既定1.5pxを超えるRMSでは保存を拒否します。カメラまたは画面群を動かした後は再確認します。

## 3. 本人の顔スケール

既知姿勢ボードを使う外部校正の代わりに、初回の近似動作確認だけを行う場合は
[APPROXIMATE_CAMERA_CHECK.md](APPROXIMATE_CAMERA_CHECK.md)を参照する。
実装済みの`manual-extrinsics`は位置3成分と`--assume-screen-normal`を必須とし、常に近似として保存する。
一般顔モデルのまま結合する場合も近似状態を維持する。治具による外部校正と同じ精度として扱わない。

```bash
build/portal-calibrate template --kind viewer --output local/viewer.yml
```

このテンプレートの五つの3D顔点と眼中点は一般的な基準モデルであり、本人の実測形状ではありません。YuNetの順序は右眼・左眼・鼻・右口角・左口角。頭部座標は中立姿勢でカメラと同じ右+X・下+Y・前+Zです。初期 `face_scale: 1`、`known_distance_m: 0`、`personal_scale_measured: 0`、`approximate: 1` を個人校正済みと扱わないでください。

最初にテンプレートのまま次節で結合し、Ubuntu実機で正面を向いて静止し、眼中点と**カメラ光学中心**の実距離 `D_known` を測ります。画面面からの距離をそのまま使わず、光学中心の位置を補正します。

追跡ログの有効な正面・静止区間の生眼位置 `raw_x_m,raw_y_m,raw_z_m` と、`T_W_C_column_major` の要素12〜14にある光学中心 `tx,ty,tz` から、各サンプルの `D_est=sqrt((raw_x_m-tx)^2+(raw_y_m-ty)^2+(raw_z_m-tz)^2)` を計算し、中央値を使います。カメラのZ成分だけを斜め方向の実距離と比較しません。

顔モデルを一様に拡大するとPnPの並進と眼中点も同じ比率になるため、`new_face_scale=old_face_scale*D_known/D_est` として `viewer.yml` の `face_scale` を更新します。`known_distance_m` に測った距離、`personal_scale_measured: 1` を保存します。正面1点だけで精度を確定せず、複数距離・左右位置・距離を保った顔の回転でも確認します。一般顔形状との差や手測定誤差が残る間は `approximate: 1` を維持します。利用者が変わったらやり直します。

## 4. 追跡用ファイルへの結合

```bash
build/portal-calibrate combine \
  --camera local/camera.yml --extrinsics local/extrinsics.yml \
  --viewer local/viewer.yml --generation "$CALIBRATION_GENERATION" \
  --output local/tracking.yml
```

`CALIBRATION_GENERATION` は正の整数で、校正を変更したら増やします。出力は `TrackingCalibration` が読む共通形式です。画像寸法、K、歪み、`T_W_C_column_major`、顔点、眼中点、個人スケール、`approximate`、`calibration_generation` を検証して保存します。未測定の個人スケール、外部校正かviewerの近似フラグがあれば、結合後も `approximate: 1` を維持します。

アプリの `--mode camera --camera-calibration local/tracking.yml` に渡します。モデルファイル、ハッシュ付きマニフェスト、カメラ取得設定も必要です。正確な起動コマンドは [installation.md](installation.md) を参照してください。カメラなしのマウス・再生モードはこれらの校正・モデルを必要としません。

## 検証範囲

```bash
make build/calibration-test
build/calibration-test
```

合成既知Kの回復、非単位回転・並進のPnPと変換合成、合成チェッカーボード画像からの内部・外部校正、結合後の追跡設定読み込み、未測定テンプレートや不正入力の拒否を確認します。合成画像は一時ディレクトリだけに置き、試験後に削除します。

Ubuntuからボード実寸・12枚保存・内部校正の12枚採用と既定RMS条件内、終了0が報告されています。
画像と校正YAML自体はクラウドへ未転送です。詳細は[ubuntu-reported-results.md](ubuntu-reported-results.md)を参照。
外部校正・本人スケール・継ぎ目・頭部回転中の実位置精度は未検証で、校正の実機受入はまだ完了していません。
