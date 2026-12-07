#pragma once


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

	void UpdateMenuBarToggle();
	void UpdateLevelShortcuts();			// Ctrl+N / Ctrl+O / Ctrl+S / Ctrl+Shift+S
	void MainMenuBar();
	void FileMenu();						// New / Open / Code Levels / Save / Save As
	void LevelDialogs();					// "Open Level" / "Save Level As" のモーダル
	void EditMenu();
	void SettingsMenu();
	void DebugMenu();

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

};
