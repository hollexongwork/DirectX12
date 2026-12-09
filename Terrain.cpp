#include "Main.h"
#include "Terrain.h"
#include "ProceduralTerrainTextures.h"
#include "AssetManager.h"
#include "FBXModel.h"
#include "SceneComponent.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <unordered_map>

namespace
{
	// 同じパラメータの地形をキャッシュから取ったときに統計 / ハイトマップを復元するための表。
	// RebuildTerrain のたびに、メッシュがもう FAssetManager に無いエントリを捨てる
	struct FTerrainCacheEntry
	{
		FProceduralTerrainStats                    Stats;
		std::shared_ptr<const FTerrainHeightfield> Heightfield;
	};
	std::unordered_map<unsigned long long, FTerrainCacheEntry> g_TerrainCache;

	void MakeTerrainMeshName(unsigned long long Hash, char (&Out)[64])
	{
		sprintf_s(Out, "Terrain_%016llx", Hash);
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
	m_Params.HeightScale = 14.0f;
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
	m_Params.RidgeHeight = 24.0f;
	m_Params.RidgeFrequency = 0.006f;
	m_Params.RidgeOctaves = 5;
	m_Params.RidgeMaskFrequency = 0.004f;
	m_Params.RidgeMaskThreshold = 0.15f;
	m_Params.RidgeMaskSoftness = 0.35f;
	m_Params.TerraceHeight = 0.0f;
	m_Params.TerraceSharpness = 0.7f;
	m_Params.ErosionDroplets = 40000;
	m_Params.ErosionStrength = 0.5f;
	m_Params.ErosionRadius = 3;

	// v3: 草 / 岩 / 砂のレイヤー。既定の地形の傾斜は p90 = 13 度 / p99 = 20 度 / 最大 37 度なので
	// 14..24 度で岩 (急な 1 割弱)、平坦化した中央は砂、その他は高さ -1.0..-0.2 m 以下 (谷底) だけ砂
	// (既定の地形は平野が 0 m 前後なので、帯を正の高さにすると平野が全部砂になる)。
	// 草 / 砂は 4 m タイル (UVTiling 50 x 1.0)、岩は 8 m タイル (x 0.5)
	m_Params.bLayerBlend = true;
	m_Params.RockSlopeStart = 14.0f;
	m_Params.RockSlopeEnd = 24.0f;
	m_Params.SandHeightStart = -1.0f;
	m_Params.SandHeightEnd = -0.2f;
	m_Params.LayerNoiseFrequency = 0.05f;
	m_Params.LayerNoiseAmount = 0.35f;
	m_Params.LayerTiling = { 1.0f, 0.5f, 1.0f };
	m_Params.LayerRoughness = { 0.85f, 0.75f, 0.9f };
	m_Params.LayerBlendSharpness = 4.0f;
	m_Params.LayerNormalStrength = 1.0f;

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
	setup.Constant.Tiling = { p.LayerTiling.x, p.LayerTiling.y, p.LayerTiling.z, 0.0f };
	setup.Constant.Roughness = { p.LayerRoughness.x, p.LayerRoughness.y, p.LayerRoughness.z, 0.0f };
	setup.Constant.Params = { p.LayerBlendSharpness, p.LayerNormalStrength, 0.0f, 0.0f };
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

	UStaticMeshComponent* mesh = GetStaticMeshComponent();
	const bool bHasMesh = mesh->GetStaticMesh() != nullptr && mesh->GetStaticMesh()->IsLoaded();
	if (!bForce && bHasMesh && hash == m_BuiltHash && m_Heightfield)
	{
		return;
	}

	const auto t0 = std::chrono::steady_clock::now();

	char name[64];
	MakeTerrainMeshName(hash, name);

	FAssetManager* assets = FAssetManager::GetInstance();

	// もう生きていないメッシュの統計 / ハイトマップを捨てる (編集のたびに別名のメッシュが生まれる)
	for (auto it = g_TerrainCache.begin(); it != g_TerrainCache.end(); )
	{
		char cachedName[64];
		MakeTerrainMeshName(it->first, cachedName);
		it = (it->first != hash && !assets->FindProceduralMesh(cachedName)) ? g_TerrainCache.erase(it) : std::next(it);
	}

	// 同じパラメータの地形が生きていれば共有し、無ければ生成する
	std::shared_ptr<FBXModel> model = (!bForce) ? assets->FindProceduralMesh(name) : nullptr;
	bool bFromCache = false;
	if (model)
	{
		auto it = g_TerrainCache.find(hash);
		if (it != g_TerrainCache.end() && it->second.Heightfield && it->second.Heightfield->IsValid())
		{
			bFromCache = true;
			m_Stats = it->second.Stats;
			m_Heightfield = it->second.Heightfield;
		}
		else
		{
			model = nullptr;	// ハイトマップが無ければ作り直す (メッシュは同名で共有される)
		}
	}

	if (!model)
	{
		const auto tGen0 = std::chrono::steady_clock::now();

		auto heightfield = std::make_shared<FTerrainHeightfield>();
		heightfield->Width = m_Params.Width;
		heightfield->Depth = m_Params.Depth;
		heightfield->Columns = m_Params.SubdivisionsX + 1;
		heightfield->Rows = m_Params.SubdivisionsZ + 1;

		FProceduralMeshSection section = FProceduralMeshBuilder::CreateTerrain(m_Params, &heightfield->Heights);
		section.MaterialIndex = GroundMaterialSlot;
		section.bAffectDistanceField = false;	// SDF ベイクに入れない (Terrain.h 冒頭)

		FProceduralTerrainStats stats;
		stats.NumVertices = static_cast<unsigned int>(section.Vertices.size());
		stats.NumTriangles = section.GetNumTriangles();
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
		stats.GenerateMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - tGen0).count();
		{
			char msg[256];
			snprintf(msg, sizeof(msg), "[Terrain] %s generated in %.1f ms (%u x %u, %u droplets, height %.1f .. %.1f)\n",
				name, stats.GenerateMs, m_Params.SubdivisionsX, m_Params.SubdivisionsZ, m_Params.ErosionDroplets,
				stats.MinHeight, stats.MaxHeight);
			OutputDebugStringA(msg);
		}

		FProceduralMeshData data = FProceduralMeshData::FromSection(std::move(section));
		model = assets->CreateProceduralMesh(name, data);	// GPU バッファ + BLAS (SDF は三角形が無いので空)

		m_Stats = stats;
		m_Heightfield = heightfield;
	}

	mesh->SetStaticMesh(model);	// MarkRenderStateDirty 込み (境界はプロキシ再生成時に CalcBounds で更新される)
	m_BuiltHash = hash;

	// 再生成全体の所要時間 (キャッシュから取ったときは 0)
	m_Stats.RebuildMs = bFromCache ? 0.0f
		: std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
	if (!bFromCache)
	{
		g_TerrainCache[hash] = { m_Stats, m_Heightfield };
	}
}

bool ATerrain::GetLocalHeightAt(float LocalX, float LocalZ, float& OutLocalY) const
{
	if (!m_Heightfield)
		return false;
	return m_Heightfield->SampleLocal(LocalX, LocalZ, OutLocalY);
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
