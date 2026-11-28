#include "Main.h"
#include "RenderManager.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveComponent.h"
#include <algorithm>

FPrimitiveSceneProxy::FPrimitiveSceneProxy(const UPrimitiveComponent* Component)
{
	XMMATRIX localToWorld = Component->GetComponentToWorld();
	XMStoreFloat4x4(&m_LocalToWorld, localToWorld);

	// 境界は生成時点のトランスフォームで初期化する
	// (以後はトランスフォームダーティ時に SendRenderTransform -> SetTransform が更新)
	m_Bounds = Component->CalcBounds(localToWorld);

	m_Visible = Component->IsVisible();
	m_bCastShadow = Component->GetCastShadow();
	m_bAffectDistanceField = Component->GetAffectDistanceFieldLighting();
	m_bRenderVelocity = Component->GetRenderVelocity();
	m_bTreatAsBackgroundForOcclusion = Component->GetTreatAsBackgroundForOcclusion();

	// 描画距離カリング (0 = 無制限)
	m_MinDrawDistance = Component->GetMinDrawDistance();
	m_MaxDrawDistance = Component->GetCachedMaxDrawDistance();

	// 永続プリミティブ定数スロット (満杯なら -1 = リング経路)
	m_PrimitiveConstantSlot = RenderManager::GetInstance()->AllocatePrimitiveConstantSlot();
}


FPrimitiveSceneProxy::~FPrimitiveSceneProxy()
{
	if (m_PrimitiveConstantSlot >= 0)
	{
		if (RenderManager* rm = RenderManager::GetInstance())
		{
			rm->FreePrimitiveConstantSlot(m_PrimitiveConstantSlot);	// GPU 完了後に再利用
		}
	}
}

void FPrimitiveSceneProxy::UploadPrimitiveConstant(RenderManager* RHI, const XMFLOAT4X4* PreviousLocalToWorld) const
{
	// ---- 永続スロット (前フレーム行列を使わないパス: ベース / シャドウ / 半透明 / Responsive AA / カードキャプチャ以外) ----
	// 内容は LocalToWorld だけで決まるので、トランスフォームが変わったフレームのコピーだけ書き直し、
	// それ以外は束縛のみ (ステートキャッシュが同じアドレスの再束縛も省く)。
	if (PreviousLocalToWorld == nullptr && m_PrimitiveConstantSlot >= 0)
	{
		const unsigned char frameBit = (unsigned char)(1u << RHI->GetCurrentFrameIndex());
		if (m_PrimitiveConstantStaleMask & frameBit)
		{
			const XMMATRIX localToWorld = XMLoadFloat4x4(&m_LocalToWorld);
			PRIMITIVE_CONSTANT constant{};
			XMStoreFloat4x4(&constant.LocalToWorld, XMMatrixTranspose(localToWorld));
			XMStoreFloat4x4(&constant.PreviousLocalToWorld, XMMatrixTranspose(localToWorld));
			RHI->WritePrimitiveConstant(m_PrimitiveConstantSlot, constant);
			m_PrimitiveConstantStaleMask &= (unsigned char)~frameBit;
		}
		RHI->BindPrimitiveConstant(m_PrimitiveConstantSlot);
		return;
	}

	// ---- リング経路 (ベロシティパス: 前フレーム行列つき / プール満杯時のフォールバック) ----
	XMMATRIX localToWorld = XMLoadFloat4x4(&m_LocalToWorld);

	PRIMITIVE_CONSTANT constant{};
	XMStoreFloat4x4(&constant.LocalToWorld, XMMatrixTranspose(localToWorld));

	// 前フレーム行列 (ベロシティパスのみ別の値。それ以外は今の値と同じ)
	const XMMATRIX previousLocalToWorld =
		(PreviousLocalToWorld != nullptr) ? XMLoadFloat4x4(PreviousLocalToWorld) : localToWorld;
	XMStoreFloat4x4(&constant.PreviousLocalToWorld, XMMatrixTranspose(previousLocalToWorld));

	RHI->SetConstant(RenderManager::CONSTANT_TYPE::PRIMITIVE, &constant, sizeof(constant));
}

// ------------------------------------------------------------
//  Volume ドメインのボクセル化要素 (境界 OBB / 球 + マテリアル入力)
// ------------------------------------------------------------
void FPrimitiveSceneProxy::AppendVoxelizeVolumeElement(std::vector<FVoxelizeVolumeElement>& Out,
	const FBoxSphereBounds* LocalBounds, const Material& Mat) const
{
	XMMATRIX boxToWorld;
	if (LocalBounds != nullptr)
	{
		// 単位ボックス -> ローカル AABB -> ワールド (OBB)
		const XMFLOAT3& e = LocalBounds->BoxExtent;
		const XMFLOAT3& o = LocalBounds->Origin;
		boxToWorld = XMMatrixScaling((std::max)(e.x, 1e-4f), (std::max)(e.y, 1e-4f), (std::max)(e.z, 1e-4f))
			* XMMatrixTranslation(o.x, o.y, o.z)
			* XMLoadFloat4x4(&m_LocalToWorld);
	}
	else
	{
		// ワールド AABB をそのままボックスに
		const XMFLOAT3& e = m_Bounds.BoxExtent;
		const XMFLOAT3& o = m_Bounds.Origin;
		boxToWorld = XMMatrixScaling((std::max)(e.x, 1e-4f), (std::max)(e.y, 1e-4f), (std::max)(e.z, 1e-4f))
			* XMMatrixTranslation(o.x, o.y, o.z);
	}

	FVoxelizeVolumeElement element;
	XMStoreFloat4x4(&element.BoxToWorld, boxToWorld);
	XMStoreFloat4x4(&element.WorldToBox, XMMatrixInverse(nullptr, boxToWorld));
	element.BoundsSphere = FSphere(m_Bounds.Origin, m_Bounds.SphereRadius);
	element.Material = Mat.VolumeParams;
	Out.push_back(element);
}
