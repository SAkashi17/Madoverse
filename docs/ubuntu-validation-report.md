# Ubuntuでの初回検証 — 2026-10-19

対象コミットは `04185b3452836f0e60897d3882d61729b9f55f48`、ブランチは `work`。
`~/Downloads/ubuntu-handoff.bundle` から既存ファイルのない
`<ãªãã¸ããª>` へcloneした。親ディレクトリの既存コードは変更していない。
AGENTS.md、SPEC.md、README.md、implementation-audit.md、UBUNTU_HANDOFF.md、validation-report.mdを確認した。

## 検証環境と境界

今回の実行先はUbuntu 24.04.3 LTS、x86_64、g++ 13.3.0、OpenCVヘッダー・実行時4.6.0。
以前のDebian 13クラウド検証とは別の実行結果である。ただしCodexの制限付きセッション内であり、
UbuntuホストのGPU・物理ディスプレイの受入完了を意味しない。
`/dev/dri` は見えず、ソフトウェア強制変数を設定しない起動でも
Mesa llvmpipe (LLVM 20.1.2, 256 bits)、OpenGL 4.5 Coreが選ばれた。

ビルド依存はシステムへ導入済みで追加導入は不要だった。curlは未導入。
`sudo -n true` はno-new-privileges等の制限で失敗し、APTによる追加導入は実施できていない。
HTTP採取にはPython標準ライブラリを使う準備をしたが、`socket.socket()` 自体が
`PermissionError: [Errno 1] Operation not permitted` となるためloopback配信も実行できない。
自動承認制約上、このセッションでネットワーク制限の解除は要求できない。

## 実行結果

| 手順 | 結果 |
|---|---|
| `make -j2 all` | pass、終了0 |
| `make doctor` | pass、終了0。C++17、OpenCVヘッダー/実行時4.6.0、JPEGを確認 |
| `make verify` | fail、終了2。test、doctor、smoke-gl、reference-build、native-test、render-testは成功。stream-testのHTTP socket作成で失敗し、その後のintegrationへは進まない |
| Node模擬DOM試験 | pass。遅延decode、resize、64bit frame ID等。実ブラウザ試験ではない |
| `make integration`（失敗範囲の確認として別途実行） | fail、終了2。ポート選定のsocket作成時にEPERM |
| 1面 `--check-config` → `--serve` | 設定は終了0。配信起動は `HTTP socket failed`、終了1 |
| 1面、配信なし30巡 | pass、終了0、AのPNG/PFM/metrics/environment/cyclesを保存 |
| 2面 `--check-config` → `--serve` | 設定は終了0。配信起動は同じ理由で終了1 |
| 2面、配信なし30巡 | pass、終了0、A/BのPNG/PFMとログを保存 |

各起動は1面の終了後に2面を実行した。共通の引数は次の通り。

```bash
./scripts/run.sh --config config/sample/one_screen.json --check-config
./scripts/run.sh --config config/sample/one_screen.json \
  --mode mouse --scene calibration_grid --render-mode preview \
  --output-width 320 --internal-scale .5 --frames 0 \
  --serve --port 8080 --output local/ubuntu-first/one/serve
```

配信なしの代替試験は `--serve --port 8080` を外し、`--frames 30`、
`--output local/ubuntu-first/one/offline` とした。
2面ではconfigを `config/sample/l_two.json`、出力の `one` を `two` に置き換えた。
完全な引数と終了コードは保存した `launch-results.json` にある。
ソフトウェア強制変数 `LIBGL_ALWAYS_SOFTWARE` は起動時未設定。
verify内のEGL試験は手順どおり明示的なソフトウェア描画である。

両試験で面ごとに30フレームを描画・JPEG圧縮し、全ログ行の `renderable` はtrue。
2面の全30巡について眼番号・眼座標・シーン時刻・開始ns・layout revisionの一致を確認した。
`nonfinite_diagnostic_values` は両試験とも0。保存PNGを目視し、黄色の枠、格子、色付き棒を確認した。
未校正サンプルによる画像確認であり、実画面の上下・色・継ぎ目の合格判定ではない。
配信起動は失敗しているため、稼働中status/surfaces/HTTP metricsは未取得。
無限起動をSIGTERM/Ctrl+Cで正常終了する試験も未達で、有限30巡の正常終了と区別する。

## 証拠と未達項目

コミット対象の非個人データ・実行ログは [validation/ubuntu-2026-10-19](validation/ubuntu-2026-10-19/) に保存した。
SHA256SUMSで各ファイルを照合できる。サンプル固定眼のcyclesのみ含み、本人画像・実測校正・認証情報は含めていない。
全生成物（PFMを含む）はGit除外の `local/ubuntu-first/`、自動試験生成物は `artifacts/` に残る。

Intel GPU選択・性能、HTTP実配信、Ubuntu/Macブラウザ全画面、マウス操作、切断復旧、SSH転送、
実寸校正、継ぎ目、実カメラ、YuNet実モデル、総遅延、面間表示差、10分連続試験は未検証。
固定モデルの取得は今回のカメラなし初回検証に含めていない。
旧2面水槽は未提供のまま `blocked_missing_source` とし、ホストにある別パスのコードを流用・同一視していない。
状態は引き続き `in_progress`。`software_complete` / `installation_validated` は宣言しない。

次は `/dev/dri` とloopback socketが使えるUbuntu側の通常端末で同じcheckoutの `make verify` と
上記の1面→2面配信を再実行し、UBUNTU_HANDOFF.mdに従ってブラウザ・API・正常停止を確認する。
既存ログを上書きしない別の出力ディレクトリを使う。Macや実寸・カメラの受入はその後に個別記録する。
