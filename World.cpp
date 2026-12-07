#include "Main.h"
#include "World.h"
#include "CameraComponent.h"
#include "PostProcessVolume.h"
#include "ActorClassRegistry.h"

#include <cctype>
#include <cstring>

UWorld::~UWorld()
{
	for (auto& actor : m_Actors)
	{
		// アクター本体 + コンポーネント両方の EndPlay を配送する
		// (BeginPlay 済みの場合のみ。内部でガードされる)
		actor->DispatchEndPlay();
		actor->UnregisterAllComponents();
	}
	m_Actors.clear();
}

void UWorld::BeginPlay()
{
	if (m_HasBegunPlay) return;
	m_HasBegunPlay = true;

	for (auto& actor : m_Actors)
	{
		actor->DispatchBeginPlay();
	}
}

void UWorld::Tick(float DeltaTime)
{
	// Tick 中の SpawnActor による push_back (再確保) に備えて
	// インデックスループで巡回する
	for (size_t i = 0; i < m_Actors.size(); ++i)
	{
		AActor* actor = m_Actors[i].get();

		if (actor->IsPendingKill()) continue;

		if (actor->bCanEverTick)
		{
			actor->Tick(DeltaTime);
		}
		actor->TickComponents(DeltaTime);
	}

	// ---- 破棄予約されたアクターの削除 (PendingKill 相当) ----
	// EndPlay 中の DestroyActor が m_PendingKillActors へ push_back しても
	// 安全なように、ローカルへ swap してから処理する (range-for 中の
	// push_back によるイテレータ無効化の防止)。処理中に新たに積まれた
	// 分も while で同フレーム内に消化する。
	while (!m_PendingKillActors.empty())
	{
		std::vector<AActor*> pendingKill;
		pendingKill.swap(m_PendingKillActors);

		for (AActor* dead : pendingKill)
		{
			auto it = std::find_if(m_Actors.begin(), m_Actors.end(),
				[dead](const std::unique_ptr<AActor>& actor) { return actor.get() == dead; });

			if (it != m_Actors.end())
			{
				// 子アクター (Root が dead にアタッチされているもの) はワールド変換を保って外す (UE と同じ)
				for (const auto& other : m_Actors)
				{
					if (other.get() != dead && other->GetAttachParentActor() == dead)
					{
						other->DetachFromActor(true);
					}
				}

				// アクター本体 + コンポーネント両方の EndPlay を配送
				FinalizeDestroy(*it);
				m_Actors.erase(it);
			}
		}
	}
}

void UWorld::SendAllEndOfFrameUpdates()
{
	m_Scene.UpdateAllPrimitiveSceneInfos();
	m_Scene.UpdateAllLightSceneInfos();
	m_Scene.UpdateAllExponentialHeightFogSceneInfos();
}

// ------------------------------------------------------------
//  FSceneView 構築 (ゲーム側フェーズ)
//  レンダラがゲームオブジェクト (UCameraComponent /
//  APostProcessVolume) を直接読まないよう、フレームに 1 回だけ
//  ここで値スナップショットへ解決する。
// ------------------------------------------------------------
FSceneView UWorld::CalcSceneView(float AspectRatio)
{
	FSceneView view;

	// ---- カメラ (アクティブビュー) ----
	// 不在時は bValid = false のまま (レンダラは前フレームの
	// ビュー定数を保持し、CSM をスキップする = 従来挙動)
	UCameraComponent* camera = m_Scene.GetActiveCamera();
	if (camera)
	{
		camera->GetSceneView(view, AspectRatio);
		view.bCameraCut = camera->ConsumeCameraCut();			// カメラのカットラッチ (テレポート / Reset / Load)
	}

	// ---- カメラカット (FSceneView::bCameraCut) ----
	view.bCameraCut = view.bCameraCut || m_bCameraCutRequested;	// ゲーム要求 (RequestCameraCut)
	m_bCameraCutRequested = false;
	if (camera != m_LastViewCamera)
	{
		// アクティブカメラの変更 (初回フレームの null -> カメラも含む)
		view.bCameraCut = true;
		m_LastViewCamera = camera;
	}
	view.CameraId = camera;

	// ---- ポストプロセス (FFinalPostProcessSettings 解決に相当) ----
	// ボリュームが登録されていればその設定を、無ければ既定値を使う。
	// (bUnbound=false の範囲判定 / BlendWeight による多段ブレンドは
	//  あたり判定フェーズで有効化)
	APostProcessVolume* volume = m_Scene.GetPostProcessVolume();
	if (volume && volume->bEnabled && volume->bUnbound)
	{
		view.FinalPostProcessSettings = volume->Settings();
	}

	return view;
}

