# 立体視モードのスマホのアプリ（iPhone、`phone/ios/`）：途中の記録（2026-10-23）

SPEC 3.3節・10.7節・13.6節・18.2節（T64）・19章（M14）のスマホのアプリの最初の版。ブランチ `claude/phone-app-ios-8bbe7c`。
**利用者の外出（Macのスリープ）のため、2026-10-23 20:55ごろに途中で止めた。** この文書は止めた所までの記録と、再開の手順。

## 1. 状況のまとめ

| 部分 | 状況 |
|---|---|
| 通信の形（フィールド名まで、2章） | 案を作った。Window側のセッション（m14-phone-gateway）へ共有メモで知らせた。**返事は未着**（相手の名前と違えばスマホ側を合わせる） |
| 送受信の部品 `phone/ios/MadoversePhoneKit`（Swiftのパッケージ、OSの部品だけ） | メッセージの書き出しと検査・QRコードの読み取り・送受信の上限・再接続の間隔・キーチェーンの保存・接続（`PhoneLink`）を書いた。Macでビルドが通る |
| 単体の試験（`ProtocolTests`、10件） | **pass**（下の3章） |
| 模擬Window（`MockWindow.swift`、ループバックだけ・試験ごとの使い捨ての証明書） | 書いた。それを使う接続の試験（ペアリング・再接続・取消・指紋の不一致・頻度と上限）は**まだ書いていない（not_run）** |
| `PhoneLink`（TLS 1.3・指紋の固定・hello/welcome・ping・自動の再接続） | ビルドは通る。**接続の試験は not_run**（上） |
| アプリ本体（Xcodeのプロジェクト・カメラの全画面・照準・案内・クリアの演出と振動・QRの読み取りの画面） | **未着手**（ディレクトリだけ作った。設計は4章） |
| 印の検出（OpenCV for iOS の ArUco） | **未着手**。差し替えられる形（検出の部品を後から入れる）にする設計は4章 |
| OpenCV for iOS の取得 | **未取得・利用者の了承もまだ求めていない**（候補を調べただけ。5章） |
| 実機（iPhone）の確認（T64の実機の項目） | not_run |

## 2. 通信の形（案 v1）

SPEC 13.6節の項目に、フィールド名を決めたもの。共有メモ `phone-protocol-v1.md`（セッションの共有フォルダ）と同じ内容。

- QRコード：UTF-8 の JSON 1行（512バイトまで）
  `{"madoverse":"phone-pairing","v":1,"host":"192.168.1.20","port":8767,"cert_sha256":"<16進64字>","code":"<16進32字>","expires_unix":…,"name":"Mac"}`。
  `cert_sha256` は証明書（葉）のDERのSHA-256。`expires_unix`・`name` は表示用で任意。未知のキーは無視する。
- 接続：`wss://<host>:<port>/phone`、TLS 1.3だけ。スマホは葉の証明書のSHA-256を比べるだけ（名前・期限・連鎖は見ない）。
  テキストのフレーム1つ＝JSONの物体1つ、4096バイトまで、全件に `"v":1` と `"type"`。最初はスマホの `hello`（1回）。
- スマホ→Window：
  - `hello`：`app_version`、`device_name`（64字まで）、`device_token`（16進64字）か `pairing_code`（16進32字）のどちらか一方、
    `camera`（`width`・`height`、センサーの向き）、`dictionary`。
  - `markers`：`seq`（接続ごとに0から、送らなかったフレームの分も進む）、`t_capture_ns`（ホストの時計）、
    `image`（`width`・`height`・`orientation_deg` 0/90/180/270、時計回り）、`intrinsics`（`fx`・`fy`・`cx`・`cy`、小数2桁）、
    `markers`（0〜24個、`id` と `corners` `[[x,y]×4]`：印刷した印の左上・右上・右下・左下、画像の左上が原点、小数2桁）。印がないフレームも `[]` で送る。
  - `ping`：`seq`、`t_phone_ns`（`t_capture_ns` と同じ時計）。1秒ごと。
