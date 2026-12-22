# プロシージャル地形 設計書 (フェーズ 1 〜 7c)

**対象ブランチ:** `Procedural` (フェーズ 1 = `81faebb` / `0df754d`、フェーズ 2 + 3 = `1c71af5`、フェーズ 4 = `4987633`、フェーズ 5 (形の自然化、v5) = `4acfb2a`、フェーズ 6 (河川侵食、v6) とフェーズ 7a (海岸の形、v7) はその上)。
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
| `ProceduralMeshGenerator.h/.cpp` | `FProceduralTerrainParams` (v1: NoiseOffset / FlatRadius / FlatFalloff、v2: Warp* / Ridge* / Terrace* / Erosion*、v5: RidgeBaseline / ValleyFlattening / FlatIrregularity / Detail* / Thermal* / TalusAngle / Flow*、v6: Fluvial* / bSeaLevel / SeaLevel、v7: bCoast / Coast* / Shelf* / MaxDepth / SeabedRelief / Wave* / Beach*、GeneratorVersion / Sanitize / ComputeHash)、`FProceduralNoise::Ridged2D`、`FProceduralMeshBuilder::EvaluateTerrainHeight` / `BuildTerrainHeightmap` / `ErodeHeightmap` / `ThermalErodeHeightmap` / `ComputeFlowAccumulation` / `FluvialErodeHeightmap` (+ 無名名前空間の `FillDepressions` / `RunFluvialErosion` / `ConnectedSeaMask` / `DistanceFromCells`)、v7 の `CoastSignedDistance` / `ShapeCoastline` / `ShapeSeabed` / `ExtendEstuaries`、`CreateTerrain(Params, OutHeightmap, OutFlow)` |
| `Terrain.h/.cpp` | `FProceduralTerrainStats`、`FTerrainHeightfield` (SampleLocal)、`ATerrain` (生成時間を `[Terrain]` で OutputDebugString) |
| `ActorClassRegistry.cpp` | `RegisterClass<ATerrain>()` (AField の次 = Add Actor メニューの並び) |
| `SettingsManager.h/.cpp` | `ActorSnapshot::bTerrain / Terrain`、Capture / Apply / Write / Read |
| `ImGuiManager.h/.cpp` | `DrawProceduralTerrainSection` (Details。統計 / カメラ直下の地表高さ / Seed / Size & Resolution / Relief / Domain Warp / Ridges / Terraces / Hydraulic Erosion / Flat Centre / Vertex Colour) |
| `Saved/Levels/Picnic.level` | `[Actor.19] ATerrain` 追加 (NumActors 20)、`[Actor.7] AField` を非表示。フェーズ 2 で `Terrain.Warp* / Ridge* / Terrace* / Erosion*` キー、フェーズ 3 で `Terrain.LayerBlend / RockSlope* / SandHeight* / LayerNoise* / Layer*` キー、フェーズ 5 で `Terrain.RidgeBaseline / ValleyFlattening / FlatIrregularity / Detail* / Thermal* / TalusAngle / Flow*` キー、フェーズ 6 で `Terrain.Fluvial* / SeaLevelEnabled / SeaLevel` キー、フェーズ 7a で `Terrain.CoastEnabled / Coast* / Shelf* / MaxDepth / SeabedRelief / WaveErosionIterations / WaveReach / WaveHeight / BeachWidth / BeachSlope / EstuaryWidth` キー追加 |
| `Shader/TerrainPS.hlsl` (新規) | `#define TERRAIN_LAYERS 1` + `#include "GeometryPS.hlsl"`。vcxproj の FxCompile (PS 5.0) |
| `Shader/GeometryPS.hlsl` / `ConstantBuffers.hlsl` / `Resources.hlsl` | `#if TERRAIN_LAYERS` のレイヤーブレンド分岐、`TerrainLayerParameters` (b8)、`TerrainLayer1/2 BaseColor/Normal` (t43..t46) |
| `RenderManager.h/.cpp` | `CONSTANT_TYPE::TERRAIN_LAYER` (b8)、`TEXTURE_TYPE::TERRAIN_LAYER1_BASE_COLOR` 〜 `TERRAIN_LAYER2_NORMAL` (t43..t46)、PSO `BasePassTerrain` (GeometryVS + TerrainPS、GBuffer 出力はベースパスと同じ) |
| `StaticMeshComponent.h/.cpp` | `TERRAIN_LAYER_CONSTANT` (48 B)、`FTerrainLayerSetup`、`UStaticMeshComponent::SetTerrainLayers / ClearTerrainLayers / GetTerrainLayers`。プロキシはレイヤー有効時にベースパスだけ `BasePassTerrain` を使い、t43..t46 と b8 を束縛する |
| `ProceduralTerrainTextures.h` (新規) + `ProceduralTreeTextures.cpp` | `FProceduralTerrainTextures::EnsureGenerated()`: 草 / 岩の BaseColor + 法線 (1024², タイル化、DDS RGBA8 + mip) を `Saved/ProceduralTexture/Terrain{Grass,Rock}_{diff,nor_dx}_v2.dds` に焼く (無ければ初回だけ) |
| `ProceduralMeshGenerator.h/.cpp` (v4) | `FProceduralTerrainParams::ChunksX / ChunksZ / NumLODs / SkirtDepth` (ハッシュ対象) と `LOD0Distance / LODDistanceFactor / ForceLOD` (描画のみ)、`CreateTerrainChunk` (格子の部分 + 間引き + スカート) |
| `Terrain.h/.cpp` (v4) | `FTerrainChunk` (LOD ごとの FBXModel + 私有の UStaticMeshComponent)、`ATerrain::DestroyChunks / SyncChunkRenderState / UpdateChunkLODs`、統計に `NumChunks / NumLODs / LOD0Triangles / DrawnTriangles / LODHistogram` |
| `StaticMeshComponent.h/.cpp` (v4) | `UStaticMeshComponent::SetMaterialSlots` (Root のスロット列をチャンクへ写す) |

### 1.1 高さ関数 (`EvaluateTerrainHeight`、解析部)

```
p  = ((x, z) + NoiseOffset) * Frequency                           ノイズ空間 (1 = 1/Frequency m)
p += WarpStrength * (FBM2D(p * WarpScale + c1, 3), FBM2D(p * WarpScale + c2, 3))   ドメインワープ (WarpStrength > 0)
h  = FBM2D(p, Octaves, Lacunarity, Persistence) * HeightScale     丘
m  = p / Frequency                                                 ワープ済みのメートル座標
mask  = smoothstep(RidgeMaskThreshold - S, RidgeMaskThreshold + S, FBM2D(m * RidgeMaskFrequency, 3))   (S = RidgeMaskSoftness)
ridge = max(Ridged2D(m * RidgeFrequency, RidgeOctaves) - RidgeBaseline, 0) / (1 - RidgeBaseline)    v5: 尾根のベースライン補正
h += ridge * RidgeHeight * mask                                                                        尾根 (RidgeHeight ≠ 0)
a = |h| / HeightScale;  if a < 1: h = sign(h) · a^(1 + ValleyFlattening) · HeightScale                v5: 谷の平坦化 (ValleyFlattening > 0)
h  = terrace(h, TerraceHeight, TerraceSharpness)                  段丘 (TerraceHeight > 0): 段内の補間を pow(1 + 15 Sharpness) で急峻に
r = sqrt(x² + z²)
R = FlatRadius · (1 + FlatIrregularity · (0.5 + 0.5 · FBM2D(x / FlatRadius · 2 + 41, z / FlatRadius · 2 + 13, 3)))   v5: 不整形の平地 (外側へだけ広がる)
t = saturate((r - R) / max(FlatFalloff, 1e-3))      (FlatRadius > 0 のとき)
h *= t² (3 - 2t)
```

v5 の 3 つはどれも 0 で旧式と同じ。`Ridged2D` の平均は ~0.6 なので、`RidgeBaseline` を引かないと山地は `RidgeHeight` の半分ほど底上げされた台地になる (0.4 で稜線だけが立つ)。谷の平坦化は丘の振幅 `HeightScale` 以下の高さにだけ冪を掛けるので、尾根の峰の高さは変わらない。平地の半径はノイズで外側にだけ広げるので、`FlatRadius` 内の小物は常に高さ 0 に残る。

`FBM2D` は改良 Perlin のオクターブ合成を振幅合計で正規化したもの ([-1, 1])。`Ridged2D` は Musgrave のリッジマルチフラクタル (オクターブごとに `n = 1 - |noise|`, `n² x weight`, `weight = saturate(2n)`) を振幅合計で正規化したもの ([0, 1]、平均 ~0.6 なので山地は尾根の高さの半分ほど底上げされる)。同じ `Seed` / パラメータからは常に同じ地形 (CPU、決定的)。

### 1.1b 格子の後処理 (`BuildTerrainHeightmap`)

水食は点関数では表せないので、フェーズ 2 から高さは格子で先に確定し、`CreateTerrain` はその格子を頂点に写すだけになった (頂点の Y == ハイトマップ、単体テストで一致を確認)。v5 / v6 / v7 で後処理は次の順になった (各段は該当パラメータが 0 なら飛ばす)。v7 の波食 / 砂浜は流量 / 河道の後、熱侵食の前 (崖の裾を切ってから安息角に崩す)、海底は最後 (1.1d):

