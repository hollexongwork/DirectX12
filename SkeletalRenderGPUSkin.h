#pragma once
#include <vector>
#include <cstdint>
#include "RenderManager.h"

// ============================================================
//  FSkeletalMeshObjectGPUSkin
//  FSkeletalMeshObjectGPUSkin (SkeletalRenderGPUSkin.h) +
//  FGPUBaseSkinVertexFactory::FShaderDataType (ボーン行列バッファ) に相当。
//  USkinnedMeshComponent が所有し (shared_ptr)、FSkeletalMeshSceneProxy が
//  同じものを参照する。毎フレーム USkinnedMeshComponent::
//  SendRenderDynamicData_Concurrent が ReferenceToLocal 行列列を
//  Update() で書き込み、プロキシがセクションを描く直前に t39 (今) / t40 (前) へバインドする。
//
//  セクションごとのボーン行列 (UE の UpdateBoneData(ReferenceToLocal, BoneMap)):
//    頂点の BLENDINDICES は「そのセクションの BoneMap 内のローカル添字」なので、
//    シェーダへ渡す行列列もセクションごとに BoneMap の順で並べる:
//      SectionBones[s][i] = ReferenceToLocal[BoneMap[s][i]]
//    全セクション分を 1 本のバッファに連結し、セクションごとに
//    FirstElement をずらした SRV を作る (描画時はセクションの SRV をバインドするだけ)。
//
//  バッファ:
//    FBoneMatrix (float3x4 = 3 x float4, 48 B) の StructuredBuffer を
//    アップロードヒープ (永続 Map) に 3 本持つリング。
//    Update のたびに次の本へ書く。3 本なのは、フレーム N (in-flight) が
//    「今」と「前」の 2 本を読んでいる間に、フレーム N+1 の書き込みが
//    フレーム N-1 (完了済み) の本に当たるようにするため。
//
//  前フレームの判定 (UE の PreviousRevisionNumber / UpdatedFrameNumber と同じ):
//    直前のフレーム (FScene::GetFrameNumber() - 1) に更新された本があれば
//    それが「前フレーム」、無ければ (一時停止中など) 今の本を使う = ボーン速度 0。
//
//  行列の規約: C++ の ReferenceToLocal (行ベクトル規約 4x4) を転置し、
//  上 3 行を Row0..2 に入れる。HLSL は mul(float3x4, float4(p, 1))
//  (VertexFactory.hlsl GetBoneMatrix)。
// ============================================================

struct FBoneMatrix
{
	XMFLOAT4 Row[3];
};
static_assert(sizeof(FBoneMatrix) == 48, "FBoneMatrix must be 3 x float4 (HLSL FBoneMatrix)");

class FSkeletalMeshObjectGPUSkin
{
private:
	static constexpr unsigned int NumBuffers = 3;
	static constexpr unsigned long long NeverUpdated = ~0ull;

	// セクション 1 つ分: BoneMap (ローカル添字 -> スケルトンのボーン添字) とバッファ内の先頭要素
	struct FSectionBones
	{
		std::vector<unsigned short> BoneMap;
		unsigned int                FirstElement = 0;
	};

	struct FBoneBuffer
	{
		ComPtr<ID3D12Resource>    Resource;
		FBoneMatrix*              Mapped = nullptr;
		std::vector<unsigned int> SectionSRVIndices;	// セクションごとの SRV (FirstElement 違い)
		unsigned long long        UpdatedFrame = NeverUpdated;
	};

	std::vector<FSectionBones> m_Sections;
	FBoneBuffer  m_Buffers[NumBuffers];
	unsigned int m_Current = 0;
	unsigned int m_NumElements = 0;		// 全セクションの BoneMap の合計
	bool         m_bValid = false;

	// Update の作業用 (スケルトン順の転置済み行列)
	std::vector<FBoneMatrix> m_ScratchMatrices;

public:
	// SectionBoneMaps[s] = セクション s の BoneMap (FSkelMeshRenderSection::BoneMap)
	explicit FSkeletalMeshObjectGPUSkin(const std::vector<std::vector<unsigned short>>& SectionBoneMaps);
	~FSkeletalMeshObjectGPUSkin();

	FSkeletalMeshObjectGPUSkin(const FSkeletalMeshObjectGPUSkin&) = delete;
	FSkeletalMeshObjectGPUSkin& operator=(const FSkeletalMeshObjectGPUSkin&) = delete;

	bool IsValid() const { return m_bValid; }
	unsigned int GetNumSections() const { return static_cast<unsigned int>(m_Sections.size()); }

	// 今フレームの ReferenceToLocal (スケルトンのボーン添字順、転置前の行ベクトル規約) を
	// 次の本へ、セクションごとに BoneMap の順で書く
	// (FSkeletalMeshObjectGPUSkin::Update -> FDynamicSkelMeshObjectDataGPUSkin)。
	// 範囲外のボーンは単位行列
	void Update(const std::vector<XMFLOAT4X4>& ReferenceToLocal, unsigned long long FrameNumber);

	// t39 にバインドするセクションの SRV (今フレーム)
	unsigned int GetBoneBufferSRVIndex(unsigned int SectionIndex) const;

	// t40 にバインドするセクションの SRV (前フレーム)。直前のフレームに更新した本が無ければ今の本
	unsigned int GetPreviousBoneBufferSRVIndex(unsigned int SectionIndex, unsigned long long FrameNumber) const;
};
