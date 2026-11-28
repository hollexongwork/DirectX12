#pragma once
#include "SkeletalMeshActor.h"

// ============================================================
//  UMannyAnimInstance
//  AManny のアニメーションインスタンス (アニメーションブループリント相当)。
//    グラフ: [Idle (SequencePlayer)] --false--\
//                                              BlendListByBool(bShouldMove) -> 出力
//            [Run  (SequencePlayer)] --true---/
//  NativeUpdateAnimation がオーナー (AManny) の移動入力を bShouldMove へ写し
//  ("Event Blueprint Update Animation" で Owner から変数を読むのに相当)、
//  Idle <-> Run を BlendTime でクロスフェードする。
//  RootMotionMode = RootMotionFromEverything: Run のルートモーションが
//  ブレンドウェイト付きで抽出され、USkeletalMeshComponent がアクターへ適用する。
// ============================================================

class UMannyAnimInstance : public UAnimInstance
{
private:
	FAnimNode_SequencePlayer  m_IdlePlayer;
	FAnimNode_SequencePlayer  m_RunPlayer;
	FAnimNode_BlendListByBool m_Locomotion;

public:
	// 走るか (AManny::IsMoving の写し)
	bool bShouldMove = false;

	UMannyAnimInstance();

	// Idle / Run のアセットを設定する (再生位置は 0 に戻る)
	void SetLocomotionSequences(std::shared_ptr<UAnimSequenceBase> Idle, std::shared_ptr<UAnimSequenceBase> Run);
	// Idle <-> Run のブレンド時間 [s]
	void SetBlendTime(float Seconds);

	void NativeUpdateAnimation(float DeltaSeconds) override;
	FAnimNode_Base* GetRootNode() override { return &m_Locomotion; }

	// Run のブレンドウェイト (0 = Idle, 1 = Run)
	float GetRunWeight() const { return m_Locomotion.GetTrueWeight(); }
	const std::shared_ptr<UAnimSequenceBase>& GetIdleSequence() const { return m_IdlePlayer.Sequence; }
	const std::shared_ptr<UAnimSequenceBase>& GetRunSequence() const { return m_RunPlayer.Sequence; }
};

// ============================================================
//  AManny
//  ASkeletalMeshActor 派生のマネキン (SKM_Manny.FBX)。
//  ACat と同じく、アセットパスと既定マテリアル / 既定トランスフォームを
//  コンストラクタで焼き込む (FObjectFinder のパス指定に相当)。
//
//  UE のアセットは cm 単位 / Z-up。FBX への書き出しで Y が、assimp の
//  aiProcess_ConvertToLeftHanded で Z が反転し、コンポーネント空間では
//  「上」が -Z、「前」が -Y になる。既定で
//    回転 (ピッチ +90 度, ヨー 0, ロール 0)
//  を与えて Y-up / 正面 -Z に合わせる (インポータは軸 / 単位を変換しない)。
//  ヨーが一番外側の回転なので、ヨーを変えると立ったまま向きが変わる:
//    正面 (ワールド) = -(sin(yaw), 0, cos(yaw))
//  INI ([Actor.N]) に保存されたトランスフォームがあればそちらが上書きする。
//
//  操作 (プレイヤーポーン相当):
//    W / A / S / D を押している間 Run、離すと Idle (UMannyAnimInstance)。
//    向きはカメラ基準 (W = カメラの奥, S = 手前, A / D = 左 / 右) で、RotationRate で
//    その方向へ回る (UCharacterMovementComponent::bOrientRotationToMovement 相当)。
//    移動そのものは Run のルートモーション (USkeletalMeshComponent がアクターへ適用) が行う。
//    右ドラッグ中 (カメラのフライト入力中) と ImGui のキーボード入力中は受け取らない。
//
//  アニメーション (Asset/Model/Animation):
//    ThirdPersonIdle.FBX / ThirdPersonRun.FBX は UE4 マネキンのスケルトンで作られている。
//    ボーン名は全て Manny に在るので名前の一致で再生し、骨の長さの違いは USkeleton の
//    ボーン平行移動リターゲット (root = Animation, pelvis = AnimationScaled, ik_* = Animation,
//    他 = Skeleton) で吸収する (UE の Compatible Skeletons と同じ扱い)。
//    ThirdPersonRun はその場走り (ルートボーンが動かない) なので、足の接地速度から
//    前進速度を推定してルートトラックへ焼き込み、ルートモーション付きにする
//    (FAnimationModifiers)。
// ============================================================