0. **河川侵食** `FluvialErodeHeightmap` (v6、`FluvialIterations > 0`): 下の 1.1c。大きな形 (谷の木) をここで決め、以降の段はその上に乗る。
1. **斜面依存の細部** (`DetailHeight > 0`): 中央差分の勾配 `g` から `slope01 = saturate(|g| / 0.6)` を取り、振幅 `DetailHeight · ((1 - DetailSlopeBias) + DetailSlopeBias · slope01)` の fBm (`DetailFrequency`、`DetailOctaves`、ノイズ空間を +101 / +57 ずらす) を足す。平坦化マスクを掛けるので平地には付かない。
2. **水食** `ErodeHeightmap` (下記)。
3. **流量と河道** (`FlowCarveDepth > 0` または `FlowSandAmount > 0` または呼び出し側が `OutFlow` を要求): `ComputeFlowAccumulation` が窪地を埋めた面 (`FillDepressions`、v6 から。細部ノイズの穴で流れが途切れないように) の上で D8 (8 近傍の最急降下) の流路を決め、各セルの集水面積 (セル数、自分を含む) を高い順に積む。`w = saturate((ln A - ln FlowThreshold) / (ln Amax - ln FlowThreshold))` を 3 x 3 の箱フィルタで 4 回ぼかして最大値で正規化したものが河道の重み [0, 1]。掘り込みは `FlowCarveDepth · w^0.7 · smoothstep(0.08, 0.20, |g|)`: 勾配 8 % 以下の平野では D8 の流路が格子に沿った直線になるので掘らない。掘り込みは海面下では行わない (v7: D8 の直線が棚を刻んで斜めの筋になる。河口は `ExtendEstuaries` が掘る)。重みの正規化は平地 (マスク 0) に溜まる流れを数えない (v6: 平地は周囲より低い盆地になり最大の流量がそこに集まるため)。重みは `OutFlow` (= `FTerrainHeightfield::Flow`) として返し、レイヤーの砂にも使う。
4. **熱侵食** `ThermalErodeHeightmap` (`ThermalIterations > 0`): Musgrave の方式。反復ごとに各セルから 8 近傍への高さ差が安息角 `tan(TalusAngle) · セル幅` (対角は √2 倍) を超える分の最大値の `0.5 · ThermalRate` を、超過量に比例して低い近傍へ移す (差分バッファで同時更新)。崖と河道の壁を安息角まで寝かせる。
5. `bSeaLevel` なら海底を造形し (1.1d、v6 の「海面で平らに潰す」の置き換え)、河口を沖へ伸ばし (`ExtendEstuaries`: 海に接する河道セルの重みを `EstuaryWidth`, `CliffBeachWidth`, `CliffNoiseFrequency/Amplitude`, `BeachUpperWidth/Slope`, `BeachRelief`, `CliffSlopeNoise`, `CliffTopRound`, `CliffStackDensity`, `CliffTalusHeight`, `ShorePlatformWidth`, `BeachBermHeight/Width`, `BeachStreamDepth/Width`, `DuneHeight/Width`, `LayerTriplanarSharpness` で線形に減衰させて海側へ広げ、その分だけ海底を `FlowCarveDepth` で掘る。D8 は海底の上も外周まで流れ続けて河道を描くので、海側の重みはこれで置き換えて河口より沖は 0 にする)、`FlatRadius > 0` なら平坦化マスクを高さと流量の両方に掛け直す。

### 1.1c 河川侵食 (`FluvialErodeHeightmap`、v6)

実測 DEM の「尾根から海まで分岐してつながる樹枝状の谷」は雨粒や熱侵食では出ない (谷が合流して川になる過程が無い)。地形学の stream power モデル (隆起 + 河川侵食 + 斜面拡散) を Braun & Willett (2013) の陰的解法で回す。

- 格子を外側へ `FluvialPadding` (12) セル、解析部 `EvaluateTerrainHeight` で延長し、その外周を固定の基準面にする (見える範囲に端の影響が出ない: 端の行 / 列と隣との差は内部の最大段差より小さい)。高さは [0, 1] に正規化して処理し、書き戻しで戻す (隆起した分だけ範囲は広がる。既定で -4.4 〜 +7.3 m)。
- 隆起 `U = FluvialUplift × (0.05 + 0.95 × 正規化高さ)`: 解析部で高い所 (尾根マスクの山地) ほど隆起するので山地が山地のまま谷が刻まれ、低地は床 5 % で基準面まで削れ切らない。
- 毎反復: (1) 窪地埋め `FillDepressions` (Barnes 2014 の priority flood + eps、外周から。湖は堆積で平らになる。取り出し順 = 高さの昇順をそのまま処理順に使う)、(2) D8 の流下先、(3) 集水面積 A を高い側から積む、(4) 低い側から陰的更新 `h' = (h + U + f h'_recv) / (1 + f)`、`f = K A^m / dist` (`K = FluvialErosion`、`m = FluvialExponent`、dist = 1 または √2 セル。流下先は先に確定している)、(5) 斜面拡散 `h += FluvialDiffusion × ラプラシアン` (4 近傍、D ≤ 0.2 で安定)、(6) `bSeaLevel` なら海面でクランプ。
- 平衡の勾配は `S = U / (K A^m)`: 丘の頂 (A = 1) で U / K、集水 100 セルで 1/10、1 万セルで 1/100 になり、凹型の谷と尖った尾根ができる。K を上げると起伏が低くなり収束が速い (K = 0.3 では 100 反復で全体が基準面近くまで削れる)。
- 分割数が `FluvialMaxCells` (256) を超える格子は 257² の粗い格子で計算し、侵食の差分 (粗い結果 − 粗い解析部) を双線形に補間して足す。コストは格子の解像度に依らず 200² で約 0.8 s (150 反復、1 反復 ≈ 5 ms: ヒープ O(N log N))、800² は補間込みで +1 s。
- v7: `bSeaLevel` のとき、外周に繋がる海面下のセル (`ConnectedSeaMask`、4 近傍) は基準面として固定し (隆起 / 侵食 / 拡散しない。海底は解析部の形のまま)、陸は `SeaLevel + CoastPlainSlope × 海からの距離` (チャンファー距離、`DistanceFromCells`) より下へ削れない。床が無いと海沿いの低地が全て海面の平面に削れ、砂浜の帯の外縁に段が付く。内陸の海面下の窪みは海ではなく海面の陸に上げる。正規化は陸 (海面以上) の範囲で行い、海の深さで陸の起伏が変わらないようにする。
- 既存の雨粒水食 (`ErodeHeightmap`) は 1 セル幅の河道を埋めて平らにしてしまう (15 万粒 / 半径 2 では谷の木が消える) ので、v6 の既定では 8,000 粒 / 半径 1 / 強さ 0.3 に落とした。細部 / 熱侵食 / 河道の掘り込みは谷の木を保つ。

- `ErodeHeightmap(Heights, Columns, Rows, Droplets, Strength, Radius, Seed)`: Hans Beyer (2015) の粒子法。高さを [0, 1] に正規化してから、雨粒を `Droplets` 個落とす。各粒は最長 30 ステップ、慣性 0.05 で勾配の下りへ進み、運搬容量 `max(-Δh · speed · water · 4, 0.01)` を超えた土砂を元のセルの 4 頂点へ双線形に堆積、余力があれば半径 `Radius` のブラシ (距離で線形に減る重み、合計 1) で `0.3 · Strength` の割合を削る。登りに当たった粒は穴を埋める分だけ堆積する。乱数は PCG32 (`Seed ^ 0x9E3779B9`) なので決定的。
- 粒が地形の外へ出ると持っていた土砂は消える (質量は厳密には保存しない: 既定で平均高さが 1.34 → 1.21 m)。
- 水食の後、`FlatRadius > 0` なら平坦化マスクを掛け直す (堆積が平地に残らないように。遷移帯はマスクの 2 乗になる)。
- コスト: 1 m 格子 200 x 200 で 4 万粒 ≈ 170 ms、15 万粒 ≈ 400 ms (Release、生成時のみ)。上限 100 万粒 / 半径 8 セル。v5 の既定 (15 万粒 + 細部 + 流量 + 熱侵食 30 回) で 200² 格子は ≈ 420 ms、800² 格子は ≈ 1.9 s。

### 1.2 既定値 (`ATerrain` のコンストラクタ)

