# Madoverse M5 記録：奥行き付きパック

実施日：2026-10-20。ブランチ `madoverse-phase1`。仕様：[SPEC.md](../../SPEC.md) 第6章、7.2節、11.4節、12.1〜12.3節、13.3節、14章、18.1節、19章 M5。
試験は表示ホスト（ThinkPad T14 Gen 6、Ubuntu 24.04.3、Mesa Intel(R) Graphics (ARL)）で実行した。自動試験はソフトウェア描画（llvmpipe）と
miniaudioの無音デバイスで、GPUの欄だけIntel GPUで測った。物理画面・ブラウザ・実スピーカー・実写の素材での確認は行っていない。

## 1. 作ったもの

| 対象 | ファイル | 内容 |
|---|---|---|
| パック形式 | [pack-format.md](pack-format.md)、`schemas/manifest-v2.schema.json`、`include/madoverse/pack.hpp`、`src/madoverse/pack.cpp`、`json.cpp` | manifest v2の読込と規則（厳密なJSON、未知のキーの拒否、表現と奥行きレベルの対応、`T_W_S`、参照、範囲、時刻）。内容の検査（ファイル・ハッシュ・寸法・2:1・乗算済みの誤り・動画のフレーム表とループ長・RGBとマットの時刻・メッシュ・画面面より手前の形状・品質値とマスク・来歴）。`.mesh` とGLB（cgltf 1.15）。画像のlinear化（straight・premultiplied・マスク）。読み取り専用のライブラリ（`library.json` のゴミ箱・お気に入り・タグ・順序）。P7／P15。`--video` 用の平面動画パック（D0） |
| シーン準備 | `include/madoverse/scene.hpp`、`src/madoverse/scene.cpp` | 形状をWへ、画像をlinearの乗算済み（マスクは被覆率）とmip段まで（CPU、2×2平均）、動画を「動画＋マット」の組にまとめる |
| 描画 | `src/madoverse/scene_gl.hpp`、`scene_gl.cpp`、`raster.cpp` | 方向背景（画面の長方形を通る視線から正距円筒）、不透明ノード、透過ノード（眼からの距離で奥から、乗算済みのブレンド）、動的マスク、マット、GLBの頂点色、暗転、被覆検査モード（穴・硬いレイヤー端・裏面）。シーンの転送は時間制限付きで少しずつ。描画器ごとにEGLコンテキストを有効化し、共有のEGLディスプレイは最後の1つだけが終了する |
| 再生 | `src/madoverse/playback.cpp` | 複数の動画（RGBとマット等）の画像をそろえて変える。風景の切替での音のフェード |
| 表示コア | `src/madoverse/window_app.cpp`、`window_main.cpp`、`http.cpp`、`runtime.cpp`、`tracking.cpp` | 風景の切替（別スレッドで準備→暗転0.25秒の間に転送→巡回境界でcommit→明転0.25秒、失敗時は旧風景）。ライブラリAPI、`/control`、セッショントークン、追跡のOn／Off（基準眼位置）、パックの観察範囲を眼の判定に加える、起動時の風景（`last_used`・`none`・ID）、`--pack`・`--scene`・`--library`・`--output-png`、`--render-preview`（F50）、`--validate-pack` |
| ページ | `web/madoverse/control.html`、`control.js`、`control.css`、`view.html`、`view.js` | コントロールページ（いまの風景と奥行きの区別、再生・位置・ループ・音量・消音、ライブラリ、追跡、面のページ、Studio停止の表示）。表示ページはトークンを付けて送り、buffering を短く通知 |
| 基準パック | `src/madoverse/window_lab_main.cpp`、`make window-lab` | window_lab（[pack-format.md 8章](pack-format.md#8-基準パック-window_lab)） |
| 依存 | `third_party/cgltf/`（1.15、ハッシュは `SOURCE.md`） | [dependencies.md](../dependencies.md) |

## 2. 試験と結果

| コマンド | 結果 |
|---|---|
| `./build/madoverse-pack-test` | pass：93項目（JSON、manifestの規則、メッシュ・GLB、alpha、内容の検査、ライブラリ、P7／P15） |
| `LIBGL_ALWAYS_SOFTWARE=1 ./build/madoverse-scene-test`、同（Intel GPU） | pass：55項目（T05b、T06b、T19、T20、方向背景、GLB、暗転） |
| `LIBGL_ALWAYS_SOFTWARE=1 ./build/madoverse-render-test`、同（Intel GPU） | pass：463項目（M4の動画の試験を、平面動画パックの経路に移して継続） |
| `node tests/madoverse_control_client_test.js`、`node tests/madoverse_view_client_test.js` | pass（模擬DOM：コントロールページの操作とトークン、表示ページのトークン） |
| `python3 tests/madoverse_scene_app_check.py` | pass：9件（実際のサーバーとHTTPで：T13、T18、T29、T31、T51、起動時の風景、F50の一致、検査CLI、スキーマとの対応） |
| `python3 tests/madoverse_window_app_check.py`、`madoverse_media_app_check.py` | pass：6件、7件（M3・M4の試験。動画はD0のパックの経路を通る） |
| `make madoverse-test` | pass（7分19秒） |
| `make verify` | pass（終了0、3分10秒、警告なし）。既存の試験・M1〜M4の試験を含む |

| ID | 内容 | 判定 |
|---|---|---|
| T05b | 近景（z −0.2）と遠景（z −3）の正方形が独立の投影の位置に出る（1.5px以内）。眼を0.2m動かしたときの画面上の移動が、予測（近景 0.2/1.0、遠景 3/3.8 × 0.2m × 1600px/m ＝ 64px、253px）と2px以内で一致し、遠景のほうが大きい。画面面より手前の部分は描かれない | pass |
| T06b | L字2面の継ぎ目の両側で、画素の色が独立の視線と壁の交点の (u, v) と一致（±3）。動画の面はA・Bとも同じフレーム | pass |
| T13 | パックの観察範囲がscreensの範囲に加わる：範囲内の眼はそのまま、範囲外は `outside_eyebox` で基準眼位置を全面で保持 | pass |
| T18 | 切替で組の情報のパックが1回だけ変わり、以後に前の風景の組がない。contentEpochが進む。検査に失敗するパックでは旧風景を保ち理由を出す。媒体のないパックでは再生操作が409 | pass |
| T19 | straight alpha 50%の白を黒の上に：linear lightで混ざる（188、128ではない）。縮小した透過レイヤーの縁が暗くならない（最暗255）。マット動画の被覆率と動的マスクの混合がlinear lightで期待値±3。マットのフレーム時刻が違う組と、乗算済みでない乗算済み画像は検査で拒否。1つの組でRGBとマットは同じフレーム | pass |
| T20 | window_labをL字2面・3面・4面のP15から：穴・硬い端・裏面が0。背景のない場合の穴、見えている硬い端、裏向きの面を検出し、黒い素材は穴に数えない | pass |
| T29（パック） | window_labで記録→再生：対応する巡回のパック・版・素材時刻・PTSベクトル・眼が一致（不一致0） | pass |
| T30 | foundation_lab（組み込み。M1〜M3の試験）とwindow_lab（検査CLIで合格）。平面動画で代用していない（D0は奥行きなしと表示） | pass |
| T31 | 風景の選択、再生・一時停止、シーク、ループ、音量、消音、追跡のOn／Off、全画面（表示ページ、M3）、短い通知。Studio停止中も使える（フェーズ2の減衰を除く） | pass（ソフトウェア。実ブラウザでの操作は未実施） |
| T51（Window側） | トークンなし・誤ったトークン・別のOrigin・別のHost（GETを含む）を403で拒否し、切替・追跡変更が起こらない。正しいOriginとトークンは受ける。CORSヘッダーを返さない | pass（nonce・Studio中継の項目はStudio側でM6以降） |
| F50 | プレビューCLIの画像が、同じ眼・同じ時刻の実表示の画像（JPEG化前）と画素ごとに差1以内（組番号の領域を除く） | pass（T45のWindow側） |

## 3. 調べて直したこと

1. **レイヤーの縁の点線**：被覆の検査がwindow_labの全レイヤーの外周に1画素の「硬い端」を見つけた。描画を見ると暗い点線が出ていた。
   シェーダーが「素材の範囲内なら読む」という画素ごとの条件の中でテクスチャを読んでおり、縁にかかる2×2画素で微分が未定義になって
   粗いmip段（素材全体の平均色・平均alpha）を読んでいた。読み込みを条件の外へ出して解消した（SPEC 12.1に記録）。
2. **水面の端**：その後もwindow_labの中景の水面が素材の縁まで不透明で、近い眼から下端と左右が見えていた（本当の硬い端）。
   レイヤーを縁の内側で0へ落とすように作り直した。
3. **閉じた立体の稜線の裏面**：llvmpipeで、GLBの四角錐の稜線上に裏面の画素が1〜2個数えられた（表と裏の深度が同じで両方通る）。
   被覆の描画だけ、裏面の深度をわずかに奥へずらした。
4. **風景の切替で描画が止まる**：llvmpipeで最大420ms、Intel GPUで最大51ms巡回が止まった。大きな画像のmipmap生成と、
   全テクスチャ・フレームバッファの確保を1回の呼び出しで行っていた。mip段をCPUの準備側で作り、確保も1個ずつ時間制限付きにして、
   Intel GPUで5回の切替を通して最大36.5ms（2周期 66.7ms以内）になった。llvmpipeでは、シェーダーの変種を初回使用時に
   コンパイルする時間（試験ではキャッシュ無効）が残る。ソフトウェア描画の試験は停止の検出だけにしている。
5. **起動直後の計測値**：最初の計測値にHTTPの数が入っていなかった（サーバーを作る前に作っていた）。順序を直した。

## 4. 事前計測（Intel GPU、ブラウザなし、受入ではない）

計測時、ノートPCは**バッテリー駆動**（電源プロファイル balanced、EPP balance_power）で、Firefoxが動いていた（負荷平均約5）。
M3・M4の数値（AC電源）とは比べられない。同じ条件で続けて測った比較だけを記す。

| 構成 | 公開 | 間隔 p95／最大 | 備考 |
|---|---|---|---|
| 2面、window_lab | 29.90〜30.00組/s | 38.7〜38.9／40.9〜46.4 ms | 動画の新規フレーム 23.9Hz（24fps）、シーンのGPUメモリ 45.5MB |
| 2面、foundation_lab（同じ条件で交互に） | 29.91〜29.97組/s | 38.6〜39.1／40.7〜44.7 ms | パックの描画で公開のばらつきは増えていない |
| 4面、window_lab | 29.99組/s | 35.3／36.7 ms | |
| 2面、5回の風景切替 | 29.9組/s | 巡回開始の間隔 最大36.5 ms | 3章の4 |

受入値（公開間隔p95 36.7ms以下）はAC電源・性能プロファイルの条件をそろえて、M7で測り直す。

## 5. ゲートの判定

| ゲート | 判定 | 根拠・残り |
|---|---|---|
| window_software_complete | **pass**（T33は模擬シンクでの判定） | F01〜F29の必須、F45、F50、F43・F44・F46・F49のWindow側を実装。T01〜T33のフェーズ1の項目とT51のWindow側がすべて合格（T01〜T13・T22〜T28・T32：M1〜M3、T14〜T17・T21・T33：M4、T05b・T06b・T13・T18〜T20・T29・T30・T31・T51：M5）。T33はアプリ内の模擬の仮想シンクで測った（OSの音声経路を通した録音は未実施）。条件付きのF29（RGB-D）・F48（仮想窓枠）は採用していない |

ソフトウェアでの合格であり、実機の見え方・遅延・スキュー・色・音の確認（installation_validated）は含まない。

## 6. 未実施・持ち越し

| 項目 | 状態 | 次 |
|---|---|---|
| 実ブラウザでのコントロールページと表示ページの操作 | not_run（模擬DOMとHTTPでは確認） | M7の通し確認 |
| 物理画面での window_lab の見え方（視差・継ぎ目・色・遮蔽解除） | not_run | M8。手順は [window-installation.md](window-installation.md) |
| OSの音声経路（PulseAudio／PipeWireの仮想シンク）を通したT33 | not_run | M7（音声サーバーの設定を一時的に変えるため、立ち会いのうえで） |
| AC電源・性能プロファイルでの公開間隔の再計測 | not_run | M7 |
| 仮想窓枠（F48）、RGB-D（F29） | 未採用（条件付き） | 必要になったら |
| Studio中継（`/studio/api/*`）、nonce、取込 | 未実装 | M6 |

## 7. 次

M6（取込経路）：ジョブキュー、Importer（取込フォルダ、調査・区間選択・正規化・画角と向き、360度）、ローカルの深度推定・レイヤー・補完・外挿・
メッシュ化、被覆計画、パック化（この形式）、プレビュー（F50）、ライブラリ登録、Studio中継、モック供給元。`ffmpeg` コマンドと
`python3-venv` の導入（管理者権限）が必要。
