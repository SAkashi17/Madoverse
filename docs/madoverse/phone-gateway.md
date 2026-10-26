# M14 Window側：スマートフォンを眼にする（眼の出所 `phone`・PhoneGateway、2026-10-23）

ブランチ `claude/m14-phone-gateway-6a3e0e`。SPEC 6.9・10.7・13.6・16.2・18.2（T61・T62）・19章のM14のうち、Window側を作った記録。
眼の出所 `phone`、立体視モードの範囲の決まり、実行設定、PhoneGateway（待受・TLS・ペアリング・端末の一覧・時刻合わせ）、模擬スマートフォン、状態。
印の配置と姿勢の計算（`marker_pose`）は [phone-markers.md](phone-markers.md)、スマホのアプリは `phone/ios/`（別のブランチ）。
**結果はすべて合成と模擬スマートフォン（ループバック）のもので、実際のスマートフォンの合格ではない**（SPEC 0.5節）。実機の項目は not_run。

## 1. 決まったこと

- **TLSは案A**（利用者の了承、2026-10-23）：「M14のTLSは案A（OpenSSLをpkg-configで使う。macOSはHomebrewのopenssl@4、Ubuntuはlibssl-dev）で進めて。
  docs/dependencies.mdに版とライセンスを記録して」。版・ライセンス・使う所は [dependencies.md](../dependencies.md) の「M14で追加」。
  `pkg-config openssl` がないとき（Ubuntu で libssl-dev がない）は、TLS なし（`phone_tls_stub.cpp`）でビルドし、立体視モードの待受は開かずに
  状態の `experience.phone.error` に `tls_unavailable`（libssl-dev を入れる案内）を出す（作りやすい方として、ビルドを止めない方にした）。
