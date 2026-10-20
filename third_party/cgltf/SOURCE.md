# cgltf（取り込んだ版）

| 項目 | 値 |
|---|---|
| 版 | 1.15（`cgltf.h` の `Version: 1.15`） |
| 取得元 | `https://raw.githubusercontent.com/jkuhlmann/cgltf/v1.15/cgltf.h`、同 `LICENSE`（タグ `v1.15`、タグオブジェクト `bbeb5b0b070ddacddac6852fb72143eb68454937`） |
| 取得日 | 2026-10-20 |
| SHA-256 `cgltf.h` | `e378a21c084bf1f288bb799de827bb26906efb024255f1ecf1705ea13f11c6ec` |
| SHA-256 `LICENSE` | `f619925f80ef862497aaf8e8155ef218fa6a2190055129523ca3df9119a9ba95` |
| ライセンス | MIT |
| 用途 | 風景パックの最小GLB読込（SPEC 6.2、12.4、M5）。三角形・位置・UV・頂点色・基本色と基本色テクスチャだけを使い、自発光として描く |

ハッシュは取得時に測った値。更新するときは版・ハッシュ・取得日を書き換え、`docs/dependencies.md` も直す。ファイル自体は変更しない。
実装は `src/madoverse/cgltf_impl.c` で1回だけコンパイルする。