| パラメータ | 値 | 意味 |
|---|---|---|
| Width / Depth | 200 m | 1 枚のメッシュ |
| SubdivisionsX / Z | 200 | 1 m 格子。40,401 頂点、80,000 三角形 |
| HeightScale | 16 m | 起伏 ±16 m (v5 で 14 → 16: 谷の平坦化で低い所が縮む分を戻す) |
| Frequency | 0.010 /m | 最大の起伏の周期 ~100 m |
| Octaves / Lacunarity / Persistence | 6 / 2.0 / 0.5 | 最小の成分の周期 ~3 m (1 m 格子で解像できる) |
| FlatRadius / FlatFalloff | 14 m / 16 m | 中央の平地 |
| UVTiling | 50 | 4 m ごとに 1 タイル |
| テクスチャ | `coast_sand_02_diff/nor` | ARM は無し → マテリアルの Roughness 0.9 / Metallic 0 (GeometryPS の ARM = 0 フォールバック) |
| WarpStrength / WarpScale | 0.35 / 0.5 | 座標を最大 ~35 m 曲げる (周期 ~200 m のワープ場) |
| RidgeHeight / RidgeFrequency / RidgeOctaves | 30 m / 0.006 /m / 5 | 尾根の間隔 ~170 m (v5 で 24 → 30: ベースライン補正で稜線以外が下がる分を戻す) |
| RidgeMaskFrequency / Threshold / Softness | 0.004 /m / 0.15 / 0.35 | 低周波 fBm が 0.15 を超える所 (面積の 3 〜 4 割) が山地 |
| TerraceHeight / TerraceSharpness | 0 (無効) / 0.7 | |
| ErosionDroplets / Strength / Radius | 8,000 / 0.3 / 1 セル | v6 で軽く (河川侵食が形を決める。雨粒は河道を埋める)。v5 単独なら 150,000 / 0.8 / 2 |
| RidgeBaseline | 0.4 | v5。稜線だけ立てる |
| ValleyFlattening | 0.3 | v5。低い所をなだらかに |
| FlatIrregularity | 0.6 | v5。平地の輪郭を最大 1.6 倍まで方向で変える |
| DetailHeight / Frequency / Octaves / SlopeBias | 1.0 m / 0.15 /m / 3 / 0.7 | v5。周期 ~7 m の細部、斜面に 70 % 偏らせる (v6 で 1.5 → 1.0) |
| ThermalIterations / TalusAngle / ThermalRate | 10 / 35° / 0.5 | v5。最大勾配 ~42° (v6 で 30 → 10: 河川侵食の尾根を崩し過ぎないように) |
| FlowThreshold / FlowCarveDepth / FlowSandAmount | 150 セル / 0.6 m / 0.6 | v5。集水 150 セル以上で沢、0.6 m 掘って砂を敷く (v6 で 1.0 → 0.6) |
| FluvialIterations / Uplift / Erosion (K) / Exponent (m) / Diffusion | 150 / 0.003 / 0.05 / 0.5 / 0.03 | v6。丘の頂の平衡勾配 U / K = 0.06 (正規化高さ / セル)。0 で無効 |
| bSeaLevel / SeaLevel | 有効 / -2 m | v6 (v7 で既定 on)。川は海に注いで止まり、海面下は 1.1d の海底になる |
| bCoast / CoastAngle / CoastDistance | 有効 / 45° / 70 m | v7。北東 (山地の反対側) 70 m 先が汀線。平地 + 砂浜の幅より外に保証 |
| CoastRampWidth / CoastDrop / CoastNoiseFrequency / Amplitude | 40 m / 8 m / 0.01 /m / 20 m | v7。幅 80 m の緩い段で 8 m 下る。湾と岬の間隔 ~100 m、振れ ±20 m |
| CoastPlainSlope | 0.02 | v7。河川侵食の床の勾配 (海から 50 m で海面 + 1 m) |
| ShelfWidth / ShelfDepth / MaxDepth / SeabedRelief | 40 m / 6 m / 12 m / 0.3 | v7。沖 40 m で 6 m 下る棚、最深 12 m、水面下の起伏は 30 % |
| WaveErosionIterations / WaveReach / WaveHeight | 10 / 6 m / 1 m | v7。汀線 6 m 以内で海面 + 1 m 以下の急な所を削る (崖の裾)。0 で無効 |
| BeachWidth / BeachSlope | 30 m / 0.05 | v7。汀線 30 m 以内の緩い所を勾配 5 % の浜に埋める。0 で無効 |
| EstuaryWidth | 10 m | v7。河道 (と砂) が汀線から沖へこの距離で消える。海底は重み^0.7 x FlowCarveDepth 掘る。0 で無効 (海側の河道は残らない) |
| SandHeightStart / End | -3 m / -1.2 m | v7 で -3 / -2 から。海底は砂、浜は海面 + 0.8 m まで砂 (幅 ~15 m) |

v1 のファイル (`Terrain.Warp*` 等のキーが無い `.level` / INI) を読むと v2 のキーはコンストラクタの既定値のまま = 上の値になる。v1 と同じ見た目に戻すには WarpStrength = 0、RidgeHeight = 0、ErosionDroplets = 0。v4 までの見た目 (`v4_look`) は RidgeBaseline / ValleyFlattening / FlatIrregularity / DetailHeight / ThermalIterations / FlowCarveDepth / FlowSandAmount = 0、ErosionDroplets 40,000 / Strength 0.5 / Radius 3、HeightScale 14、RidgeHeight 24。

`Sanitize` の上限: 分割数 1000 (頂点 ~1M)、オクターブ 12、Lacunarity [1, 8]、Persistence [0, 1]、WarpStrength [0, 10]、WarpScale [0.01, 10]、RidgeMaskThreshold [-1.5, 1.5]、RidgeMaskSoftness [0, 2]、TerraceSharpness [0, 1]、ErosionDroplets ≤ 1,000,000、ErosionStrength [0, 1]、ErosionRadius [1, 8]。v5: RidgeBaseline [0, 0.95]、ValleyFlattening [0, 3]、FlatIrregularity [0, 2]、DetailHeight [0, 50]、DetailFrequency [0, 10]、DetailOctaves [1, 12]、DetailSlopeBias [0, 1]、ThermalIterations ≤ 200、TalusAngle [5, 89]、ThermalRate [0, 1]、FlowThreshold [1, 1e6]、FlowCarveDepth [0, 100]、FlowSandAmount [0, 1]。v6: FluvialIterations ≤ 500、FluvialUplift [0, 0.1]、FluvialErosion [0, 10]、FluvialExponent [0.2, 1]、FluvialDiffusion [0, 0.2]、SeaLevel [-1000, 1000]。v7: CoastAngle [-360, 360]、CoastDistance [0, 1e5] (bCoast なら FlatRadius + FlatFalloff + BeachWidth 以上)、CoastRampWidth / ShelfWidth [1, 1e4]、CoastDrop / ShelfDepth / MaxDepth [0, 1000]、CoastNoiseFrequency [0, 10]、CoastNoiseAmplitude [0, 1e4]、CoastPlainSlope / SeabedRelief / BeachSlope [0, 1]、WaveErosionIterations ≤ 100、WaveReach / BeachWidth [0, 1000]、WaveHeight [0, 100]、EstuaryWidth [0, 1000]。

### 1.3 マテリアルレイヤー (フェーズ 3)

UE の Landscape のウェイトマップに相当するものを頂点カラーで持ち、ピクセルシェーダーで 3 組のテクスチャをブレンドする。

**レイヤーの重み (`CreateTerrain`、`bLayerBlend` のとき)。** 法線と接線を計算した後、頂点ごとに `Color = (草, 岩, 砂, 1)` を書く。
- 傾斜 = `acos(Normal.y)` に低周波 fBm (`LayerNoiseFrequency`、振幅 `LayerNoiseAmount × 10°`) を足し、`smoothstep(RockSlopeStart, RockSlopeEnd)` で岩。
- 高さ = `Position.y` に同じ fBm (振幅 `LayerNoiseAmount × 砂の帯幅`) を足し、`1 - smoothstep(SandHeightStart, SandHeightEnd)` で砂。平地 (`1 - TerrainFlatMask`) は高さに関係なく砂 (テーブル周りの地面を砂のままにするため)。砂は岩に負ける (`× (1 - 岩)`)。
- 草 = 残り。3 つの和は 1。
- これらの 6 パラメータはメッシュに入るので `ComputeHash` に混ぜ、変更時は再生成する。描画だけのパラメータ (Tiling / Roughness / BlendSharpness / NormalStrength) はハッシュに入れず、`ApplyLayerSetup` で定数だけ更新する (`ComputeLayerStyleKey` で変化を検出)。

**描画 (`TerrainPS.hlsl` = `GeometryPS.hlsl` の `TERRAIN_LAYERS` 分岐)。**
- スロット 0 のテクスチャ (t0 / t1) = レイヤー 0 (草)、t43 / t44 = レイヤー 1 (岩)、t45 / t46 = レイヤー 2 (砂)。ARM (t2) は使わず AO = 1、Roughness = `dot(TerrainLayerRoughness.xyz, 重み)`。
- 重みは `pow(Color.rgb, BlendSharpness)` を正規化したもの (UE の "height blend" の簡易版。4 で境界が締まる)。各レイヤーの UV = `TexCoord × TerrainLayerTiling[i]` (UVTiling 50 の上に掛ける倍率)。
- 法線は 3 枚の接空間法線を重みで混ぜ、xy に `LayerNormalStrength` を掛けてから正規化。
- ルートシグネチャ: b8 (1 DWORD) + t43..t46 (4 DWORD) で 58 DWORD (上限 64)。
- シャドウ / Velocity / DXR / Lumen カードは従来の PSO のまま (レイヤー 0 のテクスチャだけ)。地形は Lumen カードを持たないので実害は無い。

