# 依存・参照とライセンス

新本体はこのリポジトリでC++17 / GLSLとして実装した。Unity、Vulkan、WebGPU、GLEW、GLUTを新本体の描画APIには使用しない。

| 対象 | 使用した版・範囲 | 出典・ライセンス |
|---|---|---|
| OpenCV | 4.6.0、FileStorage、PnP、校正、YuNet API、JPEG | OpenCV 4.6.0 / Apache-2.0。YuNetモデルの実体は未提供 |
| EGL/OpenGL | 3.3 Coreのフラグメント／FBO／PBO／同期／timer query | KhronosのAPI・ヘッダー。Mesaの実体版は環境診断へ記録 |
| Debianローカル依存 | `scripts/native-packages.lock.json` の100パッケージ | URL、版、実SHA-256を固定。各著作権・ライセンスは展開先 `local/sysroot/usr/share/doc/*/copyright` |
| 旧試作 | `reference/` の初期提供ファイル | 新本体へソースを丸ごと移植せず、提供時の状態を維持。出所の記録は `reference/README.md` |
| One Euro、非対称投影、SVGF等 | 数式・方式の参考。各公式実装のソースは取り込んでいない | SPEC §19のR02/R05/R06等。限定的な自前実装で、論文や公式ライブラリの完全移植を表明しない |
| SHA-256 | FIPS 180-4の手順によるローカルファイル検査 | モデルmanifestの内容を実バイトと照合する自前実装。既知ベクトルを試験 |

モデルを取得する場合はOpenCV Zooコミット `7e062e54cf5410c09b795ff71b4a255e58498c79` と実際のモデルの利用条件を確認し、実体ハッシュを記録する。モデルの未提供状態でそのハッシュや利用確認を架空に作らない。通常起動では外部モデル・JSを取得しない。
