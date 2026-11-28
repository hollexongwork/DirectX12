#include "Main.h"
#include "AnimationModifiers.h"

#include <cmath>

bool FAnimationModifiers::HasRootTranslation(const UAnimSequence& Sequence, float Tolerance)
{
	const int trackIndex = Sequence.GetTrackIndexForBone(0);
	if (trackIndex == INDEX_NONE) return false;

	const std::vector<XMFLOAT3>& keys = Sequence.GetRawAnimationData()[trackIndex].PosKeys;
	if (keys.size() < 2) return false;

	const XMVECTOR first = XMLoadFloat3(&keys[0]);
	for (const XMFLOAT3& key : keys)
	{
		const float distance = XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&key), first)));
		if (distance > Tolerance) return true;
	}
	return false;
}

float FAnimationModifiers::EstimateInPlaceLocomotionSpeed(const UAnimSequence& Sequence, const FReferenceSkeleton& RefSkeleton,
	const std::vector<std::string>& ContactBoneNames, const XMFLOAT3& ForwardAxis, const XMFLOAT3& UpAxis,
	float ContactHeightTolerance, int* OutNumSamples)
{
	if (OutNumSamples) *OutNumSamples = 0;

	const int numKeys = Sequence.GetNumberOfKeys();
	const float length = Sequence.GetPlayLength();
	if (numKeys < 2 || length <= 0.0f || RefSkeleton.GetNum() == 0) return 0.0f;

	std::vector<int> contactBones;
	for (const std::string& name : ContactBoneNames)
	{
		const int boneIndex = RefSkeleton.FindBoneIndex(name);
		if (boneIndex != INDEX_NONE) contactBones.push_back(boneIndex);
	}
	if (contactBones.empty()) return 0.0f;

	const XMVECTOR forward = XMLoadFloat3(&ForwardAxis);
	const XMVECTOR up = XMLoadFloat3(&UpAxis);
	const float dt = length / static_cast<float>(numKeys - 1);

	// ---- 各キーの接地ボーンのコンポーネント空間位置 (前方成分 / 高さ) ----
	FBoneContainer boneContainer;
	boneContainer.InitializeTo(RefSkeleton);
	FCompactPose pose;
	pose.SetBoneContainer(&boneContainer);
	FBlendedCurve curve;
	std::vector<FTransform> componentSpace;

	const size_t numContacts = contactBones.size();
	std::vector<float> along(numContacts * numKeys);
	std::vector<float> height(numContacts * numKeys);
	float minHeight = 1.0e30f;

	for (int k = 0; k < numKeys; ++k)
	{
		// ルートは固定しない (その場アニメーションの素のポーズを見る)
		Sequence.GetBonePose(pose, curve, FAnimExtractContext(static_cast<float>(k) * dt, false));
		FAnimationRuntime::FillUpComponentSpaceTransforms(RefSkeleton, pose.Bones, componentSpace);

		for (size_t c = 0; c < numContacts; ++c)
		{
			const XMVECTOR p = componentSpace[contactBones[c]].GetTranslation();
			along[c * numKeys + k] = XMVectorGetX(XMVector3Dot(p, forward));
			height[c * numKeys + k] = XMVectorGetX(XMVector3Dot(p, up));
			minHeight = fminf(minHeight, height[c * numKeys + k]);
		}
	}

	// ---- 接地中の区間で、ボーンが後ろへ流れる速さを平均する ----
	double sum = 0.0;
	int numSamples = 0;
	for (size_t c = 0; c < numContacts; ++c)
	{
		for (int k = 0; k + 1 < numKeys; ++k)
		{
			const float h0 = height[c * numKeys + k];
			const float h1 = height[c * numKeys + k + 1];
			if (h0 > minHeight + ContactHeightTolerance || h1 > minHeight + ContactHeightTolerance) continue;

			const float backwardSpeed = -(along[c * numKeys + k + 1] - along[c * numKeys + k]) / dt;
			if (backwardSpeed <= 0.0f) continue;	// 接地中に前へ動く区間 (踏み替え) は数えない

			sum += backwardSpeed;
			++numSamples;
		}
	}

	if (OutNumSamples) *OutNumSamples = numSamples;
	return (numSamples > 0) ? static_cast<float>(sum / numSamples) : 0.0f;
}

void FAnimationModifiers::BakeLinearRootMotion(UAnimSequence& Sequence, const XMFLOAT3& VelocityComponentSpace)
{
	const int numKeys = (std::max)(2, Sequence.GetNumberOfKeys());
	const float length = Sequence.GetPlayLength();
	if (length <= 0.0f) return;

	const std::shared_ptr<USkeleton>& skeleton = Sequence.GetSkeleton();
	const FTransform rootRefPose = (skeleton && skeleton->GetNumBones() > 0)
		? skeleton->GetReferenceSkeleton().GetRefBonePose()[0]
		: FTransform::Identity();

	FRawAnimSequenceTrack track;
	track.PosKeys.resize(numKeys);
	track.RotKeys.push_back(rootRefPose.Rotation);		// 定数トラック
	track.ScaleKeys.push_back(rootRefPose.Scale3D);		// 定数トラック
	for (int k = 0; k < numKeys; ++k)
	{
		const float t = length * static_cast<float>(k) / static_cast<float>(numKeys - 1);
		track.PosKeys[k] = {
			rootRefPose.Translation.x + VelocityComponentSpace.x * t,
			rootRefPose.Translation.y + VelocityComponentSpace.y * t,
			rootRefPose.Translation.z + VelocityComponentSpace.z * t };
	}

	Sequence.AddTrack(0, track);
	Sequence.bEnableRootMotion = true;
}
