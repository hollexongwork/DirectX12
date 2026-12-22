#pragma once
#include "StaticMeshActor.h"
#include "ProceduralMeshGenerator.h"

#include <memory>
#include <vector>

// ============================================================
//  ATerrain
//  AStaticMeshActor 派生のプロシージャル地形 (ハイトフィールド)。
//  FProceduralTerrainParams から FProceduralMeshBuilder::CreateTerrain で
//  メッシュを生成し、FAssetManager のプロシージャルメッシュキャッシュ
//  ("Terrain_<パラメータハッシュ>") を通して UStaticMeshComponent に載せる。
//  ATree と同じ規約: 再生成はフレームの外 (Tick) で行い、Details / INI /
//  .level からの変更は RequestRebuild() で予約する。
//
//  設計 (Docs/Procedural/ProceduralTerrain_Design.md):
//    - 原点を中心に FlatRadius の円内は高さ 0 に保つ (テーブル / 石像 /
//      焚き火 / Manny など既存の地上の小物をそのまま平地に残す)
//    - Mesh Distance Field には寄与しない (1 メッシュ 64^3 のボクセルでは
//      100 m 級の地形は 1.5 m 粒になり、DF シャドウ / Lumen のノイズ源になる)。
//      影はシャドウマップ、GI は Screen Probe の受け側だけに参加する
//    - 格子点の高さ (ハイトマップ) をアクターが保持し、GetHeightAt で
//      ワールド XZ -> 地表の Y を双線形補間で返す (木 / 岩 / キャラクタを
//      地面に吸着させる唯一の入口)
//
//  マテリアルスロット: 0 = 地面 (Opaque、砂のテクスチャ)
// ============================================================

// 直近の生成結果の統計 (Details 表示用)
struct FProceduralTerrainStats
{
	unsigned int NumVertices = 0;		// 格子 (LOD 0 全体、スカート抜き)
	unsigned int NumTriangles = 0;
	float        MinHeight = 0.0f;		// ローカル (m)
	float        MaxHeight = 0.0f;
	float        GenerateMs = 0.0f;		// CreateTerrain + チャンク分割 (CPU) の所要時間
	float        RebuildMs = 0.0f;		// 再生成全体 (GPU バッファ / BLAS 込み。キャッシュから取ったときは 0)

	// v4: チャンク / LOD (DrawnTriangles と LODHistogram は Tick の LOD 選択で毎フレーム更新)
	unsigned int NumChunks = 0;
	unsigned int NumLODs = 0;
	unsigned int LOD0Triangles = 0;		// 全チャンクの LOD 0 の三角形数 (スカート込み)
	unsigned int DrawnTriangles = 0;	// 今の LOD 選択で描く三角形数 (スカート込み。フラスタムカリング前)
	unsigned int LODHistogram[FProceduralTerrainParams::MaxLODs] = {};	// 段ごとのチャンク数
};

// チャンク 1 つ (= UStaticMeshComponent 1 つ + LOD ごとのメッシュ)。
// コンポーネントは ATerrain が私的に所有し、AActor の所有リストには入れない
// (.level / INI に C<n> として保存されない。Outliner の Details では Root の子として見える)
struct FTerrainChunk
{
	unsigned int X = 0;
	unsigned int Z = 0;
	XMFLOAT3     LocalMin = { 0.0f, 0.0f, 0.0f };	// LOD 0 のローカル AABB (スカート込み)
	XMFLOAT3     LocalMax = { 0.0f, 0.0f, 0.0f };
	std::vector<std::shared_ptr<FBXModel>> LODs;	// [k] = 格子を 2^k 間隔で間引いたメッシュ
	std::vector<unsigned int>              LODTriangles;
	std::unique_ptr<UStaticMeshComponent>  Component;
	int          CurrentLOD = -1;
};

// 格子点の高さ (CreateTerrain の OutHeightmap と同じ並び: 行 0 = +Z 端、列 0 = -X 端)
struct FTerrainHeightfield
{
	float              Width = 0.0f;
	float              Depth = 0.0f;
	unsigned int       Columns = 0;		// = SubdivisionsX + 1
	unsigned int       Rows = 0;		// = SubdivisionsZ + 1
	std::vector<float> Heights;
	std::vector<float> Flow;			// v5: 河道の重み [0, 1] (同じ並び。散布 / マテリアル用。空なら未計算)
	std::vector<float> ShoreDistance;	// 7b: 汀線 (海面以下のセル) からの距離 [m] (同じ並び。海は 0。bSeaLevel でなければ空)

	bool IsValid() const { return Columns >= 2 && Rows >= 2 && Heights.size() == static_cast<size_t>(Columns) * Rows; }

