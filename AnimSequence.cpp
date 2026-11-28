#include "Main.h"
#include "AnimSequence.h"

// ============================================================
//  UAnimSequenceBase
// ============================================================

void UAnimSequenceBase::GetAnimationPose(FAnimationPoseData& OutPoseData, const FAnimExtractContext& ExtractionContext) const
{
	(void)ExtractionContext;
	OutPoseData.Pose.ResetToRefPose();
	OutPoseData.Curve.Reset();
}

// ============================================================
//  UAnimSequence
// ============================================================

bool UAnimSequence::AddTrack(int BoneIndex, const FRawAnimSequenceTrack& Track)
{
	if (BoneIndex < 0) return false;
	if (m_Skeleton && !m_Skeleton->GetReferenceSkeleton().IsValidIndex(BoneIndex)) return false;

	const int existing = GetTrackIndexForBone(BoneIndex);
	if (existing != INDEX_NONE)
	{
		m_RawAnimationData[existing] = Track;
		return true;
	}

	m_RawAnimationData.push_back(Track);
	FTrackToSkeletonMap map;
	map.BoneTreeIndex = BoneIndex;
	m_TrackToSkeletonMapTable.push_back(map);
	return true;
}

int UAnimSequence::GetTrackIndexForBone(int BoneIndex) const
{
	for (size_t i = 0; i < m_TrackToSkeletonMapTable.size(); ++i)
	{
		if (m_TrackToSkeletonMapTable[i].BoneTreeIndex == BoneIndex)
		{
			return static_cast<int>(i);
		}
	}
	return INDEX_NONE;
}

void UAnimSequence::GetAnimationPose(FAnimationPoseData& OutPoseData, const FAnimExtractContext& ExtractionContext) const
{
	GetBonePose(OutPoseData.Pose, OutPoseData.Curve, ExtractionContext);
}

void UAnimSequence::GetBonePose(FCompactPose& OutPose, FBlendedCurve& OutCurve, const FAnimExtractContext& ExtractionContext) const
{
	// UE: UAnimSequence::GetBonePose -> リファレンスポーズで初期化し、
	// トラックを持つボーンだけ BuildPoseFromRawData で上書きする
	OutPose.ResetToRefPose();
	OutCurve.Reset();

	if (!OutPose.IsValid()) return;

	const FBoneContainer& boneContainer = OutPose.GetBoneContainer();
	const int numBones = OutPose.GetNumBones();
	for (size_t track = 0; track < m_RawAnimationData.size(); ++track)
	{
		const int boneIndex = m_TrackToSkeletonMapTable[track].BoneTreeIndex;
		if (boneIndex < 0 || boneIndex >= numBones) continue;

		ExtractBoneTransform(m_RawAnimationData[track], OutPose[boneIndex], ExtractionContext.CurrentTime);

		// ボーン平行移動のリターゲット (USkeleton のモード)
		RetargetBoneTransform(boneIndex, OutPose[boneIndex], boneContainer.GetRefPoseTransform(boneIndex));
	}

	// ---- ルートモーション: ルートボーンの固定 ----
	// UE: 抽出中 (アクターがルートの移動を受け取る) はポーズ側のルートを固定する。
	// bForceRootLock は抽出しない時も固定する
	if (numBones > 0 && ((ExtractionContext.bExtractRootMotion && bEnableRootMotion) || bForceRootLock))
	{
		ResetRootBoneForRootMotion(OutPose[0], boneContainer.GetRefPoseTransform(0));
	}
}

