#pragma once
#include "ContentDrawer.h"
#include <unordered_map>
#include <string>
#include <vector>


class ImGuiManager
{
public:
	// ---- レイアウト設定 (SettingsManager が [ImGui] セクションへ永続化) ----
	// メニューバー / 各ウィンドウの表示状態と Outliner のスプリッタ比率。
	// 起動時に SettingsManager::Initialize が INI から復元し、終了時に
	// 現在値を保存する。Reset to Default > Debug Windows でコード初期値へ戻る。
	// ウィンドウ位置 / サイズは ImGui 本体の imgui.ini が担当するので対象外。
	struct FLayoutSettings
	{
		// ENG キーボードの "-" キー (VK_OEM_MINUS) で表示/非表示をトグルする。
		// バー非表示中でも各ウィンドウの表示状態 (bShow*) は保持される。
		bool  bShowMainMenuBar = true;

		// Edit     : シーン編集用パネル (Outliner + Details を 1 ウィンドウに統合)
		// Settings : Lumen / Anti-Aliasing
		// Debug    : レンダラのデバッグ表示 (G-Buffer / Light Grid / Culling。Show/Hide All は Lumen / Anti-Aliasing も含む)
		bool  bShowOutliner = true;
		bool  bShowGBuffer = true;
		bool  bShowLightGrid = true;
		bool  bShowLumen = true;
		bool  bShowAntiAliasing = false;
		bool  bShowCulling = true;

		// Window   : Content Drawer (Ctrl+Space でトグル。UE5 の Content Drawer 相当)
		bool  bShowContentDrawer = false;

		// ウィンドウ内容領域に対する Outliner ペインの高さ比 (0..1)
		float OutlinerSplitRatio = 0.35f;
	};

private:
	class FSceneRenderer* m_SceneRenderer = nullptr;

	class UWorld* m_World = nullptr;
	class ColorGradingLUTBaker* m_LUTBaker = nullptr;
	class AutoExposure* m_AutoExposure = nullptr;
	class SettingsManager* m_Settings = nullptr;

	// ---- Outliner / Details 選択状態 ----
	class AActor* m_SelectedActor = nullptr;
	class UActorComponent* m_SelectedComponent = nullptr;
	char                   m_LabelBuffer[128] = {};

	// ---- メインメニューバー / ウィンドウ表示フラグ / スプリッタ比率 ----
	FLayoutSettings m_Layout;

	// ---- File メニュー (レベル) の状態 ----
	// メニュー / ショートカットはダイアログを開く要求を立てるだけで、ポップアップは Draw の
	// ルートで開く (メニュー内の OpenPopup は ID スタックの都合で届かない)。
	// レベルの入れ替えは GameManager::OpenLevel / NewLevel に要求を積むだけ (次フレームの先頭で実行)
	bool m_bRequestOpenLevelDialog = false;
	bool m_bRequestSaveAsDialog = false;
	char m_SaveAsNameBuffer[128] = {};
	int  m_OpenLevelSelection = -1;

	// ---- Content Drawer (UE5 の Content Browser / Content Drawer 相当。ContentDrawer.h) ----
	// アセット (ディスクのファイル + FAssetManager のキャッシュ) の一覧 / 検索と、.level を開く /
	// メッシュを配置する / 選択アクターのメッシュを差し替える操作。Ctrl+Space / Window メニューで開閉
	FContentDrawer m_ContentDrawer;

	void UpdateMenuBarToggle();
	void UpdateLevelShortcuts();			// Ctrl+N / Ctrl+O / Ctrl+S / Ctrl+Shift+S / Ctrl+Space (Content Drawer)
	void MainMenuBar();
	void FileMenu();						// New / Open / Code Levels / Save / Save As
	void LevelDialogs();					// "Open Level" / "Save Level As" のモーダル
	void EditMenu();
	void WindowMenu();						// Content Drawer / 各パネルの表示切替 (UE の Window メニュー)
	void SettingsMenu();
	void DebugMenu();

