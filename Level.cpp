#include "Main.h"
#include "Level.h"
#include "World.h"
#include "ConfigFile.h"
#include "SettingsManager.h"
#include "ActorClassRegistry.h"

#include <filesystem>
#include <algorithm>

const char* ULevel::DefaultDirectory = "Saved/Levels";
const char* ULevel::FileExtension = ".level";

// ------------------------------------------------------------
//  種別 / パス
// ------------------------------------------------------------
bool ULevel::HasFile() const
{
	if (FilePath.empty()) return false;
	std::error_code ec;
	return std::filesystem::is_regular_file(FilePath, ec);
}

const char* ULevel::GetKindLabel() const
{
	if (bCodeLevel)
		return HasFile() ? "C++ + .level" : "C++";
	return ".level";
}

std::string ULevel::DefaultPathForName(const std::string& LevelName)
{
	return std::string(DefaultDirectory) + "/" + LevelName + FileExtension;
}

std::string ULevel::NameFromPath(const std::string& Path)
{
	return std::filesystem::path(Path).stem().string();
}

bool ULevel::LooksLikePath(const std::string& NameOrPath)
{
	return NameOrPath.find('/') != std::string::npos ||
		NameOrPath.find('\\') != std::string::npos ||
		NameOrPath.find('.') != std::string::npos;
}

void ULevel::EnumerateLevelFiles(std::vector<std::pair<std::string, std::string>>& OutNameAndPath)
{
	std::error_code ec;
	if (!std::filesystem::is_directory(DefaultDirectory, ec))
		return;

	for (const auto& entry : std::filesystem::directory_iterator(DefaultDirectory, ec))
	{
		if (!entry.is_regular_file(ec)) continue;
		if (entry.path().extension().string() != FileExtension) continue;
		OutNameAndPath.emplace_back(entry.path().stem().string(), entry.path().generic_string());
	}
	std::sort(OutNameAndPath.begin(), OutNameAndPath.end());
}

void ULevel::Log(const std::string& Text)
{
	OutputDebugStringA(("[Level] " + Text + "\n").c_str());
}

// ------------------------------------------------------------
//  保存
// ------------------------------------------------------------
bool ULevel::SaveToFile(const UWorld& World, const std::string& Path) const
{
	ConfigFile ini;
	ini.SetInt("Level", "FormatVersion", FormatVersion);
	ini.SetString("Level", "Name", Name);

	int index = 0;
	for (const auto& actor : World.GetActors())
	{
		if (actor->IsPendingKill())
			continue;

		const std::string className = UWorld::GetClassDisplayName(actor.get());
		if (!FActorClassRegistry::IsRegistered(className))
		{
			Log("warning: class " + className + " (" + actor->GetActorLabel() +
				") is not registered in RegisterEngineActorClasses; it will be skipped when the level is loaded from file");
		}

		char section[32];
		sprintf_s(section, "Actor.%d", index++);
		SettingsManager::WriteActorSection(ini, section, actor.get());
	}
	ini.SetInt("Level", "NumActors", index);

	std::error_code ec;
	const std::filesystem::path parent = std::filesystem::path(Path).parent_path();
	if (!parent.empty())
	{
		std::filesystem::create_directories(parent, ec);
	}

	const bool ok = ini.Save(Path);
	Log((ok ? "saved " : "failed to save ") + Path + " (" + std::to_string(index) + " actors)");
	return ok;
}

// ------------------------------------------------------------
//  読み込み
// ------------------------------------------------------------
bool ULevel::ReadHeader(const ConfigFile& Ini, const std::string& Path, int& OutNumActors, std::string& OutName)
{
	if (!Ini.HasSection("Level"))
	{
		Log("not a level file (no [Level] section): " + Path);
		return false;
	}

	int version = 0;
	Ini.GetInt("Level", "FormatVersion", version);
	if (version <= 0 || version > FormatVersion)
	{
		Log("unsupported FormatVersion " + std::to_string(version) + ": " + Path);
		return false;
	}

	OutNumActors = 0;
	Ini.GetInt("Level", "NumActors", OutNumActors);
	if (OutNumActors < 0) OutNumActors = 0;

	OutName = NameFromPath(Path);
	Ini.GetString("Level", "Name", OutName);
	if (OutName.empty()) OutName = NameFromPath(Path);
	return true;
}

