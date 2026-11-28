#pragma once
#include "SceneComponent.h"

// ============================================================
//  UPrimitiveComponent
//  描画されるコンポーネントの基底 (UPrimitiveComponent)。
//  OnRegister / OnUnregister で FScene に自身を登録し、FScene が
//  CreateSceneProxy() でレンダー側ミラー (FPrimitiveSceneProxy) を
//  生成・所有する。描画本体はプロキシへ移設済みで、レンダラは
//  ゲーム側のこのクラスにはもう触れない。
//  シャドウ深度パス (FShadowSceneRenderer) も同じプロキシ列を巡回する。
//
//  フラスタムカリング: SendRenderTransform が UpdateBounds ->
//  SetTransform でワールド境界をプロキシへプッシュし、
//  FSceneRenderer::ComputeViewVisibility が判定する。
//  MinDrawDistance / CachedMaxDrawDistance による距離カリングも
//  同じ場所で行われる (0 = 無制限)。
// ============================================================

class FPrimitiveSceneProxy;

class UPrimitiveComponent : public USceneComponent
{
protected:
	bool m_Visible = true;

	// シャドウマップに影を落とすか (CastShadow)。
	// 空ドームのようなシーン全体を覆うプリミティブは false にすること。
	bool m_bCastShadow = true;

	// Distance Field (SDF レイマーチ) に寄与するか
	// (bAffectDistanceFieldLighting)。空ドームは false にすること。
	bool m_bAffectDistanceFieldLighting = true;

	// ベロシティパスに参加するか (空 = IsSky マテリアルは速度を書かない)。
	// カメラ追従の空ドームは false にすること (平行移動のみでカメラと一緒に動くため、
	// 遠方画素の回転のみ再投影 (d = Q) で正しく再構成される。速度を書くとアンチゴースト判定を誤らせる)。
	bool m_bRenderVelocity = true;

	// 遮蔽判定上は背景として扱う (bTreatAsBackgroundForOcclusion)。
	// ベースパスは背景を最後に描き、手前のジオメトリに隠れる画素を早期 Z で棄却する
	// (全画面を覆う空ドームを先に描くと、後続の全ジオメトリが G-Buffer を上書きする)。
	// 空ドームは true にすること。
	bool m_bTreatAsBackgroundForOcclusion = false;

	// ---- 描画距離カリング (MinDrawDistance / LDMaxDrawDistance) ----
	// カメラから境界中心までの距離で判定する。0 = 無制限。
	// ComputeViewVisibility がフラスタム判定の前に距離で棄却する。
	float m_MinDrawDistance = 0.0f;
	float m_CachedMaxDrawDistance = 0.0f;

	// ---- TranslucencySortPriority (UPrimitiveComponent 同名) ----
	// 低い優先度は高い優先度の後ろに描かれる。同値内はバウンズ原点
	// 基準の後→前ソート。不透明では無視される。既定 0。
	int m_TranslucencySortPriority = 0;

	// レンダー側ミラー (所有は FScene::FPrimitiveSceneInfo。ここはキャッシュ)
	FPrimitiveSceneProxy* m_SceneProxy = nullptr;

	// レンダーステート (マテリアル / メッシュ / テクスチャ) 変更フラグ。
	// 立っている = FScene のレンダーステートダーティリストに
	// エンキュー済み (登録中のみ)。次の
	// FScene::UpdateAllPrimitiveSceneInfos でプロキシがその場で
	// 再生成される (描画順は変わらない)。
	bool m_RenderStateDirty = false;

	// 動的データ (スキニングのボーン行列など、プロキシを作り直さずに
	// 毎フレーム送る値) の変更フラグ。立っている = FScene の動的データ
	// ダーティリストにエンキュー済み。次の UpdateAllPrimitiveSceneInfos で
	// SendRenderDynamicData_Concurrent が呼ばれる (MarkRenderDynamicDataDirty)
	bool m_RenderDynamicDataDirty = false;

public:
	void OnRegister() override;
	void OnUnregister() override;

	// レンダー側ミラーの生成 (UPrimitiveComponent::CreateSceneProxy)。
	// nullptr を返すと描画されない。
	virtual FPrimitiveSceneProxy* CreateSceneProxy() { return nullptr; }

	FPrimitiveSceneProxy* GetSceneProxy() const { return m_SceneProxy; }
	void SetSceneProxy(FPrimitiveSceneProxy* Proxy) { m_SceneProxy = Proxy; }

