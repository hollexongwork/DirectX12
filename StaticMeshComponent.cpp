#include "Main.h"
#include "RenderManager.h"
#include "AssetManager.h"
#include "StaticMeshComponent.h"
#include "ProceduralMeshGenerator.h"
#include "PrimitiveSceneProxy.h"
#include "MaterialPipelines.h"

// ============================================================
//  FStaticMeshSceneProxy
//  UStaticMeshComponent のレンダー側ミラー (
//  FStaticMeshSceneProxy 相当)。生成時に全てを値スナップショット
//  するため、以後コンポーネントには一切触れない:
//    - Material   : 値コピー (以後コンポーネント側の編集は
//                    MarkRenderStateDirty による再生成で反映)
//    - テクスチャ : shared_ptr のコピー (FAssetManager のキャッシュと
//                    共有。プロキシ自身が参照カウントで生存を保証する)
//    - メッシュ   : shared_ptr のコピー (FStaticMeshSceneProxy が
//                    レンダーデータを参照カウントで保持するのに相当。
//                    コンポーネント側でメッシュが差し替えられても、
//                    旧プロキシが in-flight の間は旧メッシュが生存する)
//
//  Blend Mode / Two Sided:
//    - Opaque / Masked サブセット -> DrawPrimitive (ベースパス)
//    - Translucent / Additive サブセット -> DrawTranslucency
//      (トランスルーセンシーパス, SceneColor へフォワード合成)
//      + bEnableResponsiveAA なら DrawResponsiveAA (Responsive AA マスク)
//    - PSO はサブセットごとにマテリアルから選択する
//      (BasePass / BasePassTwoSided / Translucency 系 / ShadowDepth 系)
// ============================================================

class FStaticMeshSceneProxy : public FPrimitiveSceneProxy
{
private:
	// マテリアルスロットの値スナップショット (コンポーネント側と同じ型)
	using FSlot = FMaterialSlot;

	// 共有メッシュレンダーデータ (UStaticMesh::RenderData 相当)。
	// メッシュ未設定のコンポーネントでは nullptr。
	std::shared_ptr<FBXModel> m_Mesh;
	std::vector<FSlot>        m_Slots;
	std::vector<FMaterialSlotRenderData> m_SlotRenderData;	// m_Slots と 1:1 (生成時に名前 -> PSO を解決)

	// 地形レイヤー (StaticMeshComponent.h FTerrainLayerSetup のスナップショット)。
	// bEnabled なら Opaque / Masked のサブセットを BasePassTerrain で描き、t43..t48 + b8 を束縛する
	FTerrainLayerSetup   m_TerrainLayers;
	ID3D12PipelineState* m_TerrainBasePass = nullptr;

	bool UsesTerrainLayers() const { return m_TerrainLayers.bEnabled && m_TerrainBasePass != nullptr; }

	void BindTerrainLayers(RenderManager* RM) const
	{
		using TT = RenderManager::TEXTURE_TYPE;
		const FTerrainLayerSetup& L = m_TerrainLayers;
		RM->SetTexture(TT::TERRAIN_LAYER1_BASE_COLOR, L.Layer1BaseColor ? L.Layer1BaseColor.get() : RM->GetDefaultTexture(TT::BASE_COLOR));
		RM->SetTexture(TT::TERRAIN_LAYER1_NORMAL,     L.Layer1Normal    ? L.Layer1Normal.get()    : RM->GetDefaultTexture(TT::NORMAL));
		RM->SetTexture(TT::TERRAIN_LAYER2_BASE_COLOR, L.Layer2BaseColor ? L.Layer2BaseColor.get() : RM->GetDefaultTexture(TT::BASE_COLOR));
		RM->SetTexture(TT::TERRAIN_LAYER2_NORMAL,     L.Layer2Normal    ? L.Layer2Normal.get()    : RM->GetDefaultTexture(TT::NORMAL));
		RM->SetTexture(TT::TERRAIN_LAYER3_BASE_COLOR, L.Layer3BaseColor ? L.Layer3BaseColor.get() : RM->GetDefaultTexture(TT::BASE_COLOR));
		RM->SetTexture(TT::TERRAIN_LAYER3_NORMAL,     L.Layer3Normal    ? L.Layer3Normal.get()    : RM->GetDefaultTexture(TT::NORMAL));
		RM->SetConstant(RenderManager::CONSTANT_TYPE::TERRAIN_LAYER, &L.Constant, sizeof(L.Constant));
	}

