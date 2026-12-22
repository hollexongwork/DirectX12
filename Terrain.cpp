#include "Main.h"
#include "Terrain.h"
#include "ProceduralTerrainTextures.h"
#include "AssetManager.h"
#include "FBXModel.h"
#include "SceneComponent.h"
#include "CameraComponent.h"
#include "Scene.h"
#include "World.h"

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <unordered_map>

namespace
{
	// チャンクのローカル AABB と LOD ごとの三角形数 (メッシュ本体は FAssetManager の弱参照キャッシュから名前で引く)
	struct FTerrainChunkLayout
	{
		XMFLOAT3                  LocalMin;
		XMFLOAT3                  LocalMax;
		std::vector<unsigned int> LODTriangles;
	};

	// 同じパラメータの地形をキャッシュから取ったときに統計 / ハイトマップ / チャンク配置を復元するための表。
	// RebuildTerrain のたびに、メッシュがもう FAssetManager に無いエントリを捨てる
	struct FTerrainCacheEntry
	{
		FProceduralTerrainStats                    Stats;
		std::shared_ptr<const FTerrainHeightfield> Heightfield;
		std::vector<FTerrainChunkLayout>           Chunks;		// [cz * ChunksX + cx]
	};
	std::unordered_map<unsigned long long, FTerrainCacheEntry> g_TerrainCache;

	// チャンク (ChunkX, ChunkZ) の LOD 段のメッシュ名。(0, 0, 0) をその地形の代表名として使う
	void MakeTerrainMeshName(unsigned long long Hash, unsigned int ChunkX, unsigned int ChunkZ, unsigned int LOD, char (&Out)[64])
	{
		sprintf_s(Out, "Terrain_%016llx_c%u_%u_l%u", Hash, ChunkX, ChunkZ, LOD);
	}

