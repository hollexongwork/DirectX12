#pragma once
#include <vector>
#include <memory>
#include <string>
#include <set>
#include <type_traits>
#include <functional>
#include "Actor.h"
#include "Scene.h"
#include "SceneView.h"

// ============================================================
//  UWorld
//  UWorld に相当。アクターの生成 (SpawnActor)・破棄・
//  Tick ディスパッチと FScene の所有を担う。
//
//  Outliner / SettingsManager 対応:
//    - SpawnActor が型名から一意な既定ラベルを割り当てる
//      (例: "PointLight", "PointLight2")
//    - GetActors() で全アクターをスポーン順に列挙できる
//    - CleanTypeName / GetClassDisplayName は typeid 名から
//      "class " 等の装飾を除いた表示名を返す
// ============================================================

class UWorld
{
private:
	// 注意: m_Scene は m_Actors より先に宣言すること。
	// (メンバ破棄は宣言の逆順なので、アクター破棄時の
	//  Scene からの登録解除が安全に行える)
	FScene m_Scene;

	std::vector<std::unique_ptr<AActor>> m_Actors;
	std::vector<AActor*>                 m_PendingKillActors;

	bool m_HasBegunPlay = false;

	// 型名から一意な既定ラベルを割り当てる (SpawnActor から呼ばれる)
	void AssignDefaultLabel(AActor* Actor);

	// アクターを即時に破棄する内部処理 (EndPlay 配送 + コンポーネント登録解除 + 通知)
	void FinalizeDestroy(std::unique_ptr<AActor>& Actor);

public:
	UWorld() = default;
	~UWorld();

	// ---- アクターの生成 / 破棄の通知 (SettingsManager が Reset 用スナップショットの追従に使う) ----
	// OnActorSpawned  : SpawnActor の末尾 (コンポーネント登録 / BeginPlay の後)
	// OnActorDestroyed: 実際に破棄される直前 (Tick の PendingKill 処理 / DestroyAllActorsImmediate)
	std::function<void(AActor*)> OnActorSpawned;
	std::function<void(AActor*)> OnActorDestroyed;

	// ---- スポーン (UWorld::SpawnActor) ----
	template <class T, class... Args>
	T* SpawnActor(Args&&... args)
	{
		static_assert(std::is_base_of<AActor, T>::value, "T must derive from AActor");

		auto actor = std::make_unique<T>(std::forward<Args>(args)...);
		T* ptr = actor.get();
		m_Actors.push_back(std::move(actor));

		ptr->SetWorld(this);
		AssignDefaultLabel(ptr);
		ptr->RegisterAllComponents();

		if (m_HasBegunPlay)
		{
			ptr->DispatchBeginPlay();
		}

		if (OnActorSpawned)
		{
			OnActorSpawned(ptr);
		}

		return ptr;
	}

	// ---- クラス名からスポーン (UClass* 版の SpawnActor 相当) ----
	// FActorClassRegistry に登録されたクラス名 ("ACat" 等)。未登録なら nullptr。
	// .level の [Actor.N] Class= からの復元と Outliner の Add Actor が使う
	AActor* SpawnActorByClassName(const std::string& ClassName);

	// ---- 検索 (UGameplayStatics::GetActorOfClass 相当) ----
	template <class T>
	T* GetActorOfClass() const
	{
		for (const auto& actor : m_Actors)
		{
			if (auto* casted = dynamic_cast<T*>(actor.get()))
			{
				return casted;
			}
		}
		return nullptr;
	}

	// ---- 一括検索 (UGameplayStatics::GetAllActorsOfClass 相当) ----
	// SettingsManager::ResetAllLights などが基底型 (ALight 等) で全件列挙する
	template <class T>
	void GetActorsOfClass(std::vector<T*>& OutActors) const
	{
		for (const auto& actor : m_Actors)
		{
			if (auto* casted = dynamic_cast<T*>(actor.get()))
			{
				OutActors.push_back(casted);
			}
		}
	}

	// ---- 全アクター列挙 (Outliner / SettingsManager 用) ----
	// スポーン順を保持する。
	const std::vector<std::unique_ptr<AActor>>& GetActors() const { return m_Actors; }

