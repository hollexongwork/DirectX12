#pragma once
#include <string>
#include <vector>
#include "World.h"

// ============================================================
//  FActorClassRegistry
//  UClass + FindObject<UClass> + SpawnActor(UClass*) に相当。
//  クラス名 ("ACat" 等 = UWorld::GetClassDisplayName と同じ表記) から
//  アクターをスポーンできるよう、エンジンのアクタークラスを明示登録する。
//
//    - .level の [Actor.N] Class= からの復元 (ULevel::LoadIntoWorld)
//    - Outliner の "Add Actor" メニュー (登録順 = メニューの並び)
//
//  新しいアクタークラスを作ったら RegisterEngineActorClasses() に
//  RegisterClass<T>() を 1 行足すこと (忘れると、そのクラスを含む .level は
//  読み込み時にそのアクターだけ読み飛ばし、保存時にデバッグ出力へ警告が出る)。
// ============================================================

class FActorClassRegistry
{
public:
	using SpawnFunc = AActor* (*)(UWorld&);

	// 登録 (同名の再登録は上書き。順序は最初の登録位置を保つ)
	static void RegisterClass(const std::string& ClassName, SpawnFunc Func);

	template <class T>
	static void RegisterClass()
	{
		static_assert(std::is_base_of<AActor, T>::value, "T must derive from AActor");
		RegisterClass(UWorld::CleanTypeName(typeid(T).name()),
			[](UWorld& World) -> AActor* { return World.SpawnActor<T>(); });
	}

	// クラス名からスポーン。未登録なら nullptr (呼び出し側でログする)
	static AActor* Spawn(UWorld& World, const std::string& ClassName);

	static bool IsRegistered(const std::string& ClassName);

	// 登録順のクラス名一覧 (Add Actor メニュー用)
	static const std::vector<std::string>& GetClassNames();

private:
	struct Entry
	{
		std::string Name;
		SpawnFunc   Func;
	};
	static std::vector<Entry>& Entries();
	static std::vector<std::string>& Names();
};

// エンジンの全アクタークラスを登録する (GameManager のコンストラクタから 1 回)
void RegisterEngineActorClasses();
