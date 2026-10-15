# 作成・公開の確認

1. GitHubの個人アカウントに `portal-path-tracing` 等の作品用リポジトリを作成する。初期はPrivateを推奨。
2. このフォルダの内容をリポジトリのルートへ登録する。
3. Codexの `Work in > Cloud > Create environment` からリポジトリを選ぶ。
4. `CLOUD_SETUP_PROMPT.md` の指示を送り、依存導入と `make verify` を実行する。
5. OpenCV 4.6.0、2つの参考コードのビルド、EGLの描画確認を含む結果を確認する。
6. 作成画面のPublishで再利用可能な環境として確定する。
7. 新規タスクを開始し、`CODEX_START.md` を送って作品の実装へ進む。

リポジトリ作成と環境のPublishは、ファイル一式を作っただけでは完了しない。
作成結果が画面またはAPIで確認できるまでは未完了と記録する。

