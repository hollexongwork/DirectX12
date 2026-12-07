#pragma once
#include <string>
#include <vector>

class UWorld;
class AActor;
class ConfigFile;

// ============================================================
//  ULevel
//  UE5 の ULevel (UWorld::PersistentLevel) + .umap に相当。
//  「今開いているレベル」の名前 / 種別 / 保存先を持つ。アクターの所有は
//  従来どおり UWorld (ULevel は一覧を複製しない)。
//
//  1 つのレベル "X" =
//    - (任意) C++ の SpawnLevel_X (Levels.h / FLevelRegistry): アクターの登録と順序
//    - (任意) Saved/Levels/X.level                            : 各アクターの値 (Details で編集して Save)
//  両方あれば C++ がスポーン → .level の [Actor.N] を添字 + クラス名一致で重ねる。
//  .level に C++ より多い [Actor.N] があれば (エディタで Add した分) Class= からスポーンする。
//  C++ が無い名前は「ファイルだけのレベル」で、全アクターを Class= からスポーンする。
//
//  ファイル形式 (ConfigFile = INI):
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

	std::string Name;				// 表示名 (コードレベル名 / ファイル名の拡張子抜き)
	std::string FilePath;			// 保存先 (常に持つ。既定は Saved/Levels/<Name>.level)
	bool        bCodeLevel = false;	// アクターの構成が C++ (FLevelRegistry) 由来

	bool IsCodeLevel() const { return bCodeLevel; }
	bool IsFileBacked() const { return !FilePath.empty(); }
	bool HasFile() const;			// FilePath が実在する

	// "C++ + .level" / "C++" / ".level" (タイトルバー / メニューバー / Open Level ダイアログ)
	const char* GetKindLabel() const;

	// ---- パスユーティリティ ----
	static std::string DefaultPathForName(const std::string& LevelName);	// Saved/Levels/<Name>.level
	static std::string NameFromPath(const std::string& Path);				// 拡張子抜きのファイル名
	static bool        LooksLikePath(const std::string& NameOrPath);		// 区切り / 拡張子を含む
	// Saved/Levels/*.level を名前順で列挙する (拡張子抜きの名前とパス)
	static void EnumerateLevelFiles(std::vector<std::pair<std::string, std::string>>& OutNameAndPath);

	// ---- 保存 (FEditorFileUtils::SaveLevel) ----
	// ワールドの全アクター (PendingKill を除く) をスポーン順に [Actor.N] へ書き出す。
	// 未登録クラス (FActorClassRegistry) のアクターはデバッグ出力に警告を出すが書き出す
	bool SaveToFile(const UWorld& World, const std::string& Path) const;

	// ---- 読み込み: ファイルだけのレベル ----
	// ファイルを解析できなければ false (ワールドは不変)。成功時は全アクターを即時破棄し、
	// [Actor.N] の Class= からスポーンして値を適用する (未登録クラスは読み飛ばしてログ)。
	// OutName にファイルの Name= (無ければ拡張子抜きのファイル名) を返す
	static bool LoadIntoWorld(UWorld& World, const std::string& Path, std::string* OutName = nullptr);

	// ---- 読み込み: コードレベルへ値を重ねる ----
	// 既存アクターへ [Actor.N] を添字 + クラス名一致で適用する (不一致は "[Level] ... (skipped)" でログ)。
	// ワールドのアクター数を超える [Actor.N] は Class= からスポーンして適用する (エディタで追加した分)。
	// ファイルが無ければ false (ワールドは不変 = クラス既定値のまま)
	static bool ApplyFileToWorld(UWorld& World, const std::string& Path);

private:
	static bool ReadHeader(const ConfigFile& Ini, const std::string& Path, int& OutNumActors, std::string& OutName);
	static AActor* SpawnFromSection(UWorld& World, const ConfigFile& Ini, const std::string& Section);
	static void Log(const std::string& Text);
};
