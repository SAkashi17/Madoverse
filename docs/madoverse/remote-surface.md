# 別のMacで描く面（立体視モードの横の面、設計案、2026-10-24）

利用者「外部モニターがないのでもう1台のMacBook Airに自分で描かせる方式（眼と時刻だけを送る）を検討したい。SPECの改訂案と作る量をまとめて」。
SPECとAGENTS.mdへの反映は、利用者の了承の後に行う。この文書は案であり、実装・検証済みを意味しない。

**状態（2026-10-24）：止めた**。利用者「Airで描かせる方式はいったん止めて、他の方法を考えたい」。Wi-Fiは5 GHz＋`awdl0` を止めれば足りる見込み（6.1節）だったが、
Airでのビルドで止まった：Airのコマンドラインツールが古い（Apple clang 11.0.3）うえ、HomebrewではIntelのmacOS 14がTier 3になり、OpenCV 5.0.0とVTKなどを
Airの上で作り直す必要が出た（導入は失敗し、何も入っていない。Homebrewは7.0.10に上がり、ダウンロードの約4 GBがキャッシュに残る）。

**見直し（2026-10-26）**：利用者がThunderboltのケーブルを買い、前A＝MacBook Pro・横B＝MacBook Airの2画面にする。ケーブルで遅れの揺れが解消できる見込みなら見直す、との依頼。9章。

## 1. なぜ要るか

立体視モードの実機（`stereo_3_phone`）は、前A＝MacBook Pro 14の内蔵画面、上C＝iPad Air（Sidecar）、横B＝MacBook Air Retina 13（2018）。

- SidecarとAirPlayの受信側のMacは同時に使えない（有線のSidecarでも同じ、2026-10-24の実機）。
- 横Bをブラウザの表示ページ（JPEGのFrameSet、Wi-Fi、SSHの転送）にすると、内蔵画面に対して p50 200 ms・p95 492 ms 遅れ、新しい絵は約10枚/s、
  面間スキュー p95 358 ms で、受入値（スキュー p95 33 ms、スマートフォンの位置→3画面 p95 60 ms）に届かない（[stereo-displays.md](stereo-displays.md) 4.4節）。
- 外部モニターは手元にない。

絵（数MB/s）ではなく、巡回ごとの不変スナップショット（数百バイト）だけを送り、Airが自分のGPUで面Bを描けば、通信の量と遅れが小さくなる。

## 2. 方式

```text
MacBook Pro（ホスト：今のWindow）                                MacBook Air（描く側：Windowの描く役だけ）
  スマートフォンの印 → 眼（10.7節）                                  
  時計・ゲーム・音・状態                                            
  巡回Nを確定：ViewFamily（眼・contentTimeNs・合図・世代…）  ──TLS（LAN）──▶  受け取ったViewFamily Nで面Bだけを描く
  面A・Cを描く                                                       
  表示時刻 T_N に A・C を出す            ◀── 出した巡回の番号・時刻 ──     表示時刻 T_N（時計を合わせて換算）に面Bを出す
```

- **ホストが唯一の決め手**：眼の推定、再生時計、ゲームの判定、音、ライブラリ、状態は、今までどおりホストのWindowだけが持つ。Airは描くだけ。
- **送るもの**：巡回ごとの `ViewFamily` の写し（`RemoteViewSample`）。
  - 中身：巡回番号、表示時刻 T_N（ホストの時計）、`renderEyeWorldM`、`contentTimeNs`・`motionTimeNs`・`loopIndex`、`fade`・`sceneTurnRad`・`sceneTurnPivot`、
    `nodeTransforms`、`cues`・`glows`、`glassDropsOn`・`rainScale`、`timecode`、`notice`、`packId`・版・中身のハッシュ、`layout`・`calibration`・`surfaceSet` の世代。
  - 1件300〜600バイト。巡回は120 Hzでも、Airの画面は60 Hzなので、送るのは60件/sまで。
  - 動画の絵（`videoFrames`）と画面の上の小窓（`inset`）は送らない。立体視モードのパックは動画を持たない（6.9節）ので要らない。動画のあるパックの面は、別のMacで描けない（読込で拒否する）。
- **描く側**：同じ `madoverse-window` を「描く役」（例：`--remote-surface B --host <ホスト>`）で起動する。
  - 同じパック（同じ版・同じハッシュ）と同じ面の設定を自分の手元から読み、受け取ったスナップショットで面Bだけを描く。
  - 描画のコード（`RasterSceneRenderer`、手続き的な動き、ガラスの雨粒、時刻コード）は今のものをそのまま使う。全面で同じ絵になる決まり（F55・T56）が、別のMacでも同じ絵を保証する。
