#pragma once
#include "RenderManager.h"
#include "Material.h"

// ============================================================
//  FMaterialSlotRenderData
//  マテリアルスロット 1 つ分の解決済み PSO。
//  プロキシ生成時に名前 -> ID3D12PipelineState* を解決しておき、
//  毎ドローの文字列検索 (std::unordered_map<std::string>) を避ける。
//  PSO 名の選択規則 (Two Sided / Masked / Additive) は以前プロキシの
//  各 Draw* に書かれていた三項演算子と同じ。
//  VertexFactorySuffix: ローカル VF は "", GPU スキニングは "_GPUSkin"。
// ============================================================
struct FMaterialSlotRenderData
{
	ID3D12PipelineState* BasePass = nullptr;
	ID3D12PipelineState* ShadowDepth = nullptr;				// Masked (BaseColor テクスチャあり) なら clip 版
	ID3D12PipelineState* Velocity = nullptr;				// 同上
	ID3D12PipelineState* ResponsiveAA = nullptr;
	ID3D12PipelineState* TranslucencyStandard = nullptr;	// Additive は加算 PSO
	ID3D12PipelineState* TranslucencyDepthPrepass = nullptr;// Additive は nullptr (深度プリパスでは描かない)
	ID3D12PipelineState* TranslucencyColorEqual = nullptr;	// Additive は加算 PSO (Equal を使わない)

	// 永続マテリアル定数 (b2)。無効ならリング経由 (BindMaterialConstant のフォールバック)
	FMaterialConstantHandle MaterialConstant;
};

// 永続スロットがあればそれを b2 へ束縛、無ければ Material::Bind (リング経由)
inline void BindMaterialConstant(RenderManager* RM, const FMaterialConstantHandle& Handle, const Material& Fallback)
{
	if (Handle.IsValid())
	{
		RM->BindMaterialConstant(Handle.GetSlot());
	}
	else
	{
		Fallback.Bind(RM);
	}
}

inline ID3D12PipelineState* FindVertexFactoryPipeline(RenderManager* RM, const char* BaseName, const char* VertexFactorySuffix)
{
	char name[96];
	sprintf_s(name, "%s%s", BaseName, VertexFactorySuffix);
	return RM->FindPipelineState(name);
}

inline FMaterialSlotRenderData ResolveMaterialSlotRenderData(RenderManager* RM, const FMaterialSlot& Slot, const char* VertexFactorySuffix)
{
	FMaterialSlotRenderData pipelines;

	// マテリアルスナップショットは不変なので定数は確保時に 1 回だけ書く
	pipelines.MaterialConstant = FMaterialConstantHandle(Slot.Mat.AllocatePersistentConstantSlot(RM));

	const EBlendMode blendMode = Slot.Mat.GetBlendMode();
	const bool bTwoSided = Slot.Mat.IsTwoSided();
	const bool bAdditive = (blendMode == EBlendMode::BLEND_Additive);
	// Masked は BaseColor テクスチャがある場合のみ clip 経路 (テクスチャ未設定時は不透明として扱う)
	const bool bMaskedWithTexture = IsMaskedBlendMode(blendMode) && Slot.BaseColor != nullptr;

	auto find = [&](const char* BaseName, const char* TwoSidedBaseName)
	{
		return FindVertexFactoryPipeline(RM, bTwoSided ? TwoSidedBaseName : BaseName, VertexFactorySuffix);
	};

	pipelines.BasePass = find("BasePass", "BasePassTwoSided");
	pipelines.ShadowDepth = bMaskedWithTexture
		? find("ShadowDepthMasked", "ShadowDepthMaskedTwoSided")
		: find("ShadowDepth", "ShadowDepthTwoSided");
	pipelines.Velocity = bMaskedWithTexture
		? find("VelocityMasked", "VelocityMaskedTwoSided")
		: find("Velocity", "VelocityTwoSided");
	pipelines.ResponsiveAA = find("ResponsiveAA", "ResponsiveAATwoSided");

	if (bAdditive)
	{
		pipelines.TranslucencyStandard = find("TranslucencyAdditive", "TranslucencyAdditiveTwoSided");
		pipelines.TranslucencyDepthPrepass = nullptr;
		pipelines.TranslucencyColorEqual = pipelines.TranslucencyStandard;
	}
	else
	{
		pipelines.TranslucencyStandard = find("Translucency", "TranslucencyTwoSided");
		pipelines.TranslucencyDepthPrepass = find("TranslucencyDepthPrepass", "TranslucencyDepthPrepassTwoSided");
		pipelines.TranslucencyColorEqual = find("TranslucencyEqual", "TranslucencyEqualTwoSided");
	}

	return pipelines;
}
