# M14 Window側：スマートフォンを眼にする（作業の記録、2026-10-23、途中で中断）

ブランチ `claude/m14-phone-gateway-6a3e0e`。SPEC 6.9・10.7・13.6・16.2・18.2（T61・T62）・19章のM14のうち、Window側（眼の出所 `phone`、
立体視モードの範囲の決まり、実行設定、PhoneGateway、模擬スマートフォン、状態）。利用者の依頼（Macをスリープして外出）で、途中で止めた。
数値の結果はまだない。模擬スマートフォンの結果は、実際のスマートフォンの合格に数えない（SPEC 0.5節）。

## 1. 決まったこと

- **TLSは案A**（利用者の了承、2026-10-23）：「M14のTLSは案A（OpenSSLをpkg-configで使う。macOSはHomebrewのopenssl@4、Ubuntuはlibssl-dev）で進めて。
  docs/dependencies.mdに版とライセンスを記録して」。macOS：Homebrew の openssl@4 4.0.3（FFmpeg が既に依存して入っている）、Ubuntu 24.04：libssl-dev 3.0.13（apt、利用者の操作）。
  ライセンス Apache-2.0。使うのは Window の PhoneGateway と試験だけ。
  - Ubuntu で libssl-dev がないとき：ビルドを分かる言葉で止めるか、PhoneGateway なしでビルドできるようにするか、作りやすい方で決めて報告する（未決）。
  - SPEC 3.3節と AGENTS.md の Window の依存の行に OpenSSL を足す改訂は、**案を利用者に示してから**書く（未提示）。案：AGENTS.md の Window の行の
    「FFmpeg 6.1 の libraries ... vendored miniaudio 0.11.21」の後に「OpenSSL 3（Ubuntu libssl-dev 3.0.13・macOS Homebrew openssl@4 4.0.3、Apache-2.0）を
    立体視モードのスマートフォンの待受のTLS 1.3だけに使う（M14、利用者の決定 2026-10-23）」を足す。SPEC 3.3節にも同じ一文。
- **立体視モードの眼の入力**：`--mode camera`・`mouse`（ふだんの入力）のとき眼の出所をスマートフォンにする。`fixed`（診断の正確な眼）・`trajectory`（合成）・
  `replay`（記録）はそのまま残し、範囲は立体視の規則で判定する（window_app.cpp の組み込みはまだ）。
- **待受を開く条件**：立体視モードで眼の入力がスマートフォンのとき、`phone.enabled` と `phone.interface` があるときだけ。結ぶのはそのインタフェースのIPv4の
  アドレスだけ（0.0.0.0 には結ばない）。TLSが入るまでの試験用に、平文の通り道（`plain_loopback`）を、インタフェースのアドレスがループバック（127.*）のときだけ
  受け付ける（LANのアドレスでは結ぶ前に断る）。
- **メッセージの形**：スマホのアプリのセッション（phone-app-ios）の案（共有メモ `phone-protocol-v1.md`）に合わせる。違う所は4章。

## 2. できたこと