- **表示時刻をそろえる**（スキューを小さくする仕組み）：
  - ホストは巡回Nの表示時刻を `T_N = 今 + D`（Dは固定の予算、例 35 ms）として決め、眼はその T_N へ予測する（10.4節の予測をそのまま使う）。
  - ホストは面A・Cを描いた後、T_N まで待ってから出す。Airは受け取ったら面Bを描き、T_N（時計の差で換算）に出す。
  - D より遅れて届いた巡回は出さずに捨て、次の巡回を待つ（数を記録する）。
  - こうすると、3面とも同じ巡回が同じ時刻に出る。代わりに、全体の遅れが D だけ増える。D はWi-Fiの揺れに合わせて決める（実測、5章）。
- **時計合わせ**：スマートフォンと同じ `ping`／`pong`（13.6節）。往復時間の短いものから時計の差を求める。
- **抜けたとき**：Airがつながっていない、パックのハッシュが違う、遅れが続く、のどれかなら、ホストは面Bを「抜けた必須面」として状態に出す（7.2節・14.5節の今の扱い）。
  A・Cの表示は止めない。Airは自分の画面に理由を出す。

## 3. 安全（待受の例外を広げる）

- ホストの待受は、立体視モードのスマートフォンの待受（13.6節、TLS 1.3、OpenSSL）を共有し、つないでくる端末の種類に「描く側」を足す。新しい待受は増やさない。
- 「描く側」も、QRコードか手で打つ使い捨てのコードでペアリングし、証明書の指紋で固定し、登録した1台だけがつなげる。
- 運ぶのは、スナップショット・時計合わせ・状態・抜けた理由だけ。ライブラリ・再生・設定は変えられない。ループバックのAPIとセッショントークンには届かない。カメラの映像も、絵も運ばない。
- AGENTS.md の待受の行に、この役を足す改訂が要る（4章）。

## 4. SPEC・AGENTS.md の改訂案

| 場所 | 改訂 |
|---|---|
| 0.2節 | 柱の表に「描く側（別のMac、立体視モードの面を描くだけ）」を足す |
| 2.4節 | 立体視モードの流れに、横の面を別のMacで描く構成と、そのつなぎ方（ペアリング）を足す |
| 4.1節 | 要件 **F63**（別のMacで描く面）を足す：ホストが確定した不変スナップショットを送り、別のMacが同じ描画器で面を描き、共通の表示時刻に出す。動画のある面は対象外 |
| 7.1節 | 構成要素に `RemoteSurfaceLink`（ホスト）と `RemoteRenderer`（描く側）を足す |
| 7.3節 | 「全対象面で眼・時刻・世代を一致させる」を、別のMacの面にも当てはめる。一致は巡回番号と世代で確かめ、描く側は受け取った写しだけで描く（新しい眼や時刻を自分で作らない）と書く |
| F21・13.1節 | 完全なFrameSetの定義を改める。別のMacの面は、ホストのFrameSetに絵を入れず、「巡回Nを出した」という報告で数える。`/view/{面}` の表示ページには、別のMacの面は出ない |
| 10.4節 | 表示時刻への予測の上限（100 ms）の中に、共通の表示時刻の予算 D が入ることを書く |
| 13.6節 | スマートフォンの待受を「立体視モードのLANの待受」に広げ、端末の種類（スマートフォン・描く側）、描く側のメッセージ（`hello`・`view`・`presented`・`ping`／`pong`）、上限を書く |
| 16.2節 | 実行設定に `remote_surfaces`（例：`{"B": {"budget_ms": 35}}`）を足す。描く側の起動の設定（ホスト・面・パックの場所） |
| 16.4節 | `stereo_3_phone` の機材を「前＝MacBook Pro、上＝iPad（Sidecar）、横＝MacBook Air（別のMacで描く）」にする |
| 18.2節 | 試験 **T65**（同じスナップショットからの絵が、ホストで描いた面Bと一致）、**T66**（共通の表示時刻・遅れた巡回を捨てる・抜けたときの状態、模擬の描く側で）、**T67**（描く側の接続の安全） |
| 18.3節 | 別のMacの面の遅れ（ホストの表示時刻に対する差 p95）と、全体の遅れに D が入ることを書く |
| 19章 | M14に「別のMacで描く面」の段を足す |
| 20.2節 | 予算 D の値、ペアリングの方法、パックの配り方を決める項目を足す |
| AGENTS.md | 待受の行に、同じLANの待受の2つ目の役（描く側、登録した1台、スナップショットと状態だけ）を足す。Windowの依存は増えない（OpenSSLは既にある） |

## 5. 作る量の見込み