	// サブセット -> マテリアルスロット解決 (範囲外は末尾へクランプ)
	const FSlot& ResolveSlot(unsigned int SubsetIndex) const
	{
		unsigned int slotIndex = m_Mesh->GetMaterialIndex(SubsetIndex);
		if (slotIndex >= m_Slots.size())
		{
			slotIndex = static_cast<unsigned int>(m_Slots.size()) - 1;
		}
		return m_Slots[slotIndex];
	}

	// マテリアルスロットのテクスチャ (t0/t1/t2) + 定数 (b2) をバインド
	unsigned int ResolveSlotIndex(unsigned int SubsetIndex) const
	{
		unsigned int slotIndex = m_Mesh->GetMaterialIndex(SubsetIndex);
		if (slotIndex >= m_Slots.size())
		{
			slotIndex = static_cast<unsigned int>(m_Slots.size()) - 1;
		}
		return slotIndex;
	}

	const FMaterialSlotRenderData& ResolveSlotRenderData(unsigned int SubsetIndex) const
	{
		return m_SlotRenderData[ResolveSlotIndex(SubsetIndex)];
	}

	void BindSlot(RenderManager* RM, unsigned int Index) const
	{
		const FSlot& Slot = ResolveSlot(Index);
		// テクスチャが無いスロットは RenderManager の既定 1x1 (白 / 平坦法線 / 黒 ARM) をバインドする。
		// 未バインドだと直前のドローが t0/t1/t2 に残したテクスチャを読み、見た目が描画順に依存する。
		using TT = RenderManager::TEXTURE_TYPE;
		RM->SetTexture(TT::BASE_COLOR, Slot.BaseColor ? Slot.BaseColor.get() : RM->GetDefaultTexture(TT::BASE_COLOR));
		RM->SetTexture(TT::NORMAL,     Slot.Normal    ? Slot.Normal.get()    : RM->GetDefaultTexture(TT::NORMAL));
		RM->SetTexture(TT::MSRA,       Slot.ARM       ? Slot.ARM.get()       : RM->GetDefaultTexture(TT::MSRA));

		BindMaterialConstant(RM, ResolveSlotRenderData(Index).MaterialConstant, Slot.Mat);	// b2 (永続スロット。無ければリング)
	}

	bool IsMeshValid() const { return m_Mesh != nullptr && m_Mesh->IsLoaded(); }

	// Responsive AA マスクへ描くスロットか (Translucent / Additive かつ bEnableResponsiveAA、
	// または bForceAll = FTemporalAADebugSettings::bForceResponsiveAA)
	static bool IsResponsiveAASlot(const FSlot& Slot, bool bForceAll)
	{
		return !Slot.Mat.IsVolumeDomain()
			&& IsTranslucentBlendMode(Slot.Mat.GetBlendMode()) && (bForceAll || Slot.Mat.ShouldEnableResponsiveAA());
	}

	// 全スロットが Material Domain = Volume (サーフェスを持たない = DF / Lumen に参加しない)
	bool HasOnlyVolumeDomainSlots() const
	{
		for (const FSlot& slot : m_Slots)
		{
			if (!slot.Mat.IsVolumeDomain()) return false;
		}
		return !m_Slots.empty();
	}

public:
	FStaticMeshSceneProxy(UStaticMeshComponent* Component)
		: FPrimitiveSceneProxy(Component)
		, m_Mesh(Component->GetStaticMesh())
		, m_Slots(Component->GetMaterialSlots())	// Material は値コピー / テクスチャは shared_ptr コピー (参照カウント +1)
		, m_TerrainLayers(Component->GetTerrainLayers())
	{
		// スロットごとの PSO を生成時に解決 (毎ドローの名前検索を避ける)
		m_SlotRenderData.reserve(m_Slots.size());
		for (const FSlot& slot : m_Slots)
		{
			m_SlotRenderData.push_back(ResolveMaterialSlotRenderData(RenderManager::GetInstance(), slot, ""));
		}
		if (m_TerrainLayers.bEnabled)
		{
			m_TerrainBasePass = RenderManager::GetInstance()->FindPipelineState("BasePassTerrain");
		}

		// Volume ドメインだけのプリミティブは Distance Field (DF シャドウ / Lumen) に寄与しない
		if (HasOnlyVolumeDomainSlots())
		{
			m_bAffectDistanceField = false;
		}
	}

