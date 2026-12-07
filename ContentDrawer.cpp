#include "Main.h"
#include "ContentDrawer.h"
#include "ImGUI/imgui.h"
#include "GameManager.h"
#include "AssetManager.h"
#include "World.h"
#include "Actor.h"
#include "Camera.h"
#include "StaticMeshActor.h"
#include "StaticMeshComponent.h"
#include "SkeletalMeshActor.h"
#include "SkeletalMeshComponent.h"
#include "FBXModel.h"
#include "SkeletalMesh.h"
#include "Level.h"
#include "ActorClassRegistry.h"
#include "SceneView.h"
#include "ImGUI/imgui_internal.h"	// HoveredWindow (ビューポートへのドロップ判定)

#include <filesystem>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace fs = std::filesystem;

const char* FContentDrawer::DragDropPayloadType = "CONTENT_DRAWER_ASSET";

// スキャンするルート (リポジトリ相対。実行時のカレント = リポジトリルート)
static const char* const kContentRoots[] = { "Asset", "Saved", "Shader" };
static const char* const kLoadedFolderPath = "@Loaded";
static const char* const kActorsFolderPath = "@Actors";
static const char* const kActorsPathPrefix = "@Actors/";	// 項目のパス = "@Actors/<ClassName>" (ドラッグのペイロードもこれ)
static const double      kRescanIntervalSeconds = 2.0;

// ------------------------------------------------------------
//  文字列ユーティリティ
// ------------------------------------------------------------
static std::string ToLower(std::string s)
{
	for (auto& c : s) c = (char)tolower((unsigned char)c);
	return s;
}

static bool ContainsCI(const std::string& Haystack, const std::string& NeedleLower)
{
	if (NeedleLower.empty()) return true;
	return ToLower(Haystack).find(NeedleLower) != std::string::npos;
}

static std::string NormalizeSlashes(std::string Path)
{
	for (auto& c : Path) if (c == '\\') c = '/';
	while (!Path.empty() && Path.back() == '/') Path.pop_back();
	if (Path.size() >= 2 && Path[0] == '.' && Path[1] == '/') Path.erase(0, 2);
	return Path;
}

static std::string ParentOf(const std::string& Path)
{
	const size_t pos = Path.find_last_of('/');
	return (pos == std::string::npos) ? std::string() : Path.substr(0, pos);
}

static std::string ExtensionLower(const std::string& Path)
{
	return ToLower(fs::path(Path).extension().string());
}

static std::string StemOf(const std::string& Path)
{
	return fs::path(Path).stem().string();
}

static std::string FormatSize(unsigned long long Bytes)
{
	char buf[64];
	if (Bytes >= 1024ull * 1024ull * 1024ull) sprintf_s(buf, "%.2f GB", Bytes / (1024.0 * 1024.0 * 1024.0));
	else if (Bytes >= 1024ull * 1024ull)      sprintf_s(buf, "%.1f MB", Bytes / (1024.0 * 1024.0));
	else if (Bytes >= 1024ull)                sprintf_s(buf, "%.1f KB", Bytes / 1024.0);
	else                                      sprintf_s(buf, "%llu B", Bytes);
	return buf;
}

