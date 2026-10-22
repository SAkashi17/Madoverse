# Macを2面目にする（プロファイル baseline_l2_30_mac、M12）

M12の実機受入は、Ubuntu（このThinkPad、表示ホスト）の内蔵画面を面A、Macの画面を面Bにして行う（利用者の決定、2026-10-21）。
Windowは127.0.0.1でしか待ち受けないので、MacからはSSHのポート転送で1つのポートだけを使う（SPEC 7.2、13章）。IPや資格情報はリポジトリに書かない。

## 1. つなぐ（Macのターミナル）

Ubuntuと同じLAN（例：同じWi-Fi）にいること。以前はMacからのSSHが別ネットワーク経由でtimeoutした（SPEC 3章の記録）。

```bash
ssh -N -o ServerAliveInterval=15 -o ExitOnForwardFailure=yes -L 8765:127.0.0.1:8765 <ユーザー名>@<UbuntuのLANのIPアドレス>
```

- UbuntuのIPアドレスはUbuntu側で `hostname -I` の最初の値（2026-10-21は `192.168.0.x` の形）。UbuntuのSSHサーバーは動いている（ポート22）。
- つながらないとき：`ssh -v` で止まる場所を見る。timeoutなら同じネットワークにいるか、Ubuntuのファイアウォール（`sudo ufw status`）を確かめる。
  外出先などLANが別なら、VPN（Tailscale等）でつなぐかは利用者が決める（Madoverseは外部サービスを使わない）。
- 転送が生きている間だけ表示できる。切れても窓は止まらず、表示ページが自動で再接続する（SPEC 14.5）。

## 2. 表示する（Mac）

```bash
caffeinate -d &                                              # 画面を眠らせない
open -a "Google Chrome" --args --kiosk http://127.0.0.1:8765/view/B   # 全画面。Safariなら開いてから「全画面で開始」
```

- 面Aは、Ubuntuのブラウザで `http://127.0.0.1:8765/view/A` を開き「全画面で開始」。
- コントロールページ `http://127.0.0.1:8765/control` はどちらのブラウザからでも使える（Macからの取込の操作もこの1ポートで足りる）。

## 3. 画面の設定

`screens.json` の面Bに、Macの画面の実寸と位置を入れる（[screen-measurement.md](screen-measurement.md)）。Macの画面の画素数は
表示ページが自分の大きさを知らせるので、面の出力は960×640のまま（プロファイルの条件）。ベゼルの幅と、2つの画面の角度・すき間を測る。

## 4. このプロファイルで特に測ること

| 項目 | 理由 |
|---|---|
| 面間の表示時間差（p95 33 ms） | 面BはSSHとネットワークを通るので、面Aより遅れやすい。外部カメラで両画面の組番号を同時に撮る（[foundation-installation.md](foundation-installation.md)） |
| 動作から表示まで（p95 100 ms） | 面Bの経路の遅れを含めて |
| 表示ページの切断と復帰 | SSHの転送を切って張り直し、組の取り違えがなく戻ること |

結果は `baseline_l2_30_mac` として記録し、`local`（外部モニター）の結果とは混ぜない（SPEC 18.3）。