| 部分 | 中身 | 量の見込み |
|---|---|---|
| 1. SPEC・AGENTS.md の改訂 | 4章の表 | 小（文書だけ） |
| 2. スナップショットの写し | `ViewFamily` から送る分の版付きの形（JSONかバイナリ）、読み書き、検査 | 小〜中（C++ 200〜300行、試験） |
| 3. 待受と接続（ホスト） | PhoneGateway の待受に描く側の役を足す（ペアリング、登録、時計合わせは使い回す）、送る頻度と上限、抜けたときの状態 | 中（C++ 400〜600行、試験） |
| 4. 共通の表示時刻（ホスト） | T_N の決定、眼の予測を T_N へ、面A・Cを T_N まで待って出す（`display_presenter_macos.mm`）、遅れた巡回の記録 | 中（C++/Obj-C++ 300〜500行） |
| 5. 描く側の役 | `--remote-surface`：接続、パックと面の設定を読んでハッシュを照合、受け取った写しで1面だけ描いて T_N に出す、状態の報告、自分の画面への理由の表示 | 中〜大（C++ 600〜900行） |
| 6. 試験 | 模擬の描く側（ループバック）、同じ写しから同じ絵（同じMacの上で画素一致）、時刻・捨てる・抜ける・安全 | 中（試験 600〜900行） |
| 7. Airでのビルドと入れ方 | Intelの macOS（2018年のAirは macOS 14 まで）で、HomebrewのOpenCV・FFmpeg・OpenSSLを入れてビルド。手順の文書 | 小（文書）。ただし利用者の操作と、動かないときの直しが要る |
| 8. 実機の測定 | 時刻コードで3面のスキューと、スマートフォンの位置→3画面 | 利用者と一緒に |

合計：C++で2,000〜3,000行と試験。今までの進め方なら、2〜3つのセッションに分けて（「2・3」「4」「5・6」）並べて進め、マージと実機の確認まで含めて数日分。

## 6. 先に確かめた方がよいこと（作る前に、小さく）

作る量が大きいので、全部を作る前に、次の2つを測ると無駄が減る。

1. **AirでWindowが動くか、どれだけ速く描けるか**：Airに今の `madoverse-window` をビルドし、浮島のパックを `--render-preview` か `--present` で出して、1440×900 の1面を
   60 Hzで描けるか（Intel UHD Graphics 617）を測る。描けなければ、出力の解像度を下げる案になる。
2. **Wi-Fiの往復時間の揺れ**：AirとこのMacの間で、数百バイトの往復時間を数分測り、p95・最大を見る。予算 D（と全体の遅れ）は、この値で決まる。
   p95が数十msを超えるようなら、ケーブル（Thunderbolt、またはUSB-CのLANアダプター2つ）を使う前提にする。

### 6.1 測った結果（2026-10-24、このMacBook Pro ⇄ MacBook Air、同じWi-Fi）

- Air：macOS 14.7、Intel Core i5-8210Y、コマンドラインツール・Homebrew（`/usr/local`）・git・python3 あり。このMacからSSHの鍵（`~/.ssh/madoverse_air`）で入れる。
- Wi-Fi：2台とも **2.4 GHz の2チャンネル（20 MHz幅）**。このMacは 802.11ax（−49 dBm）、Airは 802.11n（−54 dBm）。2台とも `awdl0`（AirDrop・Sidecar・Handoffの無線）が動いている。
- 往復時間（`scripts/measure-link-rtt.py`、SSHの上で512バイトを60件/s、3分、10,800件、届かなかった0件）：
  p50 148 ms、p90 397 ms、p95 592 ms、p99 1,701 ms、最大 2,154 ms。50 msを超えたのが 9,873件、100 msを超えたのが 7,627件。
- 比べるために ICMP の ping（0.1秒ごとに300回、Sidecarはつないでいない時）：平均 66 ms、最大 385 ms、標準偏差 68 ms、2.7% が届かなかった。
  ふつうの家のWi-Fiでは数msなので、**SSHの上の測り方の問題ではなく、このWi-Fiそのものが遅く揺れている**。
- 判定：このままのWi-Fiでは、別のMacで描く面も、スマートフォン→ホストの通信（13.6節、こちらもWi-Fi）も、受入値（p95 60 ms）に届かない。
  2.4 GHzの混み具合と、AirDrop・Sidecarの無線（`awdl0`）がWi-Fiの電波を時々よそへ切り替えることが疑わしい。5 GHzのネットワークへの切り替え、有線、`awdl0` を止めた上での再測定で確かめる。

- **5 GHzにつなぎ替えた後**（同じ日、2台とも36チャンネル・80 MHz幅。このMacは 802.11ax −55 dBm、Airは 802.11ac −58 dBm、`awdl0` は動いたまま）：
  - ping（300回）：平均 17 ms、最大 101 ms、標準偏差 22 ms、届かなかった0。
  - SSHの上の512バイト×60件/s×3分：p50 **8.5 ms**、p90 56 ms、p95 **81 ms**、p99 97 ms、最大 152 ms（届かなかった0）。10 ms超 3,530件、50 ms超 1,226件、100 ms超 41件。
  - 判定：真ん中の値はよくなった（片道で約4 ms）が、1割ほどが50 msを超える「尾」が残る。予算 D を尾に合わせると40 ms以上になり、受入値 p95 60 ms に届かない。
    尾の原因として `awdl0`（AirDrop・Sidecar・Handoffの無線の切り替え）を疑い、止めた上で測り直して確かめる（利用者の操作）。