- **SPEC 3.3節と AGENTS.md の改訂**（利用者の了承「Add the OpenSSL sentence to SPEC 3.3 and AGENTS.md as proposed in phone-gateway.md section 1.」、2026-10-24。書いた）。
  合わせて、両方の「Windowの依存は増やさない」は「印の角からの姿勢のためには増やさない」と読めるように直した。書いた案：AGENTS.md の Window の行の
  「... vendored miniaudio 0.11.21 for media (M4).」の後に「OpenSSL 3 (Ubuntu libssl-dev 3.0.13, macOS Homebrew openssl@4 4.0.3, Apache-2.0) only for
  the stereo mode's phone listener's TLS 1.3 (M14, the user's decision of 2026-10-23); without it the Window builds without the listener.」を足す。
  SPEC 3.3節の Window の依存に同じ内容の一文（「立体視モードのスマートフォンの待受のTLS 1.3だけに OpenSSL（Apache-2.0）を使う。ない環境では待受なしでビルドする」）。
- **メッセージの形**：スマホのアプリのセッション（phone-app-ios）の案（共有メモ `phone-protocol-v1.md`、`phone/ios/MadoversePhoneKit/.../PhoneProtocol.swift`）に合わせた。
  SPEC 13.6節が決めているメッセージの種類と中身の範囲に収まる細部（キーの名前、パス `/phone`、閉じるコード 4000〜4004、QRの表示用のキー、
  `ping` の任意の `last_pong`）なので、SPEC は書き換えていない。`last_pong`（前の pong を受けた時刻 t4）は、往復時間から時計のずれを求めるために
  Windowから頼んで、スマホ側に足してもらった。
- **立体視モードの眼の入力**：`--mode camera`・`mouse`（ふだんの入力）のとき眼の出所をスマートフォンにする（`eye_input: phone`）。
  `fixed`（診断の正確な眼）・`trajectory`（合成）・`replay`（記録）はそのまま残し、範囲は立体視の規則で判定する。追跡オフは基準の眼。
- **待受を開く条件**：立体視モードで眼の入力がスマートフォンのとき、`phone.enabled` と `phone.interface` があり、印の配置（`phone.markers`）が読めるときだけ。
  結ぶのはそのインタフェースのIPv4のアドレスだけ（0.0.0.0 には結ばない）。試験はループバックのインタフェース（macOS `lo0`、Linux `lo`）と模擬スマートフォンで行う。

## 2. 眼の出所 `phone`（`include/madoverse/phone_eye.hpp`、`src/madoverse/phone_eye.cpp`）

| 段 | 内容 |
|---|---|
| 時刻 | スマートフォンの `t_capture_ns` を、時刻合わせ（`PhoneClock`）でWindowの時計へ移す。直近10回の往復のうち最短のもののずれ（t1〜t4、NTPと同じ式）。`last_pong` がない間は、ping の届いた時刻−送った時刻の最小（ずれ＋最速の片道、数 ms 遅く出る、`clock.method: one_way`）。同期の前は到着時刻（`time_source: arrival`）。到着より後にはしない（`clamped` を数える） |
| 並べ直し | 描画の巡回ごとに、届いた出来事を取り出し、`markers` の続きを取得時刻の順に並べる（`orderPhoneEvents`）。前に使った取得時刻より古いものは使わない（`out_of_order`、同じ観測の再投入なし）。到着の時点で1秒より古いものも使わない（`too_old`） |
| 姿勢 | `estimateMarkerPose`（実行設定の `pose_inlier_px`・`pose_max_rms_px`、0.5秒以内の前の姿勢で鏡映しの曖昧さを決める）。失敗の理由は数えて状態に出す |
| 平滑化 | 光学中心を軸ごとの等速度Kalmanへ取得時刻で入れる。測定の雑音＝姿勢の1σ×5（下限1 mm、1σは実際の誤差の約1/4のため）、加速度の雑音1、門4σ（3回続けば始め直し）、0.25秒より空けば始め直し |
| 予測 | 描画の時刻＋`display_latency_ms` まで速度で進める。上限は `render_time_extrapolation_ms` と100 msの小さい方。速さ0.04 m/s以下で重み0、0.12 m/s以上で1（`prediction_rest_mps`・`prediction_full_mps`） |
| 保持 | 使える姿勢が150 msより古い：最後の眼で保持（`phone_stale`、理由 `no_markers`＝メッセージは届くが姿勢がない、`no_messages`＝届かない）。2秒で `phone_lost`（3画面とスマートフォンに「箱のまわりの印をスマートフォンで映してください」）。切断で `phone_disconnected`。復帰（接続の最初を含む）は保持した眼から0.3秒のsmoothstepで移る |
| 範囲 | 立体視の規則（3章）の門。箱の中に入ったら、範囲の中の最後の眼で保持（`outside_eyebox`、スマートフォンへ `out_of_range`） |
| 向き | ゲーム（6.10節）と画角の条件のためだけに、別に平滑化（時定数50 ms）して `PhoneView` に持つ。投影には使わない |
| 通さないもの | 奥行き軸のモード（10.6節）と視点増幅（10.5節）。`RenderEye.zMode` は tracked、`gain` は [1, 1, 1] |

Kalmanの既定値は合成（雑音0.5 px、箱から0.65 m、60 Hz）で選んだ開始値：測定の雑音を姿勢の1σのまま・加速度の雑音2（顔の既定）にすると、
静止したスマートフォンの速さの雑音が最大107 mm/sになり、予測で眼が数 mm〜1 cm動いた。×5・1にすると最大37 mm/s（予測の重みの下限の下）で、
0.3 m/sを50 ms遅れで受けても2.3 mm以内（`viewpoint_profiles.stereo` に `kalman_accel`・`kalman_gate_sigma` を書けばそれを使う）。実機の記録で決め直す。

## 3. 立体視モードの範囲の決まり（`include/madoverse/geometry.hpp` の `ViewRule`）

- 窓モード（`ViewRule::window`、今までどおり）：眼が観察範囲の中で、すべての必須面の表側（`min_eye_distance_m` より前）。
- 立体視モード（`ViewRule::stereo`）：眼が観察範囲の中で、必須面の角でできる箱（`min_eye_distance_m` だけ広げる）の外にあり、必須面の少なくとも1つを表から見る。
  裏から見える面は描かずに外し（除外の理由 `seen from behind`）、必須面の欠け（`required_surface_missing`）には数えない（[stereo-island.md](stereo-island.md) の1節・3節）。
- 使う所：`EyeProvider`（立体視モードの `fixed`・`trajectory`）、`PhoneEye`、描画の巡回と状態の `planViews`。

## 4. 実行設定（SPEC 16.2節、`runtime.cpp`）

`phone.registration_frames` をやめ（書けば未知のキーとして拒否）、`phone.markers`（既定 `markers-stereo.json`、実行設定のファイルからの相対）、
`phone.pose_inlier_px`（既定4、0.5〜20）、`phone.pose_max_rms_px`（既定2、0.2〜`pose_inlier_px`）を読み、書き戻す。

## 5. PhoneGateway（`include/madoverse/phone_gateway.hpp`、`src/madoverse/phone_gateway.cpp`、`phone_tls.*`）

- **TLS 1.3 だけ**（OpenSSL、`SSL_CTX_set_min/max_proto_version(TLS1_3_VERSION)`、セッションチケットなし）。初回に EC P-256 の鍵と自己署名の証明書（CN「Madoverse phone listener」、
  20年）を作り、私的なディレクトリ（`--phone-dir`、既定は macOS `~/Library/Application Support/Madoverse/phone`、ほかは `local/phone`、0700）に
  `phone-tls-key.pem`（0600）・`phone-tls-cert.pem` として置く。再起動で引き継ぐ。片方だけ・合わないときは作り直さずに止める（ペアリングした
  スマートフォンが証明書を固定しているため）。QRの `cert_sha256` は証明書のDERのSHA-256。
- **ペアリング**：`POST /api/v1/phone/pairing`（ループバックのAPI、セッショントークンの検査あり）で、使い捨ての128ビットのコード（`pairing_code_ttl_s`、1回だけ）を作り、QRの文字列を返す：
  `{"madoverse":"phone-pairing","v":1,"host":"<インタフェースのIPv4>","port":8767,"cert_sha256":"<64字>","code":"<32字>","expires_unix":…,"name":"Madoverse"}`。
  状態にはコードを出さない（`pairing.active`・`expires_in_s` だけ）。3画面・アプリのメニューでのQRの表示はまだない（6章）。
- **端末の一覧**：`phone-devices.json`（schema_version 1、0600で作って fsync して rename）。各端末の id（64ビット）・名前・登録と最後の接続の時刻・
  トークンのSHA-256・取消の印。トークン（256ビット）は `welcome` で一度だけ渡し、Windowには残さない。照合は定数時間。
  `GET /api/v1/phone/devices`（トークンなし）、`POST /api/v1/phone/devices/revoke {"id": …}`（接続中なら切断し、以後拒否）。
- **接続**：`wss://<host>:<port>/phone`。Origin のある要求は403、ほかのパスは404（ループバックのAPIには何も届かない）。同時に未認証3件まで、
  認証した1台だけ（同じ端末の新しい接続は古い接続を置き換え、別の端末は busy）。`hello` は5秒以内、無通信5秒で切断（スマホは1秒ごとに ping）。
- **上限**：1件4 KiB（本文を読む前に断る）、1秒に120件（超えたら切断）、`markers` の印は24個まで、未知の種類・キー・形の違い・バイナリのフレーム・
  マスクのないフレームは切断。
- **閉じるコード**（スマホの動き）：4000 protocol（形の違い・未知・大きすぎ・速すぎ・helloの期限）、4001 pairing_code_rejected（`pairing_none`・`pairing_wrong`・
  `pairing_used`・`pairing_expired`）、4002 device_unknown（未登録・取消済み）、4003 busy、4004 mode_closed（窓モードへの切替・終了）、1000 置き換え、1001 無通信。
  `welcome` の後の接続だけ、閉じる前に `notice`（code と日本語の text）を送る（`welcome` の前は、スマホは `welcome` か閉じるコードしか受け付けない）。
  閉じるフレームを送った後は、スマホの閉じるフレームとスマホが接続を終えるのを最大0.5秒待ってから終える（Windowが先にTCPを切ると、
  Network.framework が閉じるコードの前に「Socket is not connected」を報告した）。拒否は理由ごとに数えて状態に出す（トークンやコードは出さない）。
- **メッセージ**（すべて `"v":1` と `"type"`、1フレームに1件）：
  - スマートフォン→Window：
    - `hello`：`device_token`（64字）か `pairing_code`（32字）のどちらか一方、`device_name`（64字まで、任意）、`app_version`、`camera{width,height}`、`dictionary`。
    - `markers`：`seq`、`t_capture_ns`（スマートフォンの時計、整数）、`image{width,height,orientation_deg}`、`intrinsics{fx,fy,cx,cy}`、`distortion`（任意、OpenCVの順の0・4・5・8個）、
      `markers[{id, corners[[x,y]×4]}]`（0〜24個。印がないフレームも空で送る）。
    - `ping`：`seq`、`t_phone_ns`、任意の `last_pong{seq, t_phone_rx_ns}`。
    - `shoot`（2026-10-26、光の矢）：`seq`、`t_phone_ns`。時刻は `markers` と同じくWindowの時計に直して `PhoneEvent::Kind::shoot` で渡す。
      1秒に5件を超えた分は数えて（`shots_ignored`）無視し、切らない。
  - Window→スマートフォン：
    - `welcome`：`device_id`、ペアリングのときだけ `device_token`、`dictionary`、`marker_ids`、`mode`、`state`、`limits`。
    - `pose_status`（10 Hzまで）：`seq`、`state`（tracking・phone_stale・phone_lost）、`ok`、`reason`（姿勢の理由か `out_of_range`）、`hold_reason`、`markers_seen`、
      `markers_used`、姿勢があるときだけ `rms_px`・`max_px`。
    - `notice`：`code`（`phone_lost`・`out_of_range`・`none`（消す）と、閉じる前の理由）、`text`。
    - `pong`：`seq`、`t_phone_ns`、`t_window_ns`、`t_window_rx_ns`、`t_window_tx_ns`。
    - `game`・`cleared` は M15（`PhoneGateway::sendJson`）。`game` は2026-10-26から `clear`・`ready` も持つ。`shot`（`phoneShotJson`：`seq`・`hit`・
      当たりの `figure_id`）は `shoot` への答えだけ（射ないスマホには来ない）。
- SHA-1・SHA-256・base64 は既存の FFmpeg の libavutil、乱数は OS（`arc4random_buf`・`getrandom`）。

## 6. Windowへの組み込み（`window_app.cpp`：眼の経路と状態だけ）

- 描画の巡回の初めに、届いた出来事を取り出して並べ直し、`PhoneEye` に入れて眼を得る。スマートフォンへ `pose_status` と案内を送り、
  `phone_lost` の案内は3画面にも出す（`notify`）。描画の `planViews` と状態は立体視の規則。
- モードの切替（暗転の中）と設定の再読込で待受を開閉する。窓モードでは閉じる。
- `--record DIR`：描画の眼のログ（`render-eye.csv`、`source` は `phone`）と `phone.jsonl`（入った出来事・印のidと角・内部・姿勢の結果・描画の時刻。映像はない）。
  `replayPhoneLog` で同じ眼を解き直せる（T29）。`--mode replay` は立体視モードでも使える（記録した眼）。
- `/api/v1/status` の `experience.phone`：`state`・`reason`・`input`・`configured`・`listening`・`interface`・`address`・`port`・`transport`・`tls`・`error`・
  `markers_file`・`markers_error`・`connected`・`device{id,name}`・`devices`・`pairing{active,expires_in_s}`・`clock{synced,method,offset_ms,rtt_ms,exchanges}`・
  `pose{ok,reason,markers_seen,markers_used,rms_px,max_px,sigma_mm,sigma_deg,planar,age_ms,time_source}`・`counts{…}`・`rejected{理由:件数}`。
- 触っていない：表示の部分（`display_presenter*`・`presentAnchor`・複数ディスプレイ）、`app_ui_macos.mm`、`trick_judge`、`preview.cpp`、`motion.cpp`・`sound.cpp`、
  `island_main.cpp`・`miniature_main.cpp`・`procedural_mesh.*`・`pack-format.md`。

## 7. 模擬スマートフォン（`include/madoverse/phone_mock.hpp`、`src/madoverse/phone_mock.cpp`、`madoverse-phone-mock`）

合成のカメラ（iPhoneに似せた 1920×1440・fx 1450 px）を既知の姿勢に置き、`markers-stereo.json` の印の角を投影する（正面から75°以内、1辺12 px以上、
雑音、画像の外にかかる印も送れる）。WebSocketのクライアントは、TLS（QRの指紋で固定、名前・期限・連鎖は見ない）か、ゲートウェイの試験だけの平文
（`plain_loopback`、ループバックのアドレスのときだけ受け付ける）。ループバックのアドレスにしか繋がない。CLI はペアリングかトークンのファイルで繋ぎ、
動く・時計のずれ・遅れ・雑音・印が見えない区間・送らない区間を作り、受け取ったものの要約を1行のJSONで出す（トークンは `--token-out` の0600のファイルにだけ）。

## 8. 試験と結果（2026-10-23、このMac、macOS 26・OpenCV 5.0.0・OpenSSL 4.0.3）

| 試験 | 内容 | 結果 |
|---|---|---|
| `./build/madoverse-phone-test` | メッセージの厳しい読み取り、時刻合わせ（往復・片道）、眼の経路（予測・上限100 ms・静止・並べ直し・重複・古い・150 msで保持・2秒で見失い・`no_markers`と`no_messages`・0.3秒の復帰・切断・箱に入る・曖昧な1枚・門）、メッセージを通した姿勢の精度、記録再生、ゲートウェイ（TLSの鍵と0600、平文はLANに結ばない、指紋の不一致、404・Origin、コードなし・誤り・使用済み・期限切れ、未登録・busy・置き換え、時計のずれ、取得時刻の換算、pose_statusの頻度、未知・壊れたJSON・4 KiB超・バイナリ・120件/s超・helloの二度目・helloの期限、無通信、取消、TLSを通した眼） | pass（697項目） |
| `tests/madoverse_phone_check.py` | Windowで：立体視モードの待受（lo0、TLS 1.3）、ペアリングのAPI（トークン・Originの検査）、模擬スマートフォンが眼を動かす（FrameSetの眼の出所 phone、位置）、状態（接続・印の数・残差・時計・理由）、印が見えない→`no_markers`、送らない→`no_messages`→`phone_lost` と案内、端末の一覧と取消（4002）、指紋の不一致、平文のHTTPに答えない・TLSでの /api/v1/status は404・TLS 1.2を拒否、受け取ったものにセッショントークンがない、ファイルの権限、窓モードで待受が閉じる、`enabled: false`・インタフェースなし・印の配置なしで開かない、立体視の規則（Bだけ描き、AとCは `seen from behind`）、立体視モードの記録再生 | pass（3件） |
| `./build/madoverse-geometry-test`（T13-stereo） | 立体視の範囲の決まり | pass |
| `./build/madoverse-pack-test`（実行設定の phone） | 新しいキーの読み書き、古いキーの拒否 | pass |
| `./build/madoverse-tracking-test`、`tests/madoverse_modes_check.py` | 既存の試験（立体視の `eye_input` を `phone` に直した） | pass |
| `make madoverse-test` | 全体 | 9章（Studio の3件は負荷による期限切れ、単独で pass） |
| 実際のスマートフォン（iPhone）での T61・T64・18.3節 | — | not_run |
| Ubuntu（OpenSSL 3.0.13・OpenCV 4.6）でのビルドと試験 | — | not_run |

T61の数値（合成）：0.3 m/sで動くスマートフォンを50 ms遅れで受けて、描画の時刻の眼の誤差の最大1.7 mm（予測は最大66 ms）。メッセージを通した姿勢（300視点、0.5 m、
雑音0.5 px、外れた印と取り違えたidを含む）：位置 p95 1.63 mm、向き p95 0.20°、条件の良い264/300の最大4.61 mm・0.40°。

## 9. 全体の試験

`make madoverse-test`（2026-10-23〜24、このMac）：Studio の試験まですべて pass（`madoverse-phone-test` 697項目、`tests/madoverse_phone_check.py` 3件を含む）。
従来どおり、領域分割のモデルと深度のモデルを使う項目は not_run／skipped。
`tests/madoverse_studio_check.py` の3件（T40・T46・T48）は、取込のジョブが段 I7（`madoverse-window --validate-pack`・`--render-preview`）で600秒の期限を
超えて fail した。ほかのセッションのビルドと試験が同時に走っていて（load 11〜14、全体で2時間18分、CPU 11%）、`preview.cpp` は窓モードの規則のままで
このブランチの変更が通らないため、依頼のとおり単独で走らせ直した：pass（15件、154秒、深度モデルの1件は not_run）。
Studio の試験のところで make が止まったので、その後ろの `tests/madoverse_studio_relay_check.py` は単独で走らせた：pass。
最後の2つの修正（窓モードへ戻るときに出来事の待ち行列を空にする、捨てた数をロックの中で読む）の後に、Windowを作り直して
`tests/madoverse_phone_check.py`・`madoverse_modes_check.py`・`madoverse_window_app_check.py`・`madoverse_studio_relay_check.py` を走らせ直した：pass。

`madoverse-phase1`（5b60306：3画面の表示）を取り込んだ後（マージのコミット 93f6e66、衝突なし、2026-10-24）：`make` pass、`make app` pass、
`make madoverse-test`：1回目は `tests/madoverse_motion_check.py` の1件（動きの描画の費用 8.06 ms が上限 4 ms を超えた。ほかのセッションの処理で load 20）で止まり、
単独では pass。2回目は Studio の試験の手前まで pass（`madoverse-phone-test` 697項目、`madoverse_phone_check.py` を含む）、Studio の試験は固定のポートが
ほかのセッション（M15・M13）の Studio の試験とぶつかって（Address already in use）エラー。ほかの Studio の試験が終わってから単独で走らせて pass（15件、
深度モデルの1件は not_run）。その後ろの `tests/madoverse_studio_relay_check.py` も pass。

`madoverse-phase1`（89e0f73：M15の判定、CGの後片付け、スマホのアプリ）を取り込んだ後（マージのコミット 19e8767。衝突は Makefile の `madoverse-test` の依存の行だけで、
両方の試験を残した）：`make` pass、`make app` pass（ad-hoc署名、OpenSSL は Homebrew の openssl@4 にリンク）、`make madoverse-test` pass（約12分、Studio の試験を含む。
従来どおり、領域分割・深度・YuNet のモデルを使う項目は not_run／skipped）。その後のコミット ff7d4a2 は SPEC.md・AGENTS.md・この文書だけ。

## 9.1 本物のスマホのアプリの通信の部分とつなぐ（2026-10-24）

スマホのアプリの `MadoversePhoneKit` の `PhoneLink`（Swift、Network.framework の TLS 1.3 と WebSocket、`HostClock`＝`mach_absolute_time`）を、
このMacの上の小さな Swift の道具から動かし、本物の Window（立体視モード、`lo0` の待受、私的なディレクトリ）につないだ。
印の角は模擬スマートフォンと同じ投影で作った合成のもの（実際のカメラの画像ではない）。道具はリポジトリに入れていない（作業用のフォルダ）。

最初の実行（21項目中16が pass）で、Window側の2つの誤りが見つかり、直した：
(1) 閉じるフレームの直後に TCP を切っていたので、スマホが閉じるコード（4002・4004）を受け取れずに「Socket is not connected」として扱った。
(2) 認証に失敗したとき `welcome` の前に `notice` を送っていて、スマホがそれを違反（4000）として扱い、3回で `protocolErrors` で止まった。

直した後（3回とも同じ）：**20/21 pass**。

| 項目 | 結果 |
|---|---|
| QRの文字列での `pair` → 接続、`welcome` のトークン、`.paired`／Windowの状態の端末名 | pass |
| アプリの `send`（60件/sの上限）の印で追跡（印14枚、残差0.37〜0.42 px）、拒否なし | pass |
| `last_pong` での往復の時計合わせ（往復0.1 ms、ずれ367441 s＝Windowの steady_clock（スリープを含む）と `mach_absolute_time`（含まない）の差）、取得時刻はWindowの時計 | pass |
| FrameSetの眼の出所 phone、位置がアプリのカメラの位置 | pass |
| アプリが `pose_status`（10 Hz）と `pong` を読める | pass |
| 印のないフレーム → 両方で `phone_stale`／`no_markers`。送らない → `phone_lost` と案内がアプリに届き、戻ると `none` で消える | pass |
| 窓モードへの切替（4004）で、アプリが「stereo mode closed」として待つ | **fail**（下） |
| 立体視モードに戻ると、保存したトークンで自動で再接続、追跡に戻る | pass |
| 取消（4002）でアプリがペアリングを消して止まる | pass（3回とも。直す前の1回は fail） |
| 違う証明書のQR → アプリが何も送らずに止まる（`certificateMismatch`）、Windowは TLS の握手の失敗だけを数える | pass |
| 取消の後に新しいコードでペアリングし直せる、アプリの停止で `phone_disconnected` | pass |

（下の段落は、アプリを直す前の記録。直した後は次の段落。）

残った fail はアプリの側の順番の問題：`PhoneLink.receiveNext` が閉じるフレームの印（metadata の close code）より先に error を見るので、
スマホが閉じるコードに返事をしてすぐ接続を終えると、閉じるコードの代わりに「Socket is not connected」の再試行になる（Windowの記録では、スマホは
4004 に返事をして +0 ms で接続を終えている）。4004 はどちらでも待って再接続するので動きは同じだが、同じ順番で 4001（コードの拒否）・4002（取消）を
落とすと、アプリが読み直しの案内を出さずに再試行を続ける。直し方の案：`receiveNext` で `.close` の metadata を error より先に見る、受け取った閉じるコードを
覚えて、その後の接続の失敗をそのコードとして扱う（`phone/ios/MadoversePhoneKit/Sources/MadoversePhoneKit/PhoneLink.swift`、スマホのアプリの部分）。

**スマホのアプリの直し（2026-10-24）**：アプリの直しは、スマホのアプリのセッションのブランチ `claude/phone-app-ios-8bbe7c` のコミット 20c6075 に入った
（下と同じ直しに加えて、Network.framework が閉じるフレームの前の notice を誤り付きで返したときも受信をやめずに閉じるフレームまで読む。
その報告では、5b60306 に 9dfd8b6 を重ねた Window との接続が3回とも 21/21 pass、試しの道具は `phone/ios/InteropTests/run-window-interop.py` に引き継がれた）。
このブランチの a00baa4 のスマホ側の変更（PhoneLink.swift・MockWindow.swift・LinkTests.swift・phone-app.md）は、20c6075 とぶつからないように外した。
下の段落は、このブランチで a00baa4 を試したときの記録。

このブランチで試した直し（a00baa4、外した）：`PhoneLink` は、受け取ったメッセージが閉じるフレームなら error より先にその閉じるコードで動き、接続の失敗
（`.waiting`・`.failed`）を受けたら0.2秒（`Configuration.closeGrace`）待ってから再試行にする（その間に閉じるフレームが届けばそれが勝つ）。
`swift test` は22件 pass（閉じるフレームの直後に接続を終える模擬Windowの試験2件を足した。模擬Windowではこの順番が起きず、直す前から pass）。
本物のWindowとの接続：8回のうち6回は21/21 pass、2回は20/21（4004 だけ）。直す前は4004が毎回落ちていた。
残る2回をWindowの記録で調べると、Windowは notice と 4004 を送り、スマホのNetwork.frameworkは 4004 に返事をして +0 ms で接続を終えていたが、
アプリには notice も閉じるフレームも渡さずに「Socket is not connected」だけを渡していた（Network.framework の中で捨てられる。PhoneLink の順番では直せない）。
そのときもアプリは待ってから保存したトークンで再接続する（試験の「stereo again」は毎回 pass）。4001・4002 を同じように落としても、次の接続で同じコードを
受け取るので、余分な再試行が1回増えるだけ（取消の試験は、Windowを直した後の回では毎回 pass）。

## 10. 残ること

- 3画面とアプリのメニューでペアリングのQRを出す（`POST /api/v1/phone/pairing` の `qr_text` を `cv::QRCodeEncoder` などで絵にする）、端末の一覧と取消のメニュー
  （表示とアプリの部分なので、そのセッションと分けて行う）。
- M15：`PhoneView`（描画に使ったカメラの姿勢と内部）でのトリックアートの判定、`game`・`cleared` の送信。
- スマホのアプリ：閉じるコードの直し（9.1節）は phone-app-ios の 20c6075 で madoverse-phase1 に入る予定。実機の iPhone でも確かめる。
- 実機：iPhoneでの接続・遅延・精度・印が見える割合（phone-markers.md 4.3）、Kalmanの既定値の決め直し。Ubuntu でのビルドと試験。
