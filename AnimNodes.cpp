#include "Main.h"
#include "AnimNodes.h"
#include "AnimInstance.h"

// ============================================================
//  FAnimNode_SequencePlayer
// ============================================================

void FAnimNode_SequencePlayer::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	(void)Context;
	SetAccumulatedTime(StartPosition);
	bFinished = false;
}

void FAnimNode_SequencePlayer::SetAccumulatedTime(float Time)
{
	const float length = GetCurrentAssetLength();
	InternalTimeAccumulator = (length > 0.0f) ? (std::max)(0.0f, (std::min)(Time, length)) : 0.0f;
}

void FAnimNode_SequencePlayer::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	if (!Sequence) return;

	const float length = Sequence->GetPlayLength();
	if (length <= 0.0f)
	{
		InternalTimeAccumulator = 0.0f;
		return;
	}

	// UE: FAnimNode_SequencePlayer::UpdateAssetPlayer -> CreateTickRecordForNode ->
	//     FAnimationRuntime::AdvanceTime(bLoop, PlayRate * RateScale * DeltaTime, ...)
	const float previousTime = InternalTimeAccumulator;
	const float moveDelta = GetEffectivePlayRate() * Context.GetDeltaTime();
	const ETypeAdvanceAnim result = FAnimationRuntime::AdvanceTime(bLoopAnimation, moveDelta, InternalTimeAccumulator, length);
	bFinished = (result == ETypeAdvanceAnim::ETAA_Finished);

	// ---- ルートモーション ----
	// UE: UAnimSequence::TickAssetPlayer -> Context.RootMotionMovementParams.AccumulateWithBlend。
	// 進めた区間 [previousTime, previousTime + moveDelta] の差分を、このノードの最終ブレンド
	// ウェイトで UAnimInstance へ積む (非ループで端に達した場合は ExtractRootMotion が端で止める)
	if (moveDelta != 0.0f && Context.AnimInstance != nullptr &&
		Context.AnimInstance->ShouldExtractRootMotion() && Sequence->HasRootMotion())
	{
		const FTransform rootMotion = Sequence->ExtractRootMotion(previousTime, moveDelta, bLoopAnimation);
		Context.AnimInstance->AccumulateRootMotion(rootMotion, Context.GetFinalBlendWeight());
	}
}

void FAnimNode_SequencePlayer::Evaluate_AnyThread(FPoseContext& Output)
{
	if (Sequence && Output.IsValid())
	{
		FAnimationPoseData poseData(Output.Pose, Output.Curve);
		FAnimExtractContext extractionContext(InternalTimeAccumulator, bLoopAnimation);
		// 抽出中はアセット側がルートボーンを固定する (移動はアクターが受け取る)
		extractionContext.bExtractRootMotion = (Output.AnimInstance != nullptr) && Output.AnimInstance->ShouldExtractRootMotion();
		Sequence->GetAnimationPose(poseData, extractionContext);
	}
	else
	{
		Output.ResetToRefPose();
	}
}

// ============================================================
//  FAnimNode_SequenceEvaluator
// ============================================================

void FAnimNode_SequenceEvaluator::Evaluate_AnyThread(FPoseContext& Output)
{
	if (Sequence && Output.IsValid())
	{
		float time = ExplicitTime;
		const float length = Sequence->GetPlayLength();
		if (bShouldLoop && length > 0.0f)
		{
			time = std::fmod(time, length);
			if (time < 0.0f) time += length;
		}
		else
		{
			time = (std::max)(0.0f, (std::min)(time, length));
		}

		FAnimationPoseData poseData(Output.Pose, Output.Curve);
		FAnimExtractContext extractionContext(time, bShouldLoop);
		extractionContext.bExtractRootMotion = (Output.AnimInstance != nullptr) && Output.AnimInstance->ShouldExtractRootMotion();
		Sequence->GetAnimationPose(poseData, extractionContext);
	}
	else
	{
		Output.ResetToRefPose();
	}
}

// ============================================================
//  FAnimNode_TwoWayBlend
// ============================================================

void FAnimNode_TwoWayBlend::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	A.Initialize(Context);
	B.Initialize(Context);
}

void FAnimNode_TwoWayBlend::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	const float alpha = (std::max)(0.0f, (std::min)(1.0f, Alpha));

	// UE は片側のウェイトが 0 なら、その側の更新を省く (bAlwaysUpdateChildren = false)
	if (alpha < 1.0f)
	{
		A.Update(Context.FractionalWeight(1.0f - alpha));
	}
	if (alpha > 0.0f)
	{
		B.Update(Context.FractionalWeight(alpha));
	}
}

void FAnimNode_TwoWayBlend::Evaluate_AnyThread(FPoseContext& Output)
{
	const float alpha = (std::max)(0.0f, (std::min)(1.0f, Alpha));

	if (alpha <= 0.0f)
	{
		A.Evaluate(Output);
		return;
	}
	if (alpha >= 1.0f)
	{
		B.Evaluate(Output);
		return;
	}

	FPoseContext poseA(Output, true);
	FPoseContext poseB(Output, true);
	A.Evaluate(poseA);
	B.Evaluate(poseB);

	FAnimationRuntime::BlendTwoPosesTogether(poseA.Pose, poseB.Pose, poseA.Curve, poseB.Curve,
		1.0f - alpha, Output.Pose, Output.Curve);
}

// ============================================================
//  FAnimNode_BlendListByBool
// ============================================================

void FAnimNode_BlendListByBool::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	TruePose.Initialize(Context);
	FalsePose.Initialize(Context);

	// 初期化時はブレンドせず現在の値の側にする
	TrueWeight = bActiveValue ? 1.0f : 0.0f;
}

void FAnimNode_BlendListByBool::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	// ---- ウェイトを目標へ線形に進める (入る側の BlendTime) ----
	const float target = bActiveValue ? 1.0f : 0.0f;
	const float blendTime = bActiveValue ? TrueBlendTime : FalseBlendTime;
	if (blendTime <= 0.0f)
	{
		TrueWeight = target;
	}
	else
	{
		const float step = Context.GetDeltaTime() / blendTime;
		if (TrueWeight < target)      TrueWeight = (std::min)(target, TrueWeight + step);
		else if (TrueWeight > target) TrueWeight = (std::max)(target, TrueWeight - step);
	}

	// ---- ウェイトのある側だけ更新する (FAnimNode_BlendListBase) ----
	const float falseWeight = 1.0f - TrueWeight;
	if (TrueWeight > 1.0e-5f)
	{
		TruePose.Update(Context.FractionalWeight(TrueWeight));
	}
	if (falseWeight > 1.0e-5f)
	{
		FalsePose.Update(Context.FractionalWeight(falseWeight));
	}
}

void FAnimNode_BlendListByBool::Evaluate_AnyThread(FPoseContext& Output)
{
	if (TrueWeight <= 1.0e-5f)
	{
		FalsePose.Evaluate(Output);
		return;
	}
	if (TrueWeight >= 1.0f - 1.0e-5f)
	{
		TruePose.Evaluate(Output);
		return;
	}

	FPoseContext falseContext(Output, true);
	FPoseContext trueContext(Output, true);
	FalsePose.Evaluate(falseContext);
	TruePose.Evaluate(trueContext);

	FAnimationRuntime::BlendTwoPosesTogether(falseContext.Pose, trueContext.Pose, falseContext.Curve, trueContext.Curve,
		1.0f - TrueWeight, Output.Pose, Output.Curve);
}