// ------------------------------------------------------------
//  分類
// ------------------------------------------------------------
EContentAssetType FContentDrawer::ClassifyPath(const std::string& Path)
{
	const std::string ext = ExtensionLower(Path);
	const std::string name = ToLower(fs::path(Path).filename().string());
	const std::string parent = ToLower(fs::path(ParentOf(Path)).filename().string());

	if (ext == ".level") return EContentAssetType::Level;

	if (ext == ".fbx" || ext == ".obj" || ext == ".gltf" || ext == ".glb" || ext == ".dae")
	{
		// FAssetManager のキャッシュが一番確かな手掛かり (スケルタル / アニメーションとしてロード済み)
		if (FAssetManager* am = FAssetManager::GetInstance())
		{
			if (am->FindSkeletalMesh(Path))         return EContentAssetType::SkeletalMesh;
			if (am->IsAnimSequenceFileLoaded(Path)) return EContentAssetType::Animation;
		}
		// パスの慣例: Animation フォルダ = アニメーション、SKM_ / SK_ = スケルタルメッシュ
		if (parent == "animation" || parent == "animations" || parent == "anim") return EContentAssetType::Animation;
		if (name.rfind("skm_", 0) == 0 || name.rfind("sk_", 0) == 0) return EContentAssetType::SkeletalMesh;
		return EContentAssetType::StaticMesh;
	}

	if (ext == ".dds" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" || ext == ".hdr")
		return EContentAssetType::Texture;
	if (ext == ".hlsl" || ext == ".hlsli" || ext == ".fx") return EContentAssetType::Shader;
	if (ext == ".cso")  return EContentAssetType::ShaderBinary;
	if (ext == ".mdf")  return EContentAssetType::DistanceField;
	if (ext == ".ini")  return EContentAssetType::Config;
	return EContentAssetType::Other;
}

const char* FContentDrawer::GetTypeName(EContentAssetType Type)
{
	switch (Type)
	{
	case EContentAssetType::Folder:        return "Folder";
	case EContentAssetType::Level:         return "Level";
	case EContentAssetType::StaticMesh:    return "Static Mesh";
	case EContentAssetType::SkeletalMesh:  return "Skeletal Mesh";
	case EContentAssetType::Animation:     return "Animation";
	case EContentAssetType::Texture:       return "Texture";
	case EContentAssetType::Shader:        return "Shader (HLSL)";
	case EContentAssetType::ShaderBinary:  return "Shader Binary";
	case EContentAssetType::DistanceField: return "Distance Field";
	case EContentAssetType::Config:        return "Config";
	case EContentAssetType::ActorClass:    return "Actor Class";
	default:                               return "Other";
	}
}

const char* FContentDrawer::GetTypeAbbreviation(EContentAssetType Type)
{
	switch (Type)
	{
	case EContentAssetType::Folder:        return "DIR";
	case EContentAssetType::Level:         return "LVL";
	case EContentAssetType::StaticMesh:    return "SM";
	case EContentAssetType::SkeletalMesh:  return "SK";
	case EContentAssetType::Animation:     return "ANIM";
	case EContentAssetType::Texture:       return "T2D";
	case EContentAssetType::Shader:        return "HLSL";
	case EContentAssetType::ShaderBinary:  return "CSO";
	case EContentAssetType::DistanceField: return "MDF";
	case EContentAssetType::Config:        return "INI";
	case EContentAssetType::ActorClass:    return "ACT";
	default:                               return "FILE";
	}
}

// UE5 のアセット種類色に寄せた色帯 (StaticMesh = シアン、SkeletalMesh = マゼンタ、Texture = 赤、
// Animation = 紫、Level (World) = オレンジ、Material 系 = 緑 → ここではシェーダに流用)
unsigned int FContentDrawer::GetTypeColor(EContentAssetType Type)
{
	switch (Type)
	{
	case EContentAssetType::Folder:        return IM_COL32(200, 180, 120, 255);
	case EContentAssetType::Level:         return IM_COL32(255, 140, 0, 255);
	case EContentAssetType::StaticMesh:    return IM_COL32(0, 200, 255, 255);
	case EContentAssetType::SkeletalMesh:  return IM_COL32(255, 60, 200, 255);
	case EContentAssetType::Animation:     return IM_COL32(170, 110, 255, 255);
	case EContentAssetType::Texture:       return IM_COL32(230, 60, 60, 255);
	case EContentAssetType::Shader:        return IM_COL32(90, 210, 90, 255);
	case EContentAssetType::ShaderBinary:  return IM_COL32(50, 140, 60, 255);
	case EContentAssetType::DistanceField: return IM_COL32(130, 150, 190, 255);
	case EContentAssetType::Config:        return IM_COL32(220, 200, 70, 255);
	case EContentAssetType::ActorClass:    return IM_COL32(70, 140, 255, 255);	// UE の Blueprint Class の青
	default:                               return IM_COL32(150, 150, 150, 255);
	}
}

// ------------------------------------------------------------
//  構築 / スキャン
// ------------------------------------------------------------
FContentDrawer::FContentDrawer()
{
	for (bool& b : m_TypeFilter) b = true;
	m_Root.Name = "Content";
	m_CurrentPath = "Asset";
	m_History.push_back(m_CurrentPath);
	m_HistoryIndex = 0;
}

void FContentDrawer::ScanIfNeeded()
{
	const double now = ImGui::GetTime();
	if (m_bScanDirty || m_LastScanTime < 0.0 || now - m_LastScanTime > kRescanIntervalSeconds)
	{
		Scan();
		m_LastScanTime = now;
		m_bScanDirty = false;
	}
	RefreshLoadedFlags();
}

void FContentDrawer::Scan()
{
	m_Root.Children.clear();
	m_Files.clear();

	for (const char* root : kContentRoots)
	{
		std::error_code ec;
		if (!fs::is_directory(root, ec))
			continue;

		FFolderNode node;
		node.Path = root;
		node.Name = root;
		ScanDirectory(root, node, m_Files);
		m_Root.Children.push_back(std::move(node));
	}

	// 名前順 (フォルダは ScanDirectory 内で、ファイルはここで)
	std::sort(m_Files.begin(), m_Files.end(), [](const FContentItem& a, const FContentItem& b)
		{
			return ToLower(a.Path) < ToLower(b.Path);
		});
}

void FContentDrawer::ScanDirectory(const std::string& RelativeDir, FFolderNode& Node, std::vector<FContentItem>& OutFiles)
{
	std::error_code ec;
	for (fs::directory_iterator it(RelativeDir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
	{
		const fs::directory_entry& entry = *it;
		const std::string path = NormalizeSlashes(entry.path().generic_string());
		const std::string name = entry.path().filename().string();

		std::error_code ec2;
		if (entry.is_directory(ec2))
		{
			FFolderNode child;
			child.Path = path;
			child.Name = name;
			ScanDirectory(path, child, OutFiles);
			Node.Children.push_back(std::move(child));
		}
		else if (entry.is_regular_file(ec2))
		{
			FContentItem item;
			item.Path = path;
			item.Name = name;
			item.Type = ClassifyPath(path);
			item.Size = entry.file_size(ec2);
			OutFiles.push_back(std::move(item));
		}
	}

	std::sort(Node.Children.begin(), Node.Children.end(), [](const FFolderNode& a, const FFolderNode& b)
		{
			return ToLower(a.Name) < ToLower(b.Name);
		});
}

// FAssetManager のキャッシュに載っているファイルへ印を付ける (キーは大文字小文字を無視して比較)
void FContentDrawer::RefreshLoadedFlags()
{
	FAssetManager* am = FAssetManager::GetInstance();
	if (am == nullptr)
		return;

	std::vector<FAssetManager::FLoadedAssetInfo> loaded;
	am->EnumerateLoadedAssets(loaded);

	std::vector<std::string> keys;
	keys.reserve(loaded.size());
	for (const auto& l : loaded) keys.push_back(ToLower(NormalizeSlashes(l.Key)));
	std::sort(keys.begin(), keys.end());

	for (FContentItem& item : m_Files)
	{
		item.bLoaded = std::binary_search(keys.begin(), keys.end(), ToLower(item.Path));
	}
}

void FContentDrawer::GetFilesOfType(EContentAssetType Type, std::vector<std::string>& OutPaths)
{
	if (m_LastScanTime < 0.0 || m_bScanDirty)
	{
		Scan();
		m_LastScanTime = ImGui::GetTime();
		m_bScanDirty = false;
	}
	for (const FContentItem& item : m_Files)
	{
		if (item.Type == Type)
			OutPaths.push_back(item.Path);
	}
}

// ------------------------------------------------------------
//  ナビゲーション
// ------------------------------------------------------------
const FContentDrawer::FFolderNode* FContentDrawer::FindFolder(const std::string& Path) const
{
	if (Path.empty())
		return &m_Root;

	const FFolderNode* node = &m_Root;
	size_t start = 0;
	while (start <= Path.size())
	{
		const size_t end = Path.find('/', start);
		const std::string part = Path.substr(start, end == std::string::npos ? std::string::npos : end - start);
		const FFolderNode* next = nullptr;
		for (const FFolderNode& child : node->Children)
		{
			if (ToLower(child.Name) == ToLower(part))
			{
				next = &child;
				break;
			}
		}
		if (next == nullptr)
			return nullptr;
		node = next;
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return node;
}

bool FContentDrawer::FolderExists(const std::string& Path) const
{
	return Path == kLoadedFolderPath || Path == kActorsFolderPath || FindFolder(Path) != nullptr;
}

void FContentDrawer::NavigateTo(const std::string& Path, bool bPushHistory)
{
	m_CurrentPath = Path;
	m_SelectedPath.clear();
	if (bPushHistory)
	{
		if (m_HistoryIndex >= 0 && m_HistoryIndex + 1 < (int)m_History.size())
			m_History.resize(m_HistoryIndex + 1);
		m_History.push_back(Path);
		m_HistoryIndex = (int)m_History.size() - 1;
	}
}

// ------------------------------------------------------------
//  アクション
// ------------------------------------------------------------
std::string FContentDrawer::ToAbsolutePath(const std::string& RelativePath)
{
	std::error_code ec;
	fs::path abs = fs::absolute(RelativePath, ec);
	return ec ? RelativePath : abs.make_preferred().string();
}

void FContentDrawer::ShowInExplorer(const std::string& Path)
{
	const std::string abs = ToAbsolutePath(Path);
	std::error_code ec;
	if (fs::is_directory(abs, ec))
	{
		ShellExecuteA(nullptr, "open", "explorer.exe", ("\"" + abs + "\"").c_str(), nullptr, SW_SHOWNORMAL);
	}
	else
	{
		ShellExecuteA(nullptr, "open", "explorer.exe", ("/select,\"" + abs + "\"").c_str(), nullptr, SW_SHOWNORMAL);
	}
}

void FContentDrawer::OpenExternal(const std::string& Path)
{
	ShellExecuteA(nullptr, "open", ToAbsolutePath(Path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void FContentDrawer::PlaceInFrontOfCamera(UWorld* World, AActor* Actor)
{
	if (World == nullptr || Actor == nullptr || Actor->GetRootComponent() == nullptr)
		return;
	if (dynamic_cast<ACameraActor*>(Actor) != nullptr)
		return;
	if (ACameraActor* camera = World->GetActorOfClass<ACameraActor>())
	{
		const XMFLOAT3 p = camera->GetActorLocation();
		const XMFLOAT3 f = camera->GetActorForwardVector();
		Actor->SetActorLocation({ p.x + f.x * 3.0f, p.y + f.y * 3.0f, p.z + f.z * 3.0f });
	}
}

void FContentDrawer::FinishPlacement(AActor* Actor, const FContext& Ctx, const XMFLOAT3* Location)
{
	if (Actor == nullptr)
		return;
	if (Location != nullptr && Actor->GetRootComponent() != nullptr)
	{
		Actor->SetActorLocation(*Location);
	}
	else
	{
		PlaceInFrontOfCamera(Ctx.World, Actor);
	}
	if (Ctx.SelectActor) Ctx.SelectActor(Actor);
	GameManager::GetInstance()->MarkLevelDirty();
}

AActor* FContentDrawer::PlaceActorClassInLevel(const std::string& ClassName, const FContext& Ctx, const XMFLOAT3* Location)
{
	if (Ctx.World == nullptr || !FActorClassRegistry::IsRegistered(ClassName))
		return nullptr;

	AActor* actor = Ctx.World->SpawnActorByClassName(ClassName);
	if (actor == nullptr)
		return nullptr;

	// カメラはビューを乗っ取らないよう位置を変えない (Outliner の Add と同じ)
	const bool isCamera = dynamic_cast<ACameraActor*>(actor) != nullptr;
	FinishPlacement(actor, Ctx, isCamera ? nullptr : Location);
	return actor;
}

bool FContentDrawer::ComputeViewportDropLocation(UWorld* World, float MouseX, float MouseY, float DisplayW, float DisplayH,
	XMFLOAT3& OutLocation, float FallbackDistance)
{
	if (World == nullptr || DisplayW <= 0.0f || DisplayH <= 0.0f)
		return false;
	ACameraActor* camera = World->GetActorOfClass<ACameraActor>();
	if (camera == nullptr || camera->GetCameraComponent() == nullptr)
		return false;

	// UCameraComponent::GetSceneView は副作用無し (UWorld::CalcSceneView はカメラカットのラッチを消費するので使わない)
	FSceneView view;
	camera->GetCameraComponent()->GetSceneView(view, DisplayW / DisplayH);

	const XMMATRIX viewProj = XMLoadFloat4x4(&view.ViewMatrix) * XMLoadFloat4x4(&view.ProjectionMatrix);
	XMVECTOR det;
	const XMMATRIX invViewProj = XMMatrixInverse(&det, viewProj);
	if (XMVectorGetX(det) == 0.0f)
		return false;

	// ピクセル → NDC → ワールド (近 / 遠の 2 点からレイ)
	const float ndcX = (MouseX / DisplayW) * 2.0f - 1.0f;
	const float ndcY = 1.0f - (MouseY / DisplayH) * 2.0f;
	const XMVECTOR nearP = XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 0.0f, 1.0f), invViewProj);
	const XMVECTOR farP = XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 1.0f, 1.0f), invViewProj);
	const XMVECTOR origin = XMLoadFloat3(&view.ViewOrigin);
	XMVECTOR dir = XMVector3Normalize(farP - nearP);
	if (XMVectorGetX(XMVector3Dot(dir, XMLoadFloat3(&view.ViewForward))) < 0.0f)
	{
		dir = -dir;
	}

	// 地面 (y = 0) との交点。下向きのレイで 0 < t < 200 m なら採用、それ以外は FallbackDistance 先
	const float dy = XMVectorGetY(dir);
	const float oy = XMVectorGetY(origin);
	float t = FallbackDistance;
	if (dy < -1.0e-4f)
	{
		const float hit = -oy / dy;
		if (hit > 0.0f && hit < 200.0f)
			t = hit;
	}
	XMStoreFloat3(&OutLocation, origin + dir * t);
	return true;
}

AActor* FContentDrawer::PlaceMeshInLevel(const std::string& Path, EContentAssetType Type, const FContext& Ctx, const XMFLOAT3* Location)
{
	if (Ctx.World == nullptr || !IsMeshType(Type))
		return nullptr;

	AActor* actor = nullptr;
	bool loaded = false;
	if (Type == EContentAssetType::SkeletalMesh)
	{
		ASkeletalMeshActor* skeletal = Ctx.World->SpawnActor<ASkeletalMeshActor>();
		loaded = skeletal->GetSkeletalMeshComponent()->SetSkeletalMesh(Path.c_str());
		actor = skeletal;
	}
	else
	{
		AStaticMeshActor* staticMesh = Ctx.World->SpawnActor<AStaticMeshActor>();
		loaded = staticMesh->GetStaticMeshComponent()->SetStaticMesh(Path.c_str());
		actor = staticMesh;
	}

	if (!loaded)
	{
		// 読めないファイル (assimp 非対応など): スポーンしたアクターは残さない (次の Tick で消える)
		Ctx.World->DestroyActor(actor);
		return nullptr;
	}

	// UE と同じくアセット名をアクター名にする
	actor->SetActorLabel(StemOf(Path));
	FinishPlacement(actor, Ctx, Location);
	return actor;
}

bool FContentDrawer::CanAssignMeshToActor(EContentAssetType Type, const AActor* Actor)
{
	if (Actor == nullptr) return false;
	for (const auto& component : Actor->GetComponents())
	{
		if (Type == EContentAssetType::StaticMesh && dynamic_cast<UStaticMeshComponent*>(component.get()))
			return true;
		if (Type == EContentAssetType::SkeletalMesh && dynamic_cast<USkeletalMeshComponent*>(component.get()))
			return true;
	}
	return false;
}

bool FContentDrawer::AssignMeshToActor(const std::string& Path, EContentAssetType Type, AActor* Actor)
{
	if (Actor == nullptr) return false;

	// Root が該当コンポーネントならそれ、無ければ最初に見つかったもの
	UStaticMeshComponent* staticComp = nullptr;
	USkeletalMeshComponent* skeletalComp = nullptr;
	if (auto* root = Actor->GetRootComponent())
	{
		staticComp = dynamic_cast<UStaticMeshComponent*>(root);
		skeletalComp = dynamic_cast<USkeletalMeshComponent*>(root);
	}
	for (const auto& component : Actor->GetComponents())
	{
		if (!staticComp)   staticComp = dynamic_cast<UStaticMeshComponent*>(component.get());
		if (!skeletalComp) skeletalComp = dynamic_cast<USkeletalMeshComponent*>(component.get());
	}

	if (Type == EContentAssetType::StaticMesh && staticComp)
	{
		return staticComp->SetStaticMesh(Path.c_str());
	}
	if (Type == EContentAssetType::SkeletalMesh && skeletalComp)
	{
		return skeletalComp->SetSkeletalMesh(Path.c_str());
	}
	return false;
}

void FContentDrawer::ActivateItem(const FContentItem& Item, const FContext& Ctx)
{
	if (Item.bDirectory)
	{
		NavigateTo(Item.Path);
		return;
	}
	if (!Item.LoadedKind.empty())
	{
		// 仮想フォルダの項目: ディスク上のファイルならそのフォルダへ
		std::error_code ec;
		if (fs::is_regular_file(Item.Path, ec))
		{
			NavigateTo(ParentOf(Item.Path));
			m_SelectedPath = Item.Path;
		}
		return;
	}

	switch (Item.Type)
	{
	case EContentAssetType::ActorClass:
		if (AActor* actor = PlaceActorClassInLevel(Item.ClassName, Ctx))
			m_StatusText = "Placed '" + actor->GetActorLabel() + "' (" + Item.ClassName + ") in the level";
		else
			m_StatusText = "Could not spawn " + Item.ClassName;
		break;
	case EContentAssetType::Level:
		GameManager::GetInstance()->OpenLevel(Item.Path);
		m_StatusText = "Opening level " + Item.Path;
		break;
	case EContentAssetType::StaticMesh:
	case EContentAssetType::SkeletalMesh:
		if (AActor* actor = PlaceMeshInLevel(Item.Path, Item.Type, Ctx))
			m_StatusText = "Placed '" + actor->GetActorLabel() + "' in the level";
		else
			m_StatusText = "Could not load mesh " + Item.Path;
		break;
	default:
		OpenExternal(Item.Path);
		break;
	}
}

void FContentDrawer::DrawItemContextMenu(const FContentItem& Item, const FContext& Ctx)
{
	ImGui::TextDisabled("%s", Item.Name.c_str());
	ImGui::TextDisabled("%s", GetTypeName(Item.Type));
	ImGui::Separator();

	if (Item.Type == EContentAssetType::ActorClass)
	{
		if (ImGui::MenuItem("Place in Level"))
		{
			if (AActor* actor = PlaceActorClassInLevel(Item.ClassName, Ctx))
				m_StatusText = "Placed '" + actor->GetActorLabel() + "' (" + Item.ClassName + ") in the level";
			else
				m_StatusText = "Could not spawn " + Item.ClassName;
		}
		if (ImGui::MenuItem("Copy Class Name"))
		{
			ImGui::SetClipboardText(Item.ClassName.c_str());
		}
		ImGui::Separator();
		ImGui::TextDisabled("Drag into the viewport to place it under the cursor.");
		return;
	}

	if (Item.bDirectory)
	{
		if (ImGui::MenuItem("Open")) NavigateTo(Item.Path);
	}
	else if (Item.Type == EContentAssetType::Level)
	{
		if (ImGui::MenuItem("Open Level"))
		{
			GameManager::GetInstance()->OpenLevel(Item.Path);
			m_StatusText = "Opening level " + Item.Path;
		}
	}
	else if (IsMeshType(Item.Type))
	{
		const char* placeLabel = (Item.Type == EContentAssetType::SkeletalMesh) ? "Place in Level (ASkeletalMeshActor)" : "Place in Level (AStaticMeshActor)";
		if (ImGui::MenuItem(placeLabel))
		{
			if (AActor* actor = PlaceMeshInLevel(Item.Path, Item.Type, Ctx))
				m_StatusText = "Placed '" + actor->GetActorLabel() + "' in the level";
			else
				m_StatusText = "Could not load mesh " + Item.Path;
		}
		const bool canAssign = CanAssignMeshToActor(Item.Type, Ctx.SelectedActor);
		char assignLabel[256];
		if (canAssign)
			sprintf_s(assignLabel, "Assign to Selected Actor (%s)", Ctx.SelectedActor->GetActorLabel().c_str());
		else
			sprintf_s(assignLabel, "Assign to Selected Actor");
		if (ImGui::MenuItem(assignLabel, nullptr, false, canAssign))
		{
			if (AssignMeshToActor(Item.Path, Item.Type, Ctx.SelectedActor))
				m_StatusText = "Assigned " + Item.Name + " to '" + Ctx.SelectedActor->GetActorLabel() + "'";
			else
				m_StatusText = "Could not load mesh " + Item.Path;
		}
		if (ImGui::IsItemHovered() && !canAssign)
			ImGui::SetTooltip("Select an actor with a %s component in the Outliner first.",
				Item.Type == EContentAssetType::SkeletalMesh ? "USkeletalMeshComponent" : "UStaticMeshComponent");
	}

	if (!Item.bDirectory && Item.Type != EContentAssetType::Level && Item.LoadedKind.empty())
	{
		if (ImGui::MenuItem("Open (external)")) OpenExternal(Item.Path);
	}

	ImGui::Separator();
	std::error_code ec;
	if (ImGui::MenuItem("Show in Explorer", nullptr, false, Item.LoadedKind.empty() || fs::exists(Item.Path, ec)))
		ShowInExplorer(Item.Path);
	if (ImGui::MenuItem("Copy Path"))
	{
		ImGui::SetClipboardText(Item.Path.c_str());
		m_StatusText = "Copied " + Item.Path;
	}
	if (ImGui::MenuItem("Copy Absolute Path"))
	{
		ImGui::SetClipboardText(ToAbsolutePath(Item.Path).c_str());
	}
}

// 直前に出した項目 (Selectable) に対するダブルクリック / 右クリック / ドラッグの処理
void FContentDrawer::HandleItemInteraction(const FContentItem& Item, const FContext& Ctx, bool bActivated)
{
	if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0))
	{
		m_SelectedPath = Item.Path;
	}
	if (bActivated)
	{
		ActivateItem(Item, Ctx);
	}

	// ドラッグ元 (Details の Static Mesh / Skeletal Mesh 行、またはビューポート (HandleViewportDrop) が受け取る)
	if (!Item.bDirectory && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
	{
		ImGui::SetDragDropPayload(DragDropPayloadType, Item.Path.c_str(), Item.Path.size() + 1);
		ImGui::Text("%s  (%s)", Item.Name.c_str(), GetTypeName(Item.Type));
		if (Item.Type == EContentAssetType::ActorClass || IsMeshType(Item.Type))
			ImGui::TextDisabled("Drop in the viewport to place");
		ImGui::EndDragDropSource();
	}

	if (ImGui::BeginPopupContextItem("##ContentItemContext"))
	{
		m_SelectedPath = Item.Path;
		DrawItemContextMenu(Item, Ctx);
		ImGui::EndPopup();
	}

	if (ImGui::IsItemHovered() && !ImGui::IsPopupOpen("##ContentItemContext"))
	{
		if (Item.bDirectory)
			ImGui::SetTooltip("%s", Item.Path.c_str());
		else if (Item.Type == EContentAssetType::ActorClass)
			ImGui::SetTooltip("%s (C++ actor class, FActorClassRegistry)\nDouble-click = place in front of the camera, drag into the viewport = place under the cursor.", Item.ClassName.c_str());
		else if (!Item.LoadedKind.empty())
			ImGui::SetTooltip("%s\n%s (loaded in FAssetManager)", Item.Path.c_str(), Item.LoadedKind.c_str());
		else
			ImGui::SetTooltip("%s\n%s, %s%s", Item.Path.c_str(), GetTypeName(Item.Type), FormatSize(Item.Size).c_str(),
				Item.bLoaded ? "\nLoaded in FAssetManager" : "");
	}
}

// ------------------------------------------------------------
//  描画
// ------------------------------------------------------------
void FContentDrawer::Draw(bool* pOpen, const FContext& Ctx)
{
	ScanIfNeeded();

	// 初回は UE と同じく画面下部に横いっぱい。以降の位置 / サイズは imgui.ini
	const ImGuiIO& io = ImGui::GetIO();
	const float defaultHeight = (std::max)(240.0f, io.DisplaySize.y * 0.32f);
	ImGui::SetNextWindowPos(ImVec2(0.0f, io.DisplaySize.y - defaultHeight), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, defaultHeight), ImGuiCond_FirstUseEver);

	if (m_bRequestFocus)
	{
		ImGui::SetNextWindowFocus();
		m_bRequestFocus = false;
	}
	if (!ImGui::Begin("Content Drawer", pOpen, ImGuiWindowFlags_NoCollapse))
	{
		ImGui::End();
		return;
	}

	// UE の Content Drawer: フォーカスを失ったら閉じる (Auto-hide のとき。ポップアップ / ドラッグ中は除く)
	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	const bool anyPopup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
	if (m_bAutoHide && m_bWasFocused && !focused && !anyPopup && ImGui::GetDragDropPayload() == nullptr && pOpen)
	{
		*pOpen = false;
	}
	m_bWasFocused = focused || anyPopup;

	DrawToolbar(Ctx);
	ImGui::Separator();

	// ---- 左: フォルダツリー / スプリッタ / 右: アセット一覧 ----
	const float footerHeight = ImGui::GetFrameHeightWithSpacing();
	const float bodyHeight = (std::max)(ImGui::GetContentRegionAvail().y - footerHeight, 40.0f);

	ImGui::BeginChild("##ContentTree", ImVec2(m_TreeWidth, bodyHeight), true);
	{
		ImGuiTreeNodeFlags rootFlags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
		if (m_CurrentPath.empty()) rootFlags |= ImGuiTreeNodeFlags_Selected;
		const bool rootOpen = ImGui::TreeNodeEx("Content (repository root)", rootFlags);
		if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) NavigateTo("");
		if (rootOpen)
		{
			for (const FFolderNode& child : m_Root.Children)
				DrawFolderTree(child, 1);
			ImGui::TreePop();
		}

		ImGui::Separator();
		{
			ImGuiTreeNodeFlags actorFlags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen;
			if (m_CurrentPath == kActorsFolderPath) actorFlags |= ImGuiTreeNodeFlags_Selected;
			const ImVec2 pos = ImGui::GetCursorScreenPos();
			ImGui::TreeNodeEx("Actor Classes (C++)", actorFlags);
			ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(pos.x - 2.0f, pos.y + 2.0f), ImVec2(pos.x, pos.y + ImGui::GetTextLineHeight() - 2.0f), GetTypeColor(EContentAssetType::ActorClass));
			if (ImGui::IsItemClicked()) NavigateTo(kActorsFolderPath);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every actor class registered in FActorClassRegistry (UE: C++ Classes / Place Actors).\nDouble-click or drag into the viewport to place one.");
		}
		ImGuiTreeNodeFlags loadedFlags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		if (m_CurrentPath == kLoadedFolderPath) loadedFlags |= ImGuiTreeNodeFlags_Selected;
		ImGui::TreeNodeEx("Loaded Assets (FAssetManager)", loadedFlags);
		if (ImGui::IsItemClicked()) NavigateTo(kLoadedFolderPath);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Everything currently held by the FAssetManager caches\n(static meshes, textures, skeletal meshes, animations, procedural meshes).");
	}
	ImGui::EndChild();

	ImGui::SameLine();
	ImGui::InvisibleButton("##ContentSplitter", ImVec2(6.0f, bodyHeight));
	if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
	if (ImGui::IsItemActive())
	{
		m_TreeWidth = (std::max)(120.0f, (std::min)(m_TreeWidth + ImGui::GetIO().MouseDelta.x, ImGui::GetWindowWidth() * 0.6f));
	}
	{
		const ImVec2 mn = ImGui::GetItemRectMin();
		const ImVec2 mx = ImGui::GetItemRectMax();
		const float midX = (mn.x + mx.x) * 0.5f;
		ImGui::GetWindowDrawList()->AddLine(ImVec2(midX, mn.y), ImVec2(midX, mx.y),
			ImGui::GetColorU32(ImGui::IsItemActive() ? ImGuiCol_SeparatorActive : ImGui::IsItemHovered() ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator), 1.0f);
	}
	ImGui::SameLine();

	ImGui::BeginChild("##ContentAssets", ImVec2(0.0f, bodyHeight), true);
	DrawAssetView(Ctx);
	ImGui::EndChild();

	// ---- フッタ: 直前のアクション / ヒント ----
	if (!m_StatusText.empty())
	{
		ImGui::TextDisabled("%s", m_StatusText.c_str());
	}
	else
	{
		ImGui::TextDisabled("Double-click: folder = open, .level = open level, mesh = place in level, other = open externally.  Drag a mesh onto the Details panel to assign it.");
	}

	ImGui::End();
}