**テクスチャ (`FProceduralTerrainTextures`、Version 2)。** 草: ブレード状のストリーク fBm (非等方 96 x 320 / 128 x 256、ワープ付き) + Worley 24 の株 + 色相 / 明度の粗場。岩: 強いドメインワープ + Worley 5 の割れ目 (太さをノイズで変調、fBm マスクで途切れさせる) + Worley 12 の細かい割れ目 + 板状の段差 + リッジ + 粒。法線は高さから (草 2.5、岩 4)。砂は既存の `coast_sand_02` アセット。`Version` を上げるとファイル名が変わり再生成される (旧ファイルは手で消す)。

**既定値 (`ATerrain` コンストラクタ、`Terrain.*` キー)。**

| パラメータ | 値 | 意味 |
|---|---|---|
| LayerBlend | true | false = 従来 (スロット 0 = 砂、`ClearTerrainLayers`) |
| RockSlopeStart / End | 14° / 24° | 既定地形の傾斜は p90 13°、p99 20°、最大 37° なので岩は急斜面の帯だけ (頂点の ~2 %) |
| SandHeightStart / End | -3.0 / -2.0 m | 深い谷底だけ砂 (v5 で -1.0 / -0.2 から下げた: 谷の平坦化で低地が広がり、砂だらけになるため)。平地は別扱いで常に砂。v5 では河道の重み `saturate(Flow · FlowSandAmount · 2)` も砂に足す (岩には負ける) |
| LayerNoiseFrequency / Amount | 0.05 /m / 0.35 | 境界を ±3.5° / ±0.3 m 揺らす |
| LayerTiling | (1, 0.5, 1) | 岩だけ 2 倍の粗さ (8 m / タイル) |
| LayerRoughness | (0.85, 0.75, 0.9) | 草 / 岩 / 砂 |
| LayerBlendSharpness / LayerNormalStrength | 4 / 1 | |

`Sanitize`: 傾斜 [0, 90] (End ≥ Start)、砂 End ≥ Start、ノイズ周波数 [0, 10]、量 [0, 2]、Tiling [0.001, 1000]、Roughness [0, 1]、Sharpness [1, 16]、NormalStrength [0, 4]。Details には "Material Layers" ツリー (再生成するもの / "Render only" の順)。`bLayerBlend` のときは "Vertex Colour" ツリーを隠す (Color が重みで占有されるため)。

### 1.4 チャンクと LOD (フェーズ 4)

UE の Landscape のコンポーネント (セクション) + LOD の固定機能版。SDF / Lumen の枠は引き続き使わない (チャンクは全て `bAffectDistanceField = false`、DF が無いので HWRT の TLAS にも入らない)。

**生成 (`RebuildTerrain`)。** 格子全体を `CreateTerrain` で 1 度作り (位置 / 法線 / 接線 / レイヤー重みはここで確定)、`ChunksX x ChunksZ` 個のチャンク x `NumLODs` 段を `CreateTerrainChunk` で切り出す。
- チャンク (cx, cz) は列 `[Sx·cx/Cx, Sx·(cx+1)/Cx]` x 行 `[Sz·cz/Cz, Sz·(cz+1)/Cz]` (割り切れないときは端のチャンクが 1 クアッド小さい)。
- LOD k は格子を `2^k` 間隔で間引く。端の列 / 行は間隔に関係なく必ず含めるので、チャンク境界の頂点列は段に関係なく同じ位置にある (隣と段が違うと T 字接合になるが、頂点は一致する)。頂点は格子からコピーするだけなので、段が変わっても法線 / 重みは同じ (陰影が跳ばない)。
- スカート: 外周の各辺の下に、辺の頂点を `SkirtDepth` だけ下げた写しとの帯を外向きに張る (法線 / UV / カラーは辺の頂点と同じ)。T 字接合の隙間から空が抜けるのを隠す。
- メッシュ名 `Terrain_<hash>_c<x>_<z>_l<k>` で `FAssetManager::CreateProceduralMesh` (弱参照キャッシュ)。同じパラメータの地形が生きていれば全メッシュを名前で引いて共有する。`g_TerrainCache` は統計 / ハイトマップ / チャンクの AABB と段ごとの三角形数を持つ (メッシュ本体は持たない)。

**コンポーネント。** Root の `UStaticMeshComponent` はメッシュを持たず (`SetStaticMesh(nullptr)`。プロキシは `IsMeshValid()` で描画を飛ばす)、マテリアル / テクスチャ / `FTerrainLayerSetup` / 可視性 / 影の置き場になる。チャンクは `FTerrainChunk` が `std::unique_ptr<UStaticMeshComponent>` として私有し、`SetOwner(this)` + `SetupAttachment(Root)` + `RegisterComponent(World)` を `RebuildTerrain` で直接行う。AActor の所有リスト (`GetComponents`) には入れないので `.level` / INI に C<n> として保存されず (NumComponents=1 のまま)、`DispatchEndPlay` / `UnregisterAllComponents` の対象にもならない。その代わり `ATerrain::EndPlay` / `~ATerrain` / `DestroyChunks` が EndPlay / 登録解除 / 破棄を行う (Root より先に破棄する: `~USceneComponent` が親の子リストから自分を外す)。
- `SyncChunkRenderState`: Root のスロット列 (`SetMaterialSlots`)、レイヤー、可視性、影、ベロシティを鍵 (`ComputeRenderStateKey`: Material のバイト列 + テクスチャのポインタ + フラグの FNV) が変わったときだけ全チャンクへ写す。Details の Material 編集や INI の C0.* 適用は Root に対して行われるので、これで追従する。
- フラスタムカリング / シャドウはチャンクごと (従来のプロキシ列に 16 個並ぶ)。

**LOD 選択 (`UpdateChunkLODs`、毎 Tick)。** カメラ (`FScene::GetActiveCamera`) からチャンクのワールド AABB (LOD 0 のローカル AABB の 8 頂点を Root の変換で回したもの) への最短距離 d で、`d < LOD0Distance·Factor^k` となる最小の k。今の段の境界を 5 % 越えるまで段を変えないヒステリシス付き。`ForceLOD >= 0` は全チャンクをその段に固定 (Details / `.level` の `Terrain.ForceLOD`。検証用)。段が変わったら `SetStaticMesh(LODs[k])` (プロキシ再生成)。統計の `DrawnTriangles` と `LODHistogram` もここで更新する。

**既定値 (`ATerrain` コンストラクタ、`Terrain.*` キー)。**

| パラメータ | 値 | 意味 |
|---|---|---|
| ChunksX / ChunksZ | 4 / 4 | 50 m 角、16 コンポーネント |
| NumLODs | 4 | 1 / 2 / 4 / 8 m 格子 |
| SkirtDepth | 2 m | 隣接段の高さ差 (既定の起伏で最大 ~1 m) を隠す |
| LOD0Distance / LODDistanceFactor | 60 m / 2 | 60 m 以内 LOD 0、120 m まで LOD 1、240 m まで LOD 2、以遠 LOD 3 |
| ForceLOD | -1 | 自動 |

`Sanitize`: チャンク数 [1, 32] かつ分割数以下、段数 [1, 6]、SkirtDepth [0, 1000]、LOD0Distance [1, 100000]、Factor [1, 16]、ForceLOD [-1, NumLODs-1]。`ChunksX = ChunksZ = 1`、`NumLODs = 1`、`SkirtDepth = 0` でフェーズ 3 までと同じ単一メッシュ (コンポーネントは 1 つのチャンク)。三角形数の目安 (既定、スカート込み): L0 86,400 / L1 23,200 / L2 7,072 / L3 2,464。全段を GPU に持つので VRAM は LOD 0 の約 1.4 倍。

---

## 2. 検証 (2026-12-07、Release)

- ビルド: 警告 0 / エラー 0。
- `x64\Release\DirectX12.exe -taatest=static -taaframes=30 -taacapture=30 -taaout=<dir> -level=Picnic` → exit 0。既定カメラでは平地の砂地の上にテーブル / 小物 / 焚き火が従来どおり載る。
- カメラを差し替えた一時レベル (`[Actor.5]` の Location / Rotation を書き換えたコピーを `-level=<path>` で指定): 俯瞰 (0, 30, -75) と丘の上 (45, 14, 45) で地平線に起伏が出る。フォグを切ったコピー (`[Actor.12] Enabled=false`) で起伏 / 法線 / タイリングを確認。
- EngineSettings.ini / imgui.ini の md5 は実行前後で不変 (テストドライバは保存しない)。
- 未確認: Details の操作 (スライダー / Random / Rebuild) と Save Level は対話起動していない。`GetHeightAt` は Details の "Ground under camera" 表示で読めるが、呼び出し側 (木 / Manny の吸着) はまだ無い。

### 2.1 フェーズ 2 (2026-12-07、Release)

- ビルド: 警告 0 / エラー 0 (ImGui 1.80 に `SeparatorText` は無いので `Separator` + `TextDisabled`)。
- 単体テスト (スクラッチの vcxproj で `ProceduralMeshGenerator.cpp` を直接ビルド、`BuildTerrainHeightmap` を既定値で呼ぶ): 決定的 (2 回で一致)、`CreateTerrain` の頂点 Y == ハイトマップ、平地 (半径 14 m) の高さは水食後も 0、既定値の生成 205 ms (水食なし 37 ms)。ハイトマップの PGM で尾根の稜線と水食の谷筋を目視。
- `-taatest=static ... -level=Picnic` → exit 0 (既定カメラ: 平地の小物はそのまま)。フォグを切った一時レベルの俯瞰 (0, 40, -90) / (0, 70, -130) / 斜め (-60, 30, -60) で地平線の起伏と山地側の持ち上がりを確認。シーンの太陽が高く斜面の陰影が弱いので、ハイトマップの方が形は読みやすい。
- 未確認: Details の新しいツリー (Domain Warp / Ridges / Terraces / Hydraulic Erosion) の操作は対話起動していない。

