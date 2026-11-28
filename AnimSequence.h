#pragma once
#include <string>
#include <vector>
#include <memory>
#include "AnimationRuntime.h"
#include "Skeleton.h"

// ============================================================
//  UAnimSequenceBase / UAnimSequence
//  UAnimSequenceBase / UAnimSequence (Animation/AnimSequence.h) に相当。
//  ボーンごとの生トラック (FRawAnimSequenceTrack) を一定フレーム
//  レート (SamplingFrameRate) で持ち、GetAnimationPose / GetBonePose
//  で時刻のポーズを抽出する。トラックを持たないボーンは
//  リファレンスポーズになる (UE の BuildPoseFromRawData と同じ)。
//
//  ルートモーション (UAnimSequence::bEnableRootMotion):
//    ルートボーン (添字 0) のトラックの移動 / 回転を「キャラクターの移動」として取り出す。
//    ExtractRootMotion(StartTime, DeltaTime, bLooping) が区間の差分をコンポーネント空間の
//    FTransform で返し、アニメーションノード (FAnimNode_SequencePlayer) がブレンドウェイト付きで
//    UAnimInstance へ積む。抽出中 (FAnimExtractContext::bExtractRootMotion) のポーズでは
//    ルートボーンを RootMotionRootLock の位置に固定する (二重に動かないように)。
//
//  ボーン平行移動のリターゲット (USkeleton::GetBoneTranslationRetargetingMode):
//    別プロポーションのスケルトンで作られたアニメーション (UE4 マネキン -> UE5 Manny 等) を
//    ボーン名の一致で再生するとき、平行移動キーをそのまま使うと骨の長さが変わってメッシュが歪む。
//    GetBonePose がボーンごとのモードで平行移動を差し替える (FAnimationRuntime::RetargetBoneTransform)。
//    リターゲット元のリファレンスポーズ (アニメーションを作ったスケルトンの静止ポーズ) は
//    SetRetargetSourceRefPose で持つ (USkeleton::AnimRetargetSources 相当)。
//
//  圧縮 (FCompressedAnimSequence) / カーブ / 通知 / 加算アニメーションは持たない。
// ============================================================

// ボーン 1 本分のキー列。キー数 1 = 定数トラック (UE と同じ)。
// Pos / Rot / Scale で個別にキー数が異なってもよい (各自 NumberOfKeys または 1)
struct FRawAnimSequenceTrack
{
	std::vector<XMFLOAT3> PosKeys;
	std::vector<XMFLOAT4> RotKeys;		// 四元数 (x, y, z, w)
	std::vector<XMFLOAT3> ScaleKeys;	// 空 = スケール 1

	bool IsEmpty() const { return PosKeys.empty() && RotKeys.empty() && ScaleKeys.empty(); }
};

// トラック添字 -> スケルトンのボーン添字 (FTrackToSkeletonMap)
struct FTrackToSkeletonMap
{
	int BoneTreeIndex = INDEX_NONE;
};

// フレームレート (FFrameRate)
struct FFrameRate
{
	int Numerator = 30;
	int Denominator = 1;

	float AsDecimal() const { return (Denominator != 0) ? static_cast<float>(Numerator) / static_cast<float>(Denominator) : 0.0f; }
	float AsInterval() const { return (Numerator != 0) ? static_cast<float>(Denominator) / static_cast<float>(Numerator) : 0.0f; }
};

class UAnimSequenceBase
{
protected:
	std::string                m_Name;
	std::shared_ptr<USkeleton> m_Skeleton;
	float                      m_SequenceLength = 0.0f;	// [s]

public:
	// 再生速度の倍率 (UAnimSequenceBase::RateScale)
	float RateScale = 1.0f;

	virtual ~UAnimSequenceBase() = default;

	const std::string& GetName() const { return m_Name; }
	void SetName(const std::string& Name) { m_Name = Name; }

	const std::shared_ptr<USkeleton>& GetSkeleton() const { return m_Skeleton; }
	void SetSkeleton(std::shared_ptr<USkeleton> Skeleton) { m_Skeleton = std::move(Skeleton); }

	// 再生長 [s] (UAnimSequenceBase::GetPlayLength)
	virtual float GetPlayLength() const { return m_SequenceLength; }

	// 時刻のポーズ (UAnimSequenceBase::GetAnimationPose)。
	// 既定はリファレンスポーズ
	virtual void GetAnimationPose(FAnimationPoseData& OutPoseData, const FAnimExtractContext& ExtractionContext) const;

	// ---- ルートモーション (UAnimSequenceBase::HasRootMotion / ExtractRootMotion) ----
	virtual bool HasRootMotion() const { return false; }
	// [StartTime, StartTime + DeltaTime] のルートの差分 (コンポーネント空間)。
	// bAllowLooping なら終端を越えた分を先頭から続ける
	virtual FTransform ExtractRootMotion(float StartTime, float DeltaTime, bool bAllowLooping) const
	{
		(void)StartTime; (void)DeltaTime; (void)bAllowLooping;
		return FTransform::Identity();
	}

	// このメッシュ (スケルトン) で再生できるか
	bool IsCompatibleWith(const USkeleton* Skeleton) const
	{
		return m_Skeleton != nullptr && Skeleton != nullptr && m_Skeleton->IsCompatible(Skeleton);
	}
};