void UAnimSequence::ExtractBoneTransform(const FRawAnimSequenceTrack& Track, FTransform& OutAtom, float Time) const
{
	// 各キー列ごとに時刻 -> (Key1, Key2, Alpha) を引く (列ごとにキー数が異なってもよい)
	auto Sample3 = [&](const std::vector<XMFLOAT3>& Keys, const XMFLOAT3& Default) -> XMVECTOR
		{
			if (Keys.empty()) return XMLoadFloat3(&Default);
			if (Keys.size() == 1) return XMLoadFloat3(&Keys[0]);

			int k1 = 0, k2 = 0;
			float alpha = 0.0f;
			FAnimationRuntime::GetKeyIndicesFromTime(k1, k2, alpha, Time, static_cast<int>(Keys.size()), m_SequenceLength);
			return XMVectorLerp(XMLoadFloat3(&Keys[k1]), XMLoadFloat3(&Keys[k2]), alpha);
		};

	auto SampleRot = [&](const std::vector<XMFLOAT4>& Keys) -> XMVECTOR
		{
			if (Keys.empty()) return XMQuaternionIdentity();
			if (Keys.size() == 1) return XMQuaternionNormalize(XMLoadFloat4(&Keys[0]));

			int k1 = 0, k2 = 0;
			float alpha = 0.0f;
			FAnimationRuntime::GetKeyIndicesFromTime(k1, k2, alpha, Time, static_cast<int>(Keys.size()), m_SequenceLength);
			const XMVECTOR q1 = XMLoadFloat4(&Keys[k1]);
			const XMVECTOR q2 = XMLoadFloat4(&Keys[k2]);
			if (alpha <= 0.0f) return XMQuaternionNormalize(q1);
			return XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, alpha));
		};

	static const XMFLOAT3 kZero = { 0.0f, 0.0f, 0.0f };
	static const XMFLOAT3 kOne = { 1.0f, 1.0f, 1.0f };

	OutAtom.SetTranslation(Sample3(Track.PosKeys, kZero));
	OutAtom.SetRotation(SampleRot(Track.RotKeys));
	OutAtom.SetScale3D(Sample3(Track.ScaleKeys, kOne));
}

// ============================================================
//  ボーン平行移動のリターゲット
//  UE: FAnimationRuntime::RetargetBoneTransform
//    Animation         : アニメーションのキーそのまま
//    Skeleton          : ターゲット (このスケルトン) のリファレンスポーズの平行移動
//    AnimationScaled   : キーを |ターゲットの骨の長さ| / |元の骨の長さ| 倍する
//    AnimationRelative : 元のリファレンスポーズからの差分をターゲットのリファレンスポーズへ足す
// ============================================================
void UAnimSequence::RetargetBoneTransform(int BoneIndex, FTransform& InOutBoneTransform, const FTransform& TargetRefPose) const
{
	if (!m_Skeleton) return;

	const EBoneTranslationRetargetingMode mode = m_Skeleton->GetBoneTranslationRetargetingMode(BoneIndex);
	if (mode == EBoneTranslationRetargetingMode::Animation) return;

	// リターゲット元 (アニメーションを作ったスケルトン) のリファレンスポーズ
	const FTransform& sourceRefPose =
		(BoneIndex < static_cast<int>(m_RetargetSourceRefPose.size())) ? m_RetargetSourceRefPose[BoneIndex] : TargetRefPose;

	switch (mode)
	{
	case EBoneTranslationRetargetingMode::Skeleton:
		InOutBoneTransform.Translation = TargetRefPose.Translation;
		break;

	case EBoneTranslationRetargetingMode::AnimationScaled:
	{
		const float sourceLength = XMVectorGetX(XMVector3Length(sourceRefPose.GetTranslation()));
		if (sourceLength > 1.0e-4f)
		{
			const float targetLength = XMVectorGetX(XMVector3Length(TargetRefPose.GetTranslation()));
			InOutBoneTransform.SetTranslation(XMVectorScale(InOutBoneTransform.GetTranslation(), targetLength / sourceLength));
		}
		break;
	}

	case EBoneTranslationRetargetingMode::AnimationRelative:
	{
		// Rot = Bone * inverse(SourceRef) * TargetRef (UE の FQuat 積 = 右から適用)
		const XMVECTOR rotation = XMQuaternionMultiply(
			XMQuaternionMultiply(TargetRefPose.GetRotation(), XMQuaternionInverse(sourceRefPose.GetRotation())),
			InOutBoneTransform.GetRotation());
		InOutBoneTransform.SetRotation(XMQuaternionNormalize(rotation));
		InOutBoneTransform.SetTranslation(XMVectorAdd(InOutBoneTransform.GetTranslation(),
			XMVectorSubtract(TargetRefPose.GetTranslation(), sourceRefPose.GetTranslation())));
		break;
	}

	default:
		break;
	}
}