- **5 GHz＋`awdl0` を2台とも止めた後**（`sudo ifconfig awdl0 down`、測り終わりまで2台とも inactive のまま）：
  - ping（300回）：平均 **7.3 ms**、最大 16 ms、標準偏差 1.4 ms、届かなかった0。
  - SSHの上の512バイト×60件/s×3分：p50 **7.4 ms**、p90 9.5 ms、p95 **11.4 ms**、p99 104 ms、最大 812 ms（届かなかった0）。30 ms超 181件（1.7%）、100 ms超 111件（1.0%）。
  - 判定：`awdl0` が尾の主な原因だった。片道の p95 は約6 ms なので、予算 D は 15〜20 ms で足りる見込み。残る1%ほどの大きな遅れ（100 ms超、最大0.8秒）の巡回は
    間に合わずに捨てることになり、その間は面Bだけ絵が止まる。`awdl0` を止めると無線のSidecarとAirDropが使えないので、iPadは有線のSidecarにする必要がある（確かめていない）。
  - 測った記録：`local/link-rtt/`（Git管理外）。

## 7. 危うい所

- **全体の遅れ**：スマートフォン→ホスト（Wi-Fi）、印から姿勢、描画、予算 D、表示が重なる。受入値の p95 60 ms は厳しく、D が 30 ms を超えると届かない見込みが高い。
  そのときは、受入値を見直すか、ケーブルでつなぐかを利用者が決める。
- **2018年のAirのGPU**：描画が60 Hzに届かないと、面Bだけ絵が粗くなる（巡回を間引く）。
- **macOSのバージョン**：Airは macOS 14 まで。Homebrewの版や、このMacで使っている OpenCV 5 との違いで、ビルドの直しが要るかもしれない。
- **パックを2台で同じに保つ手間**：最初の版は、利用者がパックをAirへ写し、Windowがハッシュで照合する。自動で配る仕組みは後回し。

## 8. 利用者に決めてもらうこと

1. この方式で進めるか（SPEC・AGENTS.md の改訂を含む）。
2. 先に6章の2つ（Airでのビルドと描画の速さ、Wi-Fiの揺れ）だけを測るか、いきなり作り始めるか。
3. 予算 D を測ってから決めてよいか（案：最初は 35 ms）。
4. パックをAirへ写す方法（AirDrop・`rsync`・USBメモリ）。

## 9. Thunderboltのケーブルでつなぐ場合の見直し（2026-10-26）

構成：前A＝MacBook Pro 14の内蔵画面、横B＝MacBook Air Retina 13（2018、このWindowの描く役）。2台をThunderboltのケーブルで直結する。
macOSは2台の間に「Thunderbolt Bridge」のネットワーク（`bridge0`）を作る。ケーブルは Thunderbolt 3／4 か USB4（40 Gbps）の表示のあるもので、充電用のUSB-Cケーブル（USB 2.0）ではつながらない。

### 9.1 止めた理由ごとに

| 止めた理由（2026-10-24） | ケーブルで | 残ること |
|---|---|---|
| Wi-Fiの遅れの揺れ（5 GHz＋`awdl0` 停止で片道 p95 約6 ms、ただし1%が100 ms超・最大0.8秒） | 直結のネットワークにはWi-Fiの混雑も `awdl0` の切り替えもない。往復は一般に1 ms未満の見込み（届いてから測る） | 予算 D は35 ms案から、Airの描画時間と画面の更新待ちで決まる約10 msへ。Wi-Fiの尾で巡回を捨てることもなくなる見込み |
| Airでのビルド（古いコマンドラインツール、HomebrewでIntelのmacOS 14がTier 3、OpenCVをAirの上で作り直す必要） | **このMacでAir向けに作って送る**。このMacのXcode（SDK 27、Apple clang 21）で `-arch x86_64 -mmacosx-version-min=14.0` の実行ファイルを作れることを確かめた（OpenGLの小さな試験。Airでの実行はまだ） | 描く役に要るものだけを入れる：描画（OpenGL）、パックの読込（GLB・画像）、TLS。OpenCV（core・imgproc・imgcodecsだけ）とOpenSSLを x86_64・macOS 14 向けにこのMacでソースから作る（このMacにcmakeが要る）。FFmpegは外す（立体視モードのパックは動画を持たない）。Airには何も入れない（Homebrewも使わない）。実行ファイルとライブラリ一式をSSHで写す |
| AirのGPU（Intel UHD Graphics 617）で1440×900を60 Hzで描けるか | 変わらない | 上の方法で作った描く役で、先に測る（6章の1） |

スマートフォン→MacBook ProはWi-Fiのまま（5 GHz＋`awdl0` 停止で p95 約11 ms、6.1節）。

### 9.2 構成で変わること

- 2画面（A・B）では、AirPlayもSidecarも使わない。AirPlayの受信とSidecarが同時に使えない制約（1章）に当たらないので、
  あとでiPadを上Cに加えた3画面（`stereo_3_phone`）もできる。ただし無線のSidecarは `awdl0` を使い、スマートフォンのWi-Fiに尾を作るので、iPadは有線のSidecarにする（確かめていない）。