| 部分 | ファイル | 状態 |
|---|---|---|
| 立体視モードの範囲の決まり（`ViewRule::stereo`：箱の外で、必須面の少なくとも1つを表から見る。裏から見える面は `seen from behind` で外し、必須面の欠けに数えない。窓モードの決まりは変えない） | `include/madoverse/geometry.hpp`・`src/madoverse/geometry.cpp`・`tests/madoverse_geometry_test.cpp`（`t13StereoRule`） | **pass**（`./build/madoverse-geometry-test`：439587項目、T13-stereo を含む）。コミット済み |
| 実行設定：`phone.registration_frames` をやめ、`phone.markers`（実行設定のファイルからの相対パス、既定 `markers-stereo.json`）・`pose_inlier_px`（既定4、0.5〜20）・`pose_max_rms_px`（既定2、0.2〜inlier）を読む・書く。古いキーは拒否 | `include/madoverse/runtime.hpp`・`src/madoverse/runtime.cpp`・`tests/madoverse_pack_test.cpp` | 文法の検査のみ（`madoverse-pack-test` は not_run）。未コミット |
| `EyeSource::phone`（記録の `source` 列に `phone`）、`EyeProviderConfig::viewRule`（立体視モードの合成の眼の範囲） | `include/madoverse/tracking.hpp`・`src/madoverse/tracking.cpp` | 文法の検査のみ。未コミット |
| 眼の出所 `PhoneEye`：時刻合わせ（`PhoneClock`、直近10回の往復の最短）、取得時刻への換算（到着より後にしない）、取得時刻の順の並べ直し（`orderPhoneEvents`）、古い・逆行した印の除外、`estimateMarkerPose`（前の姿勢を0.5秒まで使う）、軸ごとの等速度Kalman（測定の雑音＝姿勢の1σ、下限0.5 mm、門4σ、3回続けば始め直し）、表示時刻への予測（上限100 ms、速さの重み）、150 msで保持（`phone_stale`、`no_markers`／`no_messages`）、2秒で `phone_lost`、切断で `phone_disconnected`、0.3秒で復帰、立体視の規則の門（箱の中は `outside_eyebox`）、向きの平滑化（ゲーム用の `PhoneView`）、記録（`PhoneLog`：入った出来事と印の角・内部と描画の時刻のJSON行）と再生（`replayPhoneLog`） | `include/madoverse/phone_eye.hpp`・`src/madoverse/phone_eye.cpp`（新規） | 文法の検査のみ。試験なし。未コミット |
| PhoneGateway：メッセージの厳しい読み取り（`parsePhoneMessage`、4 KiB・24個・未知のキーや種類を拒否）、書き出し、端末の一覧（`phone-devices.json`、0600で作ってから rename、0700のディレクトリ、トークンはSHA-256だけ、照合は定数時間）、使い捨てのペアリングコード（128ビット、期限、1回だけ）、WebSocket（RFC 6455、マスクの検査、4 KiBを本文を読む前に断る、断片、ping・close）、Originのある要求は403、他のパスは404、待受（指定のインタフェースのアドレスだけ、同時に未認証3件まで、1台だけ・同じ端末は置き換え・別の端末は busy）、hello の期限5秒、無通信5秒で切断、120件/sで切断、ping／pongで時計のずれ、pose_status 10 Hzまで。SHA-1・SHA-256・base64 は既存の libavutil、乱数は arc4random_buf／getrandom | `include/madoverse/phone_gateway.hpp`・`src/madoverse/phone_gateway.cpp`（新規） | 文法の検査のみ。試験なし。TLSなし。未コミット |

## 3. 残っていること（再開の順）

1. **メッセージの形をスマホのアプリの案に合わせる**（4章）。
2. **TLS（案A、OpenSSL）**：`docs/dependencies.md` に版・ライセンス・取得元・使う所を書く。Makefile に `pkg-config openssl`（macOS は Homebrew の
   `openssl@4` の pkgconfig を PKG_CONFIG_PATH に、Ubuntu は libssl-dev）。`src/madoverse/phone_tls.cpp`：初回に EC P-256 の鍵と自己署名の証明書を作り
   `<private dir>/phone-tls-key.pem`（0600）・`phone-tls-cert.pem` に置く（再起動で引き継ぐ）、葉のDERのSHA-256（QRの `cert_sha256`）、
   `SSL_CTX_set_min_proto_version(TLS1_3_VERSION)` の `PhoneStream`（`PhoneStreamFactory`）、模擬スマートフォン用のTLSのクライアント（指紋で固定）。
   Ubuntuで libssl-dev がないときの扱いを決める。SPEC 3.3節・AGENTS.md の改訂案（1章）を利用者に示す。
3. **模擬スマートフォン**（`phone_mock.hpp/.cpp`、ループバックだけ）：合成のカメラ（姿勢と内部）から `markers-stereo.json` の印の角を投影し、雑音・外れた印・取り違えたid・
   画像の外・印が見えない区間・時計のずれと遅れ・取得順の入れ替えを作って送る。CLI `madoverse-phone-mock`。