	// ローカル XZ の高さ (双線形補間)。範囲外なら false
	bool SampleLocal(float LocalX, float LocalZ, float& OutHeight) const;
};

class ATerrain : public AStaticMeshActor
{
private:
	FProceduralTerrainParams m_Params;
	FProceduralTerrainStats  m_Stats;
	std::shared_ptr<const FTerrainHeightfield> m_Heightfield;	// 現在のメッシュの格子点高さ (同じハッシュの地形と共有)
	unsigned long long       m_BuiltHash = 0;
	bool                     m_bRebuildPending = true;	// 初回は Tick で構築する
	bool                     m_bForceRebuild = false;
	unsigned long long       m_AppliedLayerStyle = ~0ull;	// ApplyLayerSetup を最後に適用したときの描画設定の鍵 (Tick で比較)

	// v4: チャンク (Root の UStaticMeshComponent はメッシュを持たず、マテリアル / レイヤー / 可視性の
	// 置き場になる。Tick が Root の設定を各チャンクへ写し、距離で LOD を選ぶ)
	std::vector<FTerrainChunk> m_Chunks;
	unsigned long long         m_SyncedRenderState = 0;	// 最後にチャンクへ写した Root の描画設定の鍵

	void DestroyChunks();
	void SyncChunkRenderState(bool bForce);
	void UpdateChunkLODs();

public:
	static constexpr unsigned int GroundMaterialSlot = 0;
	static constexpr unsigned int NumMaterialSlots = 1;

	ATerrain();
	~ATerrain() override;

	void Tick(float DeltaTime) override;
	void EndPlay() override;

	// ---- チャンク (読み取り専用。Details の表示用) ----
	const std::vector<FTerrainChunk>& GetChunks() const { return m_Chunks; }

	// ---- パラメータ ----
	// 直接書き換えた場合は RequestRebuild() を呼ぶこと (次の Tick で再生成)
	FProceduralTerrainParams&       GetTerrainParams() { return m_Params; }
	const FProceduralTerrainParams& GetTerrainParams() const { return m_Params; }
	void SetTerrainParams(const FProceduralTerrainParams& Params);

	// 次の Tick で再生成する。bForce = true はパラメータが前回と同じでも作り直す
	void RequestRebuild(bool bForce = false) { m_bRebuildPending = true; m_bForceRebuild |= bForce; }
	bool IsRebuildPending() const { return m_bRebuildPending; }

	// 即時再生成 (パラメータのハッシュが前回と同じなら bForce = false では何もしない)。
	// 描画中には呼ばないこと (メッシュ構築はコマンドリストをフラッシュする)
	void RebuildTerrain(bool bForce = false);

	const FProceduralTerrainStats& GetTerrainStats() const { return m_Stats; }

	// ---- 高さクエリ ----
	// ワールド XZ の地表の高さ (ワールド Y)。アクターのトランスフォーム (位置 / 回転 /
	// スケール) を考慮する。地形の外、またはメッシュ未構築なら false
	bool GetHeightAt(float WorldX, float WorldZ, float& OutWorldY) const;

	// ローカル XZ の高さ (ローカル Y)。範囲外 / 未構築なら false
	bool GetLocalHeightAt(float LocalX, float LocalZ, float& OutLocalY) const;

	const std::shared_ptr<const FTerrainHeightfield>& GetHeightfield() const { return m_Heightfield; }

	// ---- 海面 (7c: ASea が水面の高さに使う) ----
	bool  HasSeaLevel() const { return m_Params.bSeaLevel; }
	float GetSeaLevelWorldY() const;	// ローカル (0, SeaLevel, 0) をワールドへ (bSeaLevel でなくても SeaLevel を返す)

	// ---- マテリアル ----
	// 地面スロットをコンストラクタの既定値に戻す (MarkRenderStateDirty 込み)。テクスチャは変えない
	void ApplyDefaultMaterial();

	// レイヤー (bLayerBlend) に応じてテクスチャと UStaticMeshComponent の FTerrainLayerSetup を組む:
	//   true  = スロット 0 が草 (生成)、レイヤー 1 = 岩 (生成)、レイヤー 2 = 砂 (アセット)、BasePassTerrain
	//   false = スロット 0 が砂のみ (フェーズ 1 / 2 の見た目)
	// Tick が描画設定 (bLayerBlend / LayerTiling / LayerRoughness / 鋭さ / 法線強度) の変化で呼ぶ。
	// メッシュは作り直さない (重みは頂点に焼いてあるので bLayerBlend の変化は RequestRebuild 側)
	void ApplyLayerSetup();

	// 直接書き換えた場合は GetStaticMeshComponent()->MarkRenderStateDirty() を呼ぶこと
	Material& GetGroundMaterial() { return GetStaticMeshComponent()->GetMaterial(GroundMaterialSlot); }
};
