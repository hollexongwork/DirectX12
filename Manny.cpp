#include "Main.h"
#include "Manny.h"
#include "AssetManager.h"
#include "AnimationModifiers.h"
#include "GameManager.h"
#include "Input.h"
#include "InputManager.h"
#include "World.h"
#include "CameraComponent.h"

#include <cmath>

namespace
{
	// SKM_Manny のコンポーネント空間の軸。UE のメッシュ (Z-up / +Y 前方) は FBX へ書き出す時に
	// Y が反転し (メタデータ FrontAxis = Y, 符号 -1)、aiProcess_ConvertToLeftHanded で Z が反転する:
	// 前方 = -Y、上 = -Z
	const XMFLOAT3 kMannyForwardAxis = { 0.0f, -1.0f, 0.0f };
	const XMFLOAT3 kMannyUpAxis = { 0.0f, 0.0f, -1.0f };

	// (-pi, pi] へ丸める
	float WrapAngle(float Radians)
	{
		const float twoPi = XM_2PI;
		Radians = std::fmod(Radians + XM_PI, twoPi);
		if (Radians < 0.0f) Radians += twoPi;
		return Radians - XM_PI;
	}

	// Manny のスケルトンのボーン平行移動リターゲット (UE の SK_Mannequin と同じ設定):
	//   root = Animation, pelvis = AnimationScaled, ik_* = Animation, 他 = Skeleton
	void ConfigureMannyRetargeting(USkeleton& Skeleton)
	{
		const FReferenceSkeleton& ref = Skeleton.GetReferenceSkeleton();
		for (int i = 0; i < ref.GetNum(); ++i)
		{
			const std::string& name = ref.GetBoneName(i);
			EBoneTranslationRetargetingMode mode = EBoneTranslationRetargetingMode::Skeleton;
			if (i == 0 || name == "root" || name.compare(0, 3, "ik_") == 0)
			{
				mode = EBoneTranslationRetargetingMode::Animation;
			}
			else if (name == "pelvis")
			{
				mode = EBoneTranslationRetargetingMode::AnimationScaled;
			}
			Skeleton.SetBoneTranslationRetargetingMode(i, mode);
		}
	}
}

// ============================================================
//  UMannyAnimInstance
// ============================================================

UMannyAnimInstance::UMannyAnimInstance()
{
	// グラフの結線 (false = Idle, true = Run)
	m_Locomotion.FalsePose.SetLinkNode(&m_IdlePlayer);
	m_Locomotion.TruePose.SetLinkNode(&m_RunPlayer);
	m_Locomotion.TrueBlendTime = 0.2f;
	m_Locomotion.FalseBlendTime = 0.2f;

	m_IdlePlayer.bLoopAnimation = true;
	m_RunPlayer.bLoopAnimation = true;

	// 全アセットのルートモーションを抽出してアクターへ適用する
	RootMotionMode = ERootMotionMode::RootMotionFromEverything;
}

void UMannyAnimInstance::SetLocomotionSequences(std::shared_ptr<UAnimSequenceBase> Idle, std::shared_ptr<UAnimSequenceBase> Run)
{
	m_IdlePlayer.Sequence = std::move(Idle);
	m_RunPlayer.Sequence = std::move(Run);

	const FAnimationInitializeContext context(this, &m_RequiredBones);
	m_Locomotion.bActiveValue = bShouldMove;
	m_Locomotion.Initialize_AnyThread(context);
}

void UMannyAnimInstance::SetBlendTime(float Seconds)
{
	m_Locomotion.TrueBlendTime = (std::max)(0.0f, Seconds);
	m_Locomotion.FalseBlendTime = (std::max)(0.0f, Seconds);
}

void UMannyAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	(void)DeltaSeconds;

	// オーナーの状態を変数へ写す (Try Get Pawn Owner -> ShouldMove)
	const AManny* owner = m_SkelMeshComponent ? dynamic_cast<const AManny*>(m_SkelMeshComponent->GetOwner()) : nullptr;
	bShouldMove = (owner != nullptr) && owner->IsMoving();

	m_Locomotion.bActiveValue = bShouldMove;
}

// ============================================================
//  AManny
// ============================================================

AManny::AManny()
{
	// 入力を読むためアクター本体も Tick する (基底 ASkeletalMeshActor は Tick 不要にしている)
	bCanEverTick = true;

	// 基底 ASkeletalMeshActor が USkeletalMeshComponent を Root として生成済み。
	USkeletalMeshComponent* mesh = GetSkeletalMeshComponent();

	// ---- 既定メッシュ (FAssetManager のキャッシュで共有) ----
	mesh->SetSkeletalMesh(MeshPath);

	// ---- 既定トランスフォーム: cm / Z-up -> m / Y-up, 正面 -Z (ヨー 0)。テーブルの -Z 側に置く ----
	SetActorLocation({ -8.5f, 0.0f, -8.0f });
	SetActorRotation({ XMConvertToRadians(90.0f), 0.0f, 0.0f });
	SetActorScale3D({ ImportUniformScale, ImportUniformScale, ImportUniformScale });

	ApplyDefaultMaterials();

	// ---- アニメーション (Idle / Run + ルートモーション) ----
	SetupAnimation();
}