- 待受：描く側の接続は、Thunderbolt Bridgeのインタフェース（`bridge0`）だけに結ぶ（ケーブルの先のAirしかいない）。TLS 1.3・ペアリング・登録した1台だけ・運ぶものの制限は、
  スマートフォンの待受（SPEC 13.6節）と同じ決まり。スマートフォンの待受（Wi-Fiの `en0`）とは別のインタフェースなので、2つ目の待受になる。AGENTS.md の待受の例外を広げる改訂が要る（4章の表の AGENTS.md の行を、この形に改める）。
- 画面の印（SPEC 10.7節）は、描く側も同じ描画器と同じ巡回の設定で描くので、そのまま出る。

### 9.3 コードなしで先に試せること：表示ページをケーブル越しに

2026-10-24の表示ページ（`/view/B`）は、2.4 GHzのWi-FiとSSHの転送で p50 200 ms・p95 492 ms、新しい絵は約10枚/s だった（[stereo-displays.md](stereo-displays.md) 4.4節）。
約10枚/sはWi-Fiの帯域（1枚 200 KB前後のJPEG）で決まっていたと見られ、ケーブルなら公開の上限の30組/sまで出る見込み。
遅れは、JPEGの作成と復号、30組/sの公開の間隔、ブラウザの表示で、50〜80 ms程度になると見込む（測っていない）。面間スキューの受入値（p95 33 ms）には届かない見込みだが、
コードを書かずに今日から2画面で遊べる構成になる。ケーブルが届いたら最初に時刻コードで測る（4.2節の手順。AirからこのMacへのSSHのポート転送を、`bridge0` のアドレスで張る）。

### 9.4 進め方の案

| 段 | 中身 | ケーブル | 量 |
|---|---|---|---|
| 0 | ケーブルでつなぎ、`bridge0` のアドレスを確かめ、往復時間（`scripts/measure-link-rtt.py`）と、表示ページの遅れ・スキュー（時刻コード）を測る | 要る | コードなし、30分ほど |
| 1 | Air向けの描く役のビルド（このMacで x86_64・macOS 14、OpenCVの一部とOpenSSLをソースから、FFmpegなし）。Airで浮島を全画面に出して1枚の描画時間を測る | 要らない（Wi-FiのSSHで写せる） | 中（ビルドの台本と、動画を外した描画のビルド） |
| 2 | 2〜8章の別のMacで描く面（予算 D は約10 msから、待受は `bridge0`）。模擬の描く側（ループバック）での試験 | 試験は要らない。実機の確認で要る | 2〜3つのセッション（C++ 2,000〜3,000行と試験） |
| 3 | 実機：時刻コードで2画面のスキュー、スマートフォンの位置→2画面 | 要る | 利用者と一緒に |

段1と段2の模擬の試験は、ケーブルが届く前に始められる。段1にはこのMacへのcmakeの導入（`brew install cmake`）と、OpenCVのビルドに1〜2 GBの空きが要る（2026-10-26の空きは17 GB）。

### 9.5 決めてもらうこと（2026-10-26）

1. ケーブル越しの別のMacで描く面で進めるか（SPEC・AGENTS.md の改訂、待受を `bridge0` に結ぶ2つ目の待受とすることを含む）。
2. ケーブルが届く前に段1（Air向けのビルドとAirの描画の速さ）を始めるか。始めるなら、このMacにcmakeを入れてよいか。Airは電源を入れ、リモートログインを開けておく。

### 9.6 段1の進み（2026-10-26）

利用者の了承（2026-10-26）：「ケーブル越しの別のMacで描く面で進めて。先に段1から。このMacにcmakeを入れてよい」。

- このMacに Homebrew の CMake 4.4.4 を入れた。
- `scripts/build-air-deps.sh`：OpenCV 4.12.0 の core・imgproc・imgcodecs・calib3d（features2d・flann）を、x86_64・macOS 14 向けの静的ライブラリとして組んだ（約3分、`local/air-build/opencv-x86_64`、取得の記録は [dependencies.md](../dependencies.md)）。
- パックの読込（`pack.cpp`）は `-DMADOVERSE_NO_FFMPEG` でFFmpegなしに組めるようにした（SHA-256はCommonCrypto、音の長さは調べず、動画のあるパックは読めない）。普段のビルドは今までどおり。
- `madoverse-render-bench`（`src/madoverse/render_bench_main.cpp`）：Windowの描画器で指定の面だけを描き、1巡回ずつ glFinish まで待った時間を測る（窓・カメラ・音・待受なし、眼は基準の眼のまわりをゆっくり揺らす、動きの時刻は1巡回60 Hz分ずつ）。
  `make air` で Air 向け（`build/air/madoverse-render-bench`、x86_64、minos 14.0、システムのフレームワークだけに依存）、`make build/madoverse-render-bench` でこのMac向け。
- MacBook Pro＋Airの2画面の仮の面の設定：`local/stereo-air/screens-stereo.json`（公表の寸法から。A＝1512×982、B＝Airの1440×900。置き方の値は仮）。