	// Distance Field Shadows: 有効な SDF を持つメッシュを返す
	const FBXModel* GetDistanceFieldMesh() const override
	{
		return (IsMeshValid() && m_Mesh->GetDistanceField().bValid && !HasOnlyVolumeDomainSlots())
			? m_Mesh.get() : nullptr;
	}

	// ---- Volumetric Fog のボクセル化 (Material Domain = Volume のスロットごとに 1 要素) ----
	// メッシュのローカル AABB を LocalToWorld で OBB にする
	void GatherVoxelizeVolumeElements(std::vector<FVoxelizeVolumeElement>& Out) const override
	{
		if (!IsMeshValid()) return;

		const FBoxSphereBounds localBounds = m_Mesh->GetLocalBounds();
		for (const FSlot& slot : m_Slots)
		{
			if (slot.Mat.IsVolumeDomain())
			{
				AppendVoxelizeVolumeElement(Out, &localBounds, slot.Mat);
			}
		}
	}

	// ---- FPrimitiveViewRelevance (全マテリアルスロットの OR 集約) ----
	FPrimitiveViewRelevance GetViewRelevance() const override
	{
		FPrimitiveViewRelevance relevance;
		relevance.bOpaque = false;

		for (const FSlot& slot : m_Slots)
		{
			// Volume ドメインはサーフェス系のどのパスにも流れない (ボクセル化のみ)
			if (slot.Mat.IsVolumeDomain())
			{
				relevance.bHasVolumeMaterialDomain = true;
				continue;
			}

			switch (slot.Mat.GetBlendMode())
			{
			case EBlendMode::BLEND_Masked:
				relevance.bMasked = true;
				break;
			case EBlendMode::BLEND_Translucent:
			case EBlendMode::BLEND_Additive:
				relevance.bNormalTranslucency = true;
				break;
			case EBlendMode::BLEND_Opaque:
			default:
				relevance.bOpaque = true;
				break;
			}
		}
		return relevance;
	}

