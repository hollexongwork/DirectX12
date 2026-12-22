#include "Main.h"
#include "Sea.h"
#include "Terrain.h"
#include "ProceduralMeshGenerator.h"
#include "ProceduralTerrainTextures.h"
#include "AssetManager.h"
#include "FBXModel.h"
#include "World.h"

#include <cmath>
#include <filesystem>

namespace
{
	bool FileExists(const std::string& Path)
	{
		std::error_code ec;
		return std::filesystem::exists(Path, ec);
	}

	inline float Saturate(float V) { return (V < 0.0f) ? 0.0f : (V > 1.0f) ? 1.0f : V; }
	inline float SmoothStep01(float t) { t = Saturate(t); return t * t * (3.0f - 2.0f * t); }
}

void FSeaParams::Sanitize()
{
	if (!(Height == Height)) Height = 0.0f;
	if (!(Size >= 0.0f)) Size = 0.0f;
	if (Size > 100000.0f) Size = 100000.0f;
	if (Subdivisions < 1) Subdivisions = 1;
	if (Subdivisions > 1024) Subdivisions = 1024;
	if (!(DepthFade >= 0.01f)) DepthFade = 0.01f;
	if (DepthFade > 100.0f) DepthFade = 100.0f;
	if (!(DeepDepth >= 0.01f)) DeepDepth = 0.01f;
	if (DeepDepth > 1000.0f) DeepDepth = 1000.0f;
	DeepTint.x = Saturate(DeepTint.x); DeepTint.y = Saturate(DeepTint.y); DeepTint.z = Saturate(DeepTint.z);
	if (!(WaveTiling >= 0.0f)) WaveTiling = 0.0f;
	if (WaveTiling > 10000.0f) WaveTiling = 10000.0f;
}