class UAnimSequence : public UAnimSequenceBase
{
private:
	std::vector<FRawAnimSequenceTrack> m_RawAnimationData;
	std::vector<FTrackToSkeletonMap>   m_TrackToSkeletonMapTable;
	int                                m_NumberOfKeys = 0;
	FFrameRate                         m_SamplingFrameRate = { 30, 1 };

	// リターゲット元のリファレンスポーズ (スケルトンのボーン添字順、親ボーン空間)。
	// 空 = スケルトン自身のリファレンスポーズ (= リターゲット無しと同じ結果)
	std::vector<FTransform>            m_RetargetSourceRefPose;

	// ボーン 1 本の平行移動をスケルトンのモードでリターゲットする (FAnimationRuntime::RetargetBoneTransform)
	void RetargetBoneTransform(int BoneIndex, FTransform& InOutBoneTransform, const FTransform& TargetRefPose) const;

	// ルートボーンを RootMotionRootLock の位置に固定する (ResetRootBoneForRootMotion)
	void ResetRootBoneForRootMotion(FTransform& InOutRootTransform, const FTransform& RootRefPose) const;

public:
	// ---- ルートモーション設定 (UAnimSequence の同名プロパティ) ----
	// ルートボーンのトラックをルートモーションとして取り出す
	bool                bEnableRootMotion = false;
	// 抽出中にルートボーンを固定する位置
	ERootMotionRootLock RootMotionRootLock = ERootMotionRootLock::RefPose;
	// ルートモーションを抽出しない時もルートボーンを固定する
	bool                bForceRootLock = false;

	// キー数とフレームレートを設定し SequenceLength を導く (NumberOfKeys - 1 フレーム分)
	void SetSamplingFrameRate(const FFrameRate& FrameRate) { m_SamplingFrameRate = FrameRate; }
	void SetNumberOfKeys(int NumberOfKeys)
	{
		m_NumberOfKeys = (std::max)(1, NumberOfKeys);
		m_SequenceLength = static_cast<float>(m_NumberOfKeys - 1) * m_SamplingFrameRate.AsInterval();
	}
	// 再生長を直接指定する (キー列が長さ全体に等間隔で並ぶ)
	void SetSequenceLength(float Length) { m_SequenceLength = (std::max)(0.0f, Length); }

	// トラックを追加する。同じボーンのトラックがあれば置き換える。
	// ボーン添字が無効なら無視して false
	bool AddTrack(int BoneIndex, const FRawAnimSequenceTrack& Track);
	void ClearTracks() { m_RawAnimationData.clear(); m_TrackToSkeletonMapTable.clear(); }

	int GetNumberOfKeys() const { return m_NumberOfKeys; }
	const FFrameRate& GetSamplingFrameRate() const { return m_SamplingFrameRate; }
	int GetNumTracks() const { return static_cast<int>(m_RawAnimationData.size()); }
	const std::vector<FRawAnimSequenceTrack>& GetRawAnimationData() const { return m_RawAnimationData; }
	const std::vector<FTrackToSkeletonMap>& GetTrackToSkeletonMapTable() const { return m_TrackToSkeletonMapTable; }
	int GetTrackIndexForBone(int BoneIndex) const;

	// ---- リターゲット元のリファレンスポーズ ----
	void SetRetargetSourceRefPose(const std::vector<FTransform>& RefPose) { m_RetargetSourceRefPose = RefPose; }
	const std::vector<FTransform>& GetRetargetSourceRefPose() const { return m_RetargetSourceRefPose; }

	// ---- ポーズ抽出 ----
	void GetAnimationPose(FAnimationPoseData& OutPoseData, const FAnimExtractContext& ExtractionContext) const override;

	// UAnimSequence::GetBonePose: 全ボーンをリファレンスポーズにしてからトラックを上書きし、
	// 平行移動をリターゲットする。ルートモーション抽出中はルートボーンを固定する
	void GetBonePose(FCompactPose& OutPose, FBlendedCurve& OutCurve, const FAnimExtractContext& ExtractionContext) const;

	// 1 トラックの時刻 Time の変換 (ExtractBoneTransform + キー補間)。
	// 平行移動 / スケールは線形、回転は slerp (UE の FAnimationRuntime と同じ)
	void ExtractBoneTransform(const FRawAnimSequenceTrack& Track, FTransform& OutAtom, float Time) const;

	// ---- ルートモーション (UAnimSequence::ExtractRootMotion 系) ----
	bool HasRootMotion() const override { return bEnableRootMotion; }

	// ルートボーン (添字 0) のトラックの時刻 Time の変換 (ExtractRootTrackTransform)。
	// トラックが無ければリファレンスポーズ
	FTransform ExtractRootTrackTransform(float Time) const;

	// [Start, End] (ループをまたがない) のルートの差分 (ExtractRootMotionFromRange)。
	// 先頭フレームのルート回転の逆を掛けてコンポーネント空間へそろえる
	FTransform ExtractRootMotionFromRange(float StartTrackPosition, float EndTrackPosition) const;

	FTransform ExtractRootMotion(float StartTime, float DeltaTime, bool bAllowLooping) const override;
};