	// ---- ベースパス (Opaque / Masked サブセット -> G-Buffer) ----
	void DrawPrimitive(RenderManager* RM) const override
	{
		if (!IsMeshValid()) return;

		// ---- PRIMITIVE 定数 (プロキシに積まれたワールド行列) ----
		UploadPrimitiveConstant(RM);

		// ---- サブセットごとにマテリアルスロットをバインドして描画 ----
		unsigned int subsetCount = m_Mesh->GetSubsetCount();

		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			const FSlot& slot = ResolveSlot(i);

			// Translucent / Additive はトランスルーセンシーパスが描く。Volume は描かない
			if (IsTranslucentBlendMode(slot.Mat.GetBlendMode()) || slot.Mat.IsVolumeDomain())
			{
				continue;
			}

			// Two Sided はカリング無効 PSO (Masked の clip は
			// GeometryPS 内の動的分岐なので PSO は共通)。
			// 地形レイヤーは BasePassTerrain (背面カリング固定) + t43..t48 / b8
			const bool bTerrain = UsesTerrainLayers();
			RM->SetPipelineStateObject(bTerrain ? m_TerrainBasePass : ResolveSlotRenderData(i).BasePass);

			BindSlot(RM, i);
			if (bTerrain)
			{
				BindTerrainLayers(RM);
			}

			m_Mesh->DrawSubset(i);
		}
	}

	// ---- トランスルーセンシーパス (Translucent / Additive サブセット) ----
	// FSceneRenderer::RenderTranslucency から後→前ソート順で呼ばれ、
	// 確定済み SceneColor へフォワードシェーディングで合成する。
	void DrawTranslucency(RenderManager* RM,
		ETranslucencyDrawMode Mode = ETranslucencyDrawMode::Standard) const override
	{
		if (!IsMeshValid()) return;

		UploadPrimitiveConstant(RM);

		unsigned int subsetCount = m_Mesh->GetSubsetCount();

		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			const FSlot& slot = ResolveSlot(i);

			const EBlendMode blendMode = slot.Mat.GetBlendMode();
			if (!IsTranslucentBlendMode(blendMode) || slot.Mat.IsVolumeDomain())
			{
				continue;
			}

			// ---- 描画モード -> 解決済み PSO (選択規則は MaterialPipelines.h) ----
			// Additive は加算合成で順序非依存のため深度プリパス不要:
			//   DepthPrepass では何も描かず (nullptr)、ColorEqual で加算 PSO のまま描く
			const FMaterialSlotRenderData& pipelines = ResolveSlotRenderData(i);
			ID3D12PipelineState* pipeline = nullptr;
			switch (Mode)
			{
			case ETranslucencyDrawMode::DepthPrepass:
				pipeline = pipelines.TranslucencyDepthPrepass;
				break;

			case ETranslucencyDrawMode::ColorEqual:
				pipeline = pipelines.TranslucencyColorEqual;
				break;

			case ETranslucencyDrawMode::Standard:
			default:
				pipeline = pipelines.TranslucencyStandard;
				break;
			}
			if (pipeline == nullptr)
				continue;
			RM->SetPipelineStateObject(pipeline);

			BindSlot(RM, i);

			m_Mesh->DrawSubset(i);
		}
	}

	// ---- シャドウ深度パス ----
	// Opaque   : マテリアルなしの深度のみ (従来通り)
	// Masked   : t0 + b2 をバインドし ShadowDepthMaskedPS が
	//            OpacityMask を clip する
	// Two Sided: カリング無効 PSO (両面が影を落とす)
	// Translucent / Additive : シャドウマップに描かない
	void DrawShadowDepth(RenderManager* RM) const override
	{
		if (!IsMeshValid()) return;

		UploadPrimitiveConstant(RM);

		unsigned int subsetCount = m_Mesh->GetSubsetCount();
		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			const FSlot& slot = ResolveSlot(i);

			const EBlendMode blendMode = slot.Mat.GetBlendMode();
			if (IsTranslucentBlendMode(blendMode) || slot.Mat.IsVolumeDomain())
			{
				continue;
			}


			// Masked は BaseColor テクスチャがある場合のみ clip 経路
			// (テクスチャ未設定時は不透明として扱う)
			if (IsMaskedBlendMode(blendMode) && slot.BaseColor != nullptr)
			{
				RM->SetPipelineStateObject(ResolveSlotRenderData(i).ShadowDepth);	// clip 版
				RM->SetTexture(RenderManager::TEXTURE_TYPE::BASE_COLOR, slot.BaseColor.get());
				BindMaterialConstant(RM, ResolveSlotRenderData(i).MaterialConstant, slot.Mat);	// b2 (OpacityMaskClipValue)
			}
			else
			{
				RM->SetPipelineStateObject(ResolveSlotRenderData(i).ShadowDepth);
			}

			m_Mesh->DrawSubset(i);
		}
	}

	// ---- ベロシティパス (FSceneRenderer::RenderVelocities) ----
	// 前フレームから動いた時だけ呼ばれる。b1 = LocalToWorld + PreviousLocalToWorld。
	// Opaque          : Velocity (マテリアル無し)
	// Masked          : BaseColor テクスチャがある時だけ t0 + b2 をバインドして
	//                   VelocityMaskedPS が GeometryPS と同じ OpacityMask で clip (シャドウ深度と同じ規則)
	// Two Sided       : カリング無効 PSO
	// Translucent / Additive : 描かない (半透明は速度を書かない)
	void DrawVelocity(RenderManager* RM, const XMFLOAT4X4& PreviousLocalToWorld) const override
	{
		if (!IsMeshValid()) return;

		UploadPrimitiveConstant(RM, &PreviousLocalToWorld);	// b1 = LocalToWorld + PreviousLocalToWorld

		unsigned int subsetCount = m_Mesh->GetSubsetCount();
		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			const FSlot& slot = ResolveSlot(i);

			const EBlendMode blendMode = slot.Mat.GetBlendMode();
			if (IsTranslucentBlendMode(blendMode) || slot.Mat.IsVolumeDomain())
			{
				continue;
			}

			if (IsMaskedBlendMode(blendMode) && slot.BaseColor != nullptr)
			{
				RM->SetPipelineStateObject(ResolveSlotRenderData(i).Velocity);	// clip 版
				RM->SetTexture(RenderManager::TEXTURE_TYPE::BASE_COLOR, slot.BaseColor.get());
				BindMaterialConstant(RM, ResolveSlotRenderData(i).MaterialConstant, slot.Mat);	// b2 (BlendMode / OpacityMaskClipValue)
			}
			else
			{
				RM->SetPipelineStateObject(ResolveSlotRenderData(i).Velocity);
			}

			m_Mesh->DrawSubset(i);
		}
	}

	// ---- Responsive AA マスクパス (FSceneRenderer::RenderResponsiveAAMask) ----
	// マテリアルが bEnableResponsiveAA の Translucent / Additive サブセット (bForceAll なら全半透明
	// サブセット) だけを ResponsiveAA[TwoSided] でマスク (R8_UNORM) へ描く。VS / b0 / b1 は
	// 半透明の描画と同じなので、半透明深度プリパスの深度に対する LESS_EQUAL がビット一致で通り、
	// 最前面の Translucent 層 (+ その手前の Additive) が残る。
	// ResponsiveAAPS は定数 1 を返すだけなのでテクスチャ / b2 はバインドしない
	bool HasResponsiveAATranslucency(bool bForceAll) const override
	{
		if (!IsMeshValid()) return false;

		const unsigned int subsetCount = m_Mesh->GetSubsetCount();
		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			if (IsResponsiveAASlot(ResolveSlot(i), bForceAll))
				return true;
		}
		return false;
	}

	void DrawResponsiveAA(RenderManager* RM, bool bForceAll) const override
	{
		if (!IsMeshValid()) return;

		UploadPrimitiveConstant(RM);	// b1 (半透明の描画と同じ値)

		const unsigned int subsetCount = m_Mesh->GetSubsetCount();
		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			const FSlot& slot = ResolveSlot(i);
			if (!IsResponsiveAASlot(slot, bForceAll))
				continue;

			RM->SetPipelineStateObject(ResolveSlotRenderData(i).ResponsiveAA);
			m_Mesh->DrawSubset(i);
		}
	}

	// ---- Lumen カードキャプチャパス (FLumenSceneData::RenderCardCaptures) ----
	// b0 = カードビュー (ローカル空間オルソ) は呼び出し側が積み済み。
	// b1 へ単位行列を積み、マテリアル付きでローカル空間のまま描く。
	// PSO は常にカリング無効 (LumenCardCapture)。裏面の法線反転と
	// Masked の clip は LumenCardCapturePS 内の動的分岐が担う。
	// Translucent / Additive サブセットは Surface Cache に参加しない。
	void DrawCardCapture(RenderManager* RM) const override
	{
		if (!IsMeshValid()) return;

		// b1: 単位行列 (ローカル空間描画。単位行列は転置不要)。前フレーム行列も単位行列
		PRIMITIVE_CONSTANT primitiveConstant{};
		XMStoreFloat4x4(&primitiveConstant.LocalToWorld, XMMatrixIdentity());
		XMStoreFloat4x4(&primitiveConstant.PreviousLocalToWorld, XMMatrixIdentity());
		RM->SetConstant(RenderManager::CONSTANT_TYPE::PRIMITIVE,
			&primitiveConstant, sizeof(primitiveConstant));

		RM->SetPipelineState("LumenCardCapture");

		unsigned int subsetCount = m_Mesh->GetSubsetCount();
		for (unsigned int i = 0; i < subsetCount; ++i)
		{
			const FSlot& slot = ResolveSlot(i);

			if (IsTranslucentBlendMode(slot.Mat.GetBlendMode()) || slot.Mat.IsVolumeDomain())
			{
				continue;
			}

			BindSlot(RM, i);

			m_Mesh->DrawSubset(i);
		}
	}
};