### 2.2 フェーズ 3 (2026-12-09、Release)

- ビルド: 警告 0 / エラー 0 (TerrainPS.cso が Release / Debug の両方に出る)。
- 単体テスト (上と同じスクラッチ vcxproj に `CreateTerrain(bLayerBlend = true)` の統計を追加): 重みの和の誤差 0、傾斜 p50 5.5° / p90 12.9° / p99 20.3° / 最大 37.0°、平均の重み 草 0.753 / 岩 0.022 / 砂 0.226、岩 > 0.5 の頂点 677 / 40,401。重みを RGB にした画像で、岩が山地の急斜面の筋に、砂が平地と東側の谷底に乗ることを確認。
- `-taatest=static ... -level=Picnic` → exit 0 (初回に草 / 岩のテクスチャを焼く: 4 枚で数百 ms)。フォグを切った一時レベルの俯瞰 (0, 40, -90) / 斜め (-60, 30, -60) / 西側の斜面 (-55, 25, -10 の rot (0.45, -1.571, 0)) で、草の丘、平地と谷底の砂、山地の急斜面の割れ目入りの岩、境界の滑らかなブレンドを確認。
- 既知の見え方: 草の株 (Worley 24) は 4 m タイルの繰り返しが俯瞰で分かる。目立つなら `LayerTiling.x` を 0.5 前後にするか、テクスチャの株の数を増やす。岩は日陰だと青みが強い (BaseColor が暗い灰色のため)。
- 未確認: Details の "Material Layers" ツリーの操作は対話起動していない。

### 2.3 フェーズ 4 (2026-12-09、Release)

- ビルド: 警告 0 / エラー 0。
- 単体テスト (スクラッチ vcxproj に `CreateTerrainChunk` の検証を追加、既定値 4 x 4 x 4 段 / スカート 2 m): LOD 0 の三角形の合計 = 格子の 80,000、面の頂点は格子のコピー (位置 / 法線 / カラー一致)、全頂点がチャンクの範囲内で境界の格子点を含む、スカートの三角形は全て外向きで高さ 2 m、スカート無しの `CountInvertedTriangles` = 0。段ごとの三角形数 (スカート込み) L0 86,400 / L1 23,200 / L2 7,072 / L3 2,464。16 チャンク x 4 段 x 2 回の切り出しで 9.7 ms。800 m / 800² 格子 (64 万頂点) は格子 1.15 s + 16 x 16 チャンク x 5 段の切り出し 70 ms。
- `-taatest=static ... -level=Picnic` → exit 0 (既定カメラは従来どおり)。フォグを切った俯瞰 (0, 40, -90) は自動 LOD でフェーズ 3 のキャプチャと見分けが付かない。`Terrain.ForceLOD=3` では起伏が 8 m 格子に丸まる (段の確認)。
- スカートの効果: `LOD0Distance=5` で隣接チャンクの段を変えた境界 (カメラ (42, 12, -30)、yaw +90°、x = 50 の境界を 8 m 先に見る): `SkirtDepth=0` だと境界に白い細い隙間 (空が抜ける) が 2 か所見え、`SkirtDepth=2` (既定) では消える。
- `-destroyactor=Terrain -destroyframe=20` → exit 0 (私有コンポーネントの登録解除 / 破棄の経路)。
- 未確認: Details の "Chunks & LOD" ツリーの操作は対話起動していない。チャンクのコンポーネントは Outliner の Details で Root の子として並ぶ (16 個) が、選択しても保存されない。

### 2.4 フェーズ 5: 形の自然化 (2026-12-10、Release)

- ビルド: 警告 0 / エラー 0。
- 単体テスト (`v4_look` → `v5_analytic` (ベースライン + 谷の平坦化 + 不整形平地) → `v5_detail_hyd` (+ 細部 + 15 万粒) → `v5_flow` (+ 河道) → `default_v5` (+ 熱侵食) の陰影図を並べて確認): 山地の台地状の底上げが消えて稜線だけが残る、低地がなだらか、斜面に細かい襞、尾根から下る沢が 20 本ほど (重み > 0.3 のセル 1,109 / 40,401)。高さの範囲 -3.8 〜 +9.4 m (v4 は -3.2 〜 +10.9 m)、勾配 p50 3.2° / p90 7.9° / p99 21.7° / 最大 37.1° (熱侵食の安息角 35°)。決定的 (同じ Seed で同じハッシュ)、`FlatRadius` 内の |高さ| = 0、頂点 == ハイトマップ、フェーズ 4 のチャンク検証は全て通ったまま。200² 格子 414 ms、800² 格子 1.9 s。
- 試行で捨てた設定: 谷の平坦化を `HeightScale + RidgeHeight` で正規化すると山が 4 m まで潰れる (`HeightScale` だけで正規化し、それ以上は触らない形に変更)。河道の重みを平滑のたびに元の最大値で残すと流路が格子に沿った太い直線になる (単純な箱フィルタ 4 回 + 最大値正規化 + 勾配 8 〜 20 % の smoothstep で掘る形に変更)。砂の帯 -1.0 / -0.2 m のままでは低地の 3 割が砂になった (-3 / -2 m へ)。
- キャプチャ (`-taatest=static`、全て exit 0): 既定カメラは従来どおり。フォグを切った俯瞰 (0, 40, -90) で平地の輪郭が丸でなくなり、沢に沿って砂の筋が平地から外へ伸びる。西 (-55, 25, -10) yaw -90° で稜線の岩が v4 より低く細くなる。北 (10, 30, 70) yaw 180° で沢の砂筋が尾根へ向かって分岐する。地上 (0, 4, -18) は変化なし。
- 未確認: Details の "Shape (v5)" ツリーの操作は対話起動していない。

### 2.5 フェーズ 6: 河川侵食 (2026-12-16、Release)

- ビルド: 警告 0 / エラー 0。
- 単体テスト (陰影図 + ハイトマップ): 河川侵食のみ (`v6_u3_k05`) で実測 DEM と同じ樹枝状の谷の木 (ハイトマップに尾根から外周まで分岐した暗い谷筋)。U / K の掃引: K = 0.3 では全体が基準面まで削れる (max 0 m)、K = 0.02 では尾根が立ち過ぎ、K = 0.05 / U = 0.003 / 150 反復を既定にした。河川侵食のみの勾配 p50 14.8° / p90 29.6° / p99 44.9° / 最大 59°、端の段差 (上 0.63 / 下 0.58 / 左 0.90 / 右 0.25 m) < 内部の最大段差 1.21 m。後段の切り分け: 細部 / 熱侵食 / 掘り込みは谷の木を保ち、雨粒 6 万粒 / 半径 2 は河道を埋めて消す (8,000 粒 / 半径 1 / 強さ 0.3 なら保つ)。既定の全段で高さ -4.3 〜 +7.3 m、勾配 p50 10.8° / p90 27° / p99 37° / 最大 42°、岩 24 % / 砂 20 %、河道の重み > 0.3 のセル 1,729 (窪地埋め前は 27: 細部ノイズの穴で流れが止まっていた)、決定的、平地 0、頂点 == ハイトマップ、チャンク検証は全て通過。200² 格子 1.0 s、800² 格子 3.9 s (河川侵食は 257² の粗い格子 + 補間)。
- キャプチャ (`-taatest=static`、全て exit 0): 既定カメラと地上 (0, 4, -18) は従来どおり。俯瞰 (0, 40, -90) と高所 (0, 110, -140) pitch 0.6 で谷の木が斜面の陰影と砂筋として見える。西 (-55, 25, -10) は尖った峰が並ぶ稜線。`Terrain.SeaLevelEnabled=true` / `SeaLevel=-1` の高所: 低地が平らな面になり、砂の河道がそこへ注ぐ。
- 既知: 平地 (高さ 0) は周囲の谷底より高い盆地として扱われ、河川侵食では周囲の流れが平地へ集まる (平地は湖の堆積面と同じ扱い)。平地の縁 16 m の帯で周囲の谷底 (-4 m) へ下る。
- 未確認: Details の "Rivers (v6)" ツリーの操作は対話起動していない。

### 2.6 フェーズ 7a: 海岸の形 (2026-12-16、Release)

