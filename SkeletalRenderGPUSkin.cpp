#include "Main.h"
#include "SkeletalRenderGPUSkin.h"

namespace
{
	const FBoneMatrix kIdentityBoneMatrix =
	{ {
		{ 1.0f, 0.0f, 0.0f, 0.0f },
		{ 0.0f, 1.0f, 0.0f, 0.0f },
		{ 0.0f, 0.0f, 1.0f, 0.0f },
	} };
}

FSkeletalMeshObjectGPUSkin::FSkeletalMeshObjectGPUSkin(const std::vector<std::vector<unsigned short>>& SectionBoneMaps)
{
	// ---- セクションの並び (連結バッファ内の先頭要素) ----
	m_Sections.resize(SectionBoneMaps.size());
	m_NumElements = 0;
	for (size_t s = 0; s < SectionBoneMaps.size(); ++s)
	{
		m_Sections[s].BoneMap = SectionBoneMaps[s];
		if (m_Sections[s].BoneMap.empty())
		{
			m_Sections[s].BoneMap.push_back(0);	// 空の BoneMap でも 1 要素は持つ (SRV の NumElements >= 1)
		}
		m_Sections[s].FirstElement = m_NumElements;
		m_NumElements += static_cast<unsigned int>(m_Sections[s].BoneMap.size());
	}
	if (m_Sections.empty() || m_NumElements == 0)
	{
		return;
	}

	RenderManager* rm = RenderManager::GetInstance();
	if (rm == nullptr) return;
	ID3D12Device* device = rm->GetDevice();

	const UINT64 bufferSize = sizeof(FBoneMatrix) * m_NumElements;

	D3D12_HEAP_PROPERTIES heapProperties{};
	heapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;

	D3D12_RESOURCE_DESC resourceDesc{};
	resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	resourceDesc.Width = bufferSize;
	resourceDesc.Height = 1;
	resourceDesc.DepthOrArraySize = 1;
	resourceDesc.MipLevels = 1;
	resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
	resourceDesc.SampleDesc.Count = 1;
	resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	for (unsigned int i = 0; i < NumBuffers; ++i)
	{
		FBoneBuffer& buffer = m_Buffers[i];

		HRESULT hr = device->CreateCommittedResource(
			&heapProperties,
			D3D12_HEAP_FLAG_NONE,
			&resourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&buffer.Resource));
		assert(SUCCEEDED(hr));
		if (FAILED(hr)) return;
		buffer.Resource->SetName(L"GPUSkinBoneBuffer");

		hr = buffer.Resource->Map(0, nullptr, reinterpret_cast<void**>(&buffer.Mapped));
		assert(SUCCEEDED(hr));
		if (FAILED(hr)) return;

		// 単位行列で初期化しておく = Update 前はバインドポーズのまま描ける
		for (unsigned int e = 0; e < m_NumElements; ++e)
		{
			buffer.Mapped[e] = kIdentityBoneMatrix;
		}

		// セクションごとの SRV (同じバッファの FirstElement 違い)
		buffer.SectionSRVIndices.resize(m_Sections.size());
		for (size_t s = 0; s < m_Sections.size(); ++s)
		{
			buffer.SectionSRVIndices[s] = rm->AllocateDescriptor();

			D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
			srvDesc.Format = DXGI_FORMAT_UNKNOWN;
			srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
			srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			srvDesc.Buffer.FirstElement = m_Sections[s].FirstElement;
			srvDesc.Buffer.NumElements = static_cast<UINT>(m_Sections[s].BoneMap.size());
			srvDesc.Buffer.StructureByteStride = sizeof(FBoneMatrix);
			srvDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
			device->CreateShaderResourceView(buffer.Resource.Get(), &srvDesc, rm->GetCPUDescriptorHandle(buffer.SectionSRVIndices[s]));
		}
	}

	m_bValid = true;
}

