#pragma once
#include "RenderManager.h"
#include "FBXModel.h"
#include "Material.h"
#include "PrimitiveComponent.h"

struct FProceduralMeshData;

// ============================================================
//  UStaticMeshComponent
//  UStaticMeshComponent に相当。FBX メッシュと
//  マテリアルスロット (サブセットの MaterialIndex に対応) を持つ。
//  メッシュ / テクスチャは FAssetManager のキャッシュと共有する
//  shared_ptr (UStaticMesh / UTexture2D アセット共有に相当) で、
//  コンポーネントごとの GPU リソース重複生成はしない。
//  描画本体は FStaticMeshSceneProxy (StaticMeshComponent.cpp 内)
//  へ移設済み。マテリアル / メッシュ / テクスチャの変更は
//  MarkRenderStateDirty 経由で次フレームのプロキシ再生成に反映される。
// ============================================================

// FMaterialSlot は Material.h (USkinnedMeshComponent と共用)

// ============================================================
//  地形レイヤー (ランドスケープのレイヤーブレンドの固定機能版)
//  頂点カラー rgb をレイヤー 0 / 1 / 2 の重みとして、ベースパスで 3 組の
//  BaseColor / 法線をブレンドする (Shader/TerrainPS.hlsl, PSO "BasePassTerrain")。
//  レイヤー 0 はマテリアルスロット 0 の BaseColor / Normal (t0 / t1)、
//  レイヤー 1 / 2 / 3 はここで持つ (t43..t48)。重みはメッシュ側が頂点に焼く
//  (ATerrain: 傾斜 / 高さ。ProceduralMeshGenerator.cpp CreateTerrain)。
//  bEnabled のコンポーネントは Opaque / Masked のサブセットを BasePassTerrain で描く。
//  シャドウ / ベロシティ / Lumen カードは従来のまま (レイヤー 0 のみ)
// ============================================================

// b8 : TerrainLayerParameters (HLSL 側 ConstantBuffers.hlsl と 1:1 ミラー必須)
struct TERRAIN_LAYER_CONSTANT
{
	XMFLOAT4 Tiling = { 1.0f, 1.0f, 1.0f, 0.0f };		// xyz = レイヤー 0 / 1 / 2 の UV 倍率
	XMFLOAT4 Roughness = { 0.85f, 0.75f, 0.9f, 0.0f };	// xyz = レイヤー 0 / 1 / 2 のラフネス
	XMFLOAT4 Params = { 4.0f, 1.0f, 0.0f, 0.0f };		// x = 重みの鋭さ (pow), y = 法線マップの強さ, z = トリプラナーの鋭さ (0 = 無効), w = 側面投影の 1/m 繰り返し数
	XMFLOAT4 Layer3 = { 2.0f, 0.85f, 0.0f, 3.0f };	// x = レイヤー 3 (礫) の UV 倍率, y = そのラフネス, z = チョークの地層の強さ (0 = 無効), w = 地層の間隔 [m]
	XMFLOAT4 Wet = { 0.5f, 0.35f, 0.0f, 0.0f };		// x = 濡れ (頂点 α) 1 の暗さ, y = 濡れ 1 のラフネス, zw = 未使用
};
static_assert(sizeof(TERRAIN_LAYER_CONSTANT) == 80, "TERRAIN_LAYER_CONSTANT must mirror HLSL TerrainLayerParameters (b8, 80 bytes)");

struct FTerrainLayerSetup
{
	bool bEnabled = false;
	std::shared_ptr<TEXTURE> Layer1BaseColor;	// 無ければ RenderManager の既定 (白 / 平坦法線)
	std::shared_ptr<TEXTURE> Layer1Normal;
	std::shared_ptr<TEXTURE> Layer2BaseColor;
	std::shared_ptr<TEXTURE> Layer2Normal;
	std::shared_ptr<TEXTURE> Layer3BaseColor;	// 礫 (t47 / t48)。重みは 1 - (草 + 岩 + 砂)
	std::shared_ptr<TEXTURE> Layer3Normal;
	TERRAIN_LAYER_CONSTANT   Constant;
};

class UStaticMeshComponent : public UPrimitiveComponent
{
protected:
	// FAssetManager 経由の共有メッシュアセット (UStaticMesh 相当)。
	// 未設定時は nullptr。
	std::shared_ptr<FBXModel>  m_Mesh;
	std::vector<FMaterialSlot> m_MaterialSlots;
	FTerrainLayerSetup         m_TerrainLayers;	// bEnabled = false が既定 (通常の BasePass)

public:
	UStaticMeshComponent();

	// ---- メッシュ ----
	// FAssetManager のキャッシュから共有メッシュを取得して差し替える
	bool SetStaticMesh(const char* FilePath, bool FlipUV = true);

	// プロシージャル生成メッシュ (ProceduralMeshGenerator.h) を設定する。
	// FAssetManager::CreateProceduralMesh で Name をキーに共有され、
	// 以後は FBX メッシュと同じ経路で描画 / シャドウ / Lumen に参加する。
	bool SetProceduralMesh(const char* Name, const FProceduralMeshData& Data);

	// 既に構築済みの共有メッシュを直接差し替える (FAssetManager から取得したもの)
	void SetStaticMesh(std::shared_ptr<FBXModel> Mesh);

	const std::shared_ptr<FBXModel>& GetStaticMesh() const { return m_Mesh; }

	// ---- マテリアルスロット ----
	void         SetNumMaterialSlots(unsigned int Num);
	unsigned int GetNumMaterialSlots() const { return static_cast<unsigned int>(m_MaterialSlots.size()); }

	// 直接書き換えた場合は MarkRenderStateDirty() を呼ぶこと
	Material& GetMaterial(unsigned int SlotIndex = 0);
	const std::vector<FMaterialSlot>& GetMaterialSlots() const { return m_MaterialSlots; }

	void SetBaseColorTexture(unsigned int SlotIndex, const char* FilePath);
	void SetNormalTexture(unsigned int SlotIndex, const char* FilePath);
	void SetARMTexture(unsigned int SlotIndex, const char* FilePath);

	// スロット列をまとめて差し替える (マテリアルは値コピー、テクスチャは共有)。
	// 同じ見た目のコンポーネントを複数持つアクター (ATerrain のチャンク) が Root の設定を写すのに使う
	void SetMaterialSlots(const std::vector<FMaterialSlot>& Slots);

	// ---- 地形レイヤー (上の FTerrainLayerSetup)。MarkRenderStateDirty 込み ----
	void SetTerrainLayers(const FTerrainLayerSetup& Setup);
	void ClearTerrainLayers();
	const FTerrainLayerSetup& GetTerrainLayers() const { return m_TerrainLayers; }

	// ---- 境界 (UStaticMeshComponent::CalcBounds) ----
	// メッシュのローカル AABB をワールドへ変換して返す
	FBoxSphereBounds CalcBounds(const XMMATRIX& LocalToWorld) const override;

	// ---- レンダー側ミラー生成 ----
	FPrimitiveSceneProxy* CreateSceneProxy() override;
};