	void ContentDrawerWindow();				// Content Drawer 本体 (m_ContentDrawer.Draw)
	void ToggleContentDrawer();				// Ctrl+Space / メニュー: 開くときはスキャンし直してフォーカスを移す
	FContentDrawer::FContext MakeContentDrawerContext();
	// Details の "Static Mesh" / "Skeletal Mesh" 行: 現在のアセット + 一覧 (Content Drawer のスキャン結果) から選択 +
	// Content Drawer からのドロップ先。新しく選ばれた / ドロップされたパスを返す (無ければ空)
	std::string DrawMeshAssetRow(const char* Label, const std::string& CurrentPath, EContentAssetType Type);

	void BufferWindow();
	void LightGridWindow();
	void LumenWindow();
	void AntiAliasingWindow();           // Settings > Anti-Aliasing
	void CullingWindow();

	// ---- Anti-Aliasing ウィンドウの状態 ----
	// Screen Percentage / History Screen Percentage はローカルコピーを編集し、
	// ドラッグ終了 (IsItemDeactivatedAfterEdit) で確定する (1 回のドラッグで再確保 1 回)
	float  m_EditScreenPercentage = 100.0f;
	bool   m_bEditingScreenPercentage = false;
	float  m_EditHistoryScreenPercentage = 100.0f;
	bool   m_bEditingHistoryScreenPercentage = false;
	// VRAM 使用量 (QueryVideoMemoryInfo) は 1 秒に 1 回だけ問い合わせる
	double m_LastVRAMQueryTime = -1.0;
	unsigned long long m_LastVRAMUsage = 0;
	// ---- Outliner / Details 統合ウィンドウ ----
	// 上段 = Outliner (アクター一覧)、下段 = Details (選択アクターのプロパティ)。
	// 中央のスプリッタをドラッグして上下の比率を変更できる (m_Layout.OutlinerSplitRatio)。
	void OutlinerWindow();               // 統合ウィンドウ本体 (Begin/End + 2 ペイン + スプリッタ)
	void DrawOutlinerSection();          // 上段: アクター一覧 (ウィンドウを開かない)
	void DrawDetailsSection();           // 下段: 選択アクターの Details (ウィンドウを開かない)

	// ---- Outliner / Details ヘルパ ----
	void SelectActor(class AActor* Actor);
	void ValidateSelection();
	void DrawAddActorPopup();					// Outliner "Add" : FActorClassRegistry のクラス一覧からスポーン
	void DeleteActor(class AActor* Actor);		// Outliner / Details "Delete" : UWorld::DestroyActor + レベルをダーティに

	// ---- Outliner のツリー (UE の World Outliner: フォルダ + アクターのアタッチ階層) ----
	// フォルダ = AActor::FolderPath ('/' 区切り) + UWorld の空フォルダ。アタッチされたアクターは親アクターの子として出す
	// (フォルダに関わらず)。行のドラッグ & ドロップ: アクター→アクター = AttachToActor (ワールド変換維持)、
	// アクター→フォルダ = デタッチしてフォルダへ、フォルダ→フォルダ = フォルダの移動、下の空き領域 = ルートへ。
	// フィルタ入力中は従来どおりの平らな一覧
	struct FOutlinerFolderNode;
	void DrawOutlinerTree();
	void DrawOutlinerFolderNode(const FOutlinerFolderNode& Node);
	void DrawOutlinerActorNode(class AActor* Actor, const std::vector<class AActor*>* Children,
		const std::unordered_map<class AActor*, std::vector<class AActor*>>& ChildMap);
	void DrawOutlinerActorContextMenu(class AActor* Actor);
	void DrawOutlinerFolderContextMenu(const std::string& FolderPath);
	void DrawMoveToFolderMenu(class AActor* Actor);		// "Move to Folder" サブメニュー (Root / 既存フォルダ / New Folder)
	bool AcceptOutlinerDropOnActor(class AActor* Target);	// 直前の項目へのドロップ (アクター)。何か受けたら true
	bool AcceptOutlinerDropOnFolder(const std::string& FolderPath);	// 直前の項目へのドロップ (フォルダ / "" = ルート)
	void OutlinerDialogs();									// "Rename Folder" のモーダル (Draw のルートから)
	void RequestRenameFolder(const std::string& FolderPath);
	void CreateFolder(const std::string& Parent);			// NewFolder(N) を作って選択し、改名ダイアログを開く
	void MarkLevelDirty();

