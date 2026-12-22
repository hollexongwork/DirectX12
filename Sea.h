#pragma once
#include "StaticMeshActor.h"

// ============================================================
//  ASea (7c)
//  海面。ATerrain の SeaLevel (ワールド Y) に合わせた半透明の平面メッシュ。
//  格子の頂点ごとに地形までの水深 (水面 - ATerrain::GetHeightAt) を取り、
//    - 頂点 α   = 水深 0..DepthFade で 0 -> 1 (汀線の縁が溶ける。地面より下の水面は消す)
//    - 頂点 rgb = 水深 DeepDepth で DeepTint へ (浅瀬は BaseColor のまま、沖は暗く青く)
//  に焼く (GeometryPS の通常経路: BaseColor x 頂点カラー、不透明度 = Opacity x 頂点 α)。
//  見た目 (色 / 不透明度 / ラフネス) はマテリアルスロット 0 (レベルに C0.M0 として保存)、
//  形 (高さ / 広さ / 分割 / 深さの係数) は FSeaParams (キー "Sea.*")。
//  再生成は Tick で行い、地形のハイトフィールドが差し替わったときも作り直す。
//  Mesh Distance Field / 影には寄与しない。
// ============================================================
struct FSeaParams
{
	bool         bFollowTerrain = true;		// ATerrain の SeaLevel に水面を合わせる (無ければ Height)
	float        Height = 0.0f;				// m。bFollowTerrain でない (または地形が無い) ときの水面のワールド Y
	float        Size = 0.0f;				// m 四方。0 = 地形の 1.5 倍 (地形が無ければ 1000)
	unsigned int Subdivisions = 128;		// 格子の分割数 (水深の α は頂点に焼くので汀線の精度)
	float        DepthFade = 0.6f;			// m。水深 0..これで不透明度 0 -> 1
	float        DeepDepth = 5.0f;			// m。この水深で DeepTint に達する
	XMFLOAT3     DeepTint = { 0.35f, 0.55f, 0.70f };	// 深い所の頂点カラー (BaseColor に乗算)
	float        WaveTiling = 30.0f;		// 水面全体でのさざ波の法線の繰り返し数

	void Sanitize();
	unsigned long long ComputeHash() const;
};

class ASea : public AStaticMeshActor
{
private:
	FSeaParams         m_Params;
	unsigned long long m_BuiltKey = 0;		// パラメータ + 地形 (ハイトフィールド / 位置) の鍵
	bool               m_bRebuildPending = true;
	float              m_WaterY = 0.0f;		// 最後に作った水面のワールド Y

	void RebuildSea();

public:
	ASea();

	void Tick(float DeltaTime) override;

	FSeaParams&       GetSeaParams() { return m_Params; }
	const FSeaParams& GetSeaParams() const { return m_Params; }
	void SetSeaParams(const FSeaParams& Params) { m_Params = Params; m_Params.Sanitize(); m_bRebuildPending = true; }
	void RequestRebuild() { m_bRebuildPending = true; }

	float GetWaterLevelWorldY() const { return m_WaterY; }

	// マテリアルスロット 0 を既定 (半透明の海の色、さざ波の法線) に戻す
	void ApplyDefaultMaterial();
};