void FContentDrawer::DrawToolbar(const FContext& Ctx)
{
	(void)Ctx;

	// ---- 戻る / 進む / 上へ ----
	const bool canBack = m_HistoryIndex > 0;
	const bool canForward = m_HistoryIndex + 1 < (int)m_History.size();
	if (!canBack) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
	if (ImGui::Button("<") && canBack) { --m_HistoryIndex; NavigateTo(m_History[m_HistoryIndex], false); }
	if (!canBack) ImGui::PopStyleVar();
	ImGui::SameLine();
	if (!canForward) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
	if (ImGui::Button(">") && canForward) { ++m_HistoryIndex; NavigateTo(m_History[m_HistoryIndex], false); }
	if (!canForward) ImGui::PopStyleVar();
	ImGui::SameLine();
	const bool canUp = !m_CurrentPath.empty();
	if (!canUp) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
	if (ImGui::Button("^") && canUp)
	{
		NavigateTo((m_CurrentPath == kLoadedFolderPath || m_CurrentPath == kActorsFolderPath) ? std::string() : ParentOf(m_CurrentPath));
	}
	if (!canUp) ImGui::PopStyleVar();
	ImGui::SameLine();

	// ---- ブレッドクラム ----
	DrawBreadcrumbs();

	// ---- パス入力 (Enter で移動) ----
	{
		const float pathWidth = 300.0f;
		ImGui::SameLine((std::max)(ImGui::GetCursorPosX() + ImGui::GetStyle().ItemSpacing.x, ImGui::GetWindowWidth() - pathWidth - 90.0f));
		ImGui::PushItemWidth(pathWidth);
		if (!m_bPathEditFocus)
		{
			strncpy_s(m_PathEditBuffer, m_CurrentPath.c_str(), _TRUNCATE);
		}
		if (ImGui::InputTextWithHint("##Path", "Path (e.g. Asset/Model)", m_PathEditBuffer, sizeof(m_PathEditBuffer), ImGuiInputTextFlags_EnterReturnsTrue))
		{
			const std::string target = NormalizeSlashes(m_PathEditBuffer);
			if (FolderExists(target))
			{
				NavigateTo(target);
				m_StatusText.clear();
			}
			else
			{
				m_StatusText = "No such folder: " + target;
			}
		}
		m_bPathEditFocus = ImGui::IsItemActive();
		ImGui::PopItemWidth();
		ImGui::SameLine();
		if (ImGui::Button("Refresh")) InvalidateScan();
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rescan the disk now (also happens automatically every %.0f s).", kRescanIntervalSeconds);
	}

	// ---- 検索 / フィルタ / 表示 ----
	ImGui::PushItemWidth(260.0f);
	ImGui::InputTextWithHint("##Search", "Search Assets (name, recursive)", m_SearchBuffer, sizeof(m_SearchBuffer));
	ImGui::PopItemWidth();
	ImGui::SameLine();
	if (ImGui::Button("Filters"))
		ImGui::OpenPopup("##ContentFilters");
	if (ImGui::BeginPopup("##ContentFilters"))
	{
		ImGui::TextDisabled("Show types");
		ImGui::Separator();
		if (ImGui::SmallButton("All"))  for (bool& b : m_TypeFilter) b = true;
		ImGui::SameLine();
		if (ImGui::SmallButton("None")) for (bool& b : m_TypeFilter) b = false;
		for (int t = (int)EContentAssetType::Level; t < (int)EContentAssetType::Count; ++t)
		{
			ImGui::PushID(t);
			const ImU32 col = GetTypeColor((EContentAssetType)t);
			ImGui::ColorButton("##c", ImGui::ColorConvertU32ToFloat4(col), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(ImGui::GetFrameHeight() * 0.5f, ImGui::GetFrameHeight()));
			ImGui::SameLine();
			ImGui::Checkbox(GetTypeName((EContentAssetType)t), &m_TypeFilter[t]);
			ImGui::PopID();
		}
		ImGui::EndPopup();
	}
	{
		int active = 0;
		for (int t = (int)EContentAssetType::Level; t < (int)EContentAssetType::Count; ++t) active += m_TypeFilter[t] ? 1 : 0;
		if (active < (int)EContentAssetType::Count - 1)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("(%d/%d types)", active, (int)EContentAssetType::Count - 1);
		}
	}

	ImGui::SameLine();
	if (ImGui::RadioButton("Tiles", m_bTileView)) m_bTileView = true;
	ImGui::SameLine();
	if (ImGui::RadioButton("List", !m_bTileView)) m_bTileView = false;
	if (m_bTileView)
	{
		ImGui::SameLine();
		ImGui::PushItemWidth(120.0f);
		ImGui::SliderFloat("##TileSize", &m_TileSize, 64.0f, 192.0f, "Tile %.0f");
		ImGui::PopItemWidth();
	}
	ImGui::SameLine();
	ImGui::Checkbox("Auto-hide", &m_bAutoHide);
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Close the drawer when it loses focus (UE5 Content Drawer behaviour).\nOff = stays open like a docked Content Browser.");
}