void UWorld::DestroyActor(AActor* Actor)
{
	if (Actor == nullptr || Actor->IsPendingKill()) return;

	Actor->MarkPendingKill();
	m_PendingKillActors.push_back(Actor);
}

void UWorld::FinalizeDestroy(std::unique_ptr<AActor>& Actor)
{
	if (OnActorDestroyed)
	{
		OnActorDestroyed(Actor.get());
	}
	Actor->DispatchEndPlay();
	Actor->UnregisterAllComponents();
}

// ------------------------------------------------------------
//  全アクターの即時破棄 (レベルの入れ替え)
//  破棄はスポーンの逆順 (後から置いたものから外す。FScene の登録解除順も逆順になる)
// ------------------------------------------------------------
void UWorld::DestroyAllActorsImmediate()
{
	for (auto it = m_Actors.rbegin(); it != m_Actors.rend(); ++it)
	{
		FinalizeDestroy(*it);
	}
	m_Actors.clear();
	m_PendingKillActors.clear();
	m_Folders.clear();

	// 次の CalcSceneView でアクティブカメラの変更 (= カット) を確実に検出させる
	m_LastViewCamera = nullptr;
}

// ============================================================
//  Outliner フォルダ
// ============================================================
std::string UWorld::NormalizeFolderPath(const std::string& Path)
{
	std::string out;
	std::string segment;
	auto flush = [&]()
		{
			// 前後の空白を落とす
			size_t b = segment.find_first_not_of(" \t");
			size_t e = segment.find_last_not_of(" \t");
			if (b != std::string::npos)
			{
				if (!out.empty()) out += '/';
				out += segment.substr(b, e - b + 1);
			}
			segment.clear();
		};
	for (char c : Path)
	{
		if (c == '/' || c == '\\') flush();
		else segment += c;
	}
	flush();
	return out;
}

std::string UWorld::GetFolderParent(const std::string& Path)
{
	const size_t pos = Path.find_last_of('/');
	return (pos == std::string::npos) ? std::string() : Path.substr(0, pos);
}

std::string UWorld::GetFolderLeafName(const std::string& Path)
{
	const size_t pos = Path.find_last_of('/');
	return (pos == std::string::npos) ? Path : Path.substr(pos + 1);
}

bool UWorld::AddFolder(const std::string& Path)
{
	const std::string normalized = NormalizeFolderPath(Path);
	if (normalized.empty())
		return false;
	return m_Folders.insert(normalized).second;
}

void UWorld::CollectAllFolders(std::set<std::string>& Out) const
{
	auto addWithAncestors = [&Out](const std::string& Path)
		{
			std::string p = Path;
			while (!p.empty())
			{
				Out.insert(p);
				p = GetFolderParent(p);
			}
		};
	for (const std::string& folder : m_Folders) addWithAncestors(folder);
	for (const auto& actor : m_Actors)
	{
		if (!actor->IsPendingKill()) addWithAncestors(NormalizeFolderPath(actor->GetFolderPath()));
	}
}

// Path が Folder そのもの、または Folder の子孫か
static bool IsFolderOrDescendant(const std::string& Path, const std::string& Folder)
{
	return Path == Folder || (Path.size() > Folder.size() && Path.compare(0, Folder.size(), Folder) == 0 && Path[Folder.size()] == '/');
}

bool UWorld::MoveFolder(const std::string& From, const std::string& To)
{
	const std::string from = NormalizeFolderPath(From);
	const std::string to = NormalizeFolderPath(To);
	if (from.empty() || to.empty() || from == to)
		return false;
	if (IsFolderOrDescendant(to, from))
		return false;	// 自分の中へは移せない

	// 明示フォルダ
	std::set<std::string> folders;
	for (const std::string& f : m_Folders)
	{
		folders.insert(IsFolderOrDescendant(f, from) ? to + f.substr(from.size()) : f);
	}
	folders.insert(to);
	m_Folders.swap(folders);

	// アクター
	for (const auto& actor : m_Actors)
	{
		const std::string path = NormalizeFolderPath(actor->GetFolderPath());
		if (IsFolderOrDescendant(path, from))
		{
			actor->SetFolderPath(to + path.substr(from.size()));
		}
	}
	return true;
}