// ============================================================
//  UStaticMeshComponent
// ============================================================

UStaticMeshComponent::UStaticMeshComponent()
{
	// 最低 1 スロットは常に確保しておく
	m_MaterialSlots.resize(1);
}

bool UStaticMeshComponent::SetStaticMesh(const char* FilePath, bool FlipUV)
{
	// FAssetManager のキャッシュから共有メッシュを取得する
	// (同じパスを使う他コンポーネントと GPU バッファを共有する)
	m_Mesh = FAssetManager::GetInstance()->LoadStaticMesh(FilePath, FlipUV);
	MarkRenderStateDirty();
	return m_Mesh != nullptr && m_Mesh->IsLoaded();
}

bool UStaticMeshComponent::SetProceduralMesh(const char* Name, const FProceduralMeshData& Data)
{
	// 名前をキーに FAssetManager が構築 / 共有する (同名なら既存を返す)
	m_Mesh = FAssetManager::GetInstance()->CreateProceduralMesh(Name, Data);
	MarkRenderStateDirty();
	return m_Mesh != nullptr && m_Mesh->IsLoaded();
}

void UStaticMeshComponent::SetStaticMesh(std::shared_ptr<FBXModel> Mesh)
{
	m_Mesh = std::move(Mesh);
	MarkRenderStateDirty();
}

