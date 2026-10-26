# 立体視モードのスマホのアプリ（iPhone、`phone/ios/`、M14、2026-10-23・24）

SPEC 3.3節・10.7節・13.6節・18.2節（T64）・19章（M14）のスマホのアプリの最初の版。ブランチ `claude/phone-app-ios-8bbe7c`。
使い方は [phone/ios/README.md](../../phone/ios/README.md)。数値はすべてこのMacでの合成・模擬の結果で、**実際のiPhoneの合格ではない**（SPEC 0.5節）。
実機の項目（T64の実機）はすべて not_run。

## 1. 状況

| 部分 | 状況 |
|---|---|
| 通信の形（2章） | 決めた。Window側（m14-phone-gateway セッション）が合わせると返事をくれ、その依頼で `ping` に `last_pong` を足した |
| 送受信の部品 `MadoversePhoneKit`（OSの部品だけ） | 作った。試験20件 pass |
| アプリ本体（カメラ・照準・案内・ヒント・クリアの演出と振動・QRのペアリング・設定） | 作った。シミュレーター用（OpenCVなし）と実機用（OpenCVあり、署名なし）のビルドが通り、シミュレーターで起動して画面が崩れないことを確かめた |
| 印の検出（OpenCV 5.0.0 の ArUco） | 作った。合成の画像の試験 pass（4章） |
| OpenCV for iOS | **利用者の了承（2026-10-23、5.0.0）を得て取得**し、SHA-256を照合した。`docs/dependencies.md` に記録 |
| 実機（iPhone）での確認 | not_run（5章の手順で利用者と行う） |

## 2. 通信の形（v1）

SPEC 13.6節の項目に、フィールド名を決めたもの。Window側の実装も同じ形に合わせる（共有メモ `phone-protocol-v1.md`、m14-phone-gateway の `docs/madoverse/phone-gateway.md` 4章）。

- QRコード：UTF-8 の JSON 1行（512バイトまで）
  `{"madoverse":"phone-pairing","v":1,"host":"192.168.1.20","port":8767,"cert_sha256":"<16進64字>","code":"<16進32字>","expires_unix":…,"name":"Mac"}`。
  `cert_sha256` は証明書（葉）のDERのSHA-256。`expires_unix`・`name` は表示用で任意。未知のキーは無視する。
- 接続：`wss://<host>:<port>/phone`、TLS 1.3だけ。スマホは葉の証明書のSHA-256を比べるだけ（名前・期限・連鎖は見ない）。指紋が違えば何も送らずに止まる。
  テキストのフレーム1つ＝JSONの物体1つ、4096バイトまで、全件に `"v":1` と `"type"`。最初はスマホの `hello`（1回）。
- スマホ→Window（Windowは未知のキーを拒否する）：
  - `hello`：`app_version`、`device_name`（64字まで）、`device_token`（16進64字）か `pairing_code`（16進32字）のどちらか一方、
    `camera`（`width`・`height`、センサーの向き）、`dictionary`。
  - `markers`：`seq`（接続ごとに0から、送らなかったフレームの分も進む）、`t_capture_ns`（ホストの時計）、
    `image`（`width`・`height`・`orientation_deg` 0/90/180/270、時計回り。アプリは縦向き固定なので90）、`intrinsics`（`fx`・`fy`・`cx`・`cy`、小数2桁）、
    `markers`（0〜24個、`id` と `corners` `[[x,y]×4]`：印刷した印の左上・右上・右下・左下、画像の左上が原点、画素の中心が整数（OpenCVの決まり）、小数2桁）。
    印がないフレームも `[]` で送る。24個を超えたら、`welcome` の配置のidを先に、次に大きい順に残す。
  - `ping`：`seq`、`t_phone_ns`（`t_capture_ns` と同じ時計）、任意の `last_pong`（`seq`・`t_phone_rx_ns`：前に受けた `pong` とそれを受けた時刻。
    Windowが往復時間と時計のずれを求める t4。接続の最初とまだ `pong` がない間は省く）。1秒ごと。
  - `shoot`（2026-10-26、光の矢）：`seq`（接続ごとに0から）、`t_phone_ns`（射た時刻、同じ時計）。Windowの `game` が `"clear":"shoot"` のときだけ、
    利用者が画面をタップすると送る（2026-10-26の夜までは「射る」のボタン）。1秒に4件まで（Windowは5件を超えた分を数えて無視し、切らない）。