- ビルド: 警告 0 / エラー 0。
- 単体テスト: 既定で海がセルの 24.8 %、汀線 507 セル、海底の深さ平均 2.9 / 最大 6.3 m、汀線 12 m 以内の 4,581 セルのうち勾配 < 0.12 の浜が 3,830 (平均勾配 0.059 = BeachSlope)、崖 (勾配 > 0.5) 0。海の向きの掃引: 45° (北東、低地) と 315° は崖 0、135° (北西) は崖 135 / 浜 2,768、225° (南西、尾根が海に接する) は崖 116 / 浜 2,843。崖は丘が海に接する所にしか出ない (海岸の形としては正しい。崖が欲しければ CoastAngle を 135 / 225 に)。全段の高さ -8.3 〜 +6.6 m、勾配 p50 5.2° / p99 31°、河道の重み > 0.3 のセル 2,424、決定的、平地 0、頂点 == ハイトマップ、チャンク検証は全て通過。200² 格子 1.0 s、800² 4.2 s。
- 直した問題: (1) v6 の河川侵食は海面下も海面で潰していた → 海を固定の基準面に。(2) 海沿いの低地が全て海面 (-2 m) の平面に削れ、砂浜の帯 (30 m) の外縁に 1.3 m の段の線が出た → CoastPlainSlope の床と、浜の輪郭を帯の外半分で消す重み (海側も同じ)。(3) 北西の隅の解析高さが海面下 (-2.8 m) で、外周に繋がるので海になった → 連結した海だけを海にし、内陸の窪みは海面の陸に上げる。(4) 1 セルの島 / 池 → 8 近傍の 6 以上が反対側なら多数側に。(5) 砂の帯を海面 + 0.5 m までにすると海岸平野 (高さ ~0 m) が全部砂になった → -1.2 m。
- キャプチャ (`-taatest=static`、全て exit 0): 既定カメラは従来どおり。高所 (0, 110, -140) pitch 0.6: 西の山地、草の平野、北東の砂の海岸 (海底 + 浜) が一続きに見える。海岸沿い (95, 12, 5) yaw -0.785: 浜の緩い斜面が湾へ回り込む。沖 (95, 20, 95) から陸を見る: 砂の海底が浜に上がり、平地と山地が背景になる。水面は無いので海は「砂の低地」に見える (次段の海で埋まる)。
- 既知: 低地の谷の木は v6 より浅い (海岸ランプと床で起伏が減る)。浜の縁は汀線から見ると稜線に見える (水面が無いため)。
- 河口 (2026-12-17): 海側で重み > 0.1 のセルは置き換え前 2,898 (D8 が海底の上を外周まで流れていた) → 438 (汀線から 10 m の扇形)、海底の追加の掘り込み最大 0.44 m。流量マップで川が汀線で短い扇になって終わる。河口のキャプチャ (-72, 6, 63) yaw -0.785 (北西の隅の海): 砂の河道が草地を下って汀線に届く。ビルド 0 警告 (Mouse.cpp の C4244 x 4 は既存)。
- Test.level を海岸地形にした (2026-12-17): 100 m / 200² (0.5 m セル)。HeightScale 14 / Frequency 0.02 / RidgeHeight 35 (マスク 0.012 / 0.35)、テラス 0、平地 0、雨粒 8,000 / 0.3 / 1、細部 0.5 m、熱侵食 10 / 35°、河道 150 / 0.4 m / 0.6、河川侵食 100 反復 / U 0.006 / K 0.05 (U / K = 0.12 で尾根が立つ)、海面 -2 m、海岸 45° / 28 m / ランプ 20 m / 2 m 下げ / 湾 0.025 /m ±12 m / 平野の床 0.03 / 棚 20 m / 5 m / 最深 8 m、波食 15 / 5 m、浜 10 m / 0.06、河口 6 m、砂 -3 〜 -1.2 m。単体テストで高さ -7.1 〜 +6.4 m、海 19.8 %、汀線 626 セル、汀線 12 m 以内は崖 4,111 / 浜 976 (リアス式の岩の海岸、小さな入り江と島)。それまでの Test.level (テラス 12.7 m、雨粒 128,000 / 半径 5、河川侵食 271 反復 / K 0.14、海面 +1.69) は全体が -6 〜 +6 m に削れて 85 % が海だった。
- Test.level を 1,000 m / 512² (約 2 m セル) に拡大 (2026-12-17、ユーザーがサイズ変更、パラメータを再調整): HeightScale 80 / Frequency 0.003 / Octaves 7 / RidgeHeight 200 (0.004、マスク 0.0015 / 0.35)、雨粒 50,000 / 0.3 / 1、細部 1.5 m / 0.08、熱侵食 10 / 35°、河道 2,000 セル / 2 m / 0.6、河川侵食 150 反復 / U 0.015 / K 0.05 / 拡散 0.06 (U / K = 0.3: 2 m セルでは 0.5 m セルの 0.12 と同じ勾配。拡散 0.12 では尾根が丸くなり過ぎ、0.03 では山地と平野の境が線になる)、海面 -5 m、海岸 45° / 300 m / ランプ 150 m / 25 m 下げ / 湾 0.002 /m ±100 m / 平野の床 0.01 / 棚 150 m / 15 m / 最深 30 m、波食 15 / 10 m / 1.5 m、浜 40 m / 0.04、河口 40 m、砂 -8 〜 -4 m (-3 にすると平野の海側 200 m が全部砂になる)、岩 18° 〜 30°、LOD0 300 m、スカート 30 m。単体テストで高さ -35 〜 +67 m、海 35 %、汀線 2,546 セル、12 m 以内は崖 2,566 / 浜 1,185、生成 2.7 s。北西の入り江と南東の島のある湾、山地の樹枝状の谷が平野を横切って海に注ぐ。レベルのカメラは中央 (46, 3, -1) が山の中に埋まるので (-250, 120, -250) から北東向きに移し、カメラの FarClip を 500 → 2,000 m にした (500 m では 1 km の地形の半分が切れて空になる)。
- 崖 + 平坦な浜 (2026-12-17、ノルマンディー型): 新パラメータ `CliffBeachWidth` (m、既定 0 = 無効、キー `Terrain.CliffBeachWidth`)。熱侵食の後・海底の前に、汀線 (解析の d = 0) から CliffBeachWidth 以内の陸を浜の面 `SeaLevel + 0.3 + BeachSlope x (-d)` より高くしない (`h += (min(h, 面) - h) x smoothstep`、縁は 2 セル幅)。台地はその内側の縁で垂直に切れて崖になり、河川侵食で浜の面より低く削れていた谷は崖の切れ目 (ヴァルーズ) として残る。河川侵食は切る前の台地を見るので、川は帯を横切る峡谷を掘ってから切られる。熱侵食の後に切るので崖は安息角に寝ない。Sanitize: [0, 1000]、`CoastDistance >= FlatRadius + FlatFalloff + max(BeachWidth, CliffBeachWidth)`。ハッシュは bCoast かつ > 0 のときだけ混ぜる (既存のキャッシュ名は不変)。Details "Coast (v7)" に "Cliff Beach Width (m)" (bCoast のとき)。
  Test.level の設定: HeightScale 50 / RidgeHeight 60 (起伏の緩い台地)、CoastDrop 0 (台地が崖まで続く)、湾 0.0015 /m ±60 m、海面 -15 m (崖を高く)、CliffBeachWidth 200 m、BeachSlope 0.01 (崖の足元で海面 + 2.3 m)、BeachWidth 60、波食 15 / 10 m / 1.5 m、棚 300 m / 10 m、最深 25 m、床 0.02、砂 -12.4 〜 -11.6 (浜の面 -14.7 〜 -12.7 を全部砂に: 帯を広く取ると浜の上部が草になる)、岩 18° 〜 30° (崖面は 80° 超で岩)。単体テスト: 高さ -25 〜 +61 m、海 15.5 %、汀線 1,179 セル。キャプチャ: 浜の上 (141, -11, 141) から崖の壁が海岸沿いに続く、沖 (330, -5, 330) から崖の列と切れ目の谷、レベルのカメラは台地の縁の上 (60, 70, 60) から海岸沿い。
  よりナチュラルな砂浜と崖 (2026-12-17、提案の 1 = D1 + A1 + C1 + C2):
  - D1 トリプラナー投影 (TerrainPS = GeometryPS の TERRAIN_LAYERS): 法線の |N| の pow (TerrainLayerParams.z = `LayerTriplanarSharpness`、0 = 無効、描画のみ・ハッシュ外、キー `Terrain.LayerTriplanarSharpness`、既定 4) で X / Y / Z 投影を混ぜる。上面は従来どおり頂点 UV + TBN、側面はワールド座標 (X 面 (z, -y)、Z 面 (x, -y)) を `TerrainLayerParams.w = UVTiling.x / Width` (上面と同じ 1 m あたりの密度) x レイヤー倍率で投影し、法線は軸に沿った枠でワールドへ (X 面: (nz・sign(N.x), -ny, nx))。側面の重みが 0.004 未満なら側面をサンプルしない (平地は従来と同じコスト)。重みと向きは頂点法線ではなく幾何法線 (cross(ddy(wp), ddx(wp))、頂点法線の側に向ける) から取る: 崖は 3 セル幅で頂点法線が面に沿って上向き ↔ 横向きと変わるので、頂点法線だと面の中に上面投影の縞が透けた。崖の切り口は 2 → 3 セル (格子に斜めの 2 セルの壁は三角形が交互に東 / 北を向いて縞に見える)。チャンクの四角形の対角線を固定から「高低差の小さい方」に変更 (CreateTerrainChunk。斜めの崖で三角形が交互に違う向きを向く細い縞 = 階段を消す。全 LOD に同じ規則)。レイヤーごとにワールド空間の法線を求めて重みで足し正規化 (以前は接線空間で混ぜてから 1 回 mul)。
  - A1 `CliffNoiseFrequency` / `CliffNoiseAmplitude` (1/m, m): 崖線の判定だけに足す高周波ノイズ (FBM 3 oct、オフセット 131 / 29)。汀線と浜の面は湾ノイズの d のまま。Sanitize の最小 CoastDistance に振幅を足す。
  - C1 `BeachUpperWidth` / `BeachUpperSlope`: 浜の面を 2 段に。汀線から (CliffBeachWidth - BeachUpperWidth) までは BeachSlope、崖寄りの BeachUpperWidth は BeachUpperSlope。
  - C2 `BeachRelief` (m): 海岸に沿った座標 u = -x sin a + z cos a と汀線からの距離で、FBM(u / 60, dist / 12) x 0.7 + FBM(u / 14, dist / 14) x 0.3 の異方性ノイズを浜の面に足す (汀線 10 m と崖の足元 20 m で smoothstep で消す)。
  - ハッシュ: CliffBeachWidth > 0 のときだけ混ぜる (A1 / C1 / C2)。Details "Coast (v7)" (Cliff Beach Width > 0 のとき) と "Layers" の Triplanar Sharpness。
  - Test.level: 崖ノイズ 0.03 /m ±12 m、浜の上部 40 m / 0.04、干潟 0.004、微地形 0.3 m、トリプラナー 4、砂 -12.2 〜 -11.4 (浜の面: 汀線 -14.7 → 干潟の端 -14.06 → 崖の足元 -12.46)。
  既知: 崖面のテクスチャの縦伸びは D1 で解消 (側面投影)。残り: 濡れた砂 / チョークの地層 / 礫レイヤー (D2 / D3 / D4)。崖の縁ぎりぎり (高さ 30 m 付近) にカメラを置くと地形の裏側に入るので注意。
  提案の 2 / 3 = A2 + A3 + A4 + B1 + C3 + C4 (2026-12-17、すべて崖 + 浜のパスの中。CliffBeachWidth > 0 のときだけハッシュに混ぜる。cd = 崖線 (d + 崖ノイズ) からの距離、浜側が正。cliffH = 切る前の高さ - 浜の面):
  - A2 `CliffSlopeNoise` (0..1): 切り口の幅 soft = 3 セル x (1 + 3 x 値 x ノイズ01 (0.01 /m))。`CliffTopRound` (m): 台地側 R の帯で 1/4 円 (drop = R (1 - sqrt(1 - t^2)))、cliffH < 4R では比例して弱める。切る前の高さに適用してから min(h, 浜) で切る。
  - A3 `CliffStackDensity` (0..1): 足元 40 m 以内 (25 → 40 m で消える) で FBM(0.035 /m) の n01 がしきい値 t = 0.8 - 0.3 x 値 を超える所を切らずに残す。岩柱 = cliffH x 0.7 x smoothstep((n01 - t) / 0.12) (しきい値をわずかに超えた小さな塊は低い丘になり針にならない)、崩落岩塊 = min(cliffH x 0.15, 4 m) x min(2 smoothstep((n01 - t + 0.15) / 0.08), 1)。max(切った高さ, min(浜 + 盛り上がり, 元の高さ))。
  - A4 `CliffTalusHeight` (m): 浜の面に max(T x m - 0.7 cd, 0) (tan 35 度)。m = smoothstep((n01(0.02 /m) - 0.45) / 0.25) x saturate(cliffH / 3T) (ノイズで途切れ、低い崖では小さい)。
  - B1 `ShorePlatformWidth` (m): 崖の足元から cd < 幅 を波食台 (shelfCore、2 セルで消える): 浜の微地形 (C2) を消し、0.15 m の岩の凹凸 (FBM 0.12 /m) を足し、岩マスク 1。`BeachBermHeight` / `BeachBermWidth`: 中心 cd = 幅 + W/2 の (1 - t^2)^2 の堤、岩マスク 0.5 (砂と混ざる)。
  - 谷の出口 (lowF): 崖線の 10 m と 25 m 奥 (切る前の格子 `before`) の 3x3 の最低点が浜より 2 → 17 m 高いまでを「低い」として、波食台と堤を (1 - lowF) で消し、砂丘を lowF で出す。台地の高さではなく谷底を拾うために最低点を使う。
  - C3 `BeachStreamDepth` / `BeachStreamWidth` (m): 流量の重み (flowW、陸のセルだけ。海底の D8 の流れを数えると沖に扇が出る) を幅 W の断面 streamS = s0 (1 - (r/W)^2)、幅 3W の裾 streamWide に散布 (s0 = sqrt(saturate((flow - 0.02) / 0.3)))。浜 (onBeach > 0、d < 0) で、参照位置を FBM で W/2 だけ横にずらして (蛇行) streamS を引き、幅のしきい値 (0.45 - 0.35 n01、幅 0.3 の smoothstep = 土手は半径の 1/4 ほどで立ち上がる) と深さ (0.7 + 0.3 n01) を揺らして掘る。床は海面 - 深さ / 2 (下部の浜は海面 + 0.3..0.7 m しかないので、海面で止めると平底の浅いくぼみにしかならない。河口側は海水で満たされる潮汐クリークになる)。汀線 25 m 以内は streamWide x 0.6 x 深さ で持ち上げる (扇状地)。砂丘は (1 - 1.5 streamS) で切れ目。
  - C4 `DuneHeight` / `DuneWidth` (m): lowF の浜の cd 8 → DuneWidth (+15 m で消える) に、汀線と平行な列 ridge = 0.5 + 0.5 cos(2π cd / 15 + 3 FBM(0.03 /m)) x 海岸方向の切れ目 smoothstep((n01(0.015 /m) - 0.3) / 0.4)。
  - マスク: `BuildTerrainHeightmap` の新しい引数 `FTerrainShoreMasks* OutMasks` (Beach = onBeach、Rock = 波食台 / 堤) を `CreateTerrain` が bLayerBlend && 崖 + 浜 のときに受け取り、岩 = max(傾斜の岩, Rock)、砂 = max(従来, Beach) x (1 - 岩) にする (堤の頂が砂の高さ帯より高くても草にならない)。
  - Details "Coast (v7)" に Cliff Face / Cliff Foot / Beach の 3 群 (Separator + TextDisabled。この ImGui に SeparatorText は無い)。INI キーと単体テストの LevelKeys.inc にも追加。単体テストに `-diff a.level b.level [name]` (高さの差の件数 / 最大 / 平均と `<name>_diff.pgm`、±2 m) を追加して各要素の効果を確認した。
  - Test.level: CliffSlopeNoise 0.6、CliffTopRound 3、CliffStackDensity 0.3 (0.5 では足元の帯の大半が岩になる)、CliffTalusHeight 6、ShorePlatformWidth 25、堤 1.5 x 12、川 0.7 x 8、砂丘 2.5 x 40。崖の足元の帯は岩の台 → 堤 → 砂、谷の出口は砂が谷へ続き砂丘の列、川は崖線から汀線まで蛇行する溝。
  既知: 砂丘の列は 2 m セルでは起伏がゆるく見える (DuneHeight 2.5 で実測 +1.3 m 前後)。堤の岩テクスチャは礫レイヤー (D4) があればそちらへ。Test.level の霧 (C0.FogDensity 0.02) のためレベル本体のキャプチャは霞む。 浜の川 (0.7 m x 8 m) は平坦な光では横からうっすら帯に見える程度 (高さはエンジン = 単体テストでセル単位一致: ATerrain は環境変数 TERRAIN_DUMP=<path> で高さを float32 で書き出し、TerrainTest -level は <name>.f32 を書く。-diff はエンジン経路 CreateTerrain(flow + masks) と BuildTerrainHeightmap 単体の一致も出す)。見えるようにするのは濡れた砂 (7b) / 海 (7c) の仕事。
