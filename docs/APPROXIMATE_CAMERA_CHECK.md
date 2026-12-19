# 手測定による近似設定で顔追跡を確認する

内部校正済みの実ファイルがある状態から、Ubuntuの1面でカメラ入力の動作を確認する。
既知姿勢ボードを使う[外部校正](calibration.md)とは別の入口で、常に`approximate: 1`として保存する。
実寸精度・本人スケール・2面の継ぎ目・遅延の受入を合格にする手順ではない。
Ubuntuでこの手順を案内した後に「格子は変わりました」との報告があった。
続いて画角外へ移動後に追従が止まるとの報告と、撮影・推論・配信の継続、
採用数の停止、`waiting`と棄却理由の出力を受領した。
実位置精度と復帰の実機確認は未完了。クラウドでは実カメラを開かない。

世界Wは基準画面の表示部分中心を原点、画面右+X、上+Y、観察者側+Z。
レンズ中心の上方向位置は`表示部分の高さ/2 + 表示部分上端からレンズ中心まで`で計算する。
レンズの横位置は画面中心基準で右が正、左が負。前後位置は表示面から観察者側が正、奥側が負。
未測定値を自動で0にしない。入力値が推定なら推定として現場記録に残す。

`--assume-screen-normal`は、カメラの光軸が画面から観察者へ向く法線と平行で、ロールもないという明示的な仮定。
この回転ではカメラ画像右はWの左、画像下はWの下、光軸前方はWの観察者側になる。
カメラが傾いている場合や画面と独立して動く場合は、この仮定を使わず既知姿勢ボードで外部校正する。

## 設定を作る

測定・推定した次の環境変数を入力してから実行する。寸法・カメラ位置に既定値はない。
`PORTAL_REFERENCE_EYE_DISTANCE_M`は初期表示用の設計値で、本人の実測眼位置や顔スケールの測定値ではない。

```bash
make -j2 all
: "${PORTAL_CAMERA_INTRINSICS:?実際のcamera.ymlのパス}"
: "${PORTAL_SCREEN_WIDTH_MM:?表示部分の実測横幅mm}"
: "${PORTAL_SCREEN_HEIGHT_MM:?表示部分の実測高さmm}"
: "${PORTAL_CAMERA_ABOVE_TOP_MM:?表示部分の上端からレンズ中心までのmm}"
: "${PORTAL_CAMERA_X_MM:?画面中心からレンズ中心への左右mm}"
: "${PORTAL_CAMERA_DEPTH_MM:?表示面からレンズ光学中心への前後mm}"
: "${PORTAL_REFERENCE_EYE_DISTANCE_M:?初期表示用の眼距離m}"
mkdir -p local
PORTAL_CAMERA_SESSION="$(mktemp -d "$PWD/local/ubuntu-camera-check.XXXXXXXX")"
bash scripts/prepare-camera-check.sh \
  --intrinsics "$PORTAL_CAMERA_INTRINSICS" --surface-id A \
  --screen-width-mm "$PORTAL_SCREEN_WIDTH_MM" --screen-height-mm "$PORTAL_SCREEN_HEIGHT_MM" \
  --camera-above-top-mm "$PORTAL_CAMERA_ABOVE_TOP_MM" --camera-x-mm "$PORTAL_CAMERA_X_MM" \
  --camera-depth-mm "$PORTAL_CAMERA_DEPTH_MM" --assume-screen-normal \
  --reference-eye-distance-m "$PORTAL_REFERENCE_EYE_DISTANCE_M" \
  --device /dev/video0 --port 8081 --output "$PORTAL_CAMERA_SESSION/ready"
```

この準備はカメラ・モデル・GUI・HTTPサーバー・GL描画を起動しない。
出力先は新規ディレクトリのみ許可。0700のディレクトリと0600の設定・ログを作り、入力の内部校正を保持する。

