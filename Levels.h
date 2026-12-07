#pragma once
#include <string>
#include <vector>

class UWorld;

// ============================================================
//  FLevelRegistry
//  C++ で定義するレベル (アクターの登録と順序) の一覧。
//  1 レベル = 1 cpp (<Name>Level.cpp の void SpawnLevel_<Name>(UWorld&))。
//  各アクターの値は同名の Saved/Levels/<Name>.level が持つ (ULevel)。
//
//  登録順 = File > Code Levels / Open Level ダイアログの並び。
//  先頭 = 起動時の既定 (INI の [Level] StartupLevel / -level= が無いとき)。
//
//  新しいレベルを足すとき:
//    1. <Name>Level.cpp に void SpawnLevel_<Name>(UWorld&) を書く
//    2. このヘッダに宣言を 1 行足す
//    3. RegisterEngineLevels() (Levels.cpp) に Register を 1 行足す
//  GameManager はアクターの一覧を持たない。
// ============================================================

class FLevelRegistry
{
public:
	using SpawnFunc = void (*)(UWorld&);

	static void Register(const std::string& Name, SpawnFunc Func);
	static bool IsRegistered(const std::string& Name);

	// 登録済みなら World へスポーンして true (ワールドは空にしない。呼び出し側で DestroyAllActorsImmediate)
	static bool Spawn(UWorld& World, const std::string& Name);

	static const std::vector<std::string>& GetLevelNames();

	// 先頭に登録したレベル名 (無ければ空文字)
	static std::string GetDefaultLevelName();

private:
	struct Entry
	{
		std::string Name;
		SpawnFunc   Func;
	};
	static std::vector<Entry>& Entries();
	static std::vector<std::string>& Names();
};

// ---- 各レベル (1 レベル = 1 cpp) ----
void SpawnLevel_Picnic(UWorld& World);	// PicnicLevel.cpp : ピクニックテーブルのフルシーン (-taatest の添字前提)
void SpawnLevel_Basic(UWorld& World);	// BasicLevel.cpp  : 空 / 地面 / 太陽 / 高さフォグだけの最小シーン (雛形)

// エンジンのレベルを登録する (GameManager のコンストラクタから 1 回)
void RegisterEngineLevels();
