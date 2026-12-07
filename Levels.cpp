#include "Main.h"
#include "Levels.h"
#include "World.h"

// ============================================================
//  FLevelRegistry
// ============================================================

std::vector<FLevelRegistry::Entry>& FLevelRegistry::Entries()
{
	static std::vector<Entry> entries;
	return entries;
}

std::vector<std::string>& FLevelRegistry::Names()
{
	static std::vector<std::string> names;
	return names;
}

void FLevelRegistry::Register(const std::string& Name, SpawnFunc Func)
{
	for (Entry& e : Entries())
	{
		if (e.Name == Name)
		{
			e.Func = Func;
			return;
		}
	}
	Entries().push_back({ Name, Func });
	Names().push_back(Name);
}

bool FLevelRegistry::IsRegistered(const std::string& Name)
{
	for (const Entry& e : Entries())
	{
		if (e.Name == Name)
			return true;
	}
	return false;
}

bool FLevelRegistry::Spawn(UWorld& World, const std::string& Name)
{
	for (const Entry& e : Entries())
	{
		if (e.Name == Name)
		{
			if (e.Func) e.Func(World);
			return true;
		}
	}
	return false;
}

const std::vector<std::string>& FLevelRegistry::GetLevelNames()
{
	return Names();
}

std::string FLevelRegistry::GetDefaultLevelName()
{
	return Names().empty() ? std::string() : Names().front();
}

// ============================================================
//  エンジンのレベル一覧 (登録順 = メニューの並び、先頭 = 起動時の既定)
// ============================================================
void RegisterEngineLevels()
{
	FLevelRegistry::Register("Picnic", &SpawnLevel_Picnic);
	FLevelRegistry::Register("Basic", &SpawnLevel_Basic);
}