このMac（Apple M3、OpenGL 4.1 Metal）での基準：浮島（`stereo_island`）、画面の印あり、600巡回。

| 面 | p50 | p95 | 最大 |
|---|---|---|---|
| B（1440×900） | 0.71 ms | 0.81 ms | 0.99 ms |
| A＋B | 1.23 ms | 1.70 ms | 2.33 ms |

Airでの測定（2026-10-26の夜、利用者の帰宅後。一式をWi-FiのSSHで `~/madoverse-air/` へ写し、SSHの中で `run-bench.sh`。利用者はAirにログイン中）：
Intel UHD Graphics 617（OpenGL 4.1 INTEL-22.5.12）、浮島（MacBook Pro＋Air向けに作り直したもの）、画面の印あり、600巡回。

| 面 | p50 | p95 | p99 | 最大 | 16.7 ms超 |
|---|---|---|---|---|---|
| B（1440×900） | 6.26 ms | 7.23 ms | 7.64 ms | 14.88 ms | 0 |
| A＋B | 13.73 ms | 43.18 ms | 46.20 ms | 60.21 ms | 165 |

判定：Airが描くのはBだけなので、60 Hzに余裕がある（目安の p95 約8 ms以内）。予算 `budget_ms` は10 ms前後で足りる見込み（ケーブルの往復時間を測ってから決める）。
SSHの中でもOpenGLの文脈は作れた。

ケーブル（Thunderbolt、2026-10-26の夜）：つなぐとmacOSが2台に `bridge0` の自動のアドレスを付けた（MacBook Pro・Airとも 169.254.x.x。つなぎ直すと変わることがある）。
ケーブル越しのSSHのホストの鍵（ED25519 `SHA256:Bf/O4k…`）はWi-Fi越しのものと同じで、同じAir。ping（0.1秒ごとに20回）は平均0.44 ms・最大0.56 ms。
`scripts/measure-link-rtt.py`（SSHの上で512バイト×60件/s×60秒、3600件、届かなかった0件、`local/link-rtt/thunderbolt-run-1.json`）：

| 経路 | p50 | p95 | p99 | 最大 | 10 ms超 | 100 ms超 |
|---|---|---|---|---|---|---|
| Wi-Fi 5 GHz＋`awdl0` 停止（2026-10-24、6.1節） | 7.4 ms | 11.4 ms | 104 ms | 812 ms | — | 1.0% |
| Thunderboltのケーブル | 1.06 ms | 1.54 ms | 2.90 ms | 52.11 ms | 4件（0.1%） | 0件 |

判定：片道は1 ms弱で、Wi-Fiの尾（1%が100 ms超）はなくなった。Airの描画（Bの p95 7.23 ms）と合わせても予算10 msに入る。以下は2026-10-26の昼の記録。Airへ写す一式は `local/air-build/bundle/`（約11 MB：実行ファイル、面の設定、浮島のパック、`run-bench.sh`）。

帰宅後の手順：

1. Airを電源につなぎ、このMacと同じWi-Fiにつなぐ（ケーブルが届いていれば、ケーブルでつなぐだけでよい：Thunderbolt Bridge）。リモートログインは2026-10-24に開けたまま。
2. こちらから `rsync` で一式をAirの `~/madoverse-air/` へ写し、SSHで `run-bench.sh` を走らせる（Bだけと、A＋Bの2行）。
3. SSHの中ではOpenGLの文脈が作れないことがある。そのときは、Airのターミナルで `~/madoverse-air/run-bench.sh` を利用者が走らせ、出た2行を渡してもらう。
4. 判定の目安：Bの p95 が約8 ms以内なら60 Hzに余裕あり（描く時刻をそろえる予算 D を10 ms前後にできる）。16.7 msを超えるなら、出力の解像度を下げる（例：1152×720）か、印・雨粒を外して測り直す。

### 9.7 段2：別のMacで描く面の本体（2026-10-26）

利用者の依頼（2026-10-26）：「Airの測定を待つ間に、段2（別のMacで描く面の本体）を模擬の描く側での試験まで進めて。SPECとAGENTS.mdの改訂はコミットの前に見せて」。
SPEC（1.7、F63、7.1、7.3、10.7、13.7、16.2、18.2 T65〜T67、18.3、19 M14、20.2、20.3）と AGENTS.md（依存、待受の2つ目の例外、秘密のファイル、試験）は改訂案を書き、コミットの前に見せる。

作ったもの：

- `include/madoverse/remote_surface.hpp`・`src/madoverse/remote_surface.cpp`：巡回の写し（`RemoteViewSample`、ViewFamilyのうち動画のないパックの描画が読むものだけ。小数は17桁、ナノ秒は整数で往復し、約830バイト）、
  メッセージ（`hello`・`ping`・`presented`／`welcome`・`pong`・`view`・`notice`、厳しい読み、1件16 KiB・1秒300件）、時計合わせ（往復時間の最も短いもの、直近16回）、パックのSHA-256（全ファイル）、
  ホストの待受 `RemoteSurfaceGateway`（スマートフォンの待受の部品を使い回す：TLS・ペアリング・登録・WebSocket。結ぶのは指定のインタフェースだけ、同時に1台、送るのはまだ送っていない最新の写し）、描く側の接続 `RemoteClient`。
