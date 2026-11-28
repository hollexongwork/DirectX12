#pragma once
#include <string>
#include <vector>
#include "AnimSequence.h"

// ============================================================
//  FAnimationModifiers
//  インポート後のアニメーションに手を加えるユーティリティ
//  (UE の UAnimationModifier。エディタでアセットへ適用する加工に相当)。
//
//  その場 (in-place) のロコモーション (ルートボーンが動かない走り / 歩き) を
//  ルートモーション付きにする:
//    1. EstimateInPlaceLocomotionSpeed: 接地している足が体に対して後ろへ流れる速さ
//       (= その速さで前進すれば足が滑らない) を推定する
//    2. BakeLinearRootMotion: ルートボーンのトラックを「速度 x 時刻」の平行移動に置き換え、
//       bEnableRootMotion を立てる
// ============================================================

namespace FAnimationModifiers
{
	// ルートボーン (添字 0) のトラックが移動を持つか (先頭キーからの最大変位 > Tolerance)
	bool HasRootTranslation(const UAnimSequence& Sequence, float Tolerance = 1.0e-3f);

	// その場ロコモーションの前進速度 [コンポーネント空間の単位 / s] を推定する。
	//   ContactBoneNames       : 接地判定に使うボーン (足先。例: ball_l / ball_r)
	//   ForwardAxis / UpAxis   : コンポーネント空間の前方 / 上方向 (正規化済み)
	//   ContactHeightTolerance : 全フレームでの最小の高さからこの幅以内を「接地中」とみなす
	// 接地中のボーンが前方と逆に動く速さの平均を返す (サンプルが無ければ 0)。
	// OutNumSamples は平均に使った区間数
	float EstimateInPlaceLocomotionSpeed(const UAnimSequence& Sequence, const FReferenceSkeleton& RefSkeleton,
		const std::vector<std::string>& ContactBoneNames, const XMFLOAT3& ForwardAxis, const XMFLOAT3& UpAxis,
		float ContactHeightTolerance, int* OutNumSamples = nullptr);

	// ルートボーンのトラックを「リファレンスポーズ + VelocityComponentSpace x 時刻」に置き換え
	// (回転 / スケールはリファレンスポーズ)、bEnableRootMotion = true にする。
	// 先頭と末尾のキーの差 = 1 周期の移動量になるので、ループ再生で等速に進む
	void BakeLinearRootMotion(UAnimSequence& Sequence, const XMFLOAT3& VelocityComponentSpace);
}