- 注意: `EngineSettings.ini` の `[Actor.N]` は開いたレベルの同じ添字 / 同じクラスのアクターに上書きされる (カメラも Terrain.* も)。Test.level の `[Actor.5]` = ATerrain は INI にも同じセクションがあるので、INI 側の Terrain.* も同じ値に揃えた (揃えないと起動時に INI の古い値が勝つ)。ヘッドレスのキャプチャでカメラを変えるときは INI の `[Actor.*]` を一時的に消す。単体テストは `TerrainTest.exe <out> -level <.level | .ini> [name]` でそのファイルの Terrain.* をそのまま生成できる (キー表は SettingsManager.cpp の `ReadTerrainParams` から生成した LevelKeys.inc)。
- 未確認: Details の "Coast (v7)" ツリーの操作は対話起動していない。

---

## 2.x 濡れた砂 / チョークの地層 / 礫レイヤー / 海アクター (D2〜D4 + 7b + 7c、v8、2026-12-23)

**ねらい:** 砂浜を海に「接続」する。汀線付近の砂を濡らし (暗く、低ラフネス)、崖面をチョーク (白 + 黒いフリント帯) に見せ、堤 (B1) と漂着線に礫を敷き、海面をアクターとして置く。地形メッシュ (ハイトフィールド) は変えず、頂点カラー alpha と第 4 レイヤーの重みを追加するだけなので、v7 の Test.level は同じ形のまま。

### 7b 汀線距離 + 濡れた砂 (D2)