- Window：`runtime.json` の `remote_surfaces`、立体視モードでの待受の開け閉め、パックと面の設定の照合（場面が変わると更新し、合わない描く側は切る）、巡回ごとに写しを送る、
  描く側がつながっている巡回は自分の表示も T_N まで待つ、眼の予測を予算の分延ばす、状態 `experience.remote_surfaces`、API `POST /api/v1/remote/pairing`・`GET /api/v1/remote/devices`・`POST /api/v1/remote/devices/revoke`。
  ホストはその面も描いてFrameSetに入れる（FrameSetの決まりは変えない）。
- `madoverse-remote-renderer`（`src/madoverse/remote_renderer_main.cpp`、窓は `src/madoverse/remote_present_macos.mm`）：ペアリングの文か接続先のファイル（`link.json`、0600）でつなぎ、受け取った写しで自分の面を描き、T_N に出して報告する。`--headless` は窓を開かない（試験）。
  面の設定はホストと同じものをそのまま使い、描くのは指定の面だけ（画面の印のidと繋ぎ目は有効な面で決まるため。Bだけを有効にすると印のidがずれることを試験で見つけて直した）。
- Air向け：`make air` が `build/air/madoverse-remote-renderer` を作る（x86_64、macOS 14、OpenCV 4.12.0 と OpenSSL 3.5.9 を静的に、FFmpegなし）。パックの読込と接続の部品は `-DMADOVERSE_NO_FFMPEG` で、SHA と base64 を CommonCrypto と自前の実装にした。

試験（このMac、2026-10-26。模擬とソフト上の結果で、別のMacの面の実機の合格ではない、SPEC 0.5）：

| 試験 | 中身 | 結果 |
|---|---|---|
| `build/madoverse-remote-test` | 写しの往復（ビット単位、2^53より大きい整数）、厳しい読み、時計合わせ、パックのSHA-256、**T65**：浮島の3つの視点で、JSONを通した写しを別の描画器で描いた面Bがホストの面Bと1バイトも違わない、待受（ループバックの平文の試験用）：ペアリング・照合・同時に1台・写しと報告・時計・取消・不正なメッセージ | pass（77件） |
| `tests/madoverse_remote_check.py` | Window（立体視モード、浮島、Aを模擬の表示、Bを `remote_surfaces`、ループバックのTLS）と本物の `madoverse-remote-renderer --headless`：ペアリング、3秒の描画（T_N に出す・間に合わない数・時刻合わせ）、`link.json` の権限、状態、2回目は新しいトークンなし、パックの違いで断る（4005）、待受がHTTPとAPIに答えない、取消（4002）、窓モードで閉じる | pass |
| 同じ試験を Air向けの x86_64 版（Rosetta）で | `MADOVERSE_REMOTE_RENDERER=build/air/madoverse-remote-renderer` | pass |

`make madoverse-test`：pass（2026-10-26、このMac。`madoverse-remote-test` 77件、`madoverse_remote_check.py`、`madoverse-pack-test` の `remote_surfaces` の読み書きを含む）。
1回目は途中で別のセッションのコミット（24b6d39、アプリのモード画面）がこの作業ツリーに入り、`madoverse_modes_check.py` だけが古いビルドと食い違って落ちた。ビルドし直して全体を流し直し、すべて pass。
描く側の窓での表示（`--headless` なし）は、窓を開かない試験の決まりで not_run（Airで確かめる）。

帰宅後の試用の一式（git の対象外）：ホストは `local/stereo-air/`（面の設定、MacBook Pro＋Air向けに作り直した浮島 `library/stereo_island/1`、`runtime-remote.json`：`remote_surfaces` は `bridge0`、`B`、10 ms）、
Airへ写すのは `local/air-build/bundle/`（同じ面の設定と浮島、`madoverse-remote-renderer`・`madoverse-render-bench`、`run-remote.sh`・`run-bench.sh`）。

残ること：Airでの実機（描画の速さ、ケーブルの往復時間、窓での表示、2画面のスキューを時刻コードで）。予算 `budget_ms` はその結果で決める。

### 9.8 ケーブル越しの実機（2026-10-26の夜）

構成：MacBook Pro（ホスト）でWindowを立体視モード・浮島・基準の眼（`--mode fixed --eye 0.4512,0.3582,0.45`、`--present`、`local/stereo-air/runtime-remote.json`：`remote_surfaces` は `bridge0`・`B`・10 ms）。
Airは一式を `~/madoverse-air/` に置き、SSHから `madoverse-remote-renderer` を起動。ペアリングの文は `POST /api/v1/remote/pairing` で出してSSHでAirへ渡した（コードは画面とログに出さない）。