	// ---- レンダーステート更新 (MarkRenderStateDirty) ----
	// GetMaterial() 経由で直接マテリアルを書き換えた場合は呼ぶこと。
	// (Set*Texture / SetStaticMesh 等のセッターは内部で呼ぶ)
	// フラグを立て、登録済みなら FScene のダーティリストへ自分を積む
	// (プッシュ型更新。フラグが既に立っていれば積まない = 二重登録防止)
	void MarkRenderStateDirty();
	bool IsRenderStateDirty() const { return m_RenderStateDirty; }
	void ClearRenderStateDirty() { m_RenderStateDirty = false; }

	// ---- 動的データ更新 (MarkRenderDynamicDataDirty / SendRenderDynamicData_Concurrent) ----
	// プロキシを作り直さずに毎フレーム値を送る経路 (USkinnedMeshComponent の
	// ボーン行列)。フラグを立て、登録済みなら FScene の動的データダーティリストへ
	// 自分を積む。FScene::UpdateAllPrimitiveSceneInfos が
	// SendRenderDynamicData_Concurrent を呼ぶ (既定は何もしない)
	void MarkRenderDynamicDataDirty();
	bool IsRenderDynamicDataDirty() const { return m_RenderDynamicDataDirty; }
	void ClearRenderDynamicDataDirty() { m_RenderDynamicDataDirty = false; }
	virtual void SendRenderDynamicData_Concurrent() {}

	// ---- レンダートランスフォーム更新 (プッシュ型) ----
	// フラグを立てて FScene のトランスフォームダーティリストへ自分を
	// 積んだ後、基底実装でアタッチ子へ再帰伝搬する。
	void MarkRenderTransformDirty() override;

	// トランスフォーム + 境界 + 可視性をプロキシへプッシュ
	// (SendRenderTransform。境界は UpdateBounds で再計算してから送る)
	void SendRenderTransform();

	// 可視性 / ソート優先度は SendRenderTransform でプロキシへ届くため、
	// 変更時はトランスフォームダーティで再プッシュを予約する
	void SetVisibility(bool Visible) { m_Visible = Visible; MarkRenderTransformDirty(); }
	bool IsVisible() const { return m_Visible; }

	// シャドウキャスト (変更はプロキシ再生成で反映される)
	void SetCastShadow(bool bCastShadow) { m_bCastShadow = bCastShadow; MarkRenderStateDirty(); }
	bool GetCastShadow() const { return m_bCastShadow; }

	// Distance Field への寄与 (変更はプロキシ再生成で反映される)
	void SetAffectDistanceFieldLighting(bool bAffect) { m_bAffectDistanceFieldLighting = bAffect; MarkRenderStateDirty(); }
	bool GetAffectDistanceFieldLighting() const { return m_bAffectDistanceFieldLighting; }

	// ベロシティパスへの参加 (変更はプロキシ再生成で反映される)
	void SetRenderVelocity(bool bRender) { m_bRenderVelocity = bRender; MarkRenderStateDirty(); }
	bool GetRenderVelocity() const { return m_bRenderVelocity; }

	// 背景扱い = ベースパスで最後に描く (変更はプロキシ再生成で反映される)
	void SetTreatAsBackgroundForOcclusion(bool bBackground) { m_bTreatAsBackgroundForOcclusion = bBackground; MarkRenderStateDirty(); }
	bool GetTreatAsBackgroundForOcclusion() const { return m_bTreatAsBackgroundForOcclusion; }

	// ---- 描画距離カリング (変更はプロキシ再生成で反映される) ----
	void  SetMinDrawDistance(float Distance) { m_MinDrawDistance = Distance; MarkRenderStateDirty(); }
	float GetMinDrawDistance() const { return m_MinDrawDistance; }

	void  SetCachedMaxDrawDistance(float Distance) { m_CachedMaxDrawDistance = Distance; MarkRenderStateDirty(); }
	float GetCachedMaxDrawDistance() const { return m_CachedMaxDrawDistance; }

	// ---- トランスルーセンシーソート優先度 ----
	// (SetTranslucentSortPriority 相当。SendRenderTransform 経由で
	//  プロキシへ反映されるため、変更時はトランスフォームダーティで
	//  再プッシュを予約する)
	void SetTranslucentSortPriority(int NewPriority) { m_TranslucencySortPriority = NewPriority; MarkRenderTransformDirty(); }
	int  GetTranslucentSortPriority() const { return m_TranslucencySortPriority; }
};