- Window→スマホ（既知の種類の余分なキーは無視する）：`welcome`（`dictionary`・`marker_ids`・`mode`・`state`、ペアリングコードで来たときだけ `device_token`）、
  `pose_status`（`ok`・`reason`・`markers_used`・`rms_px`（任意）・`state`）、`game`（`figures_total`・`figures_cleared`・`figure_id`（任意）・`hold` 0〜1・`hint` 0〜1、2026-10-26から任意の `clear`
  （`hold`・`shoot`、ない・ほかの値は `hold` とみなす）と `ready`（`shoot` で、図形が照準の中でできている））、
  `shot`（`shoot` への答え：`seq`・`hit`・当たったときだけ `figure_id`。`shoot` を送ったスマホにだけ来る）、
  `cleared`（`figure_id`・`label`・`figures_cleared`・`figures_total`）、`notice`（`code`、`text`（任意）。`"code":"none"` で消す）、
  `pong`（`seq`・`t_phone_ns`・`t_window_ns`。`t_window_rx_ns`・`t_window_tx_ns` は無視）。
  スマホは、未知の種類・必須のない・型の違う・4096バイト超・1秒に120件超を受けたら4000で閉じる。
- 終了コード：4000 `protocol`（待って再接続。3回続けば止める。10秒健全に続けば数え直す）、4001 `pairing_code_rejected`（止めてQRの読み直し）、
  4002 `device_unknown`（トークンを消してQRの読み直し）、4003 `busy`・4004 `mode_closed`・ほかの切断（待って再接続：0.5秒から倍々で最大5秒、±20%の揺らぎ）。
  `welcome` が5秒来ない、Windowから4秒何も来ない（`ping` には必ず `pong` が来る）ときも、つなぎ直す。
  閉じるコードは接続の失敗より先に扱う（2026-10-24）：受信の完了に閉じるフレームと誤りが一緒に来れば閉じるコードで決める。
  接続の失敗・送信の誤りを先に知らされたら、0.3秒（`closeGrace`）待ってから再試行し、その間に届いた閉じるコードで決める。
  WebSocket の層は Window の閉じるフレームに自分で返事をして接続を終えるので、その前に Window が送ったメッセージ（`notice` など）が、
  まだ読んでいないまま誤り付きで返ってくる。それも処理し、後ろの閉じるフレームまで読み切る（32件まで）。
- スマホの送信の上限：`markers` 1秒に60件、全部で1秒に110件。未完了の送信が2件あれば `markers` は捨てて待たせない（新しいものが勝つ）。

## 3. 作り（`phone/ios/`）

- `MadoversePhoneKit`（Swift 6、iOS 17・macOS 15）：`PhoneProtocol.swift`（書き出しと厳しい読み取り）、`Pairing.swift`（QR、`PairingRecord`、
  キーチェーン：この端末だけ・最初のロック解除の後・同期しない）、`PhoneLink.swift`（Network の `NWConnection` で WebSocket over TLS 1.3、
  証明書の固定、hello/welcome、ping、再接続、上限。状態はすべて1本の直列のキューに置く）、`Limits.swift`（窓の上限、再接続の間隔、ホストの時計）、
  `Markers.swift`（1フレームの内容と、24個への絞り込み）。
- アプリ（SwiftUI、縦向き固定、iOS 17）：
  - カメラ（`CameraController`）：背面の広角、1920×1440で60 fps（なければ1920×1080の60 fps）、YUV（全範囲）、手ぶれ補正なし、回さない（センサーの向き）。
    毎フレームの内部の行列（`isCameraIntrinsicMatrixDeliveryEnabled`。ないときは画角から求め、設定画面に出す）、取得時刻はセッションの時計からホストの時計へ。
    遅れたフレームは捨てる。連続オートフォーカス（近距離に限る）。QRは同じセッションの `AVCaptureMetadataOutput` で、ペアリングの間だけ読む。
  - 画面：映像を全画面（aspect fill。画面の中心＝画像の中心＝照準）、照準の輪（`hold` の弧、`hint` で光る）、上に接続と映っている印の数、下に案内
    （カメラの問題→接続の問題→`notice`→検出なし→`pose_status` の理由）と図形の数、クリアの演出（広がる輪と「クリア」、図形の名前）。
    振動：クリアと登録で成功、`phone_lost` で警告、`hold` が4分の1進むごとに軽く。ヒントの音：近いほど高く速い短い音（最大1オクターブ上）、
    クリアで3音のチャイム。音は ambient（消音スイッチで消え、ほかの音を止めない）。画面を暗くしない。バックグラウンドでカメラと接続を止める。
  - 設定：接続先（Macの名前・アドレス・証明書の指紋の先頭）、QRの読み直し、ペアリングの解除、検出器、カメラの画像と内部の出所、診断の表示
    （fps、検出の時間、送信の件数、間引き、往復時間、カメラの内部、姿勢の状態。記録はしない）、プライバシーの説明。
  - 検出：`ArucoCore.cpp`（C++。OpenCV の objdetect があるときだけ中身。`CORNER_REFINE_SUBPIX`、Macの試験と同じ設定）→ `MDVArucoDetector.mm`
    （YUVのYの面をその場で読む。写さない・残さない）→ Swift の `MarkerDetecting`（OpenCVなしなら `NoMarkerDetector`）。
  - `Info.plist`：カメラ（映像は印を探すのに使うだけで、送るのは印の番号と角の座標だけ、保存しない）とローカルネットワークの説明文。
  - 署名とバンドルidは git に入れない `Config/Local.xcconfig`。OpenCV は `Vendor/opencv.xcconfig` があるときだけ、実機用のビルドにリンクする。
