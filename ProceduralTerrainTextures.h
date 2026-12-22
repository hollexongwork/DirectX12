#pragma once
#include <string>

// ============================================================
//  FProceduralTerrainTextures
//  地形レイヤー (ATerrain / StaticMeshComponent.h FTerrainLayerSetup) 用の
//  草 / 岩のテクスチャを CPU で生成して RGBA8 + ミップチェーンの DDS として
//  Saved/ProceduralTexture/ に書き出す (木の FProceduralTreeTextures と同じ経路。
//  実装はヘルパを共有するため ProceduralTreeTextures.cpp の末尾にある)。
//  砂はアセット (Asset/Texture/coast_sand_02_*) をそのまま使う。
//  どちらも 1024²、両方向タイル。草は葉身の縦筋 + 株のむら + 枯れ色の斑、
//  岩は Worley の割れ目 + リッジのうねり + 地衣の斑。法線はハイトフィールドから (nor_dx 規約)。
//  ファイルが揃っていれば何もしない。
// ============================================================
class FProceduralTerrainTextures
{
public:
	static constexpr unsigned int Version = 2;	// ファイル名に入る版。絵柄を変えたら上げる (古いファイルは残る)。v2: 岩を舗石の網から不規則な割れ目へ

	static std::string GetDirectory();
	static std::string GetGrassBaseColorPath();	// TerrainGrass_diff_v2 (sRGB)
	static std::string GetGrassNormalPath();	// TerrainGrass_nor_dx_v2
	static std::string GetRockBaseColorPath();	// TerrainRock_diff_v2 (sRGB)
	static std::string GetRockNormalPath();		// TerrainRock_nor_dx_v2
	static std::string GetPebbleBaseColorPath();	// TerrainPebble_diff_v2 (sRGB)。D4 礫レイヤー (堤 / 漂着物の帯)
	static std::string GetPebbleNormalPath();	// TerrainPebble_nor_dx_v2
	static std::string GetWaterNormalPath();	// TerrainWater_nor_dx_v2 (ASea の水面のさざ波。法線のみ)

	// 無いファイルだけ生成する (初回のみ)。全て揃っていれば (生成済みなら) true
	static bool EnsureGenerated();
};