- `screens.json`：実寸の1面。面IDは引数で指定し、配信の縦横比を実寸から求める。N面の本体を1面固定へ変更しない。
- `extrinsics.yml`：手入力の位置と仮定した回転。常に近似で、未測定の再投影RMSを0として捏造しない。
- `viewer.yml`：一般顔モデルのテンプレート。`personal_scale_measured: 0`、`approximate: 1`を維持する。
- `tracking.yml`：実際のKと歪み、近似外部変換、一般顔モデルを結合。常に近似として読み込まれる。
- `preparation.json`と`prepare.log`：入力・仮定・失敗理由。`launch.sh`：利用者が明示実行する起動入口。

準備成功は終了0と`result: prepared`。内部校正が未校正なら終了1で失敗を記録し、起動スクリプトを作らない。
既存出力や不正・未入力の値は終了2で拒否する。

## Ubuntuで明示的にカメラを起動する

以前の配信を終了してから、通常のUbuntu端末で実行する。これは実カメラを開く。
YuNetの実体・manifest・SHA-256と内部校正の取得寸法は、既存の起動時検査を通す。

```bash
bash "$PORTAL_CAMERA_SESSION/ready/launch.sh"
```

既定の`/dev/video0`、要求30fpsで起動し、カメラ寸法は内部校正から読む。
上の例ではUbuntuブラウザで<http://127.0.0.1:8081/view/A>を開き「開始・全画面」を押す。
面IDとポートを変更した場合はその値のURLを使う。
Macへの通信や2面表示の完了はこの段階では判定しない。

正面に顔を向け、状態が追跡へ移ることと、顔の左右・上下移動に応じて格子が変わることを確認する。
本人スケールは未調整なので、動くことだけで位置精度を合格にしない。
初期表示用の眼距離は、未取得時の表示基準であり、実追跡値を一定距離へ固定するものではない。

### 起動中に状態とHzを採取する

Ubuntuの別端末で実行し、10秒の待機中は顔をカメラへ正面に向ける。カメラを新たに開く操作ではなく、
既に起動しているアプリのloopback APIを読み取る。`camera`のHzは起動後の累積平均であり、直近10秒だけの率ではない。
以下は上記のポート8081を使う場合。停止済みなら元の起動端末で`launch.sh`を再実行してから採取する。

```bash
cd <ãªãã¸ããª>
python3 - <<'PY'
import json
import os
from pathlib import Path
import tempfile
import time
import urllib.request

os.umask(0o077)
out = Path(tempfile.mkdtemp(prefix="ubuntu-camera-live-", dir="local"))
print("顔をカメラの正面に向けてください。10秒後に採取します。", flush=True)
time.sleep(10)
results = {}
try:
    for name in ("status", "surfaces", "metrics"):
        with urllib.request.urlopen(f"http://127.0.0.1:8081/api/v1/{name}", timeout=10) as response:
            results[name] = json.load(response)
        (out / f"{name}.json").write_text(json.dumps(results[name], ensure_ascii=False, indent=2) + "\n")
except (OSError, ValueError) as error:
    (out / "error.txt").write_text(str(error) + "\n")
    print("API取得失敗:", error)
    print("8081の配信が起動中か確認してください。保存先:", out.resolve())
    raise SystemExit(1)
status = results["status"]
print("モード:", status.get("mode"))
print("追跡状態:", status.get("tracking_state"))
print("校正は近似:", status.get("tracking_calibration_approximate"))
print("GPU:", status.get("renderer", {}).get("renderer"))
age = status.get("input_age_ns")
print("入力受信からの経過ms:", None if age is None else int(age) / 1e6)
print("各面:", json.dumps(status.get("surface_visibility", []), ensure_ascii=False))
print("カメラ（Hzは起動後平均）:", json.dumps(status.get("camera", {}), ensure_ascii=False, indent=2))
print("保存先:", out.resolve())
PY
```

