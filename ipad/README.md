# Madoverse（iPhone・iPad のアプリ）

iPhone と iPad の1つのアプリ（利用者の決定、2026-10-27）。ホームの地球儀から、2つのことができる：

- **窓モード**（この端末だけで）：画面が窓になる。下に書く。
- **立体視モードの目**：Mac の3画面の箱を背面カメラでのぞく、以前の iPhone アプリ（[phone/ios](../phone/ios/README.md)）。そのソースをこのアプリが
  その場所のまま組み込む。地球儀の右上「立体視の目」で開き、目の画面の地球儀の印で戻る。目の画面は縦向き（iPad も縦に固定）。

窓モード（SPEC 2.4節）を端末だけで動かす（iPad で始め、2026-10-27 に iPhone も）。画面がそのまま窓になり、前面カメラで見る人の目の
位置を測って（ARKit の顔の追跡）、Mac で作った窓モードの景色のパック（遠景の板・360度の空・手前の手すりや植物、雨の粒とガラスの雨粒、
雨音）を、その目から見えるとおりに Metal で描く。iPad の写真も、その場で遠くの景色にして見られる（2026-10-27）。
Mac も通信も使わない。カメラの映像は保存も送信もしない。
設計と試験の記録は [docs/madoverse/ipad-window.md](../docs/madoverse/ipad-window.md)。

## 中身

| 場所 | 内容 |
|---|---|
| `MadoverseWindowKit/` | 計算の部品（Swift のパッケージ、OSの部品だけ）：パックと GLB の読込、画像を線形の光に、窓の投影、目のフィルターと奥行きの規則、iPad の画面とカメラの位置、カメラの軸の確かめ、雨（粒・ガラスの雨粒・雨音のループ）、写真から遠くの景色のパックを作る（`FlatPhoto.swift`）。試験 |
| `MadoverseWindow/` | アプリ本体（SwiftUI）：`Render/` が Metal の描画（シェーダーは起動時にコンパイル）、`Tracking/` が ARKit の顔とモーションセンサーの傾き、`Sound/` が雨音、`Library/` が景色の一覧、`UI/` が画面・設定・処理の様子 |
| `MadoverseWindow.xcodeproj` | Xcode のプロジェクト（フォルダの同期。ファイルを足すとそのまま入る）。目のソース `../phone/ios/MadoversePhone`（`@main` を除く）とパッケージ `../phone/ios/MadoversePhoneKit` も組む。iPhone と iPad の両方（`TARGETED_DEVICE_FAMILY` 1,2） |
| `Config/` | ビルドの設定（`MadoverseWindow.xcconfig`）、`Info.plist`、署名の見本（`Local.xcconfig.example`） |
| `scripts/bundle-packs.sh` | Mac のライブラリから景色のパックを `Packs/` へ写す（アプリに入れる） |
| `Packs/`（git に入れない） | アプリに入れる景色のパック |

## iPhone・iPad で動かす

0. 目の印の検出を入れるなら、OpenCV for iOS を一度取る（`phone/ios/scripts/fetch-opencv-ios.sh`）。なくても窓モードは動く。

1. アプリに入れる景色を写す（既定は窓モードの3つの風景 door_fuji・door_sea・door_rain、合わせて約150 MB）：
   ```bash
   ipad/scripts/bundle-packs.sh
   ```
   ほかの窓モードのパックは id を並べる（`ipad/scripts/bundle-packs.sh door_rain miniature_island`）。別のライブラリは `--library DIR`。
2. 署名：スマホのアプリの `phone/ios/Config/Local.xcconfig` があれば、そのチームと「そのバンドルid＋`.window`」を使う。
   別にしたいときは `ipad/Config/Local.xcconfig.example` を `Local.xcconfig` に写して書く（git に入れない）。
