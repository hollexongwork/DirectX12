#include "Main.h"
#include "Actor.h"
#include "World.h"

AActor::~AActor()
{
	// コンポーネント破棄前に Scene などから登録解除しておく
	UnregisterAllComponents();
}

void AActor::DispatchBeginPlay()
{
	if (m_HasBegunPlay) return;
	m_HasBegunPlay = true;

	// コンポーネント → アクター本体の順で BeginPlay。
	// BeginPlay 中の CreateDefaultSubobject (動的追加) による
	// push_back (再確保) に備えてインデックスループで巡回する
	// (range-for だとイテレータ無効化で UB)。追加分もこのループで
	// BeginPlay される。
	for (size_t i = 0; i < m_OwnedComponents.size(); ++i)
	{
		m_OwnedComponents[i]->DispatchBeginPlay();
	}

	BeginPlay();
}

void AActor::DispatchEndPlay()
{
	if (!m_HasBegunPlay) return;
	m_HasBegunPlay = false;

	// アクター本体 → コンポーネントの順で EndPlay (BeginPlay の逆順)
	EndPlay();

	for (size_t i = 0; i < m_OwnedComponents.size(); ++i)
	{
		m_OwnedComponents[i]->DispatchEndPlay();
	}
}

void AActor::TickComponents(float DeltaTime)
{
	// TickComponent 中の動的追加に備えてインデックスループ
	// (DispatchBeginPlay と同様)
	for (size_t i = 0; i < m_OwnedComponents.size(); ++i)
	{
		if (m_OwnedComponents[i]->bCanEverTick)
		{
			m_OwnedComponents[i]->TickComponent(DeltaTime);
		}
	}
}

void AActor::RegisterAllComponents()
{
	for (auto& component : m_OwnedComponents)
	{
		component->RegisterComponent(m_World);
	}
}

void AActor::UnregisterAllComponents()
{
	for (auto& component : m_OwnedComponents)
	{
		component->UnregisterComponent();
	}
}

void AActor::Destroy()
{
	if (m_World)
	{
		m_World->DestroyActor(this);
	}
}

// ------------------------------------------------------------
//  トランスフォーム (RootComponent へ委譲)
// ------------------------------------------------------------

void AActor::SetActorLocation(const XMFLOAT3& Location)
{
	if (m_RootComponent)
	{
		m_RootComponent->SetRelativeLocation(Location);
	}
}

void AActor::SetActorRotation(const XMFLOAT3& Rotation)
{
	if (m_RootComponent)
	{
		m_RootComponent->SetRelativeRotation(Rotation);
	}
}

void AActor::SetActorScale3D(const XMFLOAT3& Scale)
{
	if (m_RootComponent)
	{
		m_RootComponent->SetRelativeScale3D(Scale);
	}
}

XMFLOAT3 AActor::GetActorLocation() const
{
	return m_RootComponent ? m_RootComponent->GetComponentLocation() : XMFLOAT3(0.0f, 0.0f, 0.0f);
}

XMFLOAT3 AActor::GetActorRotation() const
{
	return m_RootComponent ? m_RootComponent->GetRelativeRotation() : XMFLOAT3(0.0f, 0.0f, 0.0f);
}

XMFLOAT3 AActor::GetActorScale3D() const
{
	return m_RootComponent ? m_RootComponent->GetRelativeScale3D() : XMFLOAT3(1.0f, 1.0f, 1.0f);
}

XMFLOAT3 AActor::GetActorForwardVector() const
{
	return m_RootComponent ? m_RootComponent->GetForwardVector() : XMFLOAT3(0.0f, 0.0f, 1.0f);
}

XMFLOAT3 AActor::GetActorRightVector() const
{
	return m_RootComponent ? m_RootComponent->GetRightVector() : XMFLOAT3(1.0f, 0.0f, 0.0f);
}

XMFLOAT3 AActor::GetActorUpVector() const
{
	return m_RootComponent ? m_RootComponent->GetUpVector() : XMFLOAT3(0.0f, 1.0f, 0.0f);
}