- プライバシー：映像はWindowへ送らない（送るメッセージの形を模擬Windowが厳しく確かめる。4章）。映像・位置を保存しない（ファイルへの書き出しはない。
  キーチェーンにペアリングの記録だけ）。ログに端末トークン・コード・角の座標を出さない。

## 4. 試験と結果（2026-10-23、このMac：macOS 26.6.2、Xcode 27.1、Swift 6.4）

| 試験 | コマンド | 結果 |
|---|---|---|
| メッセージの形と上限（10件、2026-10-23）：helloのキー、markersの形・大きさ（24個で2.6 KB未満）・小数2桁、不正なフレームを書かない、ping と `last_pong`、24個への絞り込み、Windowの6種の読み取り（余分なキーは無視）、不正な20種の拒否、QRの読み取りと不正8種の拒否、上限と再接続の間隔、画角からの内部 | `cd phone/ios/MadoversePhoneKit && swift test` | **pass** |
| 模擬Windowとの接続（10件）：ペアリングとトークンの保存、切断後と `mode_closed` の後の自動の再接続、アプリの再起動でトークンだけでつながる、停止は通常の close（1000）、コードの再使用と期限切れの拒否、取り消されたトークン（4002でペアリングを消す）、違う指紋（何も送らずに止まる）、busy（待ってつながる）、200 Hzで渡しても `markers` は1秒に60件以下・全体で111件以下・形が正しい・`seq` が増える、約60件/秒送れる、40個の印を24個に（配置のidを残す）、ping に `last_pong`、Windowのメッセージがアプリに届く、Windowの不正（`show_markers`）で4000で閉じ3回で止まる、4096バイト超と1秒に120件超で切る、ペアリングの解除 | 同上（2026-10-24は下の1件を足して合わせて21件、約7秒） | **pass**（21件、失敗0）。初回は模擬Windowの誤り（接続の識別に再利用される `ObjectIdentifier` を使った）と、試験の後に接続を止めていなかったことで5件 fail。直して pass |
| 閉じるコードと接続の終わりの順番（2026-10-24、11件目）：模擬Windowが閉じるフレームの直後に接続を切る（`forceCancel`）。`notice` 3件の直後の 4004 で待って戻る（5回）、`notice` も読む、4002 でペアリングを消して止まる（5回）、4001 で止まる | 同上 | **pass**。直す前の形では失敗する（誤り6件）ことも確かめた |
| **Windowの実際の待受とつなぐ（21項目）**：`phone/ios/InteropTests/run-window-interop.py`（M14のセッションの道具を引き継いだ。Windowを立体視モードで `lo0` だけに待ち受けさせ、私的なライブラリ・状態・端末の一覧のディレクトリで動かし、アプリの `PhoneLink` を Swift の小さな道具から動かす。印の角は配置ファイルを iPhone に似せたカメラで投影した合成）。ペアリング、送信の頻度、`last_pong` の時計合わせ、眼の出所 phone、`pose_status`・`pong`、`no_markers`・`phone_lost` と案内、**4004 で待って戻る**、保存したトークンでの再接続、4002 でのペアリングの削除、違う証明書、新しいコードでのペアリング、停止 | `run-window-interop.py --window-repo <madoverse-phase1 5b60306 に 9dfd8b6 を重ねた一時的な worktree>` | **pass：21/21 を3回**（2026-10-24）。直す前は 20/21（4004 が「Socket is not connected」の再試行になる、phone-gateway.md 9.1）。9dfd8b6 が入った `madoverse-phase1`（2b71d8b）をこのブランチに取り込んだ後（8c105fb）、このworktreeでビルドした Window（`make build/madoverse-window`、OpenSSL 入り）と `run-window-interop.py`（既定の `--window-repo`）でも **21/21 を3回 pass**。M15 の入った `madoverse-phase1`（a6dfb2e）を取り込んだ後（2c2c928）も **21/21 を3回 pass** |
| **Windowのゲームの `game`・`cleared` を本物の `PhoneLink` で受ける（10項目、2026-10-24）**：`phone/ios/InteropTests/run-window-game.py`。`madoverse-make-island` の島（私的なライブラリ）で立体視の Window を動かし、図形の見える向きの15°外から真ん中へ動いて保つ合成のカメラ（画面の上を図形の上へ、`orientation_deg` 90。M15の試験と同じ軌跡）の印の角を、アプリの `PhoneLink` から送る。すべての `game` と `cleared` を読めて違反も再接続もない、10 Hz以下、ヒントが1まで上がる、保つ割合が出る、`cleared` の図形のid・名前・数、Windowが見つけた図形を数える | `run-window-game.py`（このworktreeの `build/madoverse-window` と `build/madoverse-make-island`） | **pass：10/10 を3回**（`madoverse-phase1` a6dfb2e を取り込んだ後。1つ目の図形「雫」がクリア、`game` 約32件） |
| 模擬Windowがループバックだけに結ぶこと | 試験の最中の `lsof -iTCP -sTCP:LISTEN` | **pass**（`127.0.0.1:<port>` だけ） |
| 印の検出（合成）：`madoverse-make-markers` の印50種を、iPhoneの広角に似せたカメラ（1920×1440、fx 1450 px）の前に3Dの正方形として置き（1辺20〜170 px、傾き0〜60°）、2倍で4×4の標本で描いて縮小、ぼかし0.6 px、雑音2階調、むらのある照明と散らかった背景。40フレーム・480枚。アプリと同じ `ArucoCore.cpp`・`MDVArucoDetector.mm` を 420f の `CVPixelBuffer`（行の詰め物つき）で通す | `phone/ios/scripts/test-detector-macos.sh` | **pass**：1辺25 px以上 413/413（100%）、20〜25 px 57/67、取り違え0、角の誤差 中央値 **0.216 px**・p95 **0.640 px**・最大 2.85 px。1フレーム 中央値5.4〜9.4 ms（このMac、ほかの作業の負荷で変わる）。印のない散らかった画像で誤検出0。知らない辞書を断る |
| 参考：ArUco 3 の速い探し方 | 同上 | 報告：413枚中251枚（61%）しか見つけず（20〜25 pxは0）、取り違え0。時間は約半分。**アプリでは使わない** |
| アプリのビルド（シミュレーター、Debug、OpenCVなし） | `xcodebuild … -destination 'generic/platform=iOS Simulator' build` | **pass**（警告なし） |
| アプリのビルド（実機、Release、署名なし、OpenCV 5.0.0） | `xcodebuild … -destination 'generic/platform=iOS' CODE_SIGNING_ALLOWED=NO build` | **pass**（警告なし。実行ファイル約5.6 MB、OpenCVは core と objdetect の ArUco だけが入る） |
| シミュレーターで起動 | `xcrun simctl install/launch`、画面の写し | **pass**（落ちない。カメラがないので「背面の広角カメラがありません」、未ペアリング、QRの枠）。確かめた後にアプリを消した |
| OpenCV for iOS の取得 | `phone/ios/scripts/fetch-opencv-ios.sh` | **pass**：44136996バイト、SHA-256一致 |