void UStaticMeshComponent::SetNumMaterialSlots(unsigned int Num)
{
	if (Num < 1) Num = 1;
	m_MaterialSlots.resize(Num);
	MarkRenderStateDirty();
}

void UStaticMeshComponent::SetMaterialSlots(const std::vector<FMaterialSlot>& Slots)
{
	m_MaterialSlots = Slots;
	if (m_MaterialSlots.empty())
	{
		m_MaterialSlots.resize(1);
	}
	MarkRenderStateDirty();
}

Material& UStaticMeshComponent::GetMaterial(unsigned int SlotIndex)
{
	assert(SlotIndex < m_MaterialSlots.size());
	return m_MaterialSlots[SlotIndex].Mat;
}

void UStaticMeshComponent::SetTerrainLayers(const FTerrainLayerSetup& Setup)
{
	m_TerrainLayers = Setup;
	MarkRenderStateDirty();
}

void UStaticMeshComponent::ClearTerrainLayers()
{
	m_TerrainLayers = FTerrainLayerSetup();
	MarkRenderStateDirty();
}

void UStaticMeshComponent::SetBaseColorTexture(unsigned int SlotIndex, const char* FilePath)
{
	assert(SlotIndex < m_MaterialSlots.size());

	// BaseColor は sRGB として読む (DDS_LOADER_FORCE_SRGB)。
	// FAssetManager のキャッシュ経由で共有テクスチャを取得する。
	m_MaterialSlots[SlotIndex].BaseColor = FAssetManager::GetInstance()->LoadTexture(FilePath, true);
	MarkRenderStateDirty();
}

void UStaticMeshComponent::SetNormalTexture(unsigned int SlotIndex, const char* FilePath)
{
	assert(SlotIndex < m_MaterialSlots.size());
	m_MaterialSlots[SlotIndex].Normal = FAssetManager::GetInstance()->LoadTexture(FilePath);
	MarkRenderStateDirty();
}

void UStaticMeshComponent::SetARMTexture(unsigned int SlotIndex, const char* FilePath)
{
	assert(SlotIndex < m_MaterialSlots.size());
	m_MaterialSlots[SlotIndex].ARM = FAssetManager::GetInstance()->LoadTexture(FilePath);
	MarkRenderStateDirty();
}

FBoxSphereBounds UStaticMeshComponent::CalcBounds(const XMMATRIX& LocalToWorld) const
{
	// メッシュのローカル AABB をワールドへ変換して返す
	// (UStaticMeshComponent::CalcBounds 相当)
	if (m_Mesh && m_Mesh->IsLoaded())
	{
		return m_Mesh->GetLocalBounds().TransformBy(LocalToWorld);
	}

	// メッシュ未設定時は基底の点境界
	return UPrimitiveComponent::CalcBounds(LocalToWorld);
}

FPrimitiveSceneProxy* UStaticMeshComponent::CreateSceneProxy()
{
	return new FStaticMeshSceneProxy(this);
}
