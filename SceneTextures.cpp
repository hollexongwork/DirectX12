#include "Main.h"
#include "RenderManager.h"
#include "SceneTextures.h"
#include "D3DX12.h"

void FSceneTextures::Init(RenderManager* RHI, unsigned int Width, unsigned int Height)
{
	// 再確保は必ず Release の後 (SRV 枠の二重確保 / 旧ターゲットの取り違えを防ぐ)
	assert(Extent.x == 0 && Extent.y == 0 && "FSceneTextures::Init: Release first");
	assert(Width > 0 && Height > 0);
	// 深度 SRV は RenderManager の深度バッファへ張る (同じサイズで作成済みであること)
	assert(RHI->GetDepthBufferWidth() == Width && RHI->GetDepthBufferHeight() == Height);

	const unsigned int width = Width;
	const unsigned int height = Height;
	Extent = { width, height };

	// G-Buffer の各レンダーターゲット生成 
	// (フォーマットは RenderManager.cpp の gbuffer[] / Shader/GBufferCommon.hlsl と一致必須)
	// GBufferC: BaseColor。Unlit は EmissionColor + BaseColor の HDR 値を持つため
	// 浮動小数 (R11G11B10F, 4 B/px) にする。α は読み手が居ないので持たない。
	GBufferC = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R11G11B10_FLOAT);
	GBufferC->Resource->SetName(L"GBufferC");

	// GBufferA: xyz = ワールド法線 * 0.5 + 0.5 (10 bit), a = シェーディングモデル (2 bit)
	GBufferA = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R10G10B10A2_UNORM);
	GBufferA->Resource->SetName(L"GBufferA");

	// Metallic(R)  Specular(G)  Roughness(B)  AO(A)
	// すべて [0,1] なので 8 bit UNORM
	GBufferB = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R8G8B8A8_UNORM);
	GBufferB->Resource->SetName(L"GBufferB");

	// Substrate Slab パックデータ (RT3/RT4)。UINT RTV のクリアは
	// float クリア値 {0,0,0,1} が uint へ変換されるため x = 0
	// (= 非 Substrate ヘッダ) が保証される。
	SubstrateMaterial0 = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R32G32B32A32_UINT);
	SubstrateMaterial0->Resource->SetName(L"SubstrateMaterial0");

	SubstrateMaterial1 = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R32G32B32A32_UINT);
	SubstrateMaterial1->Resource->SetName(L"SubstrateMaterial1");

	// Linear depth
	LinearDepth = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R32G32_FLOAT);
	LinearDepth->Resource->SetName(L"LinearDepthBuffer");

	// HDR SceneColor (linear lit result, tonemapped later)
	SceneColor = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT);
	SceneColor->Resource->SetName(L"SceneColorBuffer");

	// 屈折用シーンカラーコピー (半透明パス直前に CopyResource で確定)
	SceneColorCopy = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT);
	SceneColorCopy->Resource->SetName(L"SceneColorCopyBuffer");

	// 前フレーム SceneColor 履歴 (Lumen スクリーンスペーストレース用)
	PrevSceneColor = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT);
	PrevSceneColor->Resource->SetName(L"PrevSceneColorBuffer");

	// 前フレーム LinearDepth 履歴 (Lumen スクリーントレースの履歴深度検証用)
	PrevLinearDepth = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R32G32_FLOAT);
	PrevLinearDepth->Resource->SetName(L"PrevLinearDepthBuffer");

	// シーンベロシティ (R16G16_UNORM。最適化クリア値 (0,0,0,1) = RG 0 = 未書き込み)
	Velocity = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R16G16_UNORM);
	Velocity->Resource->SetName(L"SceneVelocity");

	// Responsive AA マスク (R8_UNORM。書き手は RenderResponsiveAAMask)
	ResponsiveAAMask = RHI->CreateRenderTarget(width, height, DXGI_FORMAT_R8_UNORM);
	ResponsiveAAMask->Resource->SetName(L"ResponsiveAAMask");

	// MRT 順 = RT0..RT4 (ベースパス出力 / RenderManager の gbuffer[] と 1:1)
	GBuffers =
	{
		GBufferC.get(),
		GBufferA.get(),
		GBufferB.get(),
		SubstrateMaterial0.get(),
		SubstrateMaterial1.get(),
	};

	// 深度バッファ用 SRV (R32_TYPELESS -> R32_FLOAT)
	{
		DepthSRVIndex = RHI->AllocateDescriptor();

		D3D12_CPU_DESCRIPTOR_HANDLE srvHandle = RHI->GetCPUDescriptorHandle(DepthSRVIndex);

		D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_R32_FLOAT; // R32_TYPELESS -> R32_FLOAT
		srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srvDesc.Texture2D.MipLevels = 1;
		srvDesc.Texture2D.MostDetailedMip = 0;

		RHI->GetDevice()->CreateShaderResourceView(RHI->GetDepthBufferResource(), &srvDesc, srvHandle);
	}

	// ---- 常在読み取り状態を (PIXEL | NON_PIXEL) へ引き上げる ----
	// G-Buffer / LinearDepth / PrevSceneColor / PrevLinearDepth は Lumen のコンピュート
	// パス (スクリーンプローブ / 反射) からも読まれるため、
	// 「読み取り状態」を PIXEL 単独から (PIXEL | NON_PIXEL) に統一する。
	// Velocity / ResponsiveAAMask も TAA (コンピュート) が読むので同じ常在状態 (§4.11)。
	// (CreateRenderTarget の初期状態は PIXEL のみ。以降の全遷移は
	//  SceneRenderer.cpp 側がこの複合状態を before/after に使う)
	{
		const D3D12_RESOURCE_STATES readState =
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

		RENDER_TARGET* const readTargets[] = {
			GBufferC.get(), GBufferA.get(), GBufferB.get(),
			SubstrateMaterial0.get(), SubstrateMaterial1.get(),
			LinearDepth.get(), PrevSceneColor.get(), PrevLinearDepth.get(),
			Velocity.get(), ResponsiveAAMask.get(),
		};
		D3D12_RESOURCE_BARRIER barriers[_countof(readTargets)];
		for (UINT i = 0; i < _countof(readTargets); ++i)
		{
			barriers[i] = CD3DX12_RESOURCE_BARRIER::Transition(readTargets[i]->Resource.Get(),
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, readState);
		}
		RHI->GetGraphicsCommandList()->ResourceBarrier(_countof(barriers), barriers);
	}

	// ImGui 表示用の線形深度 SRV (G チャンネルをグレースケール表示)
	{
		unsigned int dispIndex = RHI->AllocateDescriptor();

		D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = RHI->GetCPUDescriptorHandle(dispIndex);

		D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_R32G32_FLOAT;
		srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		// G 成分 (= 線形深度) を RGB に複製し、A を 1 に固定して可視化
		srvDesc.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
			D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1, // R <- G
			D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1, // G <- G
			D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1, // B <- G
			D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);          // A <- 1
		srvDesc.Texture2D.MipLevels = 1;
		srvDesc.Texture2D.MostDetailedMip = 0;

		RHI->GetDevice()->CreateShaderResourceView(LinearDepth->Resource.Get(), &srvDesc, cpuHandle);

		LinearDepthDisplaySRVIndex = dispIndex;
		LinearDepthDisplaySRVHandle = RHI->GetGPUDescriptorHandle(dispIndex);
	}
}