`mode: camera`、`tracking_state: tracking`、`accepted > 0`、面が`renderable: true`になっていることを確認する。
`tracking_calibration_approximate: true`を維持する。顔を外した場合の保持・待機・復帰は、別の試行として確認する。
取得・推定・採用のHzを分け、取得だけが約30Hzでも採用推定30Hzを達成したとは扱わない。
この1回のスナップショットで継続率・位置精度・遅延を合格にしない。

Ctrl+Cで停止する。起動のたびに新規の`run.XXXXXXXX`へ`app.log`、`eye.csv`、画像・環境・metrics・cyclesを保存する。
終了コードと保存先を表示し、以前の生成物を保持する。画像・校正値・追跡ログはGit管理しない。
本人の光学中心からの既知距離を測定し、[calibration.md](calibration.md)の本人スケール調整へ続ける。

## 画角外から戻っても視点が動かない場合

まずカメラへ顔全体を正面から向け、最初に追従した位置付近へ戻る。
待機理由が`target_mismatch`なら、ブラウザの「顔追跡をやり直す」を押す。
設定の初期視点へ戻り、以後の画像から新しく1人の顔を取得する。
`reprojection_error`が続く場合は、顔モデルと検出点のずれが上限5pxを超えている。
一様な本人スケール変更では再投影誤差は改善しないため、しきい値や内部校正を変更する前に診断を採る。
新ボタンと候補RMS診断はクラウドの合成試験のみ。Ubuntu実機での復帰は未検証。

稼働中に別端末で実行する。毎回新規の私有ディレクトリへ3回分のAPIを保存する。
顔の点・眼座標・実測校正は表示しない。取得/推論/採用カウンタの差と棄却理由を確認する。
旧ビルドでは`last_observation`と`pose_reprojection_rms_px`が存在しない。

```bash
cd <ãªãã¸ããª>
python3 - <<'PY'
import json
import os
from pathlib import Path
import tempfile
import time
import urllib.request

os.umask(0o077)
out = Path(tempfile.mkdtemp(prefix="ubuntu-tracking-live-", dir="local"))
for i in range(3):
    try:
        with urllib.request.urlopen("http://127.0.0.1:8081/api/v1/status", timeout=3) as r:
            s = json.load(r)
        (out / f"status-{i+1}.json").write_text(json.dumps(s, ensure_ascii=False, indent=2) + "\n")
        print(json.dumps({"sample": i+1, "frame": s.get("frame_id"),
                          "tracking_state": s.get("tracking_state"),
                          "surfaces": s.get("surface_visibility"),
                          "camera": s.get("camera")}, ensure_ascii=False), flush=True)
    except (OSError, ValueError) as e:
        (out / f"error-{i+1}.txt").write_text(str(e) + "\n")
        print(type(e).__name__, str(e), flush=True)
    if i < 2:
        time.sleep(2)
print("保存先:", out.resolve())
PY
```

合格の確認は、1人の顔を正面に入れてボタンを押した後、`camera.accepted`が再び増え、
`tracking_state: tracking`になり、頭の小さな移動に格子が追従すること。
途中で画角から外して戻った試験は別に記録し、回復までの時間、やり直し操作の有無、棄却理由を残す。
正面でも`reprojection_error`が継続する場合は未解決とし、上記APIの候補RMSを採取する。
APIでPOSTを受理したことだけで復帰を合格にしない。

## 自動検証

継続追従のカクつき・前後方向・縮小と補間の比較は[SMOOTH_CAMERA_CHECK.md](SMOOTH_CAMERA_CHECK.md)を参照する。

```bash
make camera-prepare-test
make build/calibration-test
if [ -f local/env.sh ]; then source local/env.sh; fi
build/calibration-test
```

合成の内部校正だけを使い、単位・左右上下前方の向き・近似フラグの伝搬・既存データの保全・私有権限を検査する。
丸めた配信寸法と内部画素予算を本体の設定検証と照合する。GUI・モデル・実カメラ・配信は起動しない。
`make verify`にも含む。実機動作と精度の受入は別途記録する。