void AManny::SetupAnimation()
{
	USkeletalMeshComponent* mesh = GetSkeletalMeshComponent();
	const std::shared_ptr<USkeletalMesh>& skeletalMesh = mesh->GetSkeletalMesh();
	if (!skeletalMesh || !skeletalMesh->IsLoaded())
	{
		return;
	}

	const std::shared_ptr<USkeleton>& skeleton = skeletalMesh->GetSkeleton();

	// UE4 マネキン用のアニメーションを Manny のプロポーションで再生するためのリターゲット設定
	ConfigureMannyRetargeting(*skeleton);

	FAssetManager* assets = FAssetManager::GetInstance();
	std::shared_ptr<UAnimSequence> idle = assets->LoadAnimSequence(IdleAnimationPath, 0, skeleton);
	std::shared_ptr<UAnimSequence> run = assets->LoadAnimSequence(RunAnimationPath, 0, skeleton);
	if (idle) idle->SetName("ThirdPersonIdle");
	if (run)  run->SetName("ThirdPersonRun");

	// ---- Run: ルートモーション ----
	// アセットは FAssetManager で共有されるので、焼き込みは最初の 1 体だけが行う
	if (run && !run->bEnableRootMotion)
	{
		if (!FAnimationModifiers::HasRootTranslation(*run))
		{
			// その場走り: 接地している足先 (ball_l / ball_r) が後ろへ流れる速さ = 滑らない前進速度
			int numSamples = 0;
			float speed = FAnimationModifiers::EstimateInPlaceLocomotionSpeed(*run, skeleton->GetReferenceSkeleton(),
				{ "ball_l", "ball_r" }, kMannyForwardAxis, kMannyUpAxis, 3.0f, &numSamples);

			const bool bEstimated = (numSamples >= 2 && speed > 100.0f && speed < 1000.0f);
			if (!bEstimated)
			{
				speed = FallbackRunSpeed;
			}

			FAnimationModifiers::BakeLinearRootMotion(*run,
				{ kMannyForwardAxis.x * speed, kMannyForwardAxis.y * speed, kMannyForwardAxis.z * speed });

			char msg[256];
			sprintf_s(msg, "[AManny] %s is in-place: baked root motion %.1f cm/s (%s, %d contact samples)\n",
				RunAnimationPath, speed, bEstimated ? "estimated from foot contact" : "fallback", numSamples);
			OutputDebugStringA(msg);
		}

		run->bEnableRootMotion = true;
		run->RootMotionRootLock = ERootMotionRootLock::RefPose;
	}

	// ---- アニメーションインスタンス (AnimationBlueprint モード) ----
	m_AnimInstance = mesh->SetAnimInstanceClass<UMannyAnimInstance>();
	m_AnimInstance->SetLocomotionSequences(idle, run);
}

void AManny::ApplyDefaultMaterials()
{
	USkeletalMeshComponent* mesh = GetSkeletalMeshComponent();

	// マネキンの素材 (テクスチャ無しの灰色のプラスチック)
	for (unsigned int i = 0; i < mesh->GetNumMaterialSlots(); ++i)
	{
		Material& material = mesh->GetMaterial(i);
		material.Params.BaseColor = { 0.6f, 0.62f, 0.65f, 1.0f };
		material.Params.EmissionColor = { 0.0f, 0.0f, 0.0f, 0.0f };
		material.Params.Metallic = 0.0f;
		material.Params.Specular = 0.5f;
		material.Params.Roughness = 0.6f;
		material.Params.NormalWeight = 1.0f;
		material.Params.Unlit = FALSE;
	}

	// GetMaterial() 直接書き換えの反映 (次フレームでプロキシ再生成)
	mesh->MarkRenderStateDirty();
}

bool AManny::PlayAnimationFromFile(const char* FilePath, unsigned int Index, bool bLooping)
{
	USkeletalMeshComponent* mesh = GetSkeletalMeshComponent();
	const std::shared_ptr<USkeletalMesh>& skeletalMesh = mesh->GetSkeletalMesh();
	if (!skeletalMesh || !skeletalMesh->IsLoaded())
	{
		return false;
	}

	std::shared_ptr<UAnimSequence> animation =
		FAssetManager::GetInstance()->LoadAnimSequence(FilePath, Index, skeletalMesh->GetSkeleton());
	if (!animation)
	{
		char msg[512];
		sprintf_s(msg, "[AManny] animation %u not found in %s\n", Index, FilePath);
		OutputDebugStringA(msg);
		return false;
	}

	// 単一ノード再生へ切り替わる (Idle / Run のグラフのインスタンスは破棄される)
	m_AnimInstance = nullptr;
	mesh->PlayAnimation(animation, bLooping);
	return mesh->GetCurrentAnimation() == animation;
}