検出の試験は Mac の OpenCV 5.0.0（Homebrew）での結果で、iPhone の OpenCV 5.0.0 は同じ版・同じコードだが、iPhone の上では測っていない（not_run）。

## 5. 実機での確認（T64の実機の項目、すべて not_run）

利用者と一緒に行う。結果は測ったものだけを書く。

1. 準備：`fetch-opencv-ios.sh`、`Local.xcconfig`（チームとバンドルid）、iPhone で実行。Window側の待受（m14-phone-gateway）ができてから。
2. **カメラの内部の確かめ**：設定画面の「カメラの内部」が「カメラから毎フレーム」か。診断の表示の「内部」で、`cx`・`cy` が画像の中心（959.5・719.5）に近いか
   （AVFoundation の内部の行列が、送る画像の寸法に対する値であることの確かめ。違えばWindowの再投影誤差が大きくなる）。
3. 印の検出：箱に貼った印を、距離（0.15〜1 m）と角度（0〜75°）ごとに映し、検出率、静止したiPhoneでの角の揺れ（標準偏差）、
   Windowの `pose_status` の `rms_px`、1フレームの検出の時間（診断の表示）。
4. 送信の頻度：診断の「送信 件/秒」が60に近いか、間引きの数。カメラの fps と検出の時間（16.7 msを超えれば60 Hzに届かない。
   そのときは解像度を下げるか、速い探し方を印の大きさの条件つきで使うかを決める）。