void FContentDrawer::DrawBreadcrumbs()
{
	if (m_CurrentPath == kLoadedFolderPath || m_CurrentPath == kActorsFolderPath)
	{
		if (ImGui::SmallButton("Content")) NavigateTo("");
		ImGui::SameLine(); ImGui::TextDisabled(">"); ImGui::SameLine();
		ImGui::SmallButton(m_CurrentPath == kLoadedFolderPath ? "Loaded Assets" : "Actor Classes");
		return;
	}

	if (ImGui::SmallButton("Content")) NavigateTo("");
	size_t start = 0;
	while (!m_CurrentPath.empty() && start <= m_CurrentPath.size())
	{
		const size_t end = m_CurrentPath.find('/', start);
		const std::string part = m_CurrentPath.substr(start, end == std::string::npos ? std::string::npos : end - start);
		const std::string prefix = m_CurrentPath.substr(0, end == std::string::npos ? m_CurrentPath.size() : end);
		ImGui::SameLine(); ImGui::TextDisabled(">"); ImGui::SameLine();
		ImGui::PushID((int)start);
		if (ImGui::SmallButton(part.c_str())) NavigateTo(prefix);
		ImGui::PopID();
		if (end == std::string::npos) break;
		start = end + 1;
	}
}

void FContentDrawer::DrawFolderTree(const FFolderNode& Node, int Depth)
{
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (Node.Children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
	if (Node.Path == m_CurrentPath) flags |= ImGuiTreeNodeFlags_Selected;
	if (Depth <= 1) flags |= ImGuiTreeNodeFlags_DefaultOpen;

	// 現在のフォルダの祖先は開いておく
	if (!m_CurrentPath.empty() && m_CurrentPath.size() > Node.Path.size() &&
		m_CurrentPath.compare(0, Node.Path.size(), Node.Path) == 0 && m_CurrentPath[Node.Path.size()] == '/')
	{
		ImGui::SetNextItemOpen(true, ImGuiCond_Once);
	}

	// 色帯 (フォルダ色)
	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const bool open = ImGui::TreeNodeEx(Node.Path.c_str(), flags, "%s", Node.Name.c_str());
	ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(pos.x - 2.0f, pos.y + 2.0f), ImVec2(pos.x, pos.y + ImGui::GetTextLineHeight() - 2.0f), GetTypeColor(EContentAssetType::Folder));
	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
	{
		NavigateTo(Node.Path);
	}
	if (ImGui::BeginPopupContextItem())
	{
		FContentItem folder;
		folder.Path = Node.Path;
		folder.Name = Node.Name;
		folder.Type = EContentAssetType::Folder;
		folder.bDirectory = true;
		FContext dummy;
		DrawItemContextMenu(folder, dummy);
		ImGui::EndPopup();
	}
	if (open)
	{
		for (const FFolderNode& child : Node.Children)
			DrawFolderTree(child, Depth + 1);
		ImGui::TreePop();
	}
}