	// Root の描画設定 (マテリアル / テクスチャ / レイヤー / 可視性 / 影) の鍵。変わったらチャンクへ写す
	unsigned long long ComputeRenderStateKey(const UStaticMeshComponent* Root)
	{
		unsigned long long h = 1469598103934665603ULL;
		auto Mix = [&h](const void* Data, size_t Size)
			{
				const unsigned char* p = static_cast<const unsigned char*>(Data);
				for (size_t i = 0; i < Size; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
			};
		auto MixPtr = [&Mix](const void* P) { Mix(&P, sizeof(P)); };
		for (const FMaterialSlot& slot : Root->GetMaterialSlots())
		{
			Mix(&slot.Mat, sizeof(slot.Mat));	// Material は POD (MATERIAL 定数 + フラグ) なのでバイト列で比較できる
			MixPtr(slot.BaseColor.get());
			MixPtr(slot.Normal.get());
			MixPtr(slot.ARM.get());
		}
		const FTerrainLayerSetup& L = Root->GetTerrainLayers();
		const unsigned int enabled = L.bEnabled ? 1u : 0u;
		Mix(&enabled, sizeof(enabled));
		MixPtr(L.Layer1BaseColor.get());
		MixPtr(L.Layer1Normal.get());
		MixPtr(L.Layer2BaseColor.get());
		MixPtr(L.Layer2Normal.get());
		Mix(&L.Constant, sizeof(L.Constant));
		const unsigned int flags = (Root->IsVisible() ? 1u : 0u) | (Root->GetCastShadow() ? 2u : 0u) | (Root->GetRenderVelocity() ? 4u : 0u);
		Mix(&flags, sizeof(flags));
		return h;
	}

	// 原点から AABB への最短距離
	float DistanceToBox(const XMFLOAT3& P, const XMFLOAT3& Min, const XMFLOAT3& Max)
	{
		const float dx = fmaxf(fmaxf(Min.x - P.x, 0.0f), P.x - Max.x);
		const float dy = fmaxf(fmaxf(Min.y - P.y, 0.0f), P.y - Max.y);
		const float dz = fmaxf(fmaxf(Min.z - P.z, 0.0f), P.z - Max.z);
		return sqrtf(dx * dx + dy * dy + dz * dz);
	}

	bool FileExists(const std::string& Path)
	{
		return !Path.empty() && std::filesystem::exists(Path);
	}
}

// ============================================================
//  FTerrainHeightfield
// ============================================================
bool FTerrainHeightfield::SampleLocal(float LocalX, float LocalZ, float& OutHeight) const
{
	if (!IsValid() || Width <= 0.0f || Depth <= 0.0f)
		return false;

	// CreateTerrain の格子: x = -W/2 + u W (列), z = D/2 - v D (行)
	const float u = (LocalX + Width * 0.5f) / Width;
	const float v = (Depth * 0.5f - LocalZ) / Depth;
	if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
		return false;

	const unsigned int cols = Columns - 1;	// クアッド数
	const unsigned int rows = Rows - 1;
	float fx = u * static_cast<float>(cols);
	float fz = v * static_cast<float>(rows);

	unsigned int c0 = static_cast<unsigned int>(fx);
	unsigned int r0 = static_cast<unsigned int>(fz);
	if (c0 >= cols) c0 = cols - 1;	// u = 1 の端
	if (r0 >= rows) r0 = rows - 1;
	const float tx = fx - static_cast<float>(c0);
	const float tz = fz - static_cast<float>(r0);

	const float h00 = Heights[static_cast<size_t>(r0) * Columns + c0];
	const float h10 = Heights[static_cast<size_t>(r0) * Columns + c0 + 1];
	const float h01 = Heights[static_cast<size_t>(r0 + 1) * Columns + c0];
	const float h11 = Heights[static_cast<size_t>(r0 + 1) * Columns + c0 + 1];

	// 三角形分割 (i0, i1, i2) / (i1, i3, i2) は対角 i1-i2 で割るが、
	// 地面の吸着用途では双線形で十分 (対角上の誤差は格子 1 セルの高低差 x 1/8 以下)
	const float h0 = h00 + (h10 - h00) * tx;
	const float h1 = h01 + (h11 - h01) * tx;
	OutHeight = h0 + (h1 - h0) * tz;
	return true;
}

// ============================================================
//  ATerrain
// ============================================================
ATerrain::ATerrain()
{
	// 再生成は Tick で行う (AStaticMeshActor は Tick 不要にしているので戻す)
	bCanEverTick = true;

	// 既定のパラメータ: 200 m 四方 / 1 m 格子 (40k 頂点、80k 三角形)、起伏 ±14 m、
	// 周期 ~100 m のなだらかな丘。中心半径 14 m は平地 (テーブル ±8 x ±3.5 m、焚き火 (4, -7.9)、
	// 木 (-8.5, 8.5) を含む) で、そこから 16 m かけて起伏へつなぐ
	m_Params.Width = 200.0f;
	m_Params.Depth = 200.0f;
	m_Params.SubdivisionsX = 200;
	m_Params.SubdivisionsZ = 200;
	m_Params.HeightScale = 16.0f;
	m_Params.Frequency = 0.010f;
	m_Params.Octaves = 6;
	m_Params.Lacunarity = 2.0f;
	m_Params.Persistence = 0.5f;
	m_Params.Seed = 1;
	m_Params.UVTiling = { 50.0f, 50.0f };	// 4 m ごとに 1 タイル (遠景で繰り返しが目立たない)
	m_Params.FlatRadius = 14.0f;
	m_Params.FlatFalloff = 16.0f;
	m_Params.bColorByHeight = false;

	// v2: 丘の格子感をワープで崩し、低周波マスクで選んだ 4 割ほどの領域に高さ 24 m の尾根を足す。
	// 段丘は既定で無効。水食は 4 万粒 (1 m 格子 200 x 200 で数十 ms) で谷筋だけが見える程度
	m_Params.WarpStrength = 0.35f;
	m_Params.WarpScale = 0.5f;
	m_Params.RidgeHeight = 30.0f;
	m_Params.RidgeFrequency = 0.006f;
	m_Params.RidgeOctaves = 5;
	m_Params.RidgeMaskFrequency = 0.004f;
	m_Params.RidgeMaskThreshold = 0.15f;
	m_Params.RidgeMaskSoftness = 0.35f;
	m_Params.TerraceHeight = 0.0f;
	m_Params.TerraceSharpness = 0.7f;
	m_Params.ErosionDroplets = 8000;		// v6: 河川侵食が形を決めるので雨粒は軽く (半径 1、強さ 0.3)。v5 単独なら 150000 / 0.8 / 2
	m_Params.ErosionStrength = 0.3f;
	m_Params.ErosionRadius = 1;

	// v5: 形を自然に。尾根は稜線だけ立て (baseline 0.4)、谷と平野は冪で平らに、平地の縁はノイズで崩す。
	// 斜面だけに 7 m 周期の細部、熱侵食で崖を 35 度まで寝かせ、D8 流量 (150 セル以上) で沢を掘って砂を敷く
	m_Params.RidgeBaseline = 0.4f;
	m_Params.ValleyFlattening = 0.3f;
	m_Params.FlatIrregularity = 0.6f;
	m_Params.DetailHeight = 1.0f;
	m_Params.DetailFrequency = 0.15f;
	m_Params.DetailOctaves = 3;
	m_Params.DetailSlopeBias = 0.7f;
	m_Params.ThermalIterations = 10;
	m_Params.TalusAngle = 35.0f;
	m_Params.ThermalRate = 0.5f;
	m_Params.FlowThreshold = 150.0f;
	m_Params.FlowCarveDepth = 0.6f;
	m_Params.FlowSandAmount = 0.6f;

	// v6: 河川侵食。150 反復で尾根から外周まで分岐する谷を刻む (200² 格子で ~0.8 s)。海面は既定で無効。
	// 形はここで決まるので、細部 / 水食 / 熱侵食 / 河道は v5 より弱めにしてある (上の値)
	m_Params.FluvialIterations = 150;
	m_Params.FluvialUplift = 0.003f;
	m_Params.FluvialErosion = 0.05f;
	m_Params.FluvialExponent = 0.5f;
	m_Params.FluvialDiffusion = 0.03f;
	m_Params.bSeaLevel = true;
	m_Params.SeaLevel = -2.0f;

	// v7: 海岸。北東 70 m 先が汀線 (湾 / 岬 ±20 m)、陸は 80 m 幅で 8 m 下り、沖は 40 m で 6 m の棚から最大 12 m へ。
	// 波食 10 回で急な所は崖、緩い所は勾配 5 % の砂浜 (幅 30 m)
	m_Params.bCoast = true;
	m_Params.CoastAngle = 45.0f;
	m_Params.CoastDistance = 70.0f;
	m_Params.CoastRampWidth = 40.0f;
	m_Params.CoastDrop = 8.0f;
	m_Params.CoastNoiseFrequency = 0.01f;
	m_Params.CoastNoiseAmplitude = 20.0f;
	m_Params.CoastPlainSlope = 0.02f;
	m_Params.ShelfWidth = 40.0f;
	m_Params.ShelfDepth = 6.0f;
	m_Params.MaxDepth = 12.0f;
	m_Params.SeabedRelief = 0.3f;
	m_Params.WaveErosionIterations = 10;
	m_Params.WaveReach = 6.0f;
	m_Params.WaveHeight = 1.0f;
	m_Params.BeachWidth = 30.0f;
	m_Params.BeachSlope = 0.05f;
	m_Params.EstuaryWidth = 10.0f;
	m_Params.CliffBeachWidth = 0.0f;
	m_Params.CliffNoiseFrequency = 0.02f;
	m_Params.CliffNoiseAmplitude = 0.0f;
	m_Params.BeachUpperWidth = 0.0f;
	m_Params.BeachUpperSlope = 0.04f;
	m_Params.BeachRelief = 0.0f;
	m_Params.CliffSlopeNoise = 0.0f;
	m_Params.CliffTopRound = 0.0f;
	m_Params.CliffStackDensity = 0.0f;
	m_Params.CliffTalusHeight = 0.0f;
	m_Params.ShorePlatformWidth = 0.0f;
	m_Params.BeachBermHeight = 0.0f;
	m_Params.BeachBermWidth = 10.0f;
	m_Params.BeachStreamDepth = 0.0f;
	m_Params.BeachStreamWidth = 6.0f;
	m_Params.DuneHeight = 0.0f;
	m_Params.DuneWidth = 40.0f;
	// 7b / D2-D4 (既定は無効。Test.level で有効にする)
	m_Params.WetSandHeight = 0.0f;
	m_Params.WetSandDistance = 80.0f;
	m_Params.StrandlineAmount = 0.0f;
	m_Params.LayerPebbleTiling = 2.0f;
	m_Params.LayerPebbleRoughness = 0.85f;
	m_Params.ChalkStrata = 0.0f;
	m_Params.ChalkStrataSpacing = 3.0f;
	m_Params.WetSandDarkening = 0.5f;
	m_Params.WetSandRoughness = 0.35f;

	// v3: 草 / 岩 / 砂のレイヤー。既定の地形の傾斜は p90 = 13 度 / p99 = 20 度 / 最大 37 度なので
	// 14..24 度で岩 (急な 1 割弱)、平坦化した中央は砂、その他は高さ -1.0..-0.2 m 以下 (谷底) だけ砂
	// (既定の地形は平野が 0 m 前後なので、帯を正の高さにすると平野が全部砂になる)。
	// 草 / 砂は 4 m タイル (UVTiling 50 x 1.0)、岩は 8 m タイル (x 0.5)
	m_Params.bLayerBlend = true;
	m_Params.RockSlopeStart = 14.0f;
	m_Params.RockSlopeEnd = 24.0f;
	m_Params.SandHeightStart = -3.0f;	// v7: 海面 -2 m の海底は砂、浜は海面 + 0.8 m まで (勾配 5 % の浜で幅 ~15 m。ノイズで崩れる)
	m_Params.SandHeightEnd = -1.2f;
	m_Params.LayerNoiseFrequency = 0.05f;
	m_Params.LayerNoiseAmount = 0.35f;
	m_Params.LayerTiling = { 1.0f, 0.5f, 1.0f };
	m_Params.LayerRoughness = { 0.85f, 0.75f, 0.9f };
	m_Params.LayerBlendSharpness = 4.0f;
	m_Params.LayerNormalStrength = 1.0f;
	m_Params.LayerTriplanarSharpness = 4.0f;	// 崖面のテクスチャが縦に伸びないように側面投影を混ぜる

	// v4: 4 x 4 チャンク (50 m 角) x 4 段 (1 / 2 / 4 / 8 m 格子)。60 m 以内が LOD 0、以後 2 倍ごとに 1 段
	// (120 m で LOD 2、240 m で LOD 3)。スカート 2 m は既定の起伏 (±14 m + 尾根 24 m) の
	// 隣接段の高さ差 (最大 ~1 m) を十分に隠す
	m_Params.ChunksX = 4;
	m_Params.ChunksZ = 4;
	m_Params.NumLODs = 4;
	m_Params.SkirtDepth = 2.0f;
	m_Params.LOD0Distance = 60.0f;
	m_Params.LODDistanceFactor = 2.0f;
	m_Params.ForceLOD = -1;

	// Root の UStaticMeshComponent はメッシュを持たない (チャンクのコンポーネントが描く)。
	// マテリアル / テクスチャ / レイヤー / 可視性はここに置き、Tick がチャンクへ写す
	UStaticMeshComponent* mesh = GetStaticMeshComponent();
	mesh->SetNumMaterialSlots(NumMaterialSlots);

	// Mesh Distance Field には寄与しない (Terrain.h 冒頭の設計メモ)。
	// セクション側の bAffectDistanceField も RebuildTerrain で false にするので SDF ベイクも走らない
	mesh->SetAffectDistanceFieldLighting(false);
	mesh->SetCastShadow(true);

	ApplyDefaultMaterial();

	// ---- テクスチャ / レイヤー (ARM は無いのでラフネスは b8 のレイヤー値、単一テクスチャ時はマテリアル値) ----
	ApplyLayerSetup();
}

namespace
{
	// 描画のみのレイヤー設定の鍵 (ハッシュには入れない項目 + bLayerBlend)。Tick で変化を検出する
	unsigned long long ComputeLayerStyleKey(const FProceduralTerrainParams& P)
	{
		unsigned long long h = 1469598103934665603ULL;
		auto Mix = [&h](const void* Data, size_t Size)
			{
				const unsigned char* p = static_cast<const unsigned char*>(Data);
				for (size_t i = 0; i < Size; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
			};
		const unsigned int blend = P.bLayerBlend ? 1u : 0u;
		Mix(&blend, sizeof(blend));
		Mix(&P.LayerTiling, sizeof(P.LayerTiling));
		Mix(&P.LayerRoughness, sizeof(P.LayerRoughness));
		Mix(&P.LayerBlendSharpness, sizeof(P.LayerBlendSharpness));
		Mix(&P.LayerNormalStrength, sizeof(P.LayerNormalStrength));
		Mix(&P.LayerTriplanarSharpness, sizeof(P.LayerTriplanarSharpness));
		Mix(&P.LayerPebbleTiling, sizeof(P.LayerPebbleTiling));
		Mix(&P.LayerPebbleRoughness, sizeof(P.LayerPebbleRoughness));
		Mix(&P.ChalkStrata, sizeof(P.ChalkStrata));
		Mix(&P.ChalkStrataSpacing, sizeof(P.ChalkStrataSpacing));
		Mix(&P.WetSandDarkening, sizeof(P.WetSandDarkening));
		Mix(&P.WetSandRoughness, sizeof(P.WetSandRoughness));
		return h;
	}
}

void ATerrain::ApplyLayerSetup()
{
	UStaticMeshComponent* mesh = GetStaticMeshComponent();
	FAssetManager* assets = FAssetManager::GetInstance();
	m_AppliedLayerStyle = ComputeLayerStyleKey(m_Params);

	FProceduralTerrainParams p = m_Params;
	p.Sanitize();

	const std::string sandDiff = "Asset/Texture/coast_sand_02_diff_4k.dds";
	const std::string sandNor = "Asset/Texture/coast_sand_02_nor_dx_4k.dds";

	if (!p.bLayerBlend)
	{
		// 単一テクスチャ (フェーズ 1 / 2 の見た目): スロット 0 = 砂。ARM は RenderManager の既定 1x1 -> マテリアルの Roughness
		if (FileExists(sandDiff)) mesh->SetBaseColorTexture(GroundMaterialSlot, sandDiff.c_str());
		if (FileExists(sandNor))  mesh->SetNormalTexture(GroundMaterialSlot, sandNor.c_str());
		mesh->ClearTerrainLayers();
		return;
	}

	// レイヤー 0 = 草 (生成)、1 = 岩 (生成)、2 = 砂 (アセット)
	using T = FProceduralTerrainTextures;
	T::EnsureGenerated();
	const std::string grassDiff = T::GetGrassBaseColorPath();
	const std::string grassNor = T::GetGrassNormalPath();
	const std::string rockDiff = T::GetRockBaseColorPath();
	const std::string rockNor = T::GetRockNormalPath();
	if (FileExists(grassDiff)) mesh->SetBaseColorTexture(GroundMaterialSlot, grassDiff.c_str());
	if (FileExists(grassNor))  mesh->SetNormalTexture(GroundMaterialSlot, grassNor.c_str());

	FTerrainLayerSetup setup;
	setup.bEnabled = true;
	if (FileExists(rockDiff)) setup.Layer1BaseColor = assets->LoadTexture(rockDiff, true);
	if (FileExists(rockNor))  setup.Layer1Normal = assets->LoadTexture(rockNor, false);
	if (FileExists(sandDiff)) setup.Layer2BaseColor = assets->LoadTexture(sandDiff, true);
	if (FileExists(sandNor))  setup.Layer2Normal = assets->LoadTexture(sandNor, false);
	// レイヤー 3 = 礫 (生成)。無ければ岩で代用 (白い既定テクスチャが出ないように)
	const std::string pebbleDiff = T::GetPebbleBaseColorPath();
	const std::string pebbleNor = T::GetPebbleNormalPath();
	setup.Layer3BaseColor = FileExists(pebbleDiff) ? assets->LoadTexture(pebbleDiff, true) : setup.Layer1BaseColor;
	setup.Layer3Normal = FileExists(pebbleNor) ? assets->LoadTexture(pebbleNor, false) : setup.Layer1Normal;
	setup.Constant.Tiling = { p.LayerTiling.x, p.LayerTiling.y, p.LayerTiling.z, 0.0f };
	setup.Constant.Roughness = { p.LayerRoughness.x, p.LayerRoughness.y, p.LayerRoughness.z, 0.0f };
	setup.Constant.Params = { p.LayerBlendSharpness, p.LayerNormalStrength, p.LayerTriplanarSharpness,
		p.UVTiling.x / fmaxf(p.Width, 1.0e-3f) };	// 側面投影は上面と同じ密度 (1 m あたりの繰り返し数)
	setup.Constant.Layer3 = { p.LayerPebbleTiling, p.LayerPebbleRoughness, p.ChalkStrata, p.ChalkStrataSpacing };
	setup.Constant.Wet = { p.WetSandDarkening, p.WetSandRoughness, 0.0f, 0.0f };
	mesh->SetTerrainLayers(setup);
}

void ATerrain::ApplyDefaultMaterial()
{
	UStaticMeshComponent* mesh = GetStaticMeshComponent();
	if (mesh->GetNumMaterialSlots() < NumMaterialSlots)
	{
		mesh->SetNumMaterialSlots(NumMaterialSlots);
	}

	// Lit / Opaque。色はテクスチャが担うので BaseColor は白。ARM テクスチャが無いので
	// Roughness / Metallic はここで決まる (GeometryPS は ARM の G / B が 0 ならマテリアル値を使う)
	Material& m = mesh->GetMaterial(GroundMaterialSlot);
	m = Material();
	m.Params.BaseColor = { 1.0f, 1.0f, 1.0f, 1.0f };
	m.Params.EmissionColor = { 0.0f, 0.0f, 0.0f, 0.0f };
	m.Params.Metallic = 0.0f;
	m.Params.Specular = 0.3f;
	m.Params.Roughness = 0.9f;
	m.Params.NormalWeight = 1.0f;
	m.Params.Unlit = FALSE;
	m.SetBlendMode(EBlendMode::BLEND_Opaque);
	m.SetTwoSided(false);
	m.SetUseSubstrate(false);

	mesh->MarkRenderStateDirty();
}

void ATerrain::Tick(float DeltaTime)
{
	(void)DeltaTime;

	// Details / INI / .level からの変更はここでまとめて反映する (描画の外)
	if (m_bRebuildPending)
	{
		const bool bForce = m_bForceRebuild;
		m_bForceRebuild = false;
		RebuildTerrain(bForce);
	}

	// 描画のみのレイヤー設定 (テクスチャ / b8) はメッシュとは別に、変わったときだけ組み直す
	if (ComputeLayerStyleKey(m_Params) != m_AppliedLayerStyle)
	{
		ApplyLayerSetup();
	}

	// Root の描画設定 (Details / INI で変わる) をチャンクへ写し、カメラ距離で LOD を選ぶ
	SyncChunkRenderState(false);
	UpdateChunkLODs();
}

ATerrain::~ATerrain()
{
	// Root (AActor の所有リスト) より先にチャンクを外す (~USceneComponent が親の子リストから自分を除く)
	DestroyChunks();
}

void ATerrain::EndPlay()
{
	// 私有コンポーネントは AActor::DispatchEndPlay の対象外なのでここで配送する
	for (FTerrainChunk& chunk : m_Chunks)
	{
		if (chunk.Component) chunk.Component->DispatchEndPlay();
	}
}

void ATerrain::DestroyChunks()
{
	for (FTerrainChunk& chunk : m_Chunks)
	{
		if (chunk.Component)
		{
			chunk.Component->DispatchEndPlay();
			chunk.Component->UnregisterComponent();
			chunk.Component.reset();	// ~USceneComponent が Root の子リストから外す
		}
	}
	m_Chunks.clear();
}

void ATerrain::SyncChunkRenderState(bool bForce)
{
	const UStaticMeshComponent* root = GetStaticMeshComponent();
	if (root == nullptr || m_Chunks.empty())
		return;

	const unsigned long long key = ComputeRenderStateKey(root);
	if (!bForce && key == m_SyncedRenderState)
		return;
	m_SyncedRenderState = key;

	for (FTerrainChunk& chunk : m_Chunks)
	{
		UStaticMeshComponent* c = chunk.Component.get();
		if (c == nullptr) continue;
		c->SetMaterialSlots(root->GetMaterialSlots());
		if (root->GetTerrainLayers().bEnabled) c->SetTerrainLayers(root->GetTerrainLayers());
		else                                   c->ClearTerrainLayers();
		c->SetVisibility(root->IsVisible());
		c->SetCastShadow(root->GetCastShadow());
		c->SetRenderVelocity(root->GetRenderVelocity());
		c->SetAffectDistanceFieldLighting(false);
	}
}

void ATerrain::UpdateChunkLODs()
{
	if (m_Chunks.empty())
		return;

	const USceneComponent* root = GetRootComponent();
	const unsigned int numLODs = m_Params.NumLODs;

	// カメラ位置 (無ければ LOD 0 のまま)
	bool bHasCamera = false;
	XMFLOAT3 camPos = { 0.0f, 0.0f, 0.0f };
	if (UWorld* world = GetWorld())
	{
		if (UCameraComponent* camera = world->GetScene()->GetActiveCamera())
		{
			camPos = camera->GetComponentLocation();
			bHasCamera = true;
		}
	}

	// 段 k の遠い側のしきい値
	auto Threshold = [&](int k) { return m_Params.LOD0Distance * powf(m_Params.LODDistanceFactor, static_cast<float>(k)); };

	const XMMATRIX localToWorld = root ? root->GetComponentToWorld() : XMMatrixIdentity();

	m_Stats.DrawnTriangles = 0;
	for (unsigned int& n : m_Stats.LODHistogram) n = 0;

	for (FTerrainChunk& chunk : m_Chunks)
	{
		int lod = 0;
		if (m_Params.ForceLOD >= 0)
		{
			lod = (m_Params.ForceLOD < static_cast<int>(numLODs)) ? m_Params.ForceLOD : static_cast<int>(numLODs) - 1;
		}
		else if (bHasCamera && numLODs > 1)
		{
			// チャンクのワールド AABB (ローカル AABB の 8 頂点を変換) までの最短距離
			XMFLOAT3 wmin = { 1.0e30f, 1.0e30f, 1.0e30f };
			XMFLOAT3 wmax = { -1.0e30f, -1.0e30f, -1.0e30f };
			for (int i = 0; i < 8; ++i)
			{
				const XMVECTOR corner = XMVectorSet((i & 1) ? chunk.LocalMax.x : chunk.LocalMin.x,
					(i & 2) ? chunk.LocalMax.y : chunk.LocalMin.y, (i & 4) ? chunk.LocalMax.z : chunk.LocalMin.z, 1.0f);
				XMFLOAT3 w;
				XMStoreFloat3(&w, XMVector3TransformCoord(corner, localToWorld));
				wmin.x = fminf(wmin.x, w.x); wmin.y = fminf(wmin.y, w.y); wmin.z = fminf(wmin.z, w.z);
				wmax.x = fmaxf(wmax.x, w.x); wmax.y = fmaxf(wmax.y, w.y); wmax.z = fmaxf(wmax.z, w.z);
			}
			const float d = DistanceToBox(camPos, wmin, wmax);

			lod = 0;
			while (lod + 1 < static_cast<int>(numLODs) && d >= Threshold(lod)) ++lod;

			// ヒステリシス: 今の段の境界を 5 % 越えるまでは段を変えない (境界付近でのちらつき防止)
			const int cur = chunk.CurrentLOD;
			if (cur >= 0 && lod != cur)
			{
				if (lod > cur && d < Threshold(cur) * 1.05f)          lod = cur;
				else if (lod < cur && d > Threshold(cur - 1) * 0.95f) lod = cur;
			}
		}

		if (lod >= static_cast<int>(chunk.LODs.size())) lod = static_cast<int>(chunk.LODs.size()) - 1;
		if (lod < 0) lod = 0;

		if (lod != chunk.CurrentLOD && chunk.Component)
		{
			chunk.Component->SetStaticMesh(chunk.LODs[lod]);	// MarkRenderStateDirty -> 次フレームでプロキシ再生成
			chunk.CurrentLOD = lod;
		}
		if (static_cast<size_t>(lod) < chunk.LODTriangles.size()) m_Stats.DrawnTriangles += chunk.LODTriangles[lod];
		if (lod < static_cast<int>(FProceduralTerrainParams::MaxLODs)) ++m_Stats.LODHistogram[lod];
	}
}

void ATerrain::SetTerrainParams(const FProceduralTerrainParams& Params)
{
	m_Params = Params;
	RequestRebuild();
}

void ATerrain::RebuildTerrain(bool bForce)
{
	m_bRebuildPending = false;

	m_Params.Sanitize();
	const unsigned long long hash = m_Params.ComputeHash();

	if (!bForce && !m_Chunks.empty() && hash == m_BuiltHash && m_Heightfield)
	{
		return;
	}

	const auto t0 = std::chrono::steady_clock::now();

	const unsigned int chunksX = m_Params.ChunksX;
	const unsigned int chunksZ = m_Params.ChunksZ;
	const unsigned int numLODs = m_Params.NumLODs;
	const unsigned int columns = m_Params.SubdivisionsX + 1;
	const unsigned int rows = m_Params.SubdivisionsZ + 1;

	char name[64];
	MakeTerrainMeshName(hash, 0, 0, 0, name);	// 代表名 (チャンク (0, 0) の LOD 0)

	FAssetManager* assets = FAssetManager::GetInstance();

	// もう生きていないメッシュの統計 / ハイトマップを捨てる (編集のたびに別名のメッシュが生まれる)
	for (auto it = g_TerrainCache.begin(); it != g_TerrainCache.end(); )
	{
		char cachedName[64];
		MakeTerrainMeshName(it->first, 0, 0, 0, cachedName);
		it = (it->first != hash && !assets->FindProceduralMesh(cachedName)) ? g_TerrainCache.erase(it) : std::next(it);
	}

	// ---- 同じパラメータの地形が生きていれば全チャンク / 全段のメッシュを共有し、無ければ生成する ----
	// meshes[cz * chunksX + cx][lod]
	std::vector<std::vector<std::shared_ptr<FBXModel>>> meshes(static_cast<size_t>(chunksX) * chunksZ);
	std::vector<FTerrainChunkLayout> layouts;
	bool bFromCache = false;
	if (!bForce)
	{
		auto it = g_TerrainCache.find(hash);
		if (it != g_TerrainCache.end() && it->second.Heightfield && it->second.Heightfield->IsValid()
			&& it->second.Chunks.size() == meshes.size())
		{
			bool bAllAlive = true;
			for (unsigned int cz = 0; cz < chunksZ && bAllAlive; ++cz)
				for (unsigned int cx = 0; cx < chunksX && bAllAlive; ++cx)
					for (unsigned int k = 0; k < numLODs; ++k)
					{
						char n[64];
						MakeTerrainMeshName(hash, cx, cz, k, n);
						std::shared_ptr<FBXModel> m = assets->FindProceduralMesh(n);
						if (!m) { bAllAlive = false; break; }
						meshes[static_cast<size_t>(cz) * chunksX + cx].push_back(m);
					}
			if (bAllAlive)
			{
				bFromCache = true;
				m_Stats = it->second.Stats;
				m_Heightfield = it->second.Heightfield;
				layouts = it->second.Chunks;
			}
		}
	}

	if (!bFromCache)
	{
		const auto tGen0 = std::chrono::steady_clock::now();

		auto heightfield = std::make_shared<FTerrainHeightfield>();
		heightfield->Width = m_Params.Width;
		heightfield->Depth = m_Params.Depth;
		heightfield->Columns = columns;
		heightfield->Rows = rows;

		// 格子全体 (位置 / 法線 / 接線 / レイヤー重み) を 1 度作り、チャンク x 段はそこから切り出す
		FProceduralMeshSection grid = FProceduralMeshBuilder::CreateTerrain(m_Params, &heightfield->Heights, &heightfield->Flow, &heightfield->ShoreDistance);
		// 検証用: 環境変数 TERRAIN_DUMP=<path> があれば高さ (float32、行優先) を書き出す
		if (const char* dumpPath = std::getenv("TERRAIN_DUMP"))
		{
			if (FILE* f = fopen(dumpPath, "wb"))
			{
				fwrite(heightfield->Heights.data(), sizeof(float), heightfield->Heights.size(), f);
				fclose(f);
			}
		}
		grid.MaterialIndex = GroundMaterialSlot;
		grid.bAffectDistanceField = false;	// SDF ベイクに入れない (Terrain.h 冒頭)

		FProceduralTerrainStats stats;
		stats.NumVertices = static_cast<unsigned int>(grid.Vertices.size());
		stats.NumTriangles = grid.GetNumTriangles();
		stats.NumChunks = chunksX * chunksZ;
		stats.NumLODs = numLODs;
		stats.MinHeight = 1.0e30f;
		stats.MaxHeight = -1.0e30f;
		for (const float h : heightfield->Heights)
		{
			stats.MinHeight = fminf(stats.MinHeight, h);
			stats.MaxHeight = fmaxf(stats.MaxHeight, h);
		}
		if (heightfield->Heights.empty())
		{
			stats.MinHeight = stats.MaxHeight = 0.0f;
		}

		// チャンク境界の列 / 行 (格子を均等に割る。割り切れないときは端のチャンクが 1 クアッド小さい)
		layouts.resize(meshes.size());
		std::vector<FProceduralMeshData> chunkData;	// GPU 化は CPU 生成の時間計測の外で
		chunkData.reserve(meshes.size() * numLODs);
		for (unsigned int cz = 0; cz < chunksZ; ++cz)
		{
			const unsigned int row0 = (m_Params.SubdivisionsZ * cz) / chunksZ;
			const unsigned int row1 = (m_Params.SubdivisionsZ * (cz + 1)) / chunksZ;
			for (unsigned int cx = 0; cx < chunksX; ++cx)
			{
				const unsigned int col0 = (m_Params.SubdivisionsX * cx) / chunksX;
				const unsigned int col1 = (m_Params.SubdivisionsX * (cx + 1)) / chunksX;
				FTerrainChunkLayout& layout = layouts[static_cast<size_t>(cz) * chunksX + cx];
				layout.LocalMin = { 1.0e30f, 1.0e30f, 1.0e30f };
				layout.LocalMax = { -1.0e30f, -1.0e30f, -1.0e30f };
				for (unsigned int k = 0; k < numLODs; ++k)
				{
					FProceduralMeshSection section = FProceduralMeshBuilder::CreateTerrainChunk(
						grid, columns, rows, col0, col1, row0, row1, 1u << k, m_Params.SkirtDepth);
					layout.LODTriangles.push_back(section.GetNumTriangles());
					if (k == 0)
					{
						for (const VERTEX_3D& v : section.Vertices)
						{
							layout.LocalMin.x = fminf(layout.LocalMin.x, v.Position.x); layout.LocalMax.x = fmaxf(layout.LocalMax.x, v.Position.x);
							layout.LocalMin.y = fminf(layout.LocalMin.y, v.Position.y); layout.LocalMax.y = fmaxf(layout.LocalMax.y, v.Position.y);
							layout.LocalMin.z = fminf(layout.LocalMin.z, v.Position.z); layout.LocalMax.z = fmaxf(layout.LocalMax.z, v.Position.z);
						}
						stats.LOD0Triangles += section.GetNumTriangles();
					}
					chunkData.push_back(FProceduralMeshData::FromSection(std::move(section)));
				}
			}
		}
		stats.GenerateMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - tGen0).count();
		{
			char msg[256];
			snprintf(msg, sizeof(msg), "[Terrain] %s generated in %.1f ms (%u x %u, %u droplets, height %.1f .. %.1f, %u x %u chunks x %u LODs)\n",
				name, stats.GenerateMs, m_Params.SubdivisionsX, m_Params.SubdivisionsZ, m_Params.ErosionDroplets,
				stats.MinHeight, stats.MaxHeight, chunksX, chunksZ, numLODs);
			OutputDebugStringA(msg);
		}

		// GPU バッファ + BLAS (SDF は三角形が無いので空)。bForce のときも同名の生きたメッシュがあればそれが返る
		size_t di = 0;
		for (unsigned int cz = 0; cz < chunksZ; ++cz)
			for (unsigned int cx = 0; cx < chunksX; ++cx)
				for (unsigned int k = 0; k < numLODs; ++k)
				{
					char n[64];
					MakeTerrainMeshName(hash, cx, cz, k, n);
					meshes[static_cast<size_t>(cz) * chunksX + cx].push_back(assets->CreateProceduralMesh(n, chunkData[di++]));
				}

		m_Stats = stats;
		m_Heightfield = heightfield;
	}

