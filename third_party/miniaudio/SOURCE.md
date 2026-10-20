# miniaudio（取り込んだ版）

| 項目 | 値 |
|---|---|
| 版 | 0.11.21（`MA_VERSION_MAJOR/MINOR/REVISION` = 0/11/21） |
| 取得元 | `https://raw.githubusercontent.com/mackron/miniaudio/0.11.21/miniaudio.h`、同 `LICENSE`（タグ `0.11.21`） |
| 取得日 | 2026-10-20 |
| SHA-256 `miniaudio.h` | `6b2029714f8634c4d7c70cc042f45074e0565766113fc064f20cd27c986be9c9` |
| SHA-256 `LICENSE` | `d9dd1ea2752647ac5570a514c59125ce0cba4cdb9b6f6ee379f59a481603af29` |
| ライセンス | Public Domain（Unlicense）またはMIT No Attribution の選択 |
| 用途 | 環境音の出力と、出力デバイスの時計（SPEC 11.3、F45）。再生ライブラリ（ALSA・PulseAudio・PipeWire）は実行時に読み込むため、開発用ヘッダーは不要 |

ハッシュは取得時に測った値（取得元はこの値を公開していない）。更新するときは版・ハッシュ・取得日を書き換え、`docs/dependencies.md` も直す。
ファイル自体は変更しない。実装は `src/madoverse/miniaudio_impl.c` で、使わない部分（デコーダ・エンコーダ・エンジン等）を無効にしてビルドする。