bool FContentDrawer::PassesFilter(const FContentItem& Item, bool bRecursive) const
{
	if (!Item.bDirectory && !m_TypeFilter[(int)Item.Type])
		return false;

	const std::string needle = ToLower(m_SearchBuffer);
	if (!needle.empty() && !ContainsCI(Item.Name, needle) && !(bRecursive && ContainsCI(Item.Path, needle)))
		return false;
	return true;
}

// 現在のフォルダに表示する項目 (検索中は現在のフォルダ以下を再帰)
void FContentDrawer::CollectVisibleItems(std::vector<const FContentItem*>& OutItems, std::vector<FContentItem>& Storage)
{
	const bool searching = m_SearchBuffer[0] != '\0';

	if (m_CurrentPath == kActorsFolderPath)
	{
		// 仮想フォルダ: FActorClassRegistry の登録順 (= Outliner の Add メニューの並び)
		const std::vector<std::string>& names = FActorClassRegistry::GetClassNames();
		Storage.reserve(names.size());
		for (const std::string& name : names)
		{
			FContentItem item;
			item.Path = std::string(kActorsPathPrefix) + name;
			item.Name = name;
			item.ClassName = name;
			item.Type = EContentAssetType::ActorClass;
			if (PassesFilter(item, false)) Storage.push_back(std::move(item));
		}
		for (const FContentItem& item : Storage) OutItems.push_back(&item);
		return;
	}

	if (m_CurrentPath == kLoadedFolderPath)
	{
		// 仮想フォルダ: FAssetManager のキャッシュ
		std::vector<FAssetManager::FLoadedAssetInfo> loaded;
		if (FAssetManager* am = FAssetManager::GetInstance())
			am->EnumerateLoadedAssets(loaded);
		Storage.reserve(loaded.size());
		for (const auto& l : loaded)
		{
			FContentItem item;
			item.Path = NormalizeSlashes(l.Key);
			item.Name = fs::path(item.Path).filename().string();
			if (item.Name.empty()) item.Name = item.Path;
			item.LoadedKind = l.Kind;
			item.bLoaded = l.bLoaded;
			if (l.Kind == "StaticMesh" || l.Kind == "ProceduralMesh") item.Type = EContentAssetType::StaticMesh;
			else if (l.Kind == "Texture")       item.Type = EContentAssetType::Texture;
			else if (l.Kind == "SkeletalMesh")  item.Type = EContentAssetType::SkeletalMesh;
			else if (l.Kind == "AnimSequence")  item.Type = EContentAssetType::Animation;
			else                                item.Type = EContentAssetType::Other;
			item.Size = 0;
			if (PassesFilter(item, true)) Storage.push_back(std::move(item));
		}
		std::sort(Storage.begin(), Storage.end(), [](const FContentItem& a, const FContentItem& b)
			{
				if (a.LoadedKind != b.LoadedKind) return a.LoadedKind < b.LoadedKind;
				return ToLower(a.Path) < ToLower(b.Path);
			});
		for (const FContentItem& item : Storage) OutItems.push_back(&item);
		return;
	}

	// サブフォルダ (検索中は出さない)
	if (!searching)
	{
		if (const FFolderNode* node = FindFolder(m_CurrentPath))
		{
			Storage.reserve(node->Children.size());
			for (const FFolderNode& child : node->Children)
			{
				FContentItem item;
				item.Path = child.Path;
				item.Name = child.Name;
				item.Type = EContentAssetType::Folder;
				item.bDirectory = true;
				Storage.push_back(std::move(item));
			}
			for (const FContentItem& item : Storage) OutItems.push_back(&item);
		}
	}

	// ファイル
	for (const FContentItem& item : m_Files)
	{
		if (m_CurrentPath.empty())
		{
			if (!searching) continue;	// ルート直下にファイルは出さない (ルート = ルートフォルダの一覧)
		}
		else
		{
			const bool inFolder = item.Path.size() > m_CurrentPath.size() &&
				item.Path.compare(0, m_CurrentPath.size(), m_CurrentPath) == 0 && item.Path[m_CurrentPath.size()] == '/';
			if (!inFolder) continue;
			if (!searching && ParentOf(item.Path) != m_CurrentPath) continue;
		}
		if (!PassesFilter(item, searching)) continue;
		OutItems.push_back(&item);
	}
}