void UWorld::DeleteFolder(const std::string& Path)
{
	const std::string folder = NormalizeFolderPath(Path);
	if (folder.empty())
		return;
	const std::string parent = GetFolderParent(folder);

	// 中身を 1 段上へ ("A/B/C" で "A/B" を消す -> "A/C")
	auto lift = [&](const std::string& p) -> std::string
		{
			if (p == folder) return parent;
			const std::string rest = p.substr(folder.size() + 1);	// 先頭の '/' を除く
			return parent.empty() ? rest : parent + "/" + rest;
		};

	std::set<std::string> folders;
	for (const std::string& f : m_Folders)
	{
		if (f == folder) continue;
		folders.insert(IsFolderOrDescendant(f, folder) ? lift(f) : f);
	}
	m_Folders.swap(folders);

	for (const auto& actor : m_Actors)
	{
		const std::string path = NormalizeFolderPath(actor->GetFolderPath());
		if (IsFolderOrDescendant(path, folder))
		{
			actor->SetFolderPath(lift(path));
		}
	}
}

std::string UWorld::CreateUniqueFolder(const std::string& Parent)
{
	std::set<std::string> existing;
	CollectAllFolders(existing);
	const std::string parent = NormalizeFolderPath(Parent);
	for (int i = 0; ; ++i)
	{
		std::string name = (i == 0) ? "NewFolder" : "NewFolder" + std::to_string(i);
		std::string path = parent.empty() ? name : parent + "/" + name;
		if (existing.find(path) == existing.end())
		{
			m_Folders.insert(path);
			return path;
		}
	}
}

AActor* UWorld::SpawnActorByClassName(const std::string& ClassName)
{
	return FActorClassRegistry::Spawn(*this, ClassName);
}

bool UWorld::ContainsActor(const AActor* Actor) const
{
	if (Actor == nullptr) return false;

	for (const auto& actor : m_Actors)
	{
		if (actor.get() == Actor)
		{
			return true;
		}
	}
	return false;
}

// ------------------------------------------------------------
//  型名ユーティリティ
// ------------------------------------------------------------

std::string UWorld::CleanTypeName(const char* RawName)
{
	std::string name = (RawName != nullptr) ? RawName : "";

	// MSVC: "class APointLight" / "struct Foo" / "enum Bar"
	static const char* prefixes[] = { "class ", "struct ", "enum " };
	for (const char* prefix : prefixes)
	{
		const size_t len = strlen(prefix);
		if (name.compare(0, len, prefix) == 0)
		{
			name.erase(0, len);
			break;
		}
	}

	// GCC / Clang: 先頭に長さの数字が付く ("11APointLight")
	size_t digits = 0;
	while (digits < name.size() && isdigit((unsigned char)name[digits]))
	{
		++digits;
	}
	name.erase(0, digits);

	// ネームスペース修飾を除去 ("Foo::Bar" -> "Bar")
	const size_t pos = name.rfind("::");
	if (pos != std::string::npos)
	{
		name = name.substr(pos + 2);
	}

	return name;
}

std::string UWorld::GetClassDisplayName(const AActor* Actor)
{
	return (Actor != nullptr) ? CleanTypeName(typeid(*Actor).name()) : std::string("None");
}

std::string UWorld::GetClassDisplayName(const UActorComponent* Component)
{
	return (Component != nullptr) ? CleanTypeName(typeid(*Component).name()) : std::string("None");
}

// ------------------------------------------------------------
//  既定ラベルの割り当て
//  型名の 'A' プレフィックスを除いた基本名に、重複時のみ
//  連番サフィックスを付ける (例: "PointLight", "PointLight2")。
// ------------------------------------------------------------
void UWorld::AssignDefaultLabel(AActor* Actor)
{
	if (Actor == nullptr) return;

	std::string base = GetClassDisplayName(Actor);

	if (base.size() > 1 && base[0] == 'A' && isupper((unsigned char)base[1]))
	{
		base.erase(0, 1);
	}
	if (base.empty())
	{
		base = "Actor";
	}

	auto isTaken = [&](const std::string& label)
		{
			for (const auto& actor : m_Actors)
			{
				if (actor.get() != Actor && actor->GetActorLabel() == label)
				{
					return true;
				}
			}
			return false;
		};

	std::string label = base;
	int suffix = 2;
	while (isTaken(label))
	{
		label = base + std::to_string(suffix++);
	}

	Actor->SetActorLabel(label);
}