unsigned long long FSeaParams::ComputeHash() const
{
	unsigned long long h = 1469598103934665603ULL;
	auto Mix = [&h](const void* Data, size_t Size)
		{
			const unsigned char* p = static_cast<const unsigned char*>(Data);
			for (size_t i = 0; i < Size; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
		};
	const unsigned int follow = bFollowTerrain ? 1u : 0u;
	Mix(&follow, sizeof(follow));
	Mix(&Height, sizeof(Height));
	Mix(&Size, sizeof(Size));
	Mix(&Subdivisions, sizeof(Subdivisions));
	Mix(&DepthFade, sizeof(DepthFade));
	Mix(&DeepDepth, sizeof(DeepDepth));
	Mix(&DeepTint, sizeof(DeepTint));
	Mix(&WaveTiling, sizeof(WaveTiling));
	return h;
}

ASea::ASea()
{
	bCanEverTick = true;	// 再生成は Tick で (AStaticMeshActor は Tick 無効なので戻す)

	UStaticMeshComponent* mesh = GetStaticMeshComponent();
	mesh->SetCastShadow(false);
	mesh->SetAffectDistanceFieldLighting(false);

	ApplyDefaultMaterial();
}

void ASea::ApplyDefaultMaterial()
{
	UStaticMeshComponent* mesh = GetStaticMeshComponent();
	if (mesh->GetNumMaterialSlots() < 1)
	{
		mesh->SetNumMaterialSlots(1);
	}

	// 半透明 (フォワード)。色は BaseColor x 頂点カラー (深さの色)、不透明度は Opacity x 頂点 α (深さ)
	Material& m = mesh->GetMaterial(0);
	m = Material();
	m.Params.BaseColor = { 0.07f, 0.24f, 0.30f, 1.0f };
	m.Params.EmissionColor = { 0.0f, 0.0f, 0.0f, 0.0f };
	m.Params.Metallic = 0.0f;
	m.Params.Specular = 1.0f;
	m.Params.Roughness = 0.12f;
	m.Params.NormalWeight = 1.0f;
	m.Params.Unlit = FALSE;
	m.Params.Opacity = 0.85f;
	m.SetBlendMode(EBlendMode::BLEND_Translucent);
	m.SetTwoSided(false);
	m.SetUseSubstrate(false);

	// さざ波の法線 (生成。無ければ平坦な既定法線のまま)
	FProceduralTerrainTextures::EnsureGenerated();
	const std::string waterNor = FProceduralTerrainTextures::GetWaterNormalPath();
	if (FileExists(waterNor)) mesh->SetNormalTexture(0, waterNor.c_str());

	mesh->MarkRenderStateDirty();
}

void ASea::Tick(float DeltaTime)
{
	(void)DeltaTime;

	// 地形 (最初の ATerrain) のハイトフィールドと位置も鍵に入れる: 地形が作り直されたら水深を焼き直す
	const ATerrain* terrain = GetWorld() ? GetWorld()->GetActorOfClass<ATerrain>() : nullptr;
	unsigned long long key = m_Params.ComputeHash();
	if (terrain)
	{
		const std::uintptr_t hf = reinterpret_cast<std::uintptr_t>(terrain->GetHeightfield().get());
		key ^= static_cast<unsigned long long>(hf) * 0x9E3779B97F4A7C15ULL;
		const XMFLOAT3 loc = terrain->GetActorLocation();
		const unsigned char* p = reinterpret_cast<const unsigned char*>(&loc);
		for (size_t i = 0; i < sizeof(loc); ++i) { key ^= p[i]; key *= 1099511628211ULL; }
		const float sea = terrain->GetSeaLevelWorldY();
		p = reinterpret_cast<const unsigned char*>(&sea);
		for (size_t i = 0; i < sizeof(sea); ++i) { key ^= p[i]; key *= 1099511628211ULL; }
		if (terrain->GetHeightfield() == nullptr) return;	// 地形がまだ無い (次の Tick で)
	}
	if (m_bRebuildPending || key != m_BuiltKey)
	{
		m_bRebuildPending = false;
		m_BuiltKey = key;
		RebuildSea();
	}
}

void ASea::RebuildSea()
{
	m_Params.Sanitize();
	UWorld* world = GetWorld();
	const ATerrain* terrain = world ? world->GetActorOfClass<ATerrain>() : nullptr;

	// 水面の高さ / 広さ / 中心
	float waterY = m_Params.Height;
	float size = (m_Params.Size > 0.0f) ? m_Params.Size : 1000.0f;
	XMFLOAT3 center = GetActorLocation();
	if (terrain)
	{
		const FProceduralTerrainParams& tp = terrain->GetTerrainParams();
		if (m_Params.bFollowTerrain && terrain->HasSeaLevel()) waterY = terrain->GetSeaLevelWorldY();
		if (m_Params.Size <= 0.0f) size = fmaxf(tp.Width, tp.Depth) * 1.5f;
		const XMFLOAT3 tl = terrain->GetActorLocation();
		center.x = tl.x;
		center.z = tl.z;
	}
	center.y = waterY;
	m_WaterY = waterY;
	SetActorLocation(center);

	// 格子 (ローカル XZ、原点中心)。頂点ごとに水深を焼く
	const unsigned int sub = m_Params.Subdivisions;
	FProceduralMeshSection section = FProceduralMeshBuilder::CreatePlane(size, size, sub, sub, { m_Params.WaveTiling, m_Params.WaveTiling });
	for (VERTEX_3D& v : section.Vertices)
	{
		float depth = m_Params.DeepDepth;
		if (terrain)
		{
			float ground = 0.0f;
			if (terrain->GetHeightAt(center.x + v.Position.x, center.z + v.Position.z, ground))
				depth = waterY - ground;
		}
		const float alpha = SmoothStep01(depth / m_Params.DepthFade);
		const float deep = SmoothStep01(depth / m_Params.DeepDepth);
		v.Color = { 1.0f + (m_Params.DeepTint.x - 1.0f) * deep, 1.0f + (m_Params.DeepTint.y - 1.0f) * deep,
			1.0f + (m_Params.DeepTint.z - 1.0f) * deep, alpha };
	}
	section.MaterialIndex = 0;
	section.bAffectDistanceField = false;

	char name[64];
	sprintf_s(name, "Sea_%016llx", m_BuiltKey);
	std::shared_ptr<FBXModel> model = FAssetManager::GetInstance()->CreateProceduralMesh(name, FProceduralMeshData::FromSection(std::move(section)));
	GetStaticMeshComponent()->SetStaticMesh(model);
}