void FContentDrawer::DrawAssetView(const FContext& Ctx)
{
	std::vector<FContentItem> storage;
	std::vector<const FContentItem*> items;
	CollectVisibleItems(items, storage);

	// ヘッダ行 (件数)
	int folders = 0, files = 0;
	for (const FContentItem* item : items) (item->bDirectory ? folders : files)++;
	if (m_CurrentPath == kLoadedFolderPath)
		ImGui::TextDisabled("%d loaded assets", files);
	else if (m_CurrentPath == kActorsFolderPath)
		ImGui::TextDisabled("%d actor classes (FActorClassRegistry)  -  double-click or drag into the viewport to place", files);
	else
		ImGui::TextDisabled("%s  -  %d folders, %d files%s", m_CurrentPath.empty() ? "Content" : m_CurrentPath.c_str(), folders, files,
			m_SearchBuffer[0] ? " (search, recursive)" : "");
	ImGui::Separator();

	if (items.empty())
	{
		ImGui::TextDisabled("%s", m_SearchBuffer[0] ? "No assets match the search / filters." : "This folder is empty.");
	}

	if (m_bTileView)
	{
		const float tile = m_TileSize;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float avail = ImGui::GetContentRegionAvail().x;
		const int   perRow = (std::max)(1, (int)((avail + spacing) / (tile + spacing)));
		int col = 0;
		for (const FContentItem* item : items)
		{
			ImGui::PushID(item->Path.c_str());
			DrawTile(*item, Ctx, tile);
			ImGui::PopID();
			if (++col % perRow != 0) ImGui::SameLine();
		}
		if (col % perRow != 0) ImGui::NewLine();
	}
	else
	{
		for (const FContentItem* item : items)
		{
			ImGui::PushID(item->Path.c_str());
			DrawListRow(*item, Ctx);
			ImGui::PopID();
		}
	}

	// 空き領域の右クリック: フォルダ操作
	if (m_CurrentPath != kLoadedFolderPath && m_CurrentPath != kActorsFolderPath && ImGui::BeginPopupContextWindow("##ContentAreaContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
	{
		ImGui::TextDisabled("%s", m_CurrentPath.empty() ? "Content" : m_CurrentPath.c_str());
		ImGui::Separator();
		if (ImGui::MenuItem("Show in Explorer")) ShowInExplorer(m_CurrentPath.empty() ? std::string(".") : m_CurrentPath);
		if (ImGui::MenuItem("Copy Path")) ImGui::SetClipboardText(m_CurrentPath.c_str());
		if (ImGui::MenuItem("Refresh")) InvalidateScan();
		ImGui::EndPopup();
	}
}

// UE のタイル: サムネイル枠 + 下端の種類色帯 + 名前。サムネイルの代わりに種類の短縮名を中央に出す
void FContentDrawer::DrawTile(const FContentItem& Item, const FContext& Ctx, float Size)
{
	const float labelHeight = ImGui::GetTextLineHeight() * 2.0f + 4.0f;
	const ImVec2 tileSize(Size, Size + labelHeight);
	const bool selected = (m_SelectedPath == Item.Path);

	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const bool activated = ImGui::Selectable("##tile", selected, ImGuiSelectableFlags_AllowDoubleClick, tileSize) && ImGui::IsMouseDoubleClicked(0);
	ImDrawList* dl = ImGui::GetWindowDrawList();

	// サムネイル枠
	const ImVec2 thumbMin(pos.x + 4.0f, pos.y + 4.0f);
	const ImVec2 thumbMax(pos.x + Size - 4.0f, pos.y + Size - 4.0f);
	const ImU32 typeColor = GetTypeColor(Item.Type);
	dl->AddRectFilled(thumbMin, thumbMax, IM_COL32(45, 45, 48, 255), 4.0f);
	// 種類色の帯 (下端)
	dl->AddRectFilled(ImVec2(thumbMin.x, thumbMax.y - 5.0f), thumbMax, typeColor, 4.0f, ImDrawCornerFlags_Bot);
	dl->AddRect(thumbMin, thumbMax, selected ? ImGui::GetColorU32(ImGuiCol_HeaderActive) : IM_COL32(80, 80, 85, 255), 4.0f);

	// 中央の短縮名 (+ 拡張子)
	{
		const char* abbr = GetTypeAbbreviation(Item.Type);
		const ImVec2 textSize = ImGui::CalcTextSize(abbr);
		const float scale = (std::min)(2.0f, (Size - 16.0f) / (std::max)(textSize.x, 1.0f));
		const float fontSize = ImGui::GetFontSize() * (std::max)(1.0f, scale * 0.8f);
		const ImVec2 big = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, abbr);
		dl->AddText(ImGui::GetFont(), fontSize,
			ImVec2((thumbMin.x + thumbMax.x - big.x) * 0.5f, (thumbMin.y + thumbMax.y - big.y) * 0.5f - 6.0f),
			(typeColor & 0x00FFFFFF) | 0xCC000000, abbr);

		if (!Item.bDirectory && Item.Type != EContentAssetType::ActorClass)
		{
			const std::string ext = ToLower(fs::path(Item.Name).extension().string());
			const ImVec2 extSize = ImGui::CalcTextSize(ext.c_str());
			dl->AddText(ImVec2((thumbMin.x + thumbMax.x - extSize.x) * 0.5f, thumbMax.y - 8.0f - extSize.y), IM_COL32(200, 200, 200, 200), ext.c_str());
		}
	}
	// ロード済みマーク (右上の点)
	if (Item.bLoaded)
	{
		dl->AddCircleFilled(ImVec2(thumbMax.x - 8.0f, thumbMin.y + 8.0f), 4.0f, IM_COL32(120, 255, 120, 255));
	}

	// 名前 (2 行までで省略)
	{
		const char* name = Item.Name.c_str();
		const float wrapWidth = Size - 8.0f;
		ImVec2 textPos(pos.x + 4.0f, pos.y + Size + 2.0f);
		ImVec4 clip(pos.x, pos.y + Size, pos.x + Size, pos.y + Size + labelHeight);
		dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), textPos, ImGui::GetColorU32(ImGuiCol_Text), name, nullptr, wrapWidth, &clip);
	}

	HandleItemInteraction(Item, Ctx, activated);
}

