#pragma once

#include "RenderManager.h"
#include "AssetManager.h"
#include "SceneRenderer.h"
#include "Time.h"
#include "InputManager.h"
#include "World.h"
#include "Level.h"

#include "ImGuiManager.h"
#include "SettingsManager.h"
#include "TemporalAATestDriver.h"

// ============================================================
//  GameManager
//  UEngine + UGameInstance に相当する薄いエンジン層。
//  各サブシステム (RHI / SceneRenderer / Time / Input / ImGui) と
//  UWorld を所有する。
//  Phase 2: 描画のオーケストレーションは FSceneRenderer
//  (FDeferredShadingSceneRenderer 相当) に移管。RenderManager は
//  RHI 層 (デバイス / ヒープ / PSO / バインド API) に純化した。
//
//  レベル (ULevel):
//    GameManager はアクターの一覧を持たない。シーンの構成は FLevelRegistry の
//    コードレベル (<Name>Level.cpp) と Saved/Levels/<Name>.level が持つ。
//    - 起動: -level=<名前|path> → INI の [Level] StartupLevel → 既定のコードレベル (登録順の先頭)
//    - 実行時の遷移 (UGameplayStatics::OpenLevel 相当): OpenLevel / NewLevel は要求を積むだけで、
//      次の Update の先頭 (WaitGPU 後) に PerformLevelTransition が全アクターを入れ替える。
//      ImGui の描画中 (フレームの途中) にはアクターを入れ替えない
//    - 保存: SaveLevel (Ctrl+S) = 現在の保存先へ / SaveLevelAs = 名前を変えて Saved/Levels/<Name>.level へ
//    - アクターの登録 / 削除: UWorld::SpawnActor / SpawnActorByClassName / DestroyActor をそのまま使う
//      (Outliner の Add Actor / Delete)。構成が変わると MarkLevelDirty でタイトルに "*" が付く
// ============================================================

class GameManager
{
private:
	static GameManager* m_Instance;

	struct SelfInitializer
	{
		SelfInitializer(GameManager* self)
		{
			GameManager::m_Instance = self;
		}
	} m_SelfInit;

	HWND m_hWnd = nullptr;

	// RHI 層 (FD3D12DynamicRHI 相当)。SceneRenderer より先に構築される。
	RenderManager m_RenderManager;

	// アセットキャッシュ (UStaticMesh / UTexture2D 共有に相当)。
	// RenderManager の直後に宣言すること (破棄は宣言の逆順なので、
	// キャッシュ内アセットの GPU リソースが RenderManager の
	// 遅延削除キューへ安全に回る)。
	FAssetManager m_AssetManager;

	// フレームオーケストレータ (FDeferredShadingSceneRenderer 相当)。
	FSceneRenderer m_SceneRenderer;

	Time m_Time;
	InputManager m_InputManager;
	ImGuiManager m_ImGuiManager;

	// UWorld アクターと FScene を所有する。
	UWorld m_World;

	// ImGui パラメータの永続化 (Saved/Config/EngineSettings.ini)。
	// 起動時に読み込み・終了時に自動保存する。
	SettingsManager m_SettingsManager;

	// TAA 検証用テストドライバ (-taatest)。コマンドラインはコンストラクタで解析する。
	// -taatest 無しの通常起動では何もしない。
	FTemporalAATestDriver m_TestDriver;

	// ---- レベル ----
	ULevel      m_CurrentLevel;				// 開いているレベル (名前 / 種別 / 保存先)
	bool        m_bLevelDirty = false;		// アクターの構成 (Add / Delete) が保存後に変わった

	enum class EPendingLevelOp { None, Open, New };
	EPendingLevelOp m_PendingLevelOp = EPendingLevelOp::None;
	std::string     m_PendingLevelTarget;	// Open の対象 (名前 or パス)

	int m_FrameCount = 0;					// Update の回数 (1 始まり。-levelframe 用)

	// ---- 内部ヘルパ ----
	// 名前 / パスを ULevel (種別 + 保存先) に解決する。開けない (未登録でファイルも無い) なら false
	bool ResolveLevel(const std::string& NameOrPath, ULevel& OutLevel) const;
	// ワールドを空にして Level の内容を組む (コード: SpawnLevel + ApplyFileToWorld / ファイル: LoadIntoWorld)。
	// 失敗時は false (ワールドは空のまま)
	bool BuildLevel(const ULevel& Level);
	// 要求されたレベルへ入れ替える (Update の先頭)
	void PerformLevelTransition();
	void UpdateWindowTitle();

public:
	static GameManager* GetInstance() { return m_Instance; }

	// CmdLine = wWinMain の lpCmdLine (テストドライバが解析する)
	GameManager(HWND hWnd, const wchar_t* CmdLine);
	~GameManager();

	UWorld* GetWorld() { return &m_World; }
	InputManager* GetInputManager() { return &m_InputManager; }
	FAssetManager* GetAssetManager() { return &m_AssetManager; }
	FSceneRenderer* GetSceneRenderer() { return &m_SceneRenderer; }
	SettingsManager* GetSettingsManager() { return &m_SettingsManager; }

	void Begin();
	void Update();
	void Draw();

	// ---- レベル操作 (ImGui の File メニュー / テストドライバ) ----
	const ULevel& GetCurrentLevel() const { return m_CurrentLevel; }
	bool IsLevelDirty() const { return m_bLevelDirty; }
	void MarkLevelDirty();						// Add / Delete したときに Outliner が呼ぶ

	// 開く要求 (次の Update の先頭で実行)。コードレベル名 / .level のパス
	void OpenLevel(const std::string& NameOrPath);
	// 新規レベル (雛形 "Basic" の構成、名前 "Untitled" のファイルだけのレベル) を開く要求
	void NewLevel();
	// 現在の保存先へ保存 (Ctrl+S)。false = 書けなかった
	bool SaveLevel();
	// 名前を変えて Saved/Levels/<Name>.level へ保存し、以後その名前のレベルになる (Ctrl+Shift+S)
	bool SaveLevelAs(const std::string& LevelName);

	// テストドライバの終了要求 (最終フレーム後 / コマンドライン不正)。メインループが参照する
	bool ShouldExit() const { return m_TestDriver.ShouldExit(); }
	// wWinMain の戻り値 (0 = 成功, 1 = 自己テスト失敗, 2 = コマンドライン不正, 3 = BMP 書き出し失敗)
	int GetExitCode() const { return m_TestDriver.GetExitCode(); }
};