AActor* ULevel::SpawnFromSection(UWorld& World, const ConfigFile& Ini, const std::string& Section)
{
	std::string className;
	if (!Ini.GetString(Section, "Class", className) || className.empty())
	{
		Log("[" + Section + "] has no Class= (skipped)");
		return nullptr;
	}

	AActor* actor = World.SpawnActorByClassName(className);
	if (actor == nullptr)
	{
		Log("[" + Section + "] Class=" + className + " is not registered (skipped)");
		return nullptr;
	}

	SettingsManager::ReadActorSection(Ini, Section, actor);
	return actor;
}

bool ULevel::LoadIntoWorld(UWorld& World, const std::string& Path, std::string* OutName)
{
	ConfigFile ini;
	if (!ini.Load(Path))
	{
		Log("cannot open " + Path);
		return false;
	}

	int numActors = 0;
	std::string name;
	if (!ReadHeader(ini, Path, numActors, name))
		return false;

	// 解析に成功してから入れ替える (失敗時にワールドを壊さない)
	World.DestroyAllActorsImmediate();

	int spawned = 0;
	for (int i = 0; i < numActors; ++i)
	{
		char section[32];
		sprintf_s(section, "Actor.%d", i);
		if (!ini.HasSection(section))
		{
			Log(std::string("[") + section + "] is missing (skipped)");
			continue;
		}
		if (SpawnFromSection(World, ini, section) != nullptr)
			++spawned;
	}

	Log("loaded " + Path + " (" + std::to_string(spawned) + " / " + std::to_string(numActors) + " actors)");
	if (OutName) *OutName = name;
	return true;
}

bool ULevel::ApplyFileToWorld(UWorld& World, const std::string& Path)
{
	ConfigFile ini;
	if (!ini.Load(Path))
		return false;

	int numActors = 0;
	std::string name;
	if (!ReadHeader(ini, Path, numActors, name))
		return false;

	const int worldCount = (int)World.GetActors().size();
	if (numActors != worldCount)
	{
		Log("actor count mismatch: " + Path + " has " + std::to_string(numActors) +
			", C++ level spawned " + std::to_string(worldCount) +
			(numActors > worldCount ? " (extra file actors will be spawned from Class=)" : " (extra C++ actors keep class defaults)"));
	}

	// ---- 既存アクターへ添字 + クラス名一致で重ねる ----
	int applied = 0;
	for (int i = 0; i < worldCount; ++i)
	{
		char section[32];
		sprintf_s(section, "Actor.%d", i);
		if (!ini.HasSection(section))
			continue;

		AActor* actor = World.GetActors()[(size_t)i].get();
		if (!SettingsManager::ReadActorSection(ini, section, actor))
		{
			std::string savedClass;
			ini.GetString(section, "Class", savedClass);
			Log(std::string("[") + section + "] Class=" + savedClass + " does not match C++ actor " +
				UWorld::GetClassDisplayName(actor) + " (skipped)");
			continue;
		}
		++applied;
	}

	// ---- C++ に無い分 (エディタで追加して保存したアクター) を Class= からスポーン ----
	int spawned = 0;
	for (int i = worldCount; i < numActors; ++i)
	{
		char section[32];
		sprintf_s(section, "Actor.%d", i);
		if (!ini.HasSection(section))
			continue;
		if (SpawnFromSection(World, ini, section) != nullptr)
			++spawned;
	}

	Log("applied " + Path + " (" + std::to_string(applied) + " matched, " + std::to_string(spawned) + " spawned from file)");
	return true;
}
