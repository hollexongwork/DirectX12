# プロシージャル地形 設計書 (フェーズ 1)

**対象ブランチ:** `Procedural` (基点 `4b82fd5` ContentDrawer)。
**スコープ:** fBm ハイトフィールドの地形を実行時に生成し、既存のスタティックメッシュ描画経路 (ベースパス / シャドウマップ / Velocity / DXR BLAS) にそのまま載せる。Details での編集、`.level` / INI への保存、ワールド XZ → 地表高さのクエリ API を含む。
**前提:** 単位はメートル、Y アップ、左手系。表面は時計回り、接線 = +U (ProceduralMeshGenerator.h の規約)。

---

## 0. 決定事項

1. **既存の `FProceduralMeshBuilder::CreateTerrain` を使う。** 未使用だった fBm ハイトフィールド生成器に、平坦化マスク / ノイズオフセット / `Sanitize` / `ComputeHash` / ハイトマップ出力を足しただけで、頂点配置 (`CreateParametricSurface` の行優先格子) と法線 / 接線の計算は変えていない。
2. **地形は `ATerrain` (AStaticMeshActor 派生) 1 体 = `FProceduralTerrainParams` 1 組。** ATree と同じ規約: メッシュは `FAssetManager::CreateProceduralMesh("Terrain_<パラメータハッシュ>")` で共有し、再生成はフレームの外 (`Tick`) で行う。Details / INI / `.level` からの変更は `RequestRebuild()` で予約する。
3. **中央は平地。** 原点から `FlatRadius` (既定 14 m) の円内は高さ 0、そこから `FlatFalloff` (既定 16 m) の幅で smoothstep により本来の高さへ戻す。テーブル (±8 x ±3.5 m)、石像、焚き火 (4, -7.9)、木 (-8.5, 8.5)、Manny はそのまま平地に残る。平地の高さが 0 なのは旧 `AField` クアッド (Y = 0) と同じ基準に揃えるため。
4. **Mesh Distance Field には寄与しない。** 1 メッシュの SDF は 64³ 固定 (`DF_VOLUME_RES`) なので 200 m の地形では 1 ボクセル 3 m になり、DF シャドウ / SW Lumen のノイズ源になるだけ。`UPrimitiveComponent::SetAffectDistanceFieldLighting(false)` と `FProceduralMeshSection::bAffectDistanceField = false` の両方を立てる (後者でベイクそのものが走らない)。結果、地形は DF シャドウを落とさず、Lumen のカードも持たない (GI は Screen Probe の受け側だけ)。影はシャドウマップ (CSM 100 m) が担う。地形を GI に参加させるにはハイトフィールド専用のトレース (UE の Landscape 相当) が別途必要で、これはフェーズ 1 の対象外。
5. **ハイトマップを保持し、高さクエリを提供する。** `CreateTerrain(Params, &OutHeightmap)` が格子点の高さを行優先 (行 0 = +Z 端、列 0 = -X 端) で返し、`ATerrain` が `FTerrainHeightfield` (shared_ptr) として持つ。`ATerrain::GetHeightAt(WorldX, WorldZ, OutWorldY)` はアクターのトランスフォームの逆行列でローカルへ戻し、双線形補間した高さをワールドへ戻す。同じハッシュの地形がキャッシュから取られたときはモジュール内の表 (`g_TerrainCache`: 統計 + ハイトマップ) から復元し、無ければ作り直す。表は `RebuildTerrain` のたびに `FAssetManager` にもう無いメッシュの分を捨てる。
6. **保存は `[Actor.N]` の `Terrain.*` キー。** `SettingsManager::WriteTerrainParams / ReadTerrainParams` (キー名 = フィールド名、`XMFLOAT2` は Float3 の xy)。`ULevel` は `WriteActorSection / ReadActorSection` を通るので `.level` も同じキー群。既存キーは変えない。
7. **`AField` は残し、Picnic.level では非表示 (`C0.Visible=false`) にした。** 平地の高さ 0 と Y = 0 のクアッドが同じ面になり Z ファイトするため。`Basic.level` (New Level のテンプレート) は変えていない。地形が要るレベルは Outliner の Add Actor → `ATerrain` で足す。

---

## 1. 構成

