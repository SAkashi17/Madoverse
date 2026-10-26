# Madoverse のスマホのアプリ（iPhone、立体視モード）

立体視モード（SPEC 2.4節）で、iPhone の背面カメラの映像に照準を重ねて出し、箱のまわりに貼った印（ArUco 4×4）の
idと画像上の角・カメラの内部・取得時刻だけを、同じ Wi-Fi の Mac の Window へ送るアプリ。カメラの映像は送らず、保存もしない。
設計と試験の記録は [docs/madoverse/phone-app.md](../../docs/madoverse/phone-app.md)。

## 中身

| 場所 | 内容 |
|---|---|
| `MadoversePhoneKit/` | 送受信の部品（Swift のパッケージ、OSの部品だけ）：メッセージ、QRコード、TLSの指紋の固定、再接続、上限、キーチェーン。試験と模擬Window |
| `MadoversePhone/` | アプリ本体（SwiftUI）：カメラ、照準、案内、クリアの演出、光の矢（2026-10-26。画面のどこかをタップすると射る）、設定。`Detection/` が印の検出（OpenCV があるときだけ中身が入る） |
| `MadoversePhone.xcodeproj` | Xcode のプロジェクト（フォルダの同期。ファイルを足すとそのまま入る） |
| `Config/` | ビルドの設定（`MadoversePhone.xcconfig`）、`Info.plist`、署名の見本（`Local.xcconfig.example`） |
| `DetectorTests/`・`scripts/test-detector-macos.sh` | 印の検出の合成の画像の試験（Mac の OpenCV で同じコードを組む） |
| `InteropTests/` | Window の実際の待受（ループバック）とアプリの `PhoneLink` をつなぐ試験 |
| `scripts/fetch-opencv-ios.sh` | OpenCV for iOS 5.0.0 の明示の取得（版・大きさ・SHA-256を固定） |
| `Vendor/`（git に入れない） | 取得した OpenCV と、それを使う設定 `opencv.xcconfig` |

## iPhone で動かす

1. OpenCV for iOS を取る（1回だけ。約42 MiBを取り、展開して153 MB）：
   ```bash
   phone/ios/scripts/fetch-opencv-ios.sh
   ```
   取らなくてもアプリは動くが、印を見つけない（画面に「印の検出が入っていない版です」と出る）。
2. 署名：`phone/ios/Config/Local.xcconfig.example` を `Local.xcconfig` に写し、自分のチーム（Xcode の設定の Accounts。無料の Apple ID の
   Personal Team でよい）と、自分だけのバンドルid を書く。このファイルは git に入れない。
3. `phone/ios/MadoversePhone.xcodeproj` を Xcode で開き、iPhone をつないで実行する。初回は iPhone の設定で開発元を信頼する。
4. Mac の Madoverse を立体視モードにし、3画面に出るQRコードをアプリで読む（ペアリング）。以後は自動でつながる。
   カメラとローカルネットワークの許可を求められたら許可する。

シミュレーター用のビルドには OpenCV が入らない（OpenCV 5.0.0 の配布物にシミュレーター用の arm64 がないため）。シミュレーターには
カメラもないので、画面の確かめにだけ使う。

## 試験

```bash
cd phone/ios/MadoversePhoneKit && swift test
```

```bash
phone/ios/scripts/test-detector-macos.sh
```

前者は送受信の試験（24件。光の矢の `shoot`・`shot` を含む。模擬Windowは 127.0.0.1 だけに結び、証明書は試験ごとに作って消す）、後者は印の検出の試験
（Homebrew の OpenCV と `madoverse-make-markers` の印。一時ディレクトリで行い、終われば消す）。どちらもカメラ・画面・LANを使わない。

Window の実際の待受とつなぐ試験（21項目。`build/madoverse-window` を OpenSSL 入りでビルドしたチェックアウトを指す。Window は `lo0` だけに待ち受け、
私的なディレクトリで動き、終われば消す）：

```bash
phone/ios/InteropTests/run-window-interop.py --window-repo .
```

島のゲームの `game`・`cleared`・`shot` を本物の `PhoneLink` で受ける試験（24項目：保つ島と光の矢の島で1つずつ。`build/madoverse-make-island` も要る）：

```bash
phone/ios/InteropTests/run-window-game.py --window-repo .
```

ビルドの確かめ（署名なし）：

```bash
xcodebuild -project phone/ios/MadoversePhone.xcodeproj -scheme MadoversePhone -configuration Release -destination 'generic/platform=iOS' CODE_SIGNING_ALLOWED=NO build
```