3. `ipad/MadoverseWindow.xcodeproj` を Xcode で開き、iPad か iPhone をつないで実行する。初回は次の2つが要る（2026-10-27 に実機で通した手順）：
   - iPad の「設定」→「プライバシーとセキュリティ」→ いちばん下の「デベロッパモード」をオン → 再起動 → 「オンにする」。
     この項目は Mac につないで開発用に一度使おうとしてから現れる（出なければ Xcode の Window → Devices and Simulators で iPad を選ぶ）。
   - 「設定」→「一般」→「VPNとデバイス管理」で開発元（自分の Apple ID）を信頼する。
   カメラの許可を求められたら許可する。無料の Apple ID の署名は7日で切れるので、そのたびにつないで入れ直す。
   コマンドで入れるとき：`xcodebuild -project ipad/MadoverseWindow.xcodeproj -scheme MadoverseWindow -destination 'id=<iPadのUDID>' -derivedDataPath ipad/build/signed -allowProvisioningUpdates -allowProvisioningDeviceRegistration build` の後、
   `xcrun devicectl device install app --device <UDID> ipad/build/signed/Build/Products/Debug-iphoneos/MadoverseWindow.app`。
   Debug 版は `xcrun devicectl device process launch --console --device <UDID> <バンドルid>` で、目の状態を1秒ごとに見られる（画像は出さない）。
4. アプリを開くと地球儀（ホーム）。景色は撮った場所（作った景色は既定の場所）に点で並び、点か一覧を押すとカードが出て、「この窓をひらく」で窓になる。
   窓では画面をタップすると景色の一覧とボタンが出て、「地球儀へ」で戻る。場所のない景色は下に並び、カードの「場所を置く」で地球儀に置ける。
   地球儀はドラッグで回る（北は上のまま、縦は−30〜70°、拡大中は±80°）。指を離すとその速さで回り続けて約2秒で止まり、触ると止まる。
   2本指で、指を置いた場所を中心に0.8〜5倍に拡大する（極の近くでも指の下の地点がずれない。少し傾いたら、指を離すと北が上に戻る）。
   何も選んでいないときはゆっくり自転し、海を押すと選択が外れる。「視差効果を減らす」の設定では、自転・回る動き・勢いを付けない。
   景色は書類フォルダにも足せる（Mac の Finder で iPad を選び「ファイル」からこのアプリへ
   パックのフォルダ `<id>/<版>/manifest.json` を入れ、「景色を読み直す」）。
5. 写真を見る：「写真を追加」で写真アプリかファイルから選び、権利（自分で撮影／利用の許諾、作者かURL、利用の条件）を確かめ、
   名前と画角を決めて「景色にする」。写真に撮影場所の記録があれば、地球儀のその場所に置く（「撮った場所に置く」で切れる。
   場所は約1 kmに丸めて、このiPadの非公開の場所にだけ置く）。Mac の取込の「そのまま」と同じく、写真を窓の約1.5 km先に1枚の絵として置き、まわりは写真の縁を広げて
   ぼかした空にする（奥行きは推定しない）。画角は写真の記録（35 mm 換算の焦点距離）から、なければ65°。「窓に収める」で写真全体が
   普段の距離から窓に収まる大きさにできる。パックは書類フォルダの `photo_<写真のSHA-256の先頭8桁>/<版>/` に入り、写真の位置情報や
   カメラの情報は写さない。足した景色は一覧で長押しすると削除できる。

対応：iPadOS 17以降、ARKit の顔の追跡ができる iPad（A12 以降）。画面の大きさと前面カメラの位置は iPad Air（第4・第5世代）を表に持つ。
ほかの iPad は画素から 264 ppi として大きさを推し量る（設定の「このiPad」に「推定」と出る）。

## 試験

```bash
cd ipad/MadoverseWindowKit && swift test
```

Window（C++）と同じ数字になるか（ガラスの雨粒、雨の粒、光のゆらぎ、風、窓の投影）を、Window のコードで出した値と比べる試験を含む。

ビルドの確かめ（署名なし。シェーダーは実行時にコンパイルするので Metal Toolchain は要らない）：

```bash
xcodebuild -project ipad/MadoverseWindow.xcodeproj -scheme MadoverseWindow -configuration Release -destination 'generic/platform=iOS' CODE_SIGNING_ALLOWED=NO build
```

シミュレーターには顔の追跡がないので、指でなぞると視点が動く。確かめ用の起動引数：`-MVOrientation landscapeRight`（画面の向き）、
`-MVEye eye:-0.15,0.06,0.35`（視点、m）、`-last_pack door_rain`（景色）、`-processing_view YES`（処理の様子）、`-MVShowPhotoImport YES`（写真の取込の画面）、
Debug版だけ `-MVImportDocument 名前.jpg`（書類フォルダの写真を起動時に景色にする。写真の選択は指が要るため）。