5. 映像を送らないこと：Mac側で受けたメッセージの記録（Windowのログ）に `hello`・`markers`・`ping` 以外がなく、大きさが4 KiB以下であること。
   アプリの容量（設定アプリのストレージ）が使っても増えないこと（保存しない）。
6. 見失いと再接続の案内：印を隠す（`phone_lost` の案内と振動）、Wi-Fiを切る・Windowを再起動する（「つなぎ直しています…」から自動で戻る）、
   Macで登録を取り消す（「登録が取り消されました」）、期限の切れたQRを読む（「ペアリングできませんでした」）。
7. クリアの演出：M15のゲームで、`hold` の弧、ヒントの光と音、クリアの輪・文字・振動・チャイム。
8. 光の矢（2026-10-26）：`clear: shoot` の島で、図形ができると照準の輪が金色になり振動する。画面のどこかをタップすると画面に光の筋が照準へ上り、3画面にも
   光の矢が飛んで図形に当たると弾け、クリアになる。外れると軽い振動。

## 6. 残ること・決めてもらうこと

- Windowの実際の待受との試験（4章）には、M14の直し（9dfd8b6：閉じるフレームの後に少し待つ、`welcome` の前に `notice` を送らない）が要る。
  2026-10-24 に `madoverse-phase1`（2b71d8b）に入ったものをこのブランチに取り込み、このworktreeの Window で流し直した（21/21 を3回）。
- M14のブランチにあった同じ不具合への一部の直し（a00baa4）は、M14のセッションが b98a11c でスマホ側の部分を外した（2026-10-24）。
  このブランチと M14 のブランチは衝突しない（`git merge-tree` で確かめた）。
- 実機の確認（5章）。とくに60 Hzに届くか（このMacで1フレーム5〜9 ms。iPhone は測っていない）。
- シミュレーターでは検出なし（OpenCV 5.0.0 の配布物にシミュレーター用の arm64 がない）。要るなら、CMake を入れてソースからシミュレーター用を組むかを利用者が決める。
- 画面に見せている部分（aspect fill の切り取り）：Window は今、画像の全体で照準と画角を判定する。縦持ちの全画面では見えている短辺は約890画素で、
  画面からはみ出す図形もクリアになりうる。`markers.image` に `shown: [x, y, w, h]`（センサーの画素）を足す案が M15 の記録（trick-game.md 5.1）にある。
  通信の形（SPEC 13.6節）を変えるので、利用者が決める（決まればアプリは `CameraPreview` の切り取りから求めて送る）。
- 印が画角にない間のつなぎ（保持のまま。ARKitを足すかは実機の測定の後に利用者が決める、phone-markers.md 4章）。
- レンズの歪み：今はWindowが歪みなしで解く。実機の再投影誤差が大きければ、印の角から Mac で `calibrateCamera`（phone-markers.md 8章）。

## 7. 光の矢（2026-10-26、利用者「2（射抜く）を足してほしい」）

- 送受信の部品（`MadoversePhoneKit`）：`OutgoingMessage.shoot`、`PhoneLink.shoot()`（つながっている間だけ、1秒に4件まで）、`GameState` の
  `clear`・`ready`、受け取る `IncomingMessage.shot`。古い Window（`clear` を送らない）では `hold` のままで、射ない。
- アプリ（`MadoversePhone`）：`game` が `clear: shoot` の間、カメラの映像のどこをタップしても射る（利用者、2026-10-26：「専用のボタンを作るのではなく、
  画面をタップするだけで射るようにして欲しい」。上下の帯のボタンはそれぞれのタップを受ける）。下に「タップで射る」の札（図形ができている間は金色）。タップすると
  `PhoneLink.shoot()`、強い振動と短い上がる音、画面の下から照準へ上る光の筋（0.3秒、`ArrowFlight`）。照準の輪は `ready` の間は金色で太くなる。
  `shot` が外れなら軽い振動、当たりは続く `cleared` で今までのクリアの演出。
- 試験：`swift test` 24件（`shoot` の形・`game` の `clear`・`ready`・`shot` の読み取りと拒否、模擬Windowへ1秒に4件だけ送られ答えが届く、
  つながる前は送らない）、`phone/ios/InteropTests/run-window-game.py`（本物の Window と本物の `PhoneLink`。`hold` と `shoot` の島で1つずつ、24/24）、
  未署名の Release ビルド（`xcodebuild … generic/platform=iOS`）が通る。iPhone の実機での確認は not_run。