// ============================================================
//  ライフサイクル / 入力
// ============================================================

void AManny::BeginPlay()
{
	UpdatePawnControlState();
}

void AManny::EndPlay()
{
	if (GameManager* gameManager = GameManager::GetInstance())
	{
		gameManager->GetInputManager()->SetPawnControlActive(false);
	}
}

void AManny::UpdatePawnControlState() const
{
	if (GameManager* gameManager = GameManager::GetInstance())
	{
		gameManager->GetInputManager()->SetPawnControlActive(m_bInputEnabled && !m_bMovementInputOverride);
	}
}

void AManny::SetInputEnabled(bool bEnabled)
{
	m_bInputEnabled = bEnabled;
	UpdatePawnControlState();
}

void AManny::SetMovementInputOverride(bool bOverride, const XMFLOAT2& Input)
{
	m_bMovementInputOverride = bOverride;
	m_MovementInputOverride = Input;
	UpdatePawnControlState();
}

XMFLOAT2 AManny::ReadMovementInput() const
{
	if (m_bMovementInputOverride)
	{
		return m_MovementInputOverride;
	}

	XMFLOAT2 input = { 0.0f, 0.0f };
	if (!m_bInputEnabled)
	{
		return input;
	}

	const GameManager* gameManager = GameManager::GetInstance();
	if (gameManager == nullptr)
	{
		return input;
	}

	// ImGui のテキスト入力中と、右ドラッグ (カメラのフライト入力) 中は受け取らない
	const InputManager* inputManager = GameManager::GetInstance()->GetInputManager();
	if (inputManager->IsKeyboardCapturedByUI() || inputManager->IsFlightCameraInputModeActive())
	{
		return input;
	}

	if (Input::GetKeyPress('W')) input.y += 1.0f;
	if (Input::GetKeyPress('S')) input.y -= 1.0f;
	if (Input::GetKeyPress('D')) input.x += 1.0f;
	if (Input::GetKeyPress('A')) input.x -= 1.0f;
	return input;
}

void AManny::Tick(float DeltaTime)
{
	m_MovementInput = ReadMovementInput();
	m_bMoving = (m_MovementInput.x != 0.0f || m_MovementInput.y != 0.0f);

	if (!m_bMoving)
	{
		return;
	}

	// ---- カメラ基準の移動方向 (水平面) ----
	XMVECTOR forward = XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
	XMVECTOR right = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
	if (UWorld* world = GetWorld())
	{
		if (const UCameraComponent* camera = world->GetScene()->GetActiveCamera())
		{
			const XMFLOAT3 cameraForward = camera->GetForwardVector();
			const XMVECTOR flat = XMVectorSet(cameraForward.x, 0.0f, cameraForward.z, 0.0f);
			if (XMVectorGetX(XMVector3LengthSq(flat)) > 1.0e-6f)
			{
				forward = XMVector3Normalize(flat);
				// 左手系 Y-up: 右 = up x forward
				right = XMVector3Cross(XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), forward);
			}
		}
	}

	const XMVECTOR direction = XMVectorAdd(XMVectorScale(forward, m_MovementInput.y), XMVectorScale(right, m_MovementInput.x));
	if (XMVectorGetX(XMVector3LengthSq(direction)) < 1.0e-6f)
	{
		return;
	}

	// ---- 移動方向へ向きを変える (bOrientRotationToMovement) ----
	// 正面 (ワールド) = -(sin(yaw), 0, cos(yaw)) なので、目標ヨー = atan2(-x, -z)。
	// 前進そのものは Run のルートモーションが行う (ここでは位置を動かさない)
	const float desiredYaw = std::atan2(-XMVectorGetX(direction), -XMVectorGetZ(direction));

	XMFLOAT3 rotation = GetActorRotation();
	const float maxStep = XMConvertToRadians(RotationRate) * (std::max)(0.0f, DeltaTime);
	float delta = WrapAngle(desiredYaw - rotation.y);
	delta = (std::max)(-maxStep, (std::min)(maxStep, delta));
	if (delta != 0.0f)
	{
		rotation.y = WrapAngle(rotation.y + delta);
		SetActorRotation(rotation);
	}
}

float AManny::GetRunRootMotionSpeed() const
{
	if (m_AnimInstance == nullptr) return 0.0f;

	const UAnimSequenceBase* run = m_AnimInstance->GetRunSequence().get();
	if (run == nullptr || !run->HasRootMotion() || run->GetPlayLength() <= 0.0f) return 0.0f;

	// 1 周期のルートの移動量 / 長さ
	const FTransform delta = run->ExtractRootMotion(0.0f, run->GetPlayLength(), false);
	return XMVectorGetX(XMVector3Length(delta.GetTranslation())) / run->GetPlayLength();
}