	std::string m_SelectedFolder;							// Outliner で選択中のフォルダ (アクター選択と排他)
	bool        m_bRequestRenameFolderDialog = false;
	std::string m_RenameFolderTarget;
	char        m_FolderNameBuffer[128] = {};
	static const char* OutlinerActorPayload;				// "OUTLINER_ACTOR"  : AActor* (sizeof(AActor*))
	static const char* OutlinerFolderPayload;				// "OUTLINER_FOLDER" : フォルダパス (NUL 終端)
	void DrawComponentTree(class AActor* Actor);
	void DrawComponentTreeNode(class USceneComponent* Component);

	// ---- Details セクション描画 ----
	void DrawTransformSection(class USceneComponent* Component);
	void DrawPrimitiveSection(class UPrimitiveComponent* Component);
	void DrawCameraSection(class UCameraComponent* Component);
	void DrawStaticMeshSection(class UStaticMeshComponent* Component);
	// Skeletal Mesh (USkeletalMeshComponent): マテリアルスロット + Animation (単一ノード再生の操作)
	void DrawSkeletalMeshSection(class USkeletalMeshComponent* Component);
	void DrawFieldQuadSection(class UFieldQuadComponent* Component);
	void DrawPolygon2DSection(class UPolygon2DComponent* Component);
	void DrawPostProcessVolumeSection(class APostProcessVolume* Volume);
	void DrawViewportControlsSection(class ACameraActor* Camera);

	// ライト共通プロパティ (Details の "Light" セクション)
	void DrawLightComponentSection(class ULightComponent* Light);

	// Exponential Height Fog (UExponentialHeightFogComponent の全プロパティ +
	// Volumetric Fog + レンダラ設定)
	void DrawExponentialHeightFogSection(class UExponentialHeightFogComponent* Component);
	void DrawHeterogeneousVolumeSection(class UHeterogeneousVolumeComponent* Component);
	void DrawExponentialHeightFogActorSection(class AExponentialHeightFog* Fog);

	// Procedural Tree (ATree の FProceduralTreeParams。編集確定で再生成を予約)
	void DrawProceduralTreeSection(class ATree* Tree);

	// Procedural Terrain (ATerrain の FProceduralTerrainParams。編集確定で再生成を予約)
	void DrawProceduralTerrainSection(class ATerrain* Terrain);

	// ASea (FSeaParams。編集で再生成を予約。見た目はマテリアルスロット 0)
	void DrawSeaSection(class ASea* Sea);

	// AManny: プレイヤー入力 (WASD) の有効 / 無効、回転速度、Idle / Run の状態とルートモーション速度
	void DrawMannySection(class AManny* Manny);
	void DrawCampfireSection(class ACampfire* Campfire);

	// マテリアル 1 スロット分のエディタ。変更があれば true を返す
	// (呼び出し側で MarkRenderStateDirty すること)。
	bool DrawMaterialEditor(class Material& Mat);

public:
	void Start();
	void Draw();

	// レベル入れ替えの直前 (GameManager::PerformLevelTransition): 選択を捨てる
	void ClearSelection() { SelectActor(nullptr); }

	// レイアウト設定 (SettingsManager の永続化 / Reset 用)
	FLayoutSettings& GetLayoutSettings() { return m_Layout; }
	const FLayoutSettings& GetLayoutSettings() const { return m_Layout; }

	// Content Drawer (レベル保存後の再スキャン要求など)
	FContentDrawer& GetContentDrawer() { return m_ContentDrawer; }
	class AActor* GetSelectedActor() const { return m_SelectedActor; }

};
