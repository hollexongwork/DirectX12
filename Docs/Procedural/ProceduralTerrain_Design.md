# プロシージャル地形 設計書 (フェーズ 1 〜 5)

**対象ブランチ:** `Procedural` (フェーズ 1 = `81faebb` / `0df754d`、フェーズ 2 + 3 = `1c71af5`、フェーズ 4 と 5 (形の自然化、v5) はその上)。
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
| `ProceduralMeshGenerator.h/.cpp` | `FProceduralTerrainParams` (v1: NoiseOffset / FlatRadius / FlatFalloff、v2: Warp* / Ridge* / Terrace* / Erosion*、v5: RidgeBaseline / ValleyFlattening / FlatIrregularity / Detail* / Thermal* / TalusAngle / Flow*、GeneratorVersion / Sanitize / ComputeHash)、`FProceduralNoise::Ridged2D`、`FProceduralMeshBuilder::EvaluateTerrainHeight` / `BuildTerrainHeightmap` / `ErodeHeightmap` / `ThermalErodeHeightmap` / `ComputeFlowAccumulation`、`CreateTerrain(Params, OutHeightmap, OutFlow)` |
| `Terrain.h/.cpp` | `FProceduralTerrainStats`、`FTerrainHeightfield` (SampleLocal)、`ATerrain` (生成時間を `[Terrain]` で OutputDebugString) |
| `ActorClassRegistry.cpp` | `RegisterClass<ATerrain>()` (AField の次 = Add Actor メニューの並び) |
| `SettingsManager.h/.cpp` | `ActorSnapshot::bTerrain / Terrain`、Capture / Apply / Write / Read |
| `ImGuiManager.h/.cpp` | `DrawProceduralTerrainSection` (Details。統計 / カメラ直下の地表高さ / Seed / Size & Resolution / Relief / Domain Warp / Ridges / Terraces / Hydraulic Erosion / Flat Centre / Vertex Colour) |
| `Saved/Levels/Picnic.level` | `[Actor.19] ATerrain` 追加 (NumActors 20)、`[Actor.7] AField` を非表示。フェーズ 2 で `Terrain.Warp* / Ridge* / Terrace* / Erosion*` キー、フェーズ 3 で `Terrain.LayerBlend / RockSlope* / SandHeight* / LayerNoise* / Layer*` キー、フェーズ 5 で `Terrain.RidgeBaseline / ValleyFlattening / FlatIrregularity / Detail* / Thermal* / TalusAngle / Flow*` キー追加 |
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

水食は点関数では表せないので、フェーズ 2 から高さは格子で先に確定し、`CreateTerrain` はその格子を頂点に写すだけになった (頂点の Y == ハイトマップ、単体テストで一致を確認)。v5 で後処理は次の順になった (各段は該当パラメータが 0 なら飛ばす):

1. **斜面依存の細部** (`DetailHeight > 0`): 中央差分の勾配 `g` から `slope01 = saturate(|g| / 0.6)` を取り、振幅 `DetailHeight · ((1 - DetailSlopeBias) + DetailSlopeBias · slope01)` の fBm (`DetailFrequency`、`DetailOctaves`、ノイズ空間を +101 / +57 ずらす) を足す。平坦化マスクを掛けるので平地には付かない。
2. **水食** `ErodeHeightmap` (下記)。
3. **流量と河道** (`FlowCarveDepth > 0` または `FlowSandAmount > 0` または呼び出し側が `OutFlow` を要求): `ComputeFlowAccumulation` が D8 (8 近傍の最急降下) で各セルの集水面積 (セル数、自分を含む) を高い順に積む。`w = saturate((ln A - ln FlowThreshold) / (ln Amax - ln FlowThreshold))` を 3 x 3 の箱フィルタで 4 回ぼかして最大値で正規化したものが河道の重み [0, 1]。掘り込みは `FlowCarveDepth · w^0.7 · smoothstep(0.08, 0.20, |g|)`: 勾配 8 % 以下の平野では D8 の流路が格子に沿った直線になるので掘らない。重みは `OutFlow` (= `FTerrainHeightfield::Flow`) として返し、レイヤーの砂にも使う。
4. **熱侵食** `ThermalErodeHeightmap` (`ThermalIterations > 0`): Musgrave の方式。反復ごとに各セルから 8 近傍への高さ差が安息角 `tan(TalusAngle) · セル幅` (対角は √2 倍) を超える分の最大値の `0.5 · ThermalRate` を、超過量に比例して低い近傍へ移す (差分バッファで同時更新)。崖と河道の壁を安息角まで寝かせる。
5. `FlatRadius > 0` なら平坦化マスクを高さと流量の両方に掛け直す。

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
| ErosionDroplets / Strength / Radius | 150,000 / 0.8 / 2 セル | v5 で 40,000 / 0.5 / 3 から強化。細い谷筋がはっきり付く |
| RidgeBaseline | 0.4 | v5。稜線だけ立てる |
| ValleyFlattening | 0.3 | v5。低い所をなだらかに |
| FlatIrregularity | 0.6 | v5。平地の輪郭を最大 1.6 倍まで方向で変える |
| DetailHeight / Frequency / Octaves / SlopeBias | 1.5 m / 0.15 /m / 3 / 0.7 | v5。周期 ~7 m の細部、斜面に 70 % 偏らせる |
| ThermalIterations / TalusAngle / ThermalRate | 30 / 35° / 0.5 | v5。最大勾配 ~37° (細部 / 掘り込みで局所的に 41°) |
| FlowThreshold / FlowCarveDepth / FlowSandAmount | 150 セル / 1.0 m / 0.6 | v5。集水 150 セル以上で沢、1 m 掘って砂を敷く |

v1 のファイル (`Terrain.Warp*` 等のキーが無い `.level` / INI) を読むと v2 のキーはコンストラクタの既定値のまま = 上の値になる。v1 と同じ見た目に戻すには WarpStrength = 0、RidgeHeight = 0、ErosionDroplets = 0。v4 までの見た目 (`v4_look`) は RidgeBaseline / ValleyFlattening / FlatIrregularity / DetailHeight / ThermalIterations / FlowCarveDepth / FlowSandAmount = 0、ErosionDroplets 40,000 / Strength 0.5 / Radius 3、HeightScale 14、RidgeHeight 24。

`Sanitize` の上限: 分割数 1000 (頂点 ~1M)、オクターブ 12、Lacunarity [1, 8]、Persistence [0, 1]、WarpStrength [0, 10]、WarpScale [0.01, 10]、RidgeMaskThreshold [-1.5, 1.5]、RidgeMaskSoftness [0, 2]、TerraceSharpness [0, 1]、ErosionDroplets ≤ 1,000,000、ErosionStrength [0, 1]、ErosionRadius [1, 8]。v5: RidgeBaseline [0, 0.95]、ValleyFlattening [0, 3]、FlatIrregularity [0, 2]、DetailHeight [0, 50]、DetailFrequency [0, 10]、DetailOctaves [1, 12]、DetailSlopeBias [0, 1]、ThermalIterations ≤ 200、TalusAngle [5, 89]、ThermalRate [0, 1]、FlowThreshold [1, 1e6]、FlowCarveDepth [0, 100]、FlowSandAmount [0, 1]。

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

---

## 3. 次のフェーズ (未実装)

- **地面への吸着。** `ATerrain::GetHeightAt` を ATree / 岩の散布 / AManny の足元に使う。