class AManny : public ASkeletalMeshActor
{
private:
	// ---- 入力 ----
	bool     m_bInputEnabled = true;			// キーボード (WASD) を読むか
	bool     m_bMovementInputOverride = false;	// テストドライバ用: キーボードの代わりに下の値を使う
	XMFLOAT2 m_MovementInputOverride = { 0.0f, 0.0f };
	XMFLOAT2 m_MovementInput = { 0.0f, 0.0f };	// x = 右 (D - A), y = 前 (W - S)。カメラ基準
	bool     m_bMoving = false;

	UMannyAnimInstance* m_AnimInstance = nullptr;	// 所有は USkeletalMeshComponent

	// このフレームの移動入力を読む (オーバーライド > キーボード)
	XMFLOAT2 ReadMovementInput() const;
	// InputManager へ「ポーンが WASD を受け取る」状態を知らせる (カメラの WASD と競合しないように)
	void UpdatePawnControlState() const;
	// Idle / Run の読み込み、スケルトンのリターゲット設定、Run へのルートモーションの焼き込み
	void SetupAnimation();

public:
	static constexpr const char* MeshPath = "Asset/Model/SKM_Manny.FBX";
	static constexpr const char* IdleAnimationPath = "Asset/Model/Animation/ThirdPersonIdle.FBX";
	static constexpr const char* RunAnimationPath = "Asset/Model/Animation/ThirdPersonRun.FBX";

	// cm -> m
	static constexpr float ImportUniformScale = 1.0f;

	// Run の前進速度を推定できなかった時の値 [cm/s] (UE4 サードパーソンテンプレートの走り)
	static constexpr float FallbackRunSpeed = 375.0f;

	// 移動方向へ向きを変える速さ [deg/s] (UCharacterMovementComponent::RotationRate.Yaw)
	float RotationRate = 540.0f;

	AManny();

	void BeginPlay() override;
	void EndPlay() override;
	void Tick(float DeltaTime) override;

	// 既定マテリアル (全スロット) をコンストラクタの値に戻す (MarkRenderStateDirty 込み)
	void ApplyDefaultMaterials();

	// 別の FBX / glTF の Index 番目のアニメーションを読み込んでループ再生する
	// (単一ノード再生へ切り替わり、Idle / Run のグラフは外れる)。
	// スケルトンが一致しない / 無ければ false
	bool PlayAnimationFromFile(const char* FilePath, unsigned int Index = 0, bool bLooping = true);

	// ---- 入力 ----
	void SetInputEnabled(bool bEnabled);
	bool IsInputEnabled() const { return m_bInputEnabled; }

	// キーボードの代わりに与える移動入力 (テストドライバ用。x = 右, y = 前、カメラ基準)
	void SetMovementInputOverride(bool bOverride, const XMFLOAT2& Input = { 0.0f, 0.0f });

	const XMFLOAT2& GetMovementInput() const { return m_MovementInput; }
	bool IsMoving() const { return m_bMoving; }

	// ---- アニメーション ----
	UMannyAnimInstance* GetMannyAnimInstance() const { return m_AnimInstance; }
	// Run のルートトラックの前進速度 [コンポーネント空間 (cm) / s]。ルートモーションが無ければ 0
	float GetRunRootMotionSpeed() const;
};