4. **試験** `tests/madoverse_phone_test.cpp`：T61（時刻合わせ、並べ直し、予測の上限、150 ms・2秒、姿勢の状態の伝達、記録再生、メッセージを通した姿勢の精度）、
   T62（待受を開かない条件、指定のインタフェースだけ、コードの期限切れ・再使用・誤り、未登録・取消済みのトークン、指紋の不一致、未知・大きすぎ・速すぎ・形の違い・
   バイナリ・マスクなし、Origin、ループバックのAPIに届かないこと、busy）、T09・T29 の再実行（出所 `phone`）。Makefile の `madoverse-test` に入れる。
5. **Windowへの組み込み**（`window_app.cpp` は眼の経路と状態だけ）：`--phone-dir`（macOS の既定 `~/Library/Application Support/Madoverse/phone`、ほかは
   `local/phone`）、モードの切替で待受を開閉、描画の巡回の初めに出来事を取り出して並べ直し `PhoneEye` へ、`planViews(..., ViewRule::stereo)`、
   `phone_lost` の案内（3画面とスマートフォン）、`--record` で `phone.jsonl`、`--mode replay` の立体視の禁止を外す、`/api/v1/status` の `experience.phone`
   （接続・端末・使えている印の数・残差・状態と理由・時計・ペアリング・待受）、`POST /api/v1/phone/pairing`（QRの文字列）・`GET /api/v1/phone/devices`・
   `POST /api/v1/phone/devices/revoke`（ループバックの待受、セッショントークンの検査あり）。`tests/madoverse_modes_check.py` の立体視の `eye_input` の期待値を
   `phone` に直す。結合の試験 `tests/madoverse_phone_check.py`（Windowと模擬スマートフォン、ループバック）。
6. 文書：`docs/madoverse/defaults.md` の `phone` の行、`phone-markers.md` の6章・8章、`pack-format.md` には触れない。
7. `make madoverse-test` の全体（約13分）。`tests/madoverse_studio_check.py` は固定のポートなので、ほかのセッションと重なって落ちたら単独で走らせ直す。

## 4. スマホのアプリの案（phone-protocol-v1.md）との違いと、合わせ方

| 項目 | 今のWindowの実装 | 合わせる先 |
|---|---|---|
| QR | `{"v":1,"host","port","fp","code"}` | 案の `{"madoverse":"phone-pairing","v":1,"host","port","cert_sha256","code","expires_unix","name"}` |
| パス | `/phone/v1` | `/phone` |
| 画像の向き | `markers` の上の `orientation` | `image.orientation_deg` |
| 閉じるコード | 1008・1009・1002 | 4000 protocol・4001 pairing_code_rejected・4002 device_unknown・4003 busy・4004 mode_closed |
| `pong` | `t_window_rx_ns`・`t_window_tx_ns` | 案の `t_window_ns` も足す（余分なキーはスマホが無視する） |
| `pose_status` の `reason` | 眼の理由（no_markers など）と別に `pose_reason` | 案どおり `reason` を姿勢の理由か `out_of_range` に、`state` は tracking・phone_stale・phone_lost |
| **`ping` の t4** | `last_pong: {seq, t_phone_rx_ns}`（前の pong をスマホが受けた時刻）を任意で持つ | **案にない。スマホ側に足してもらう必要がある**（Windowが往復時間と時計のずれを求めるのに要る）。phone-app-ios セッションへ依頼済み |

## 5. 試験の結果（2026-10-23、このMac）

| 試験 | 結果 |
|---|---|
| `./build/madoverse-geometry-test`（T13-stereo を含む） | pass |
| 変えた・足したファイルの文法の検査（`phone_eye.cpp`・`phone_gateway.cpp`・`runtime.cpp`・`tracking.cpp`、`-fsyntax-only -Wall -Wextra -Wpedantic`） | pass（警告なし） |
| `madoverse-pack-test`（実行設定の読み書き） | not_run |
| T61・T62・T09／T29 の再実行（出所 phone） | not_run（試験を書いていない） |
| `make madoverse-test` | not_run |
| 実際のスマートフォン（iPhone）での項目 | not_run |