// ============================================================
//  アタッチ (AttachToActor / DetachFromActor) と Outliner フォルダ
// ============================================================
AActor* AActor::GetAttachParentActor() const
{
	if (m_RootComponent == nullptr || m_RootComponent->GetAttachParent() == nullptr)
		return nullptr;
	AActor* owner = m_RootComponent->GetAttachParent()->GetOwner();
	return (owner == this) ? nullptr : owner;
}

bool AActor::IsAttachedTo(const AActor* Ancestor) const
{
	if (Ancestor == nullptr) return false;
	for (const AActor* parent = GetAttachParentActor(); parent != nullptr; parent = parent->GetAttachParentActor())
	{
		if (parent == Ancestor) return true;
	}
	return false;
}

XMFLOAT3 AActor::EulerFromRotationMatrix(const XMMATRIX& Rotation)
{
	// XMMatrixRotationRollPitchYaw(pitch, yaw, roll) = Rz(roll) * Rx(pitch) * Ry(yaw) (行ベクトル規約)
	//   row2 = (cp*sy, -sp, cp*cy), row0.y = sr*cp, row1.y = cr*cp
	XMFLOAT4X4 m;
	XMStoreFloat4x4(&m, Rotation);
	float sp = -m._32;
	sp = (std::max)(-1.0f, (std::min)(1.0f, sp));
	XMFLOAT3 euler;
	euler.x = asinf(sp);
	if (fabsf(sp) < 0.9999f)
	{
		euler.y = atan2f(m._31, m._33);
		euler.z = atan2f(m._12, m._22);
	}
	else
	{
		// ジンバルロック: ロールを 0 にしてヨーへ寄せる
		euler.z = 0.0f;
		euler.y = atan2f(-m._13, m._11);
	}
	return euler;
}

void AActor::SetRootRelativeTransformFromMatrix(const XMMATRIX& LocalToParent)
{
	if (m_RootComponent == nullptr)
		return;

	XMVECTOR scale, rotationQuat, translation;
	if (!XMMatrixDecompose(&scale, &rotationQuat, &translation, LocalToParent))
	{
		// 退化 (スケール 0 など): 位置だけ写す
		XMFLOAT3 location;
		XMStoreFloat3(&location, LocalToParent.r[3]);
		m_RootComponent->SetRelativeLocation(location);
		return;
	}

	XMFLOAT3 s, t;
	XMStoreFloat3(&s, scale);
	XMStoreFloat3(&t, translation);
	m_RootComponent->SetRelativeScale3D(s);
	m_RootComponent->SetRelativeRotation(EulerFromRotationMatrix(XMMatrixRotationQuaternion(rotationQuat)));
	m_RootComponent->SetRelativeLocation(t);
}

bool AActor::AttachToActor(AActor* Parent, bool bKeepWorldTransform)
{
	if (Parent == nullptr || Parent == this || m_RootComponent == nullptr || Parent->GetRootComponent() == nullptr)
		return false;
	if (Parent->IsAttachedTo(this))
		return false;	// 循環
	if (GetAttachParentActor() == Parent)
		return true;

	USceneComponent* parentRoot = Parent->GetRootComponent();
	if (bKeepWorldTransform)
	{
		const XMMATRIX world = m_RootComponent->GetComponentToWorld();
		XMVECTOR det;
		const XMMATRIX parentWorldInv = XMMatrixInverse(&det, parentRoot->GetComponentToWorld());
		m_RootComponent->SetupAttachment(parentRoot);
		if (XMVectorGetX(det) != 0.0f)
		{
			SetRootRelativeTransformFromMatrix(world * parentWorldInv);
		}
	}
	else
	{
		m_RootComponent->SetupAttachment(parentRoot);
		m_RootComponent->MarkRenderTransformDirty();
	}
	return GetAttachParentActor() == Parent;
}

void AActor::DetachFromActor(bool bKeepWorldTransform)
{
	if (m_RootComponent == nullptr || GetAttachParentActor() == nullptr)
		return;

	if (bKeepWorldTransform)
	{
		const XMMATRIX world = m_RootComponent->GetComponentToWorld();
		m_RootComponent->DetachFromParent();
		SetRootRelativeTransformFromMatrix(world);
	}
	else
	{
		m_RootComponent->DetachFromParent();
		m_RootComponent->MarkRenderTransformDirty();
	}
}