| ファイル | 内容 |
|---|---|
| `ProceduralMeshGenerator.h/.cpp` | `FProceduralTerrainParams` (NoiseOffset / FlatRadius / FlatFalloff / GeneratorVersion / Sanitize / ComputeHash 追加)、`FProceduralMeshBuilder::EvaluateTerrainHeight`、`CreateTerrain(Params, OutHeightmap)` |
| `Terrain.h/.cpp` | `FProceduralTerrainStats`、`FTerrainHeightfield` (SampleLocal)、`ATerrain` |
| `ActorClassRegistry.cpp` | `RegisterClass<ATerrain>()` (AField の次 = Add Actor メニューの並び) |
| `SettingsManager.h/.cpp` | `ActorSnapshot::bTerrain / Terrain`、Capture / Apply / Write / Read |
| `ImGuiManager.h/.cpp` | `DrawProceduralTerrainSection` (Details。統計 / カメラ直下の地表高さ / Seed / Size & Resolution / Relief / Flat Centre / Vertex Colour) |
| `Saved/Levels/Picnic.level` | `[Actor.19] ATerrain` 追加 (NumActors 20)、`[Actor.7] AField` を非表示 |

### 1.1 高さ関数 (`EvaluateTerrainHeight`)

```
h = FBM2D((x + NoiseOffset.x) * Frequency, (z + NoiseOffset.y) * Frequency, Octaves, Lacunarity, Persistence) * HeightScale
r = sqrt(x² + z²)
t = saturate((r - FlatRadius) / max(FlatFalloff, 1e-3))      (FlatRadius > 0 のとき)
h *= t² (3 - 2t)
```

`FBM2D` は改良 Perlin のオクターブ合成を振幅合計で正規化したもの ([-1, 1])。同じ `Seed` / パラメータからは常に同じ地形 (CPU、決定的)。

### 1.2 既定値 (`ATerrain` のコンストラクタ)

| パラメータ | 値 | 意味 |
|---|---|---|
| Width / Depth | 200 m | 1 枚のメッシュ |
| SubdivisionsX / Z | 200 | 1 m 格子。40,401 頂点、80,000 三角形 |
| HeightScale | 14 m | 起伏 ±14 m |
| Frequency | 0.010 /m | 最大の起伏の周期 ~100 m |
| Octaves / Lacunarity / Persistence | 6 / 2.0 / 0.5 | 最小の成分の周期 ~3 m (1 m 格子で解像できる) |
| FlatRadius / FlatFalloff | 14 m / 16 m | 中央の平地 |
| UVTiling | 50 | 4 m ごとに 1 タイル |
| テクスチャ | `coast_sand_02_diff/nor` | ARM は無し → マテリアルの Roughness 0.9 / Metallic 0 (GeometryPS の ARM = 0 フォールバック) |

`Sanitize` の上限: 分割数 1000 (頂点 ~1M)、オクターブ 12、Lacunarity [1, 8]、Persistence [0, 1]。

---

## 2. 検証 (2026-12-07、Release)

- ビルド: 警告 0 / エラー 0。
- `x64\Release\DirectX12.exe -taatest=static -taaframes=30 -taacapture=30 -taaout=<dir> -level=Picnic` → exit 0。既定カメラでは平地の砂地の上にテーブル / 小物 / 焚き火が従来どおり載る。
- カメラを差し替えた一時レベル (`[Actor.5]` の Location / Rotation を書き換えたコピーを `-level=<path>` で指定): 俯瞰 (0, 30, -75) と丘の上 (45, 14, 45) で地平線に起伏が出る。フォグを切ったコピー (`[Actor.12] Enabled=false`) で起伏 / 法線 / タイリングを確認。
- EngineSettings.ini / imgui.ini の md5 は実行前後で不変 (テストドライバは保存しない)。
- 未確認: Details の操作 (スライダー / Random / Rebuild) と Save Level は対話起動していない。`GetHeightAt` は Details の "Ground under camera" 表示で読めるが、呼び出し側 (木 / Manny の吸着) はまだ無い。

---

## 3. 次のフェーズ (未実装)

- **フェーズ 2: 高さ関数の品質。** リッジマルチフラクタル (ProceduralTreeTextures.cpp の Musgrave を `FProceduralNoise` へ移す)、ドメインワーピング、高さ再マップ曲線 (テラス)、粒子法の水食。`GeneratorVersion` を上げる。
- **フェーズ 3: マテリアル。** 傾斜 / 高さで草・岩・土をブレンド (短期: 頂点カラー、推奨: `BasePassTerrain` PSO で 3 組のテクスチャ + 生成テクスチャ)。
- **フェーズ 4: 規模と LOD。** チャンク分割 + 距離 LOD + スカート。SDF / Lumen の枠 (16 / 32) は使わない方針のまま。
- **地面への吸着。** `ATerrain::GetHeightAt` を ATree / 岩の散布 / AManny の足元に使う。