// ------------------------------------------------------------
//  ビューポートへのドロップ (UE: Content Browser からビューポートへドラッグして配置)
//  ImGui には「ウィンドウの外」のドロップ先が無いので、ルートでペイロードを覗き、
//  どのウィンドウにもホバーしていない状態でマウスが離れたらそこに置く
// ------------------------------------------------------------
void FContentDrawer::HandleViewportDrop(const FContext& Ctx)
{
	const ImGuiPayload* payload = ImGui::GetDragDropPayload();
	if (payload == nullptr || !payload->IsDataType(DragDropPayloadType) || payload->Data == nullptr)
		return;

	ImGuiContext& g = *ImGui::GetCurrentContext();
	const bool overViewport = (g.HoveredWindow == nullptr);
	if (!overViewport)
		return;

	const std::string path(static_cast<const char*>(payload->Data));
	std::string className;
	EContentAssetType type;
	if (path.compare(0, strlen(kActorsPathPrefix), kActorsPathPrefix) == 0)
	{
		className = path.substr(strlen(kActorsPathPrefix));
		type = EContentAssetType::ActorClass;
	}
	else
	{
		type = ClassifyPath(path);
	}
	const bool placeable = (type == EContentAssetType::ActorClass) || IsMeshType(type);

	const ImGuiIO& io = ImGui::GetIO();
	XMFLOAT3 location;
	const bool haveLocation = ComputeViewportDropLocation(Ctx.World, io.MousePos.x, io.MousePos.y, io.DisplaySize.x, io.DisplaySize.y, location);

	// カーソル脇のヒント (ドラッグ中)
	{
		ImDrawList* dl = ImGui::GetForegroundDrawList();
		const ImVec2 m = io.MousePos;
		const ImU32 col = placeable ? GetTypeColor(type) : IM_COL32(200, 80, 80, 255);
		dl->AddCircle(m, 10.0f, col, 16, 2.0f);
		dl->AddLine(ImVec2(m.x - 14.0f, m.y), ImVec2(m.x + 14.0f, m.y), col, 1.0f);
		dl->AddLine(ImVec2(m.x, m.y - 14.0f), ImVec2(m.x, m.y + 14.0f), col, 1.0f);

		char hint[512];
		const std::string name = className.empty() ? fs::path(path).filename().string() : className;
		if (!placeable)
			sprintf_s(hint, "%s cannot be placed in the level", name.c_str());
		else if (haveLocation)
			sprintf_s(hint, "Place %s at (%.1f, %.1f, %.1f)", name.c_str(), location.x, location.y, location.z);
		else
			sprintf_s(hint, "Place %s (no camera: class default location)", name.c_str());
		const ImVec2 textPos(m.x + 18.0f, m.y + 12.0f);
		const ImVec2 size = ImGui::CalcTextSize(hint);
		dl->AddRectFilled(ImVec2(textPos.x - 4.0f, textPos.y - 2.0f), ImVec2(textPos.x + size.x + 4.0f, textPos.y + size.y + 2.0f), IM_COL32(20, 20, 20, 200), 3.0f);
		dl->AddText(textPos, IM_COL32(255, 255, 255, 255), hint);
	}

	// 放した: スポーン
	if (placeable && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
	{
		const XMFLOAT3* loc = haveLocation ? &location : nullptr;
		AActor* actor = (type == EContentAssetType::ActorClass)
			? PlaceActorClassInLevel(className, Ctx, loc)
			: PlaceMeshInLevel(path, type, Ctx, loc);
		if (actor)
			m_StatusText = "Placed '" + actor->GetActorLabel() + "' in the level (viewport drop)";
		else
			m_StatusText = "Could not place " + path;
	}
}

void FContentDrawer::DrawListRow(const FContentItem& Item, const FContext& Ctx)
{
	const bool selected = (m_SelectedPath == Item.Path);
	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const float lineH = ImGui::GetTextLineHeight();
	const float avail = ImGui::GetContentRegionAvail().x;

	char label[640];
	sprintf_s(label, "     %s", Item.Name.c_str());
	const bool activated = ImGui::Selectable(label, selected, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(0);

	ImDrawList* dl = ImGui::GetWindowDrawList();
	// 左端の色帯
	dl->AddRectFilled(ImVec2(pos.x + 2.0f, pos.y + 1.0f), ImVec2(pos.x + 8.0f, pos.y + lineH - 1.0f), GetTypeColor(Item.Type), 2.0f);
	if (Item.bLoaded)
		dl->AddCircleFilled(ImVec2(pos.x + 14.0f, pos.y + lineH * 0.5f), 3.0f, IM_COL32(120, 255, 120, 255));

	// 右側: 種類 / サイズ (固定幅の列)
	const char* typeName = Item.LoadedKind.empty() ? GetTypeName(Item.Type) : Item.LoadedKind.c_str();
	const std::string sizeText = (Item.bDirectory || !Item.LoadedKind.empty()) ? std::string() : FormatSize(Item.Size);
	const float sizeCol = 90.0f;
	const float typeCol = 130.0f;
	if (avail > 320.0f)
	{
		dl->AddText(ImVec2(pos.x + avail - sizeCol - typeCol, pos.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), typeName);
		const ImVec2 sz = ImGui::CalcTextSize(sizeText.c_str());
		dl->AddText(ImVec2(pos.x + avail - sz.x - 4.0f, pos.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), sizeText.c_str());
	}

	HandleItemInteraction(Item, Ctx, activated);
}