- `ComputeShoreDistance(Heights, Columns, Rows, CellX, CellZ, SeaLevel, OutDistance)`: 海セル (`h < SeaLevel + 0.02`) を 0 にして 3×3 チャンファー距離を 2 パス (前方 / 後方) で伝播。海が無いレベルは全セル 1e6。`CreateTerrain(..., OutShoreDistance)` で任意に返し、`FTerrainHeightfield::ShoreDistance` に保持。
- 頂点カラー = (草, 岩, 砂, **濡れ**)。第 4 レイヤー (礫) の重みは `1 - (r + g + b)` で暗黙に表す (礫 p を塗るときは草 / 岩 / 砂を `(1 - p)` 倍)。
- 濡れ `wet = (hs <= 0) ? 1 : wetH * wetD`、`hs = 高さ - SeaLevel`、`wetH = 1 - SmoothStep01(hs / WetSandHeight)`、`wetD = 1 - SmoothStep01(shoreDist / WetSandDistance)`。シェーダーは `baseColor *= 1 - WetSandDarkening * wet`、ラフネスを `WetSandRoughness` へ `wet` で lerp。
- 漂着線 (strandline): `hs ≈ WetSandHeight ± 0.15 m` の帯 (FBM 0.01/m で ±0.12 m 揺らし、FBM 0.06/m のしきい値 0.35..0.65 で途切れ、砂の重み > 0.3 の所だけ) に礫重み `StrandlineAmount * band`。
- 有効条件 `bWet = bSeaLevel && bLayerBlend && (WetSandHeight > 0 || StrandlineAmount > 0)`。`WetSandHeight / WetSandDistance / StrandlineAmount` は `bSeaLevel` の下でハッシュに入る (メッシュ再生成)。

### D4 礫レイヤー (第 4 レイヤー)

- `FTerrainShoreMasks { Beach, Rock, Pebble }`: Rock は波食台だけ、Pebble は堤 `onBeach * saturate(2 * bermM)`。礫は傾斜 18°〜32° でフェードアウトし (岩柱 / 崖面に乗らない)、`bSeaLevel` のとき海面 + (WetSandHeight + BeachBermHeight + 0.8 m) より上でもフェードアウト (転石の上面に乗らない)。
- `GeneratePebbleTextures`: Worley 16×16 セルを丸石のドームに (半径 0.38 + 0.22·hash、F2−F1 で縁)、灰 0.40〜0.68 に色相を少し、すき間は暗い湿った砂、HeightToNormal 強度 5、1024²。`Saved/ProceduralTexture/TerrainPebble_diff_v2.dds` / `TerrainPebble_nor_dx_v2.dds`。無ければ岩テクスチャにフォールバック。
- シェーダー: `float4 w = float4(Color.rgb, saturate(1 - r - g - b))` を pow / 正規化、第 4 レイヤーは `TerrainLayer3BaseColor / Normal` (t47 / t48)、タイリング `TerrainLayer3.x`、ラフネス `TerrainLayer3.y`。`TEXTURE_TYPE::COUNT` 58 → 60 DWORD (上限 64)。

### D3 チョークの地層 (シェーダーのみ)

- `ChalkStrata` (強さ 0..1) > 0 のとき、岩レイヤーの色を急斜面 (`steep = smoothstep(0.3, 0.65, 1 - 頂点法線.y)`、幾何法線だと三角形ごとに切り替わって多角形が見えるので補間法線) で白 (0.92, 0.90, 0.82)·層ごとのトーン 0.86..1.0 へ `0.8 * ChalkStrata` だけ寄せる。
- 地層: `yy = 高さ + 1.0·sin(x·0.013 + z·0.011) + 0.5·sin(x·0.041 − z·0.037)` (うねり ±1.5 m)、`layerId = floor(yy / ChalkStrataSpacing)`、`phase = frac(yy / spacing)`。フリント帯は `phase ≈ 0.5`、太さは場所で 3〜12 % に変化、横方向の正弦ゲートで途切れ、細かい結核 (nodules) の斑を加算、(0.10, 0.10, 0.09) に `band * 0.85 * ChalkStrata` で暗くする。
- 定数 (b8 `TERRAIN_LAYER_CONSTANT` 80 B): `Tiling, Roughness, Params, Layer3 = {礫タイリング, 礫ラフネス, ChalkStrata, ChalkStrataSpacing}, Wet = {WetSandDarkening, WetSandRoughness, 0, 0}`。`ComputeLayerStyleKey` に描画パラメータ 6 つと (以前抜けていた) `LayerTriplanarSharpness` を追加。

### 7c 海アクター `ASea` (Sea.h / Sea.cpp)

- `FSeaParams { bFollowTerrain = true, Height = 0, Size = 0 (0 = 地形の 1.5 倍), Subdivisions = 128, DepthFade = 0.6, DeepDepth = 5, DeepTint = (0.35, 0.55, 0.70), WaveTiling = 30 }` + `Sanitize / ComputeHash`。
- `ASea : AStaticMeshActor`、Tick で `key = パラメータ hash ^ 地形ハイトフィールド ptr ^ 地形位置 ^ 海面 Y` を比べて `RebuildSea()`: 位置 = (地形 x, 水面 Y, 地形 z)、`CreatePlane(size, size, sub, sub, {WaveTiling, WaveTiling})`、頂点ごとに水深 = 水面 Y − `ATerrain::GetHeightAt` (地形外は DeepDepth)、Color = (lerp(1, DeepTint, SmoothStep01(depth / DeepDepth)), alpha = SmoothStep01(depth / DepthFade))。メッシュ名 `Sea_%016llx`、`bAffectDistanceField = false`、影を落とさない。
- 水面 Y: `bFollowTerrain` かつ `ATerrain::HasSeaLevel()` なら `ATerrain::GetSeaLevelWorldY()` (ローカル (0, SeaLevel, 0) → ワールド)、それ以外は `Height`。
- マテリアル (スロット 0、`ApplyDefaultMaterial`): BaseColor (0.07, 0.24, 0.30)、Specular 1、Roughness 0.12、Opacity 0.85、BLEND_Translucent、法線 = `GenerateWaterNormal` (3 バンド FBM、強度 1.2、512²、`TerrainWater_nor_dx_v2.dds`)。波は静止 (アニメーションは未実装)。
- 設定: `ActorSnapshot::bSea / Sea`、`Sea.FollowTerrain / Height / Size / Subdivisions / DepthFade / DeepDepth / DeepTint / WaveTiling` キー、Details "Sea (7c)"、`RegisterClass<ASea>()` (ATerrain の次)。

### 新しいキー / Test.level のプリセット

| キー | 範囲 | Test.level | 用途 |
|---|---|---|---|
| `Terrain.WetSandHeight` | 0..20 m | 1 | 濡れ帯の高さ (0 で無効) |
| `Terrain.WetSandDistance` | 1..1000 m | 80 | 汀線距離のフェード |
| `Terrain.StrandlineAmount` | 0..1 | 0.6 | 漂着線の礫 |
| `Terrain.LayerPebbleTiling` | 0.001..1000 | 8 | 礫テクスチャのタイリング (2.5 だと石が 30 cm 級で大きすぎた) |
| `Terrain.LayerPebbleRoughness` | 0..1 | 0.85 | |
| `Terrain.ChalkStrata` | 0..1 | 0.7 | チョーク化の強さ |
| `Terrain.ChalkStrataSpacing` | 0.2..50 m | 3 | 地層の間隔 |
| `Terrain.WetSandDarkening` | 0..1 | 0.5 | |
| `Terrain.WetSandRoughness` | 0..1 | 0.35 | |

Test.level は `NumActors=7`、`[Actor.6] ASea` (Sea.Subdivisions 256、WaveTiling 40、DepthFade 0.6、DeepDepth 5、C0 at (0, −15, 0))。`EngineSettings.ini` も `[Actor.6]` を同期済み。

### 検証 (2026-12-23)

- MSBuild Release x64 OK、TerrainTest スイート (決定性 / チャンク / LOD / スカート / メッシュ一致) OK、`-level Test.level` の統計は v7 と同じ (高さ −25.2..60.9 m、海 15.5 %)。`-savelevel` で `Sea.*` キーと `[Actor.6]` が往復する。
- ヘッドレスキャプチャ (INI の `[Actor.N]` を剥がして): 沖から見た海面が水深で透け / 濃くなる、汀線に濡れ帯、堤に礫、崖面に白いチョーク + うねる黒帯、転石の上面に礫が乗らない。
- 既知: 海面は静止 (波のアニメーション無し、反射は SSR / Lumen 任せ)。濡れ帯は低い太陽光では暗さが分かりにくい (WetSandRoughness の鏡面で見る)。サンプルの TAA 静止キャプチャでは水面の法線が強すぎる所がある (`WaveTiling` を下げると落ち着く)。Details の "Sea (7c)" / "Wet sand / strandline (7b)" は対話起動していない。

---
## 3. 次のフェーズ (未実装)


- **海面のアニメーション / 浅瀬の泡 (7d 候補)。** `ASea` の法線をスクロールし、`alpha` の 0.1〜0.3 の帯に泡テクスチャを足す。
- **地面への吸着。** `ATerrain::GetHeightAt` を ATree / 岩の散布 / AManny の足元に使う。
