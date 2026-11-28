#include "Main.h"
#include "Skeleton.h"

bool USkeleton::IsCompatible(const USkeleton* Other) const
{
	if (Other == nullptr) return false;
	if (Other == this) return true;
	return m_ReferenceSkeleton.IsSameSkeleton(Other->m_ReferenceSkeleton);
}

bool USkeleton::IsCompatible(const FReferenceSkeleton& Other) const
{
	return m_ReferenceSkeleton.IsSameSkeleton(Other);
}

void USkeleton::SetBoneTranslationRetargetingMode(int BoneIndex, EBoneTranslationRetargetingMode Mode, bool bChildrenToo)
{
	if (!m_ReferenceSkeleton.IsValidIndex(BoneIndex)) return;

	if (m_BoneTranslationRetargetingModes.size() != static_cast<size_t>(m_ReferenceSkeleton.GetNum()))
	{
		m_BoneTranslationRetargetingModes.resize(m_ReferenceSkeleton.GetNum(), EBoneTranslationRetargetingMode::Animation);
	}

	m_BoneTranslationRetargetingModes[BoneIndex] = Mode;

	if (bChildrenToo)
	{
		// 親は必ず子より前なので、後ろのボーンを 1 パスで見ればよい
		for (int i = BoneIndex + 1; i < m_ReferenceSkeleton.GetNum(); ++i)
		{
			if (m_ReferenceSkeleton.BoneIsChildOf(i, BoneIndex))
			{
				m_BoneTranslationRetargetingModes[i] = Mode;
			}
		}
	}
}