- Window→スマホ：`welcome`（`dictionary`・`marker_ids`・`mode`・`state`、ペアリングコードで来たときだけ `device_token`）、
  `pose_status`（`ok`・`reason`・`markers_used`・`rms_px`（任意）・`state`）、`game`（`figures_total`・`figures_cleared`・`figure_id`（任意）・`hold` 0〜1・`hint` 0〜1）、
  `cleared`（`figure_id`・`label`・`figures_cleared`・`figures_total`）、`notice`（`code`、`text`（任意）。`"code":"none"` で消す）、
  `pong`（`seq`・`t_phone_ns` を返し `t_window_ns` を付ける）。スマホは未知の種類・必須のない・型の違う・4096バイト超・1秒に120件超を受けたら切る（4000）。
- 終了コード：4000 `protocol`（待って再接続、3回続けば止める）、4001 `pairing_code_rejected`（止めてQRの読み直し）、
  4002 `device_unknown`（トークンを消してQRの読み直し）、4003 `busy`・4004 `mode_closed`・ほかの切断（待って再接続：0.5秒から倍々で最大5秒、±20%の揺らぎ）。
- スマホの送信の上限：`markers` 1秒に60件、全部で1秒に110件。送信が詰まった（未完了2件）ら `markers` は捨てて待たせない。

## 3. 試験の結果（2026-10-23、このMac、macOS 26.6.2・Xcode 27.1・Swift 6.4）

| 試験 | 結果 |
|---|---|
| `cd phone/ios/MadoversePhoneKit && swift build` | pass |
| `cd phone/ios/MadoversePhoneKit && swift test --filter ProtocolTests`（10件：helloのキー・markersの形と大きさ（24個で2.6 KB未満）と小数2桁・不正なフレームを書かない・ping・印の選び方（配置のid→大きい順、24個まで）・Windowの6種のメッセージの読み取り・不正な20種の拒否・QRコードの読み取りと不正8種の拒否・上限と再接続の間隔・画角からの内部） | **pass**（10件、失敗0。最初の実行で1件、試験の入力の丸めの書き方の誤りで失敗し、入力を直して pass） |
| 接続の試験（模擬Windowに対するペアリング・コードの再使用と期限切れ・切断後の自動の再接続・取消されたトークン・指紋の不一致・busy・頻度と上限・Windowの不正なメッセージ） | not_run（まだ書いていない） |
| `swift test` 全体 | not_run（接続の試験がまだない） |
| アプリのビルド（シミュレーター・実機） | not_run（まだない） |
| 印の検出の合成の画像の試験 | not_run（まだない） |
| T64の実機の項目 | not_run |

試験の決まり：模擬Windowは `127.0.0.1` だけに結ぶ（LANに結ばない）。証明書と鍵は試験ごとに一時ディレクトリへ `/usr/bin/openssl` で作り、
メモリにだけ読み込み、すぐに消す（コミットもログもしない）。カメラ・ブラウザは開かない。キーチェーンは試験では使わない（`MemoryPairingStore`）。

## 4. 残っていること（設計の要点）

1. **接続の試験**（`Tests/MadoversePhoneKitTests/LinkTests.swift`）：`MockWindow`（書いた）に対して、ペアリング→`paired`とトークンの保存、
   同じコードの再使用と期限切れで `stopped(pairingRejected)`、`dropActive()` の後にトークンで自動の再接続、`revoke` の後に4002で
   `stopped(deviceUnknown)` とトークンの削除、違う指紋で `stopped(certificateMismatch)`（模擬Windowは何も受けない）、`setBusy` で待って再接続、
   200 Hzでフレームを渡して `markers` が1秒に60件以下・形が正しい・`seq` が増える・pingが約1秒ごと、40個の印で24個に絞る、
   Windowの未知の種類で4000で閉じて再接続し3回で止まる、4096バイト超で切れる、`pose_status`・`game`・`cleared`・`notice` がアプリに届く。