	// 指定アクターがこのワールドに登録されているか (選択の生存確認用)
	bool ContainsActor(const AActor* Actor) const;

	// ---- 型名ユーティリティ ----
	// typeid(...).name() から "class " / "struct " / 先頭の長さ数字 /
	// ネームスペースを除いた表示名を返す (例: "class APointLight" -> "APointLight")。
	static std::string CleanTypeName(const char* RawName);
	static std::string GetClassDisplayName(const AActor* Actor);
	static std::string GetClassDisplayName(const UActorComponent* Component);

	// ---- ライフサイクル ----
	void BeginPlay();
	void Tick(float DeltaTime);

	void DestroyActor(AActor* Actor);

	// ---- 全アクターの即時破棄 (UWorld::CleanupWorld 相当。レベルの入れ替え用) ----
	// 描画中のフレームの途中では呼ばないこと (GameManager::PerformLevelTransition が
	// RenderManager::WaitGPU の後、Update の先頭で呼ぶ)。BeginPlay 済みの状態は維持される
	// (以降の SpawnActor は即 BeginPlay される)
	void DestroyAllActorsImmediate();

	// アクター数 (PendingKill を含む。[Actor.N] の添字空間)
	int GetNumActors() const { return (int)m_Actors.size(); }

	// ---- Outliner フォルダ (UE の World Outliner フォルダ / AActor::FolderPath) ----
	// アクターが入っていない空のフォルダもここで覚える (アクターの FolderPath に現れるフォルダは暗黙に存在する)。
	// パスは '/' 区切り、前後の '/' と空セグメントは NormalizeFolderPath で落とす。.level の [Level] Folders= に保存
	static std::string NormalizeFolderPath(const std::string& Path);
	static std::string GetFolderParent(const std::string& Path);		// "A/B" -> "A"、"A" -> ""
	static std::string GetFolderLeafName(const std::string& Path);	// "A/B" -> "B"
	const std::set<std::string>& GetFolders() const { return m_Folders; }
	bool AddFolder(const std::string& Path);							// 既存 / 空なら false
	// 全フォルダ (明示 + アクターの FolderPath の祖先を含む) をソート済みで返す
	void CollectAllFolders(std::set<std::string>& Out) const;
	// フォルダの移動 / 改名: From とその下のフォルダ / アクターを To (新しいパス) へ付け替える。To が From の子孫なら false
	bool MoveFolder(const std::string& From, const std::string& To);
	// フォルダの削除: 中のアクター / サブフォルダは親フォルダへ移す (アクターは消さない)
	void DeleteFolder(const std::string& Path);
	// 重複しない新しいフォルダ名 (Parent 直下に "NewFolder", "NewFolder1", ...) を作って返す
	std::string CreateUniqueFolder(const std::string& Parent);

	// 変更されたレンダーステート / トランスフォームをプロキシへ反映する。
	// 毎フレーム、Tick の後・描画の前に呼ぶこと。
	// (UWorld::SendAllEndOfFrameUpdates)
	void SendAllEndOfFrameUpdates();

	// ---- FSceneView 構築 (ゲーム側フェーズ) ----
	// アクティブカメラと APostProcessVolume をフレームに 1 回だけ
	// 値スナップショットする。カメラ不在時は bValid = false のまま
	// 返し、レンダラはビュー定数 / CSM の更新をスキップする。
	// GameManager::Draw が毎フレーム呼び、レンダラのパス列へ渡す。
	// bCameraCut (ワールド要求 / カメラのカットラッチ消費 / アクティブカメラ変更) と
	// CameraId も埋め、ワールド要求をクリアする (そのため非 const)。
	FSceneView CalcSceneView(float AspectRatio);

	// ---- カメラカット要求 (ImGui "Camera Cut Now" / テストドライバ) ----
	// 次の CalcSceneView で FSceneView::bCameraCut を立てる (1 回で消費)
	void RequestCameraCut() { m_bCameraCutRequested = true; }

	FScene* GetScene() { return &m_Scene; }

private:
	std::set<std::string> m_Folders;		// 明示的に作られた Outliner フォルダ

	bool m_bCameraCutRequested = false;
	const UCameraComponent* m_LastViewCamera = nullptr;	// 前回 CalcSceneView のアクティブカメラ (変更 = カット)
};
