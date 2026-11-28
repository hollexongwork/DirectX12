#pragma once
#include <string>
#include <vector>
#include "ReferenceSkeleton.h"

// ============================================================
//  USkeleton
//  USkeleton (Animation/Skeleton.h) に相当。ボーンツリーと
//  リファレンスポーズ (FReferenceSkeleton) を所有し、
//  USkeletalMesh と UAnimSequence がこれを共有する
//  (同じ USkeleton を指すメッシュとアニメーションだけが組になる =
//  USkeleton::IsCompatibleMesh / IsCompatibleForEditor)。
//  本実装はスロット / カーブ名 / ソケット / 仮想ボーンを持たない。
// ============================================================

// ボーン平行移動のリターゲット方法 (EBoneTranslationRetargetingMode)。
// 別プロポーションのスケルトンで作られたアニメーションを再生するとき、
// UAnimSequence::GetBonePose がボーンごとに平行移動キーを差し替える
enum class EBoneTranslationRetargetingMode
{
	Animation,			// アニメーションのキーそのまま (既定)
	Skeleton,			// このスケルトンのリファレンスポーズの平行移動を使う (骨の長さを保つ)
	AnimationScaled,	// キーを 骨の長さの比 (このスケルトン / 元のスケルトン) でスケールする
	AnimationRelative,	// 元のリファレンスポーズからの差分を、このスケルトンのリファレンスポーズへ足す
};

class USkeleton
{
private:
	std::string        m_Name;
	FReferenceSkeleton m_ReferenceSkeleton;

	// ボーンごとのリターゲットモード (空 / 範囲外 = Animation)
	std::vector<EBoneTranslationRetargetingMode> m_BoneTranslationRetargetingModes;

public:
	USkeleton() = default;
	explicit USkeleton(const std::string& Name, const FReferenceSkeleton& RefSkeleton)
		: m_Name(Name)
		, m_ReferenceSkeleton(RefSkeleton)
	{
	}

	const std::string& GetName() const { return m_Name; }
	void SetName(const std::string& Name) { m_Name = Name; }

	const FReferenceSkeleton& GetReferenceSkeleton() const { return m_ReferenceSkeleton; }
	void SetReferenceSkeleton(const FReferenceSkeleton& RefSkeleton) { m_ReferenceSkeleton = RefSkeleton; }

	int GetNumBones() const { return m_ReferenceSkeleton.GetNum(); }

	// USkeleton::GetReferenceSkeleton().FindBoneIndex の短縮
	int GetBoneIndex(const std::string& BoneName) const { return m_ReferenceSkeleton.FindBoneIndex(BoneName); }

	// ---- ボーン平行移動のリターゲット (USkeleton::Get / SetBoneTranslationRetargetingMode) ----
	EBoneTranslationRetargetingMode GetBoneTranslationRetargetingMode(int BoneIndex) const
	{
		return (BoneIndex >= 0 && BoneIndex < static_cast<int>(m_BoneTranslationRetargetingModes.size()))
			? m_BoneTranslationRetargetingModes[BoneIndex]
			: EBoneTranslationRetargetingMode::Animation;
	}
	// bChildrenToo = true で子孫のボーンにも同じモードを設定する
	void SetBoneTranslationRetargetingMode(int BoneIndex, EBoneTranslationRetargetingMode Mode, bool bChildrenToo = false);

	// 同じボーン列を持つスケルトンか (USkeleton::IsCompatibleMesh のボーン検査部分)
	bool IsCompatible(const USkeleton* Other) const;
	bool IsCompatible(const FReferenceSkeleton& Other) const;
};