// ============================================================
//  ルートモーション
// ============================================================

void UAnimSequence::ResetRootBoneForRootMotion(FTransform& InOutRootTransform, const FTransform& RootRefPose) const
{
	switch (RootMotionRootLock)
	{
	case ERootMotionRootLock::AnimFirstFrame:
		InOutRootTransform = ExtractRootTrackTransform(0.0f);
		break;
	case ERootMotionRootLock::Zero:
		InOutRootTransform = FTransform::Identity();
		break;
	case ERootMotionRootLock::RefPose:
	default:
		InOutRootTransform = RootRefPose;
		break;
	}
}

FTransform UAnimSequence::ExtractRootTrackTransform(float Time) const
{
	const FTransform rootRefPose = (m_Skeleton && m_Skeleton->GetNumBones() > 0)
		? m_Skeleton->GetReferenceSkeleton().GetRefBonePose()[0]
		: FTransform::Identity();

	const int trackIndex = GetTrackIndexForBone(0);
	if (trackIndex == INDEX_NONE)
	{
		// ルートのトラックが無い = リファレンスポーズのまま (ルートモーション無し)
		return rootRefPose;
	}

	FTransform rootTransform;
	ExtractBoneTransform(m_RawAnimationData[trackIndex], rootTransform, Time);
	RetargetBoneTransform(0, rootTransform, rootRefPose);
	return rootTransform;
}

FTransform UAnimSequence::ExtractRootMotionFromRange(float StartTrackPosition, float EndTrackPosition) const
{
	// UE: UAnimSequence::ExtractRootMotionFromRange
	const FTransform initialTransform = ExtractRootTrackTransform(0.0f);
	FTransform startTransform = ExtractRootTrackTransform(StartTrackPosition);
	FTransform endTransform = ExtractRootTrackTransform(EndTrackPosition);

	// スケールは GetRelativeTransform を乱すので外す (bUseNormalizedRootMotionScale)
	startTransform.Scale3D = { 1.0f, 1.0f, 1.0f };
	endTransform.Scale3D = { 1.0f, 1.0f, 1.0f };

	// コンポーネント空間の回転へそろえる (先頭フレームのルート回転の逆)
	FTransform rootToComponentRot;
	rootToComponentRot.SetRotation(XMQuaternionInverse(initialTransform.GetRotation()));
	startTransform = rootToComponentRot * startTransform;
	endTransform = rootToComponentRot * endTransform;

	// End.GetRelativeTransform(Start) = End * inverse(Start)
	FTransform delta = endTransform * startTransform.Inverse();
	delta.Scale3D = { 1.0f, 1.0f, 1.0f };
	delta.NormalizeRotation();
	return delta;
}

FTransform UAnimSequence::ExtractRootMotion(float StartTime, float DeltaTime, bool bAllowLooping) const
{
	// UE: UAnimSequence::ExtractRootMotion。ループしない AdvanceTime で端まで進め、
	// 端に達してループ可なら残りを反対の端から続ける
	FRootMotionMovementParams rootMotionParams;

	const float length = GetPlayLength();
	if (DeltaTime != 0.0f && length > 0.0f)
	{
		const bool bPlayingBackwards = (DeltaTime < 0.0f);

		float previousPosition = (std::max)(0.0f, (std::min)(StartTime, length));
		float currentPosition = previousPosition;
		float desiredDeltaMove = DeltaTime;

		for (int iteration = 0; iteration < 64; ++iteration)
		{
			const ETypeAdvanceAnim advanceType = FAnimationRuntime::AdvanceTime(false, desiredDeltaMove, currentPosition, length);

			rootMotionParams.Accumulate(ExtractRootMotionFromRange(previousPosition, currentPosition));

			if (advanceType == ETypeAdvanceAnim::ETAA_Finished && bAllowLooping)
			{
				const float actualDeltaMove = currentPosition - previousPosition;
				desiredDeltaMove -= actualDeltaMove;

				previousPosition = bPlayingBackwards ? length : 0.0f;
				currentPosition = previousPosition;
			}
			else
			{
				break;
			}
		}
	}

	return rootMotionParams.GetRootMotionTransform();
}