FSkeletalMeshObjectGPUSkin::~FSkeletalMeshObjectGPUSkin()
{
	// GPU が in-flight のフレームで読んでいる可能性があるので遅延解放する
	// (リソースは DeferredRelease、SRV 枠は ReleaseShaderResourceView = どちらも遅延削除キュー経由)
	RenderManager* rm = RenderManager::GetInstance();
	for (unsigned int i = 0; i < NumBuffers; ++i)
	{
		FBoneBuffer& buffer = m_Buffers[i];
		if (buffer.Resource)
		{
			if (buffer.Mapped)
			{
				buffer.Resource->Unmap(0, nullptr);
				buffer.Mapped = nullptr;
			}
			if (rm)
			{
				for (unsigned int srvIndex : buffer.SectionSRVIndices)
				{
					rm->ReleaseShaderResourceView(srvIndex);
				}
				rm->DeferredRelease(std::move(buffer.Resource));
			}
			buffer.SectionSRVIndices.clear();
			buffer.Resource.Reset();
		}
	}
}

void FSkeletalMeshObjectGPUSkin::Update(const std::vector<XMFLOAT4X4>& ReferenceToLocal, unsigned long long FrameNumber)
{
	if (!m_bValid) return;

	// 同じフレーム内の 2 回目以降の Update は同じ本へ上書きする (リングを進めない)
	if (m_Buffers[m_Current].UpdatedFrame != FrameNumber)
	{
		m_Current = (m_Current + 1) % NumBuffers;
	}
	FBoneBuffer& buffer = m_Buffers[m_Current];
	buffer.UpdatedFrame = FrameNumber;

	// ---- スケルトン順の行列を転置して 3x4 にする ----
	// 行ベクトル規約の 4x4 を転置し、上 3 行を格納する (mul(float3x4, float4(p,1)) 用)
	const size_t numBones = ReferenceToLocal.size();
	m_ScratchMatrices.resize(numBones);
	for (size_t i = 0; i < numBones; ++i)
	{
		XMFLOAT4X4 t;
		XMStoreFloat4x4(&t, XMMatrixTranspose(XMLoadFloat4x4(&ReferenceToLocal[i])));
		m_ScratchMatrices[i].Row[0] = { t._11, t._12, t._13, t._14 };
		m_ScratchMatrices[i].Row[1] = { t._21, t._22, t._23, t._24 };
		m_ScratchMatrices[i].Row[2] = { t._31, t._32, t._33, t._34 };
	}

	// ---- セクションごとに BoneMap の順で書く (UE: UpdateBoneData(ReferenceToLocal, BoneMap)) ----
	for (const FSectionBones& section : m_Sections)
	{
		FBoneMatrix* dst = buffer.Mapped + section.FirstElement;
		for (size_t local = 0; local < section.BoneMap.size(); ++local)
		{
			const unsigned short boneIndex = section.BoneMap[local];
			dst[local] = (boneIndex < numBones) ? m_ScratchMatrices[boneIndex] : kIdentityBoneMatrix;
		}
	}
}

unsigned int FSkeletalMeshObjectGPUSkin::GetBoneBufferSRVIndex(unsigned int SectionIndex) const
{
	const std::vector<unsigned int>& indices = m_Buffers[m_Current].SectionSRVIndices;
	return indices[(std::min)(static_cast<size_t>(SectionIndex), indices.size() - 1)];
}

unsigned int FSkeletalMeshObjectGPUSkin::GetPreviousBoneBufferSRVIndex(unsigned int SectionIndex, unsigned long long FrameNumber) const
{
	// 直前のフレームに更新された本を探す (通常は 1 つ前の本)。
	// 無ければ今の本 (= ボーン由来の速度 0。コンポーネントの移動分は b1 が担う)
	unsigned int bufferIndex = m_Current;
	for (unsigned int i = 0; i < NumBuffers; ++i)
	{
		if (i != m_Current && m_Buffers[i].UpdatedFrame != NeverUpdated &&
			m_Buffers[i].UpdatedFrame + 1 == FrameNumber && m_Buffers[m_Current].UpdatedFrame == FrameNumber)
		{
			bufferIndex = i;
			break;
		}
	}

	const std::vector<unsigned int>& indices = m_Buffers[bufferIndex].SectionSRVIndices;
	return indices[(std::min)(static_cast<size_t>(SectionIndex), indices.size() - 1)];
}