// ============================================================
//  Release
//  全ターゲットを ~RENDER_TARGET (リソース + SRV / RTV 枠の遅延解放) で、
//  深度 SRV / 表示用 SRV を ReleaseShaderResourceView で遅延削除キューへ返す。
//  フェンス値は現在値なので、呼び出し側の WaitGPU で実解放される (§5.2)。
// ============================================================
void FSceneTextures::Release(RenderManager* RHI)
{
	if (Extent.x == 0 && Extent.y == 0)
	{
		return;	// 未確保
	}

	GBuffers.clear();

	GBufferC.reset();
	GBufferA.reset();
	GBufferB.reset();
	SubstrateMaterial0.reset();
	SubstrateMaterial1.reset();
	SceneColor.reset();
	SceneColorCopy.reset();
	PrevSceneColor.reset();
	PrevLinearDepth.reset();
	LinearDepth.reset();
	Velocity.reset();
	ResponsiveAAMask.reset();

	RHI->ReleaseShaderResourceView(DepthSRVIndex);
	RHI->ReleaseShaderResourceView(LinearDepthDisplaySRVIndex);
	DepthSRVIndex = 0;
	LinearDepthDisplaySRVIndex = 0;
	LinearDepthDisplaySRVHandle = {};

	Extent = { 0u, 0u };
}
