// 地形レイヤーのベースパス PS = GeometryPS の TERRAIN_LAYERS 順列。
// 頂点カラー rgb をレイヤー 0 / 1 / 2 の重みとして、t0 / t1 (マテリアルスロットの BaseColor / 法線) と
// t43..t46 (レイヤー 1 / 2) をブレンドする (b8 TerrainLayerParameters)。
// 本体は GeometryPS.hlsl (Masked / Unlit / Two Sided / Substrate の分岐もそのまま)。
// PSO "BasePassTerrain" (RenderManager.cpp)。FStaticMeshSceneProxy が
// FTerrainLayerSetup::bEnabled のコンポーネントで選ぶ (StaticMeshComponent.cpp)
#define TERRAIN_LAYERS 1
#include "GeometryPS.hlsl"
