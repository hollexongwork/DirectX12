#pragma once
#include <string>
#include <vector>

class UWorld;
class AActor;
class ConfigFile;

// ============================================================
//  ULevel
//  UE5 の ULevel (UWorld::PersistentLevel) + .umap に相当。
//  「今開いているレベル」の名前と保存先を持つ。アクターの所有は
//  従来どおり UWorld (ULevel は一覧を複製しない)。
//
//  レベル = Saved/Levels/<Name>.level (ConfigFile = INI 形式のテキスト) だけ。
//  アクターの構成 (何をどの順で置くか) も各アクターの値も全部このファイルが持ち、
//  開くときは [Actor.N] の Class= から FActorClassRegistry 経由でスポーンして
//  値を適用する。C++ 側にシーンの一覧は無い (Outliner の Add / Delete で編集して Save)。
//
//  ファイル形式:
//    [Level]
//    FormatVersion=1
//    Name=Picnic
//    NumActors=19
//
//    [Actor.0]
//    Class=APostProcessVolume
//    Label=PostProcessVolume
//    ... (EngineSettings.ini の [Actor.N] と同じキー群。SettingsManager::WriteActorSection / ReadActorSection)
// ============================================================

class ULevel
{
public:
	static constexpr int   FormatVersion = 1;
	static const char*     DefaultDirectory;	// "Saved/Levels"
	static const char*     FileExtension;		// ".level"
	static const char*     DefaultLevelName;	// "Picnic"   : 起動時の既定 (-level / INI の StartupLevel が無いとき)
	static const char*     TemplateLevelName;	// "Basic"    : File > New Level の雛形 (無ければ空のレベル)
	static const char*     UntitledLevelName;	// "Untitled" : New Level の名前

	std::string Name;		// 表示名 (ファイル名の拡張子抜き)
	std::string FilePath;	// 保存先 (常に持つ。既定は Saved/Levels/<Name>.level)

	bool HasFile() const;	// FilePath が実在する

	// ---- パスユーティリティ ----
	static std::string DefaultPathForName(const std::string& LevelName);	// Saved/Levels/<Name>.level
	static std::string NameFromPath(const std::string& Path);				// 拡張子抜きのファイル名
	static bool        LooksLikePath(const std::string& NameOrPath);		// 区切り / 拡張子を含む
	// 名前 (Saved/Levels/<Name>.level) またはパスを保存先のパスに正規化する
	static std::string ResolvePath(const std::string& NameOrPath);
	// Saved/Levels/*.level を名前順で列挙する (拡張子抜きの名前とパス)
	static void EnumerateLevelFiles(std::vector<std::pair<std::string, std::string>>& OutNameAndPath);

	// ---- 保存 (FEditorFileUtils::SaveLevel) ----
	// ワールドの全アクター (PendingKill を除く) をスポーン順に [Actor.N] へ書き出す。
	// 未登録クラス (FActorClassRegistry) のアクターはデバッグ出力に警告を出すが書き出す
	bool SaveToFile(const UWorld& World, const std::string& Path) const;

	// ---- 読み込み ----
	// ファイルを解析できなければ false (ワールドは不変)。成功時は全アクターを即時破棄し、
	// [Actor.N] の Class= からスポーンして値を適用する (未登録クラスは読み飛ばしてログ)。
	// OutName にファイルの Name= (無ければ拡張子抜きのファイル名) を返す
	static bool LoadIntoWorld(UWorld& World, const std::string& Path, std::string* OutName = nullptr);

private:
	static bool ReadHeader(const ConfigFile& Ini, const std::string& Path, int& OutNumActors, std::string& OutName);
	static AActor* SpawnFromSection(UWorld& World, const ConfigFile& Ini, const std::string& Section);
	static void Log(const std::string& Text);
};