2. **アプリ本体**（`phone/ios/MadoversePhone/`、`MadoversePhone.xcodeproj`）：
   - Xcodeのプロジェクトはフォルダの同期（objectVersion 77）で手書きし、`MadoversePhoneKit` をローカルのパッケージとして使う。
     署名（`DEVELOPMENT_TEAM`）とバンドルidは git に入れない `Config/Local.xcconfig` に書く（見本 `Local.xcconfig.example`）。iOS 17以降、縦向き固定。
   - `Config/Info.plist`：`NSCameraUsageDescription`（「箱のまわりの印を見つけるためにカメラを使います。映像は送らず、保存もしません」の趣旨）、
     `NSLocalNetworkUsageDescription`（同じLANのMacのWindowへ印の角だけを送る）。
   - カメラ：背面の広角、1920×1440で60 fps（なければ1920×1080）、YUV（Yの面をそのまま灰色の画像に）、手ぶれ補正なし、
     `isCameraIntrinsicMatrixDeliveryEnabled`（ないときは画角から求める）、取得時刻はホストの時計へ変換、遅れたフレームは捨てる。
     映像は全画面（aspect fill）、画面の中心に照準。案内・ヒント・`hold` の輪・クリアの演出と振動（`UINotificationFeedbackGenerator`）。
     QRの読み取りは同じセッションに `AVCaptureMetadataOutput`（ペアリングの間だけ）。バックグラウンドで止め、前に出たら再接続。
   - 検出：Swiftの差し替えの形（`MarkerDetecting`）と、C++の中核（`Detection/ArucoCore.cpp`、`__has_include` でOpenCVがあるときだけ中身）。
     OpenCVは取得の台本が書く `Vendor/opencv.xcconfig` を `#include?` で読むときだけリンクする。OpenCVがない間は検出なし（空の `markers` を送る）と画面に出す。
3. **印の検出の合成の試験**：同じ `ArucoCore.cpp` を、MacのHomebrewのOpenCV 5.0.0で組み、`madoverse-make-markers` の印の画像を
   既知のホモグラフィで写した合成の画像（2倍で描いて縮小・ぼかし0.6 px・雑音2階調）で、検出率・取り違え・角の誤差（中央値・p95）・1フレームの時間を測る
   （`useAruco3Detection` の速い設定と既定の設定を比べ、60 Hzに近い方を選ぶ）。
4. **OpenCV for iOS の取得**（5章の了承の後）、`docs/dependencies.md` への記録、`phone/ios/scripts/fetch-opencv-ios.sh`（版とSHA-256を固定、
   取ったファイルは新しい空のディレクトリに置き照合してから展開）。
5. `phone/ios/README.md`（ビルド・署名・試験の手順）と、この文書を最終の報告に書き直す。

## 5. OpenCV for iOS（了承はまだ。取得もしていない）

GitHubの公開情報（リリースのAPIの大きさと `digest`）で調べた候補。利用者に示して了承を得てから取る（phone-markers.md 8章の約束）。

| 候補 | 取得元 | 大きさ | SHA-256（GitHubの記録） |
|---|---|---|---|
| OpenCV 5.0.0（2026-06-06）。MacのHomebrewの版と同じで、Macの合成の試験の検出器と一致する | https://github.com/opencv/opencv/releases/download/5.0.0/opencv-5.0.0-ios-framework.zip | 44,136,996バイト | `c844d3466f7999b6e920d4ee53c71310c4cdd34b13f1547f373723834e308b0e` |
| OpenCV 4.14.0（2026-07-19、4系の最新） | https://github.com/opencv/opencv/releases/download/4.14.0/opencv-4.14.0-ios-framework.zip | 75,208,871バイト | `f4f428fa9270adf95b3ed4705eb18ba3028ed2c2777a4f1a002739b869986a6a` |

示すときに添えること：公式の配布物は全部の主な部品が入った静的なフレームワークで、アプリに入るのは使う部分（core・imgproc・objdetect と、
objdetect が内部で要る部分）だけ。このMacには CMake がないので、必要な部品だけをソースから組む方法は今は取れない。
シミュレーター用（arm64）の部分が入っているかは取ってみないと分からない（なければ、検出の試験はMacのOpenCV 5.0.0で行い、アプリは実機用だけOpenCVを入れる）。
空き容量はデータの領域で約15 GB（2026-10-23）。

## 6. 再開するときの最初の手順

1. 共有メモのフォルダで、m14-phone-gateway セッションの返事（通信の形）を確かめる。名前が違えば2章とコードを合わせる。
2. `cd phone/ios/MadoversePhoneKit && swift test --filter ProtocolTests` で pass を確かめる（数秒）。
3. 4章の1（`LinkTests.swift`）を書いて `swift test` を通す。
4. 5章の候補を利用者に示して、OpenCV for iOS の版の了承を得る（了承が出るまでは4章の2のアプリ本体を、検出なしで進める）。
5. 4章の2〜5。