	// ---- チャンクのコンポーネントを作り直す (Root はメッシュを持たない) ----
	UStaticMeshComponent* root = GetStaticMeshComponent();
	root->SetStaticMesh(std::shared_ptr<FBXModel>());

	DestroyChunks();
	m_Chunks.reserve(meshes.size());
	for (unsigned int cz = 0; cz < chunksZ; ++cz)
	{
		for (unsigned int cx = 0; cx < chunksX; ++cx)
		{
			const size_t ci = static_cast<size_t>(cz) * chunksX + cx;
			FTerrainChunk chunk;
			chunk.X = cx;
			chunk.Z = cz;
			chunk.LocalMin = layouts[ci].LocalMin;
			chunk.LocalMax = layouts[ci].LocalMax;
			chunk.LODs = meshes[ci];
			chunk.LODTriangles = layouts[ci].LODTriangles;
			chunk.CurrentLOD = 0;

			auto component = std::make_unique<UStaticMeshComponent>();
			component->SetOwner(this);
			component->SetupAttachment(root);	// Root と同じ変換 (相対は単位)
			component->SetNumMaterialSlots(NumMaterialSlots);
			component->SetStaticMesh(chunk.LODs.empty() ? std::shared_ptr<FBXModel>() : chunk.LODs[0]);
			if (UWorld* world = GetWorld())
			{
				component->RegisterComponent(world);	// FScene に登録 (プロキシ生成)
				if (HasBegunPlay()) component->DispatchBeginPlay();
			}
			chunk.Component = std::move(component);
			m_Chunks.push_back(std::move(chunk));
		}
	}
	SyncChunkRenderState(true);	// マテリアル / レイヤー / 可視性を Root から写す
	m_BuiltHash = hash;