| 走らせ方 | 結果 |
|---|---|
| 窓（全画面）、ペアリングの文で（1回目） | fail：`tls_handshake`。同じ時のAir付属の `openssl s_client`（LibreSSL、TLS 1.3）と、同じ OpenSSL 3.5.9 で組んだ確かめ用の小さなクライアントはつながった。原因は分かっていない（再び起きたら調べる） |
| `--headless`、新しいペアリングの文で（5秒） | pass：ペアリング、写し334件のうち描いた333・間に合わない1、T_N からの遅れ p50 0.38 ms・p95 2.40 ms（最初の1件 610 ms）、描画 p50 9.03 ms・p95 10.21 ms、時計合わせの往復 0.44 ms |
| 窓（全画面）、登録済みのトークンで | つながった。ホストの状態（つながって数秒）：表示682・間に合わない7・8.3 ms超の遅れ38、遅れ p50 3.14 ms・p95 12.83 ms（窓ではAirの画面の更新 60 Hz を待つので最大1コマ遅れる）、描画 p95 10.34 ms |

メモ：Airの描画は、ベンチ（Bの p95 7.23 ms）より実際の描く側（p95 約10.3 ms）のほうが重い。予算10 msでは描き終わる前に T_N を過ぎることがあるので、13〜15 msにするのがよい（見え方を確かめてから決める）。

目視（利用者、2026-10-26の夜）：「Airに面Bの浮島が出ている。MacBook Proの面Aとつながって見える」。基準の眼のあたりから見て、2画面の浮島が繋ぎ目でつながって見えることを確かめた（目視の合格。画面間のずれ（スキュー）の測定ではない：時刻コードで測るのは not_run）。

### 9.9 スマホのアプリを入れた（2026-10-26の夜）

同じThunderboltのケーブル（USB-C）で一度だけiPhone 17 Pro MaxをMacBook Proにつなぎ、デベロッパモードをオンにして、`xcodebuild -allowProvisioningUpdates`（無料のチーム、`phone/ios/Config/Local.xcconfig`：git の対象外）で署名して `xcrun devicectl device install app` で入れた。
開発元を信頼した後に起動。ペアリングと画面の印での位置は [phone-markers.md](phone-markers.md) 9.6節。無料のチームのアプリは7日で切れる（Xcodeから入れ直す）。

### 9.10 置き方の補正を描く側へ（2026-10-26）

立体視モードの置き方の測り直し（SPEC 10.7節、[phone-markers.md](phone-markers.md) 10章）で決めた各面の補正を、ホストは `placement`（`{"v":1,"type":"placement","revision":N,"surfaces":[{"id":"B","r":[9],"t":[3]}]}`）で描く側へ送る。welcomeの直後（補正がなければ空のまま）と、補正が変わるたび。描く側は自分の面の設定のファイル（ホストと同じSHA-256）に当て直して描画器を設定し直す（大きさの変わらない面の描き先はそのまま使う）。補正は回転と1 m以内の並進だけを受け付ける。描く側の報告（`--report`）に受け取った回数 `placements` を足した。描く側のファイルは書き換えないので、Airで面の設定を写し直す必要はない。

試験：`madoverse-remote-test`（伝言の往復、回転でないもの・1 mを超えるものの拒否、つながっている描く側へすぐ届くこと、次のwelcomeの後にも届くこと）、`madoverse_remote_check.py`（保存した置き方で起動したホストから、本物の描く側が1回受け取る）。

メモ（2026-10-26）：`madoverse_remote_check.py` の「headlessの T_N からの遅れ p95 5 ms未満」は、この時のこのMacでは6.3〜6.8 msで落ちる。変更前（HEAD a55d223）を別の作業ツリーで組んでも同じ6.6 msだったので、今回の変更ではなく、このMacの今の状態によるもの（p50 4.7 ms。以前は p95 2.4 ms）。

### 9.11 ステージで替わるパックへついていく（2026-10-26の夜）

トリックアートのステージ（SPEC 6.10節、[trick-game.md](trick-game.md) 12章）でホストの場面が替わると、描く側のパックが合わなくなり `pack_mismatch`（4005）で切られる。登録済みの描く側（つながっていた・登録済みのトークンでhelloした）には、その知らせに `"pack":{"id","version","sha256"}` を添える（未登録には添えない）。`madoverse-remote-renderer --library DIR` は `DIR/<id>/<version>` を読み、SHA-256が同じなら場面を作り直して同じリンクでつなぎ直す（置き方の補正はwelcomeの後にまた届く）。報告に `packs_loaded` と最後の `pack` を足した。Airでは、ステージのパックを全部 `~/madoverse-air/stereo3/library` に写しておく。
最初の実機では、補正を受けた後のつなぎ直しで面Bの出力の大きさが壊れ（置き換えた `screens` の中を指していたポインタ）、ホストが `bad_message` で切った。大きさを値で持つように直した（`madoverse_remote_check.py` の `test_the_remote_follows_the_next_pack`）。直した後は、夕焼けから雪への切り替えにもついていった。
