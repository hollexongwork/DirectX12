#include "Main.h"
#include <unordered_map>
#include "Level.h"
#include "World.h"
#include "ConfigFile.h"
#include "SettingsManager.h"
#include "ActorClassRegistry.h"

#include <filesystem>
#include <algorithm>

const char* ULevel::DefaultDirectory = "Saved/Levels";
const char* ULevel::FileExtension = ".level";
const char* ULevel::DefaultLevelName = "Picnic";
const char* ULevel::TemplateLevelName = "Basic";
const char* ULevel::UntitledLevelName = "Untitled";

// ------------------------------------------------------------
//  パス
// ------------------------------------------------------------
bool ULevel::HasFile() const
{
	if (FilePath.empty()) return false;
	std::error_code ec;
	return std::filesystem::is_regular_file(FilePath, ec);
}

std::string ULevel::ResolvePath(const std::string& NameOrPath)
{
	if (NameOrPath.empty()) return std::string();
	return LooksLikePath(NameOrPath) ? NameOrPath : DefaultPathForName(NameOrPath);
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

	// Outliner フォルダ (空のフォルダも残す。アクターの Folder= に現れるものは暗黙に復元される)
	{
		std::string folders;
		for (const std::string& folder : World.GetFolders())
		{
			if (!folders.empty()) folders += ';';
			folders += folder;
		}
		if (!folders.empty()) ini.SetString("Level", "Folders", folders);
	}

	// 保存される添字 (AttachParent= の参照先)。PendingKill は飛ばすので m_Actors の添字とは一致しない
	std::unordered_map<const AActor*, int> savedIndex;
	{
		int i = 0;
		for (const auto& actor : World.GetActors())
		{
			if (!actor->IsPendingKill()) savedIndex[actor.get()] = i++;
		}
	}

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

		// Outliner フォルダ / アクター同士のアタッチ (Root の相対変換は WriteActorSection が親基準の値で書いている)
		if (!actor->GetFolderPath().empty())
		{
			ini.SetString(section, "Folder", actor->GetFolderPath());
		}
		if (const AActor* parent = actor->GetAttachParentActor())
		{
			auto it = savedIndex.find(parent);
			if (it != savedIndex.end())
			{
				ini.SetInt(section, "AttachParent", it->second);
			}
		}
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

	std::string folder;
	if (Ini.GetString(Section, "Folder", folder))
	{
		actor->SetFolderPath(UWorld::NormalizeFolderPath(folder));
	}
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

	// 空の Outliner フォルダ
	{
		std::string folders;
		if (ini.GetString("Level", "Folders", folders))
		{
			size_t start = 0;
			while (start <= folders.size())
			{
				const size_t end = folders.find(';', start);
				World.AddFolder(folders.substr(start, end == std::string::npos ? std::string::npos : end - start));
				if (end == std::string::npos) break;
				start = end + 1;
			}
		}
	}

	int spawned = 0;
	std::vector<AActor*> spawnedActors(numActors, nullptr);
	for (int i = 0; i < numActors; ++i)
	{
		char section[32];
		sprintf_s(section, "Actor.%d", i);
		if (!ini.HasSection(section))
		{
			Log(std::string("[") + section + "] is missing (skipped)");
			continue;
		}
		spawnedActors[i] = SpawnFromSection(World, ini, section);
		if (spawnedActors[i] != nullptr)
			++spawned;
	}

	// アクター同士のアタッチ (全員スポーンしてから。相対変換はセクションの値のまま = 親基準)
	for (int i = 0; i < numActors; ++i)
	{
		if (spawnedActors[i] == nullptr) continue;
		char section[32];
		sprintf_s(section, "Actor.%d", i);
		int parentIndex = -1;
		if (!ini.GetInt(section, "AttachParent", parentIndex)) continue;
		if (parentIndex < 0 || parentIndex >= numActors || spawnedActors[parentIndex] == nullptr || parentIndex == i)
		{
			Log(std::string("[") + section + "] AttachParent=" + std::to_string(parentIndex) + " is invalid (left detached)");
			continue;
		}
		if (!spawnedActors[i]->AttachToActor(spawnedActors[parentIndex], false))
		{
			Log(std::string("[") + section + "] could not attach to [Actor." + std::to_string(parentIndex) + "]");
		}
	}

	Log("loaded " + Path + " (" + std::to_string(spawned) + " / " + std::to_string(numActors) + " actors)");
	if (OutName) *OutName = name;
	return true;
}