	// 再生成全体の所要時間 (キャッシュから取ったときは 0)
	m_Stats.RebuildMs = bFromCache ? 0.0f
		: std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
	if (!bFromCache)
	{
		g_TerrainCache[hash] = { m_Stats, m_Heightfield, layouts };
	}
}

bool ATerrain::GetLocalHeightAt(float LocalX, float LocalZ, float& OutLocalY) const
{
	if (!m_Heightfield)
		return false;
	return m_Heightfield->SampleLocal(LocalX, LocalZ, OutLocalY);
}

float ATerrain::GetSeaLevelWorldY() const
{
	const USceneComponent* root = GetRootComponent();
	if (root == nullptr) return m_Params.SeaLevel;
	const XMVECTOR world = XMVector3TransformCoord(XMVectorSet(0.0f, m_Params.SeaLevel, 0.0f, 1.0f), root->GetComponentToWorld());
	return XMVectorGetY(world);
}

bool ATerrain::GetHeightAt(float WorldX, float WorldZ, float& OutWorldY) const
{
	const USceneComponent* root = GetRootComponent();
	if (root == nullptr || !m_Heightfield)
		return false;

	// ワールド -> ローカル (Y はローカルで求めるので 0 を入れておく)。
	// 回転は Y 軸回りを想定 (傾けた地形では XZ 射影の高さになる)
	const XMMATRIX localToWorld = root->GetComponentToWorld();
	XMVECTOR det;
	const XMMATRIX worldToLocal = XMMatrixInverse(&det, localToWorld);
	if (fabsf(XMVectorGetX(det)) < 1.0e-12f)
		return false;

	const XMVECTOR local = XMVector3TransformCoord(XMVectorSet(WorldX, 0.0f, WorldZ, 1.0f), worldToLocal);
	const float lx = XMVectorGetX(local);
	const float lz = XMVectorGetZ(local);

	float ly = 0.0f;
	if (!m_Heightfield->SampleLocal(lx, lz, ly))
		return false;

	const XMVECTOR world = XMVector3TransformCoord(XMVectorSet(lx, ly, lz, 1.0f), localToWorld);
	OutWorldY = XMVectorGetY(world);
	return true;
}
