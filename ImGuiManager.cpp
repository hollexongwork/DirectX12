#include "Main.h"
#include "RenderManager.h"
#include "ImGUI/imgui.h"
#include "ImGuiManager.h"
#include "GameManager.h"
#include "Camera.h"
#include "CameraComponent.h"
#include "Polygon2D.h"
#include "Field.h"
#include "StaticMeshComponent.h"
#include "SkeletalMeshComponent.h"
#include "AssetManager.h"
#include "PostProcessVolume.h"
#include "SceneRenderer.h"
#include "ShadowRendering.h"
#include "LightGridInjection.h"
#include "LumenScene.h"
#include "ColorGradingLUTBaker.h"
#include "AutoExposure.h"
#include "World.h"
#include "LightComponent.h"
#include "DirectionalLightComponent.h"
#include "PointLightComponent.h"
#include "SpotLightComponent.h"
#include "RectLightComponent.h"
#include "ExponentialHeightFog.h"
#include "ExponentialHeightFogComponent.h"
#include "Tree.h"
#include "Terrain.h"
#include "Sea.h"
#include "Manny.h"
#include "Campfire.h"
#include "FogRendering.h"
#include "HeterogeneousVolumeComponent.h"
#include "HeterogeneousVolumes.h"
#include "VolumetricFog.h"
#include "SettingsManager.h"
#include "Level.h"
#include "ActorClassRegistry.h"
#include "Input.h"
#include "ScreenPercentage.h"
#include "AntiAliasingSettings.h"
#include "PostProcessUpscale.h"
#include "TemporalAA.h"

#include <filesystem>
#include <cctype>
#include <set>
#include <unordered_map>

using namespace ImGui;

// ---- 大文字小文字を無視した部分一致 (Outliner フィルタ用) ----
static bool ContainsCaseInsensitive(const std::string& Haystack, const char* Needle)
{
	if (Needle == nullptr || Needle[0] == '\0')
		return true;

	std::string h = Haystack;
	std::string n = Needle;
	for (auto& c : h) c = (char)tolower((unsigned char)c);
	for (auto& c : n) c = (char)tolower((unsigned char)c);

	return h.find(n) != std::string::npos;
}

// 既定選択は Root。Root が無ければ先頭の所有コンポーネント。
static UActorComponent* GetDefaultSelectedComponent(AActor* Actor)
{
	if (UActorComponent* root = Actor->GetRootComponent())
		return root;
	const auto& components = Actor->GetComponents();
	return components.empty() ? nullptr : components.front().get();
}

void ImGuiManager::Start()
{
	m_SceneRenderer = GameManager::GetInstance()->GetSceneRenderer();

	m_World = GameManager::GetInstance()->GetWorld();
	m_LUTBaker = m_SceneRenderer->GetColorGradingLUTBaker();
	m_AutoExposure = m_SceneRenderer->GetAutoExposure();
	m_Settings = GameManager::GetInstance()->GetSettingsManager();
}


void ImGuiManager::Draw()
{
	// "-" キーによるメニューバーのトグル (ImGui NewFrame 後・ウィンドウ構築前)
	UpdateMenuBarToggle();
	UpdateLevelShortcuts();

	if (m_Layout.bShowMainMenuBar)
	{
		MainMenuBar();
	}

	// File メニュー / ショートカットが要求したダイアログ (ルートで開く)
	LevelDialogs();
	OutlinerDialogs();		// Outliner の "Rename Folder"

	// ---- Edit ----
	if (m_Layout.bShowOutliner)  OutlinerWindow();   // Outliner (上) + Details (下)

	// ---- Window ----
	if (m_Layout.bShowContentDrawer) ContentDrawerWindow();   // Content Drawer (Ctrl+Space)
	// Content Drawer からビューポートへのドロップ (全ウィンドウの後。どのウィンドウにもホバーしていなければ配置)
	m_ContentDrawer.HandleViewportDrop(MakeContentDrawerContext());

	// ---- Debug ----
	if (m_Layout.bShowGBuffer)   BufferWindow();
	if (m_Layout.bShowLightGrid) LightGridWindow();
	if (m_Layout.bShowLumen)     LumenWindow();      // 表示切替は Settings メニュー
	if (m_Layout.bShowAntiAliasing) AntiAliasingWindow(); // 表示切替は Settings メニュー
	if (m_Layout.bShowCulling)   CullingWindow();
}


// ============================================================
//  メインメニューバー
// ============================================================

// ENG キーボードの "-" キー (VK_OEM_MINUS) でメニューバーの表示/非表示をトグル。
// ImGui のテキスト入力 (Outliner のフィルタ等) にフォーカスがある間は
// "-" の打鍵を入力として優先し、トグルしない。
void ImGuiManager::UpdateMenuBarToggle()
{
	if (ImGui::GetIO().WantTextInput)
		return;

	if (Input::GetKeyTrigger(VK_OEM_MINUS))
	{
		m_Layout.bShowMainMenuBar = !m_Layout.bShowMainMenuBar;
	}
}

// Ctrl+N / Ctrl+O / Ctrl+S / Ctrl+Shift+S (テキスト入力中は無効) / Ctrl+Space (Content Drawer。テキスト入力中も有効)
void ImGuiManager::UpdateLevelShortcuts()
{
	if (!Input::GetKeyPress(VK_CONTROL))
		return;

	// Ctrl+Space: Content Drawer のトグル (UE5 と同じ)。Ctrl 押下中の文字は ImGui の InputText が無視するので
	// 検索ボックスにフォーカスがあっても閉じられる
	if (Input::GetKeyTrigger(VK_SPACE))
	{
		ToggleContentDrawer();
	}

	if (ImGui::GetIO().WantTextInput)
		return;

	GameManager* gm = GameManager::GetInstance();
	const bool shift = Input::GetKeyPress(VK_SHIFT);

	if (Input::GetKeyTrigger('N'))       gm->NewLevel();
	if (Input::GetKeyTrigger('O'))       m_bRequestOpenLevelDialog = true;
	if (Input::GetKeyTrigger('S'))
	{
		if (shift) m_bRequestSaveAsDialog = true;
		else       gm->SaveLevel();
	}
}

void ImGuiManager::MainMenuBar()
{
	if (!ImGui::BeginMainMenuBar())
		return;

	if (ImGui::BeginMenu("File"))
	{
		FileMenu();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Edit"))
	{
		EditMenu();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Window"))
	{
		WindowMenu();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Settings"))
	{
		SettingsMenu();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Debug"))
	{
		DebugMenu();
		ImGui::EndMenu();
	}

	// 右端に開いているレベルとトグルキーのヒントを表示
	{
		const ULevel& level = GameManager::GetInstance()->GetCurrentLevel();
		char info[256];
		sprintf_s(info, "%s%s%s   [-] Hide Menu Bar ", level.Name.c_str(),
			GameManager::GetInstance()->IsLevelDirty() ? "*" : "", level.HasFile() ? "" : " (unsaved)");
		const float  width = ImGui::CalcTextSize(info).x + ImGui::GetStyle().ItemSpacing.x;
		ImGui::SameLine(ImGui::GetWindowWidth() - width);
		ImGui::TextDisabled("%s", info);
	}

	ImGui::EndMainMenuBar();
}

// File: レベルの New / Open / Save (UE の File > New Level / Open Level / Save Current Level 相当)
void ImGuiManager::FileMenu()
{
	GameManager* gm = GameManager::GetInstance();
	const ULevel& level = gm->GetCurrentLevel();

	if (ImGui::MenuItem("New Level", "Ctrl+N"))
	{
		gm->NewLevel();
	}
	if (ImGui::MenuItem("Open Level...", "Ctrl+O"))
	{
		m_bRequestOpenLevelDialog = true;
	}
	if (ImGui::BeginMenu("Levels"))
	{
		// Saved/Levels/*.level を直接開く
		std::vector<std::pair<std::string, std::string>> files;
		ULevel::EnumerateLevelFiles(files);
		if (files.empty())
			ImGui::TextDisabled("(no .level files in %s)", ULevel::DefaultDirectory);
		for (const auto& f : files)
		{
			const bool current = (level.FilePath == f.second) || (level.Name == f.first && level.HasFile());
			if (ImGui::MenuItem(f.first.c_str(), nullptr, current))
			{
				gm->OpenLevel(f.second);
			}
		}
		ImGui::EndMenu();
	}

	ImGui::Separator();

	char saveLabel[192];
	sprintf_s(saveLabel, "Save Level  (%s)", level.FilePath.c_str());
	if (ImGui::MenuItem(saveLabel, "Ctrl+S"))
	{
		gm->SaveLevel();
	}
	if (ImGui::MenuItem("Save Level As...", "Ctrl+Shift+S"))
	{
		m_bRequestSaveAsDialog = true;
	}

	ImGui::Separator();
	ImGui::TextDisabled("Current: %s%s%s", level.Name.c_str(), level.HasFile() ? "" : " (unsaved)", gm->IsLevelDirty() ? "  [modified]" : "");
}

// "Open Level" / "Save Level As" のモーダル (Draw のルートから毎フレーム呼ぶ)
void ImGuiManager::LevelDialogs()
{
	GameManager* gm = GameManager::GetInstance();

	// ---- Open Level ----
	if (m_bRequestOpenLevelDialog)
	{
		m_bRequestOpenLevelDialog = false;
		m_OpenLevelSelection = -1;
		ImGui::OpenPopup("Open Level");
	}
	if (ImGui::BeginPopupModal("Open Level", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		// Saved/Levels/*.level の一覧 (名前順)
		struct FEntry { std::string Name; std::string Target; };
		std::vector<FEntry> entries;
		std::vector<std::pair<std::string, std::string>> files;
		ULevel::EnumerateLevelFiles(files);
		for (const auto& f : files)
		{
			entries.push_back({ f.first, f.second });
		}

		ImGui::TextDisabled("%s", ULevel::DefaultDirectory);
		ImGui::BeginChild("##LevelList", ImVec2(360.0f, 200.0f), true);
		if (entries.empty())
			ImGui::TextDisabled("(no .level files)");
		for (int i = 0; i < (int)entries.size(); ++i)
		{
			char row[320];
			sprintf_s(row, "%s", entries[i].Name.c_str());
			if (ImGui::Selectable(row, m_OpenLevelSelection == i, ImGuiSelectableFlags_AllowDoubleClick))
			{
				m_OpenLevelSelection = i;
				if (ImGui::IsMouseDoubleClicked(0))
				{
					gm->OpenLevel(entries[i].Target);
					ImGui::CloseCurrentPopup();
				}
			}
		}
		ImGui::EndChild();

		const bool canOpen = m_OpenLevelSelection >= 0 && m_OpenLevelSelection < (int)entries.size();
		if (!canOpen) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
		if (ImGui::Button("Open", ImVec2(120, 0)) && canOpen)
		{
			gm->OpenLevel(entries[m_OpenLevelSelection].Target);
			ImGui::CloseCurrentPopup();
		}
		if (!canOpen) ImGui::PopStyleVar();
		ImGui::SameLine();
		if (ImGui::Button("Cancel", ImVec2(120, 0)))
		{
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	// ---- Save Level As ----
	if (m_bRequestSaveAsDialog)
	{
		m_bRequestSaveAsDialog = false;
		strncpy_s(m_SaveAsNameBuffer, gm->GetCurrentLevel().Name.c_str(), _TRUNCATE);
		ImGui::OpenPopup("Save Level As");
	}
	if (ImGui::BeginPopupModal("Save Level As", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::TextDisabled("Saves to %s/<Name>%s", ULevel::DefaultDirectory, ULevel::FileExtension);
		if (!ImGui::IsAnyItemActive() && !ImGui::IsMouseClicked(0))
			ImGui::SetKeyboardFocusHere();
		const bool enter = ImGui::InputText("Name", m_SaveAsNameBuffer, sizeof(m_SaveAsNameBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank);

		// 名前に区切り / 拡張子は使えない (Saved/Levels 直下のファイル名になる)
		const bool valid = m_SaveAsNameBuffer[0] != '\0' && !ULevel::LooksLikePath(m_SaveAsNameBuffer);
		if (!valid)
			ImGui::TextDisabled("Enter a name without '/', '\\' or '.'");
		else
		{
			ULevel probe;
			probe.FilePath = ULevel::DefaultPathForName(m_SaveAsNameBuffer);
			if (probe.HasFile())
				ImGui::TextDisabled("'%s' exists and will be overwritten", m_SaveAsNameBuffer);
		}

		if ((ImGui::Button("Save", ImVec2(120, 0)) || enter) && valid)
		{
			gm->SaveLevelAs(m_SaveAsNameBuffer);
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel", ImVec2(120, 0)))
		{
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}

// Edit: シーン編集用パネルの表示切替 + 設定の保存/リセット
void ImGuiManager::EditMenu()
{
	ImGui::MenuItem("Outliner / Details", nullptr, &m_Layout.bShowOutliner);

	ImGui::Separator();

	if (ImGui::MenuItem("Save Settings"))
	{
		m_Settings->SaveCurrent();
	}

	if (ImGui::BeginMenu("Reset to Default"))
	{
		if (ImGui::MenuItem("Selected Actor", nullptr, false, m_SelectedActor != nullptr))
		{
			m_Settings->ResetActor(m_SelectedActor);
			strncpy_s(m_LabelBuffer, m_SelectedActor->GetActorLabel().c_str(), _TRUNCATE);
		}
		if (ImGui::MenuItem("All Actors"))     m_Settings->ResetAllActors();
		if (ImGui::MenuItem("All Lights"))     m_Settings->ResetAllLights();
		if (ImGui::MenuItem("Post Process"))   m_Settings->ResetPostProcess();
		if (ImGui::MenuItem("Auto Exposure"))  m_Settings->ResetAutoExposure();
		if (ImGui::MenuItem("Lumen"))          m_Settings->ResetLumen();
		if (ImGui::MenuItem("Volumetric Fog")) m_Settings->ResetVolumetricFog();
		if (ImGui::MenuItem("Viewport Controls")) m_Settings->ResetEditorViewport();
		if (ImGui::MenuItem("Anti-Aliasing"))  m_Settings->ResetAntiAliasing();
		if (ImGui::MenuItem("Debug Windows"))  m_Settings->ResetImGuiLayout();

		ImGui::Separator();

		if (ImGui::MenuItem("Everything"))     m_Settings->ResetAll();

		ImGui::EndMenu();
	}
}

// Window: パネルの表示切替 (UE の Window メニュー相当。Content Drawer はここと Ctrl+Space)
void ImGuiManager::WindowMenu()
{
	if (ImGui::MenuItem("Content Drawer", "Ctrl+Space", m_Layout.bShowContentDrawer))
	{
		ToggleContentDrawer();
	}
	ImGui::MenuItem("Outliner / Details", nullptr, &m_Layout.bShowOutliner);

	ImGui::Separator();
	ImGui::MenuItem("Lumen", nullptr, &m_Layout.bShowLumen);
	ImGui::MenuItem("Anti-Aliasing", nullptr, &m_Layout.bShowAntiAliasing);
	ImGui::MenuItem("G-Buffer", nullptr, &m_Layout.bShowGBuffer);
	ImGui::MenuItem("Light Grid", nullptr, &m_Layout.bShowLightGrid);
	ImGui::MenuItem("Culling", nullptr, &m_Layout.bShowCulling);
}

void ImGuiManager::SettingsMenu()
{
	ImGui::MenuItem("Lumen", nullptr, &m_Layout.bShowLumen);
	ImGui::MenuItem("Anti-Aliasing", nullptr, &m_Layout.bShowAntiAliasing);
}


// ============================================================
//  Content Drawer (UE5 の Content Browser / Content Drawer 相当)
//  本体は FContentDrawer (ContentDrawer.cpp)。ここでは表示フラグとワールド /
//  選択アクターの受け渡しだけ
// ============================================================
void ImGuiManager::ToggleContentDrawer()
{
	m_Layout.bShowContentDrawer = !m_Layout.bShowContentDrawer;
	if (m_Layout.bShowContentDrawer)
	{
		m_ContentDrawer.InvalidateScan();
		m_ContentDrawer.RequestFocus();
	}
}

FContentDrawer::FContext ImGuiManager::MakeContentDrawerContext()
{
	FContentDrawer::FContext ctx;
	ctx.World = m_World;
	ctx.SelectedActor = m_SelectedActor;
	ctx.SelectActor = [this](AActor* Actor) { SelectActor(Actor); };
	return ctx;
}

void ImGuiManager::ContentDrawerWindow()
{
	ValidateSelection();
	m_ContentDrawer.Draw(&m_Layout.bShowContentDrawer, MakeContentDrawerContext());
}

std::string ImGuiManager::DrawMeshAssetRow(const char* Label, const std::string& CurrentPath, EContentAssetType Type)
{
	std::string picked;
	const std::string shown = CurrentPath.empty() ? std::string("None") : CurrentPath;

	PushItemWidth(-1.0f);
	if (BeginCombo(Label, shown.c_str()))
	{
		std::vector<std::string> files;
		m_ContentDrawer.GetFilesOfType(Type, files);
		if (files.empty())
		{
			TextDisabled("(no %s files found)", FContentDrawer::GetTypeName(Type));
		}
		for (const std::string& file : files)
		{
			if (Selectable(file.c_str(), file == CurrentPath))
			{
				picked = file;
			}
		}
		EndCombo();
	}
	PopItemWidth();

	// Content Drawer からのドロップ (メッシュ系のファイルなら種類の判定に関わらず受ける。読めるかはロードが決める)
	if (BeginDragDropTarget())
	{
		if (const ImGuiPayload* payload = AcceptDragDropPayload(FContentDrawer::DragDropPayloadType))
		{
			const std::string path(static_cast<const char*>(payload->Data));
			const EContentAssetType dropped = FContentDrawer::ClassifyPath(path);
			if (FContentDrawer::IsMeshType(dropped) || dropped == EContentAssetType::Animation)
			{
				picked = path;
			}
		}
		EndDragDropTarget();
	}
	if (IsItemHovered())
	{
		SetTooltip("%s asset of this component (saved to the .level as %s=).\nPick one from the list or drop a mesh from the Content Drawer (Ctrl+Space).",
			FContentDrawer::GetTypeName(Type), Type == EContentAssetType::SkeletalMesh ? "SkeletalMesh" : "StaticMesh");
	}
	return picked;
}


// Debug: レンダラのデバッグウィンドウの表示切替
void ImGuiManager::DebugMenu()
{
	ImGui::MenuItem("G-Buffer", nullptr, &m_Layout.bShowGBuffer);
	ImGui::MenuItem("Light Grid", nullptr, &m_Layout.bShowLightGrid);	
	ImGui::MenuItem("Culling", nullptr, &m_Layout.bShowCulling);

	ImGui::Separator();

	if (ImGui::MenuItem("Show All"))
	{
		m_Layout.bShowGBuffer = m_Layout.bShowLightGrid = m_Layout.bShowLumen = m_Layout.bShowCulling = true;
		m_Layout.bShowAntiAliasing = true;
	}
	if (ImGui::MenuItem("Hide All"))
	{
		m_Layout.bShowGBuffer = m_Layout.bShowLightGrid = m_Layout.bShowLumen = m_Layout.bShowCulling = false;
		m_Layout.bShowAntiAliasing = false;
	}
}


void ImGuiManager::BufferWindow()
{
	ImGui::Begin("G-Buffer", &m_Layout.bShowGBuffer);

	ImGui::Text("GBufferC (BaseColor)");
	ImGui::Image((void*)m_SceneRenderer->GetSceneTextures()->GBufferC->SRVHandle.ptr, ImVec2(200.0f, 100.0f));

	ImGui::Text("GBufferA (Normal)");
	ImGui::Image((void*)m_SceneRenderer->GetSceneTextures()->GBufferA->SRVHandle.ptr, ImVec2(200.0f, 100.0f));

	ImGui::Text("GBufferB (MSR/AO)");
	ImGui::Image((void*)m_SceneRenderer->GetSceneTextures()->GBufferB->SRVHandle.ptr, ImVec2(200.0f, 100.0f));

	ImGui::Text("LinearDepth");
	ImGui::Image((void*)m_SceneRenderer->GetSceneTextures()->LinearDepthDisplaySRVHandle.ptr, ImVec2(200.0f, 100.0f));

	// ベロシティの生データ (R16G16_UNORM)。静止しているが書き込んだ画素はオリーブ (0.5, 0.5)、
	// 未書き込み (クリア値 0) は黒。ベロシティパスを描かないフレーム (TAA 無効かつ可視化無し) は前回の内容
	ImGui::Text("Velocity");
	ImGui::Image((void*)m_SceneRenderer->GetSceneTextures()->Velocity->SRVHandle.ptr, ImVec2(200.0f, 100.0f));

	// 今フレームの TAA 出力 (= CommitViewState が確定した次フレームの入力履歴)。
	// RenderPostProcessing の後なのでピクセルシェーダから読める状態 (PSR / RD)。TAA 未実行なら表示しない
	{
		const FSceneViewState& viewState = m_SceneRenderer->GetViewState();
		const FTAATexture* history = viewState.GetHistoryTexture(viewState.PrevFrameViewInfo.TemporalAAHistory);
		if (history != nullptr && history->RT)
		{
			ImGui::Text("TAA History (%u x %u)", history->Extent.x, history->Extent.y);
			ImGui::Image((void*)history->RT->SRVHandle.ptr, ImVec2(200.0f, 100.0f));
		}
		else
		{
			ImGui::TextDisabled("TAA History (not written this frame)");
		}
	}

	// Responsive AA マスク (R8_UNORM)。bEnableResponsiveAA の半透明の最前面が赤 (1)。
	// 今フレーム描かなかった時 (TAA 無効 / Responsive の半透明が無い) は前回の内容のまま (TAA はダミーを読む)
	if (m_SceneRenderer->IsResponsiveAAMaskValid())
		ImGui::Text("Responsive AA");
	else
		ImGui::TextDisabled("Responsive AA (not drawn this frame)");
	ImGui::Image((void*)m_SceneRenderer->GetSceneTextures()->ResponsiveAAMask->SRVHandle.ptr, ImVec2(200.0f, 100.0f));

	ImGui::End();
}

// ============================================================
//  ライトグリッド (タイルドライトカリング) デバッグウィンドウ
// ============================================================
void ImGuiManager::LightGridWindow()
{
	ImGui::Begin("Light Grid", &m_Layout.bShowLightGrid);

	FLightGridInjection* grid = m_SceneRenderer->GetLightGrid();
	if (grid == nullptr)
	{
		ImGui::TextUnformatted("Light grid is not available.");
		ImGui::End();
		return;
	}

	// ---- 統計 ----
	ImGui::Text("Grid Size : %u x %u x %u (%u cells)",
		grid->GetGridSizeX(), grid->GetGridSizeY(), grid->GetGridSizeZ(), grid->GetNumCells());
	ImGui::Text("Tile      : %u px / Max %u lights per cell",
		LIGHT_GRID_PIXEL_SIZE, MAX_CULLED_LIGHTS_PER_CELL);

	// ライトの可視性 / バッファ (ComputeLightVisibility / ComputeLightGrid)
	const FSceneRenderer::FLightStats& lightStats = m_SceneRenderer->GetLightStats();
	ImGui::Text("Scene Lights : %d (frustum culled %d, distance culled %d)",
		lightStats.NumSceneLights, lightStats.NumFrustumCulled, lightStats.NumDistanceCulled);
	ImGui::Text("Light Buffer : %d local / %d directional (max %u / %u)",
		lightStats.NumLocalLights, lightStats.NumDirectionalLights, MAX_LOCAL_LIGHTS, MAX_DIRECTIONAL_LIGHTS);
	ImGui::Text("Lumen Lights : %d", lightStats.NumLumenLights);

	ImGui::Separator();

	// ---- 制御 ----
	FLightGridInjection::Params& params = grid->GetParams();

	ImGui::Checkbox("Use Light Grid", &params.bUseLightGrid);
	if (!params.bUseLightGrid)
	{
		ImGui::SameLine();
		ImGui::TextDisabled("(fallback: all-lights loop)");
	}

	const char* debugModes[] = { "Off", "Light Complexity", "Z Slices" };
	int debugMode = (int)params.DebugMode;
	if (ImGui::Combo("Debug View", &debugMode, debugModes, IM_ARRAYSIZE(debugModes)))
	{
		params.DebugMode = (unsigned int)debugMode;
	}

	ImGui::End();
}


// ============================================================
//  Lumen (Surface Cache / スクリーン GI) デバッグウィンドウ
// ============================================================
void ImGuiManager::LumenWindow()
{
	ImGui::Begin("Lumen", &m_Layout.bShowLumen);

	FLumenSceneData* lumen = m_SceneRenderer->GetLumenScene();
	if (lumen == nullptr)
	{
		ImGui::TextUnformatted("Lumen scene is not available.");
		ImGui::End();
		return;
	}

	FLumenSceneData::Params& params = lumen->GetParams();
	const FLumenSceneData::Stats& stats = lumen->GetStats();

	// ---- 統計 ----
	ImGui::Text("Objects    : %u / %u", stats.NumObjects, MAX_LUMEN_OBJECTS);
	ImGui::Text("Cards      : %u valid / %u pending capture",
		stats.NumValidCards, stats.NumPendingCaptures);
	ImGui::Text("Captured   : %u this frame", stats.NumCapturedThisFrame);
	ImGui::Text("Atlas      : %u x %u (%u px cards)",
		LUMEN_ATLAS_WIDTH, LUMEN_ATLAS_HEIGHT, LUMEN_CARD_RESOLUTION);
	ImGui::Text("Probes     : %u x %u (%upx, octa %ux%u)",
		stats.NumProbesX, stats.NumProbesY, LUMEN_PROBE_DOWNSAMPLE, LUMEN_PROBE_OCTA_RES, LUMEN_PROBE_OCTA_RES);

	ImGui::Text("Global SDF : %u clipmap(s) rebuilt this frame", stats.NumGlobalSDFBuilds);

	if (lumen->IsHardwareRayTracingSupported())
	{
		ImGui::Text("HWRT       : %s (%u TLAS instances)",
			stats.bHardwareRayTracingActive ? "ACTIVE (RayQuery)" : "idle (SWRT)",
			stats.NumTLASInstances);
	}
	else
	{
		ImGui::TextDisabled("HWRT       : not supported (SWRT: Mesh SDF + Global SDF)");
	}

	ImGui::Separator();

	// ---- 制御 ----
	ImGui::Checkbox("Enable Lumen", &params.bEnabled);

	const char* gatherModes[] = { "Off", "Per-Pixel Cone Trace", "Screen Probe Gather" };
	ImGui::Combo("Gather Mode", &params.GatherMode, gatherModes, IM_ARRAYSIZE(gatherModes));

	if (lumen->IsHardwareRayTracingSupported())
	{
		ImGui::Checkbox("Hardware Ray Tracing (DXR)", &params.bUseHardwareRayTracing);
	}

	ImGui::SliderFloat("GI Intensity", &params.GIIntensity, 0.0f, 4.0f);
	ImGui::SliderFloat("Emissive Boost", &params.EmissiveBoost, 0.0f, 8.0f);
	ImGui::SliderFloat("Max Trace Distance", &params.MaxTraceDistance, 1.0f, 100.0f);
	ImGui::SliderFloat("Surface Bias", &params.SurfaceBias, 0.0f, 0.3f);
	ImGui::SliderFloat("Sky Occlusion", &params.SkyOcclusionStrength, 0.0f, 1.0f);

	// Debug View は永続化対象外 (SettingsManager の [Lumen] に書かない。毎回 Off で起動)
	const char* debugModes[] = { "Off", "GI Radiance", "Sky Visibility", "GI Diffuse", "Short Range AO" };
	int debugMode = (int)params.DebugMode;
	if (ImGui::Combo("Debug View", &debugMode, debugModes, IM_ARRAYSIZE(debugModes)))
	{
		params.DebugMode = (unsigned int)debugMode;
	}
	ImGui::SameLine();
	ImGui::TextDisabled("(not saved)");

	// ---- Surface Cache ----
	if (ImGui::CollapsingHeader("Surface Cache"))
	{
		ImGui::SliderInt("Radiosity Rays", &params.NumRadiosityRays, 1, 16);
		ImGui::SliderInt("Radiosity Cards/Frame", &params.RadiosityCardsPerFrame, 1, (int)MAX_LUMEN_CARDS);
		ImGui::SliderFloat("Radiosity Temporal Alpha", &params.RadiosityTemporalAlpha, 0.02f, 1.0f);
		ImGui::SliderInt("Capture Budget/Frame", &params.CaptureBudgetPerFrame, 1, 64);
	}

	// ---- トレース (Global SDF / Screen Trace) ----
	if (ImGui::CollapsingHeader("Tracing"))
	{
		ImGui::Checkbox("Global Distance Field", &params.bGlobalSDF);
		ImGui::SliderFloat("Clipmap0 Extent [m]", &params.GlobalSDFExtent0, 4.0f, 50.0f);
		ImGui::SliderFloat("Detail Trace Distance [m]", &params.DetailTraceDistance, 0.5f, 10.0f);
		ImGui::Checkbox("Screen Space Trace", &params.bScreenSpaceTrace);
		if (params.DebugMode != 0)
		{
			// DebugMode 中は SceneColor がデバッグ画像に置き換わるため、その履歴を
			// 採光するスクリーントレースは C++ 側 (MakeBasePassParams) で無効化される
			ImGui::SameLine();
			ImGui::TextDisabled("(off while Debug View)");
		}
		ImGui::SliderFloat("Screen Trace Thickness [m]", &params.ScreenTraceThickness, 0.05f, 1.0f);
		ImGui::SliderInt("Per-Pixel Cones", &params.NumScreenCones, 1, 8);
	}

	// ---- Screen Probe Gather ----
	if (ImGui::CollapsingHeader("Screen Probe Gather"))
	{
		ImGui::SliderFloat("Temporal Alpha", &params.TemporalAlpha, 0.02f, 1.0f);
		ImGui::SliderFloat("Screen Temporal Alpha", &params.ScreenTemporalAlpha, 0.02f, 1.0f);
		ImGui::Checkbox("Probe Placement Jitter", &params.bProbeJitter);
		ImGui::SliderFloat("Sky Sample Mip", &params.SkySampleMip, 0.0f, 4.0f);
	}

	// ---- Short Range AO (Screen Probe Gather 時のみ有効) ----
	if (ImGui::CollapsingHeader("Short Range AO"))
	{
		ImGui::Checkbox("Enable Short Range AO", &params.bShortRangeAO);
		if (params.GatherMode != 2)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("(Screen Probe Gather only)");
		}
		ImGui::SliderFloat("AO Max Distance [m]", &params.ShortRangeAOMaxDistance, 0.05f, 2.0f);
		ImGui::SliderInt("AO Rays", &params.ShortRangeAORays, 1, 8);
		ImGui::SliderFloat("AO Intensity", &params.ShortRangeAOIntensity, 0.0f, 1.0f);
		ImGui::SliderFloat("AO Thickness [m]", &params.ShortRangeAOThickness, 0.02f, 0.5f);
		ImGui::Checkbox("Bent Normal", &params.bShortRangeAOBentNormal);
	}

	// ---- Reflections ----
	if (ImGui::CollapsingHeader("Reflections"))
	{
		ImGui::Checkbox("Enable Reflections", &params.bReflections);
		ImGui::SliderFloat("Max Roughness", &params.ReflectionMaxRoughness, 0.05f, 1.0f);
		ImGui::SliderFloat("Fade Start", &params.ReflectionFadeStart, 0.0f, 1.0f);
		ImGui::SliderFloat("Reflection Intensity", &params.ReflectionIntensity, 0.0f, 2.0f);
	}

	// ---- Radiance Cache / Translucency GI ----
	if (ImGui::CollapsingHeader("Radiance Cache"))
	{
		ImGui::Checkbox("Enable Radiance Cache", &params.bRadianceCache);
		ImGui::Checkbox("Translucency GI", &params.bTranslucencyGI);
		ImGui::SliderFloat("Translucency GI Intensity", &params.TranslucencyGIIntensity, 0.0f, 4.0f);
		ImGui::SliderFloat("Probe Spacing [m]", &params.RadianceCacheSpacing, 0.25f, 4.0f);
		ImGui::SliderInt("Probes/Frame", &params.RadianceCacheProbesPerFrame, 16, 1024);
	}

	// ---- プレビュー ----
	if (ImGui::CollapsingHeader("Surface Cache Atlas"))
	{
		const float previewWidth = 320.0f;
		const float previewHeight = previewWidth *
			(float)LUMEN_ATLAS_HEIGHT / (float)LUMEN_ATLAS_WIDTH;

		ImGui::Text("Albedo");
		ImGui::Image((void*)lumen->GetAlbedoAtlasSRVHandle().ptr, ImVec2(previewWidth, previewHeight));

		ImGui::Text("Normal (card space)");
		ImGui::Image((void*)lumen->GetNormalAtlasSRVHandle().ptr, ImVec2(previewWidth, previewHeight));

		ImGui::Text("Emissive");
		ImGui::Image((void*)lumen->GetEmissiveAtlasSRVHandle().ptr, ImVec2(previewWidth, previewHeight));

		ImGui::Text("Final Lighting (Direct + Radiosity + Emissive)");
		ImGui::Image((void*)lumen->GetFinalLightingSRVHandle().ptr, ImVec2(previewWidth, previewHeight));
	}

	if (ImGui::CollapsingHeader("Screen GI Buffers"))
	{
		const float previewWidth = 320.0f;

		ImGui::Text("Probe Radiance (filtered)");
		ImGui::Image((void*)lumen->GetProbeRadianceSRVHandle().ptr, ImVec2(previewWidth, 180.0f));

		ImGui::Text("Diffuse Indirect (integrated)");
		ImGui::Image((void*)lumen->GetDiffuseIndirectSRVHandle().ptr, ImVec2(previewWidth, 180.0f));

		ImGui::Text("Reflections");
		ImGui::Image((void*)lumen->GetReflectionSRVHandle().ptr, ImVec2(previewWidth, 180.0f));
	}

	ImGui::End();
}


// ============================================================
//  Anti-Aliasing (AA 方式 / スクリーンパーセンテージ /
//  Temporal AA / 空間アップスケール / ミップバイアス) ウィンドウ
//  永続化設定 (FAntiAliasingParams: [AntiAliasing]) と非永続のデバッグ設定
//  (FTemporalAADebugSettings: "(not saved)")。
// ============================================================
namespace
{
	void NotSavedTag()
	{
		ImGui::SameLine();
		ImGui::TextDisabled("(not saved)");
	}

	const char* GetHistoryFormatName(DXGI_FORMAT Format)
	{
		switch (Format)
		{
		case DXGI_FORMAT_R16G16B16A16_FLOAT: return "RGBA16F";
		case DXGI_FORMAT_R11G11B10_FLOAT:    return "R11G11B10F";
		case DXGI_FORMAT_UNKNOWN:            return "-";
		default:                             return "other";
		}
	}
}


void ImGuiManager::AntiAliasingWindow()
{
	using namespace AntiAliasingRanges;

	ImGui::SetNextWindowSize(ImVec2(470.0f, 640.0f), ImGuiCond_FirstUseEver);
	ImGui::Begin("Anti-Aliasing", &m_Layout.bShowAntiAliasing);

	FAntiAliasingParams& p = m_SceneRenderer->GetAntiAliasingParams();
	FTemporalAADebugSettings& d = m_SceneRenderer->GetTemporalAADebugSettings();
	const FViewFamilyInfo& F = m_SceneRenderer->GetViewFamily();
	const FViewInfo& V = m_SceneRenderer->GetViewInfo();
	const FTemporalAAStats& s = m_SceneRenderer->GetTemporalAAStats();
	RenderManager* rhi = m_SceneRenderer->GetRHI();

	// ---- 統計 ----
	ImGui::Text("Method       : %s  (%s)", GetAntiAliasingMethodName(F.AntiAliasingMethod),
		GetPrimaryScreenPercentageMethodName(F.PrimaryScreenPercentageMethod));
	if (F.bTemporalAA)
	{
		ImGui::Text("TAA Pass     : %s  Quality %s%s%s", GetTAAPassConfigName(F.TAAPass), GetTAAQualityName(F.TAAQuality),
			F.bTAADownsample ? "  +HalfRes" : "", F.bR11G11B10History ? "  R11G11B10" : "");
	}
	else
	{
		ImGui::Text("TAA Pass     : -");
	}
	ImGui::Text("Output O     : %u x %u", F.OutputExtent.x, F.OutputExtent.y);
	ImGui::Text("Render R     : %u x %u  (%.1f %%)", F.RenderExtent.x, F.RenderExtent.y, F.EffectivePrimaryResolutionFraction * 100.0f);
	ImGui::Text("Secondary S  : %u x %u", F.SecondaryExtent.x, F.SecondaryExtent.y);
	ImGui::Text("History H    : %u x %u", F.HistoryExtent.x, F.HistoryExtent.y);
	ImGui::Text("Post P       : %u x %u (actual)%s", s.PostExtent.x, s.PostExtent.y, F.bSpatialUpscale ? "  -> spatial upscale" : "");
	// 一次空間アップスケール: 実際に走ったパス (PSO) / トーンマップ統合 (バイリニア) / 不要
	if (s.UpscalePipeline != nullptr)
		ImGui::Text("Upscale      : %s  (requested %s)", s.UpscalePipeline, GetUpscaleMethodName(p.UpscaleQuality));
	else if (s.bUpscaleMerged)
		ImGui::Text("Upscale      : merged with tonemap (bilinear)");
	else
		ImGui::Text("Upscale      : -  (P = O)");
	ImGui::Text("UF (H.x/R.x) : %.4f", (F.RenderExtent.x > 0) ? (double)F.HistoryExtent.x / (double)F.RenderExtent.x : 0.0);
	ImGui::Text("Jitter       : #%d / %d  (%+.4f, %+.4f) px", V.TemporalJitterIndex, V.TemporalJitterSequenceLength,
		V.TemporalJitterPixels.x, V.TemporalJitterPixels.y);
	ImGui::Text("Mip bias     : %.4f", V.MaterialTextureMipBias);
	ImGui::Text("Camera cut   : %s   Prev transforms reset: %s", V.bCameraCut ? "YES" : "no", V.bPrevTransformsReset ? "YES" : "no");
	ImGui::Text("TAA history  : %s  %s  %u x %u", s.bHistoryValidThisFrame ? "valid" : "invalid",
		GetHistoryFormatName(s.HistoryFormat), s.HistoryExtent.x, s.HistoryExtent.y);
	ImGui::Text("Lumen / Fog history : %s / %s", s.bLumenHistoryValid ? "valid" : "invalid", s.bFogHistoryValid ? "valid" : "invalid");
	ImGui::Text("Velocity draws : %d   Merge : %s   TAA ran : %s   PSO fallback : %s",
		s.NumVelocityDraws, s.bUpscaleMerged ? "yes" : "no", s.bTAARanThisFrame ? "yes" : "no", s.bFallbackMissingPSO ? "YES" : "no");
	ImGui::Text("Resizes : %d   Free SRV %zu / RTV %zu   Deferred queue %zu", s.NumResizes,
		rhi->GetNumFreeSRVDescriptors(), rhi->GetNumFreeRTVDescriptors(), rhi->GetDeferredReleaseQueueLength());
	{
		// VRAM (CurrentUsage) は 1 秒に 1 回だけ問い合わせる
		const double now = ImGui::GetTime();
		if (m_LastVRAMQueryTime < 0.0 || now - m_LastVRAMQueryTime >= 1.0)
		{
			m_LastVRAMUsage = rhi->QueryLocalVideoMemoryUsage();
			m_LastVRAMQueryTime = now;
		}
		ImGui::Text("VRAM   : %.1f MB   Frame index : %u", (double)m_LastVRAMUsage / (1024.0 * 1024.0), m_SceneRenderer->GetViewState().FrameIndex);
	}
	if (s.LastSelfTestFailures < 0)
		ImGui::Text("Self test : not run");
	else if (s.LastSelfTestFailures == 0)
		ImGui::Text("Self test : all passed");
	else
		ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Self test : %d FAILED (see debug output)", s.LastSelfTestFailures);

	ImGui::Separator();

	// ---- 手法 / スクリーンパーセンテージ / TAAU ----
	{
		static const char* kMethodNames[] = { "None", "FXAA (n/a)", "Temporal AA", "MSAA (n/a)", "TSR (n/a)" };
		const int current = std::clamp(p.AntiAliasingMethod, 0, 4);
		if (ImGui::BeginCombo("Method", kMethodNames[current]))
		{
			for (int i = 0; i < IM_ARRAYSIZE(kMethodNames); ++i)
			{
				const bool bImplemented = (i == 0 || i == 2);	// 1 / 3 / 4 は未実装 (INI 読み込みでも 0 / 0 / 2 へ丸める)
				if (ImGui::Selectable(kMethodNames[i], current == i, bImplemented ? 0 : ImGuiSelectableFlags_Disabled))
				{
					p.AntiAliasingMethod = i;
				}
			}
			ImGui::EndCombo();
		}
	}
	{
		// ドラッグ中はローカルコピーだけを動かし、離した時に確定する (再確保はドラッグ 1 回につき 1 回)
		if (!m_bEditingScreenPercentage)
			m_EditScreenPercentage = p.ScreenPercentage;
		ImGui::SliderFloat("Screen Percentage", &m_EditScreenPercentage, kScreenPercentageMin, kScreenPercentageMax, "%.0f %%", ImGuiSliderFlags_AlwaysClamp);
		m_bEditingScreenPercentage = ImGui::IsItemActive();
		if (ImGui::IsItemDeactivatedAfterEdit())
			p.ScreenPercentage = m_EditScreenPercentage;
		const bool bTAAU = (F.PrimaryScreenPercentageMethod == EPrimaryScreenPercentageMethod::TemporalUpscale);
		ImGui::SameLine();
		ImGui::TextDisabled("(%s: %.0f-%.0f, R %ux%u)", bTAAU ? "TAAU" : "Spatial",
			(bTAAU ? kMinTAAUpsampleResolutionFraction : kMinSpatialResolutionFraction) * 100.0f,
			(bTAAU ? kMaxTAAUpsampleResolutionFraction : kMaxSpatialResolutionFraction) * 100.0f,
			F.RenderExtent.x, F.RenderExtent.y);
	}
	ImGui::Checkbox("Temporal Upsampling (TAAU)", &p.bTemporalAAUpsampling);

	// ---- Temporal AA ----
	if (ImGui::CollapsingHeader("Temporal AA", ImGuiTreeNodeFlags_DefaultOpen))
	{
		{
			ImGui::Combo("Quality", &p.TemporalAAQuality,
				[](void*, int i, const char** out) { *out = GetTAAQualityName((ETAAQuality)i); return true; }, nullptr, kQualityMax + 1);

			ImGui::SliderInt("Samples", &p.TemporalAASamples, kSamplesMin, kSamplesMax, "%d", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SameLine();
			ImGui::TextDisabled("(N %d, #%d)", V.TemporalJitterSequenceLength, V.TemporalJitterIndex);

			ImGui::SliderFloat("Current Frame Weight", &p.TemporalAACurrentFrameWeight, kCurrentFrameWeightMin, kCurrentFrameWeightMax, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderFloat("Filter Size", &p.TemporalAAFilterSize, kFilterSizeMin, kFilterSizeMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::Checkbox("Catmull-Rom", &p.bTemporalAACatmullRom);
			if (F.bTemporalAA && F.TAAPass != ETAAPassConfig::Main)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(Main only)");
			}
		}
		{
			ImGui::Checkbox("Upsample Filtered", &p.bTemporalAAUpsampleFiltered);
			if (F.bTemporalAA && F.TAAPass != ETAAPassConfig::MainUpsampling)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(MainUpsampling only)");	// SuperSampling は常に AA_FILTERED
			}

			if (!m_bEditingHistoryScreenPercentage)
				m_EditHistoryScreenPercentage = p.TemporalAAHistoryScreenPercentage;
			ImGui::SliderFloat("History Screen Percentage", &m_EditHistoryScreenPercentage,
				kHistoryScreenPercentageMin, kHistoryScreenPercentageMax, "%.0f %%", ImGuiSliderFlags_AlwaysClamp);
			m_bEditingHistoryScreenPercentage = ImGui::IsItemActive();
			if (ImGui::IsItemDeactivatedAfterEdit())
				p.TemporalAAHistoryScreenPercentage = m_EditHistoryScreenPercentage;
			ImGui::SameLine();
			ImGui::TextDisabled("(H %ux%u)", F.HistoryExtent.x, F.HistoryExtent.y);
		}
		{
			ImGui::Checkbox("R11G11B10 History", &p.bTemporalAAR11G11B10History);
			ImGui::SameLine();
			ImGui::TextDisabled("(Quality 0/1, not SuperSampling)");
			// UAV の型付きストア (D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) が無ければ ComputeViewFamilyInfo は選ばない
			const FDefaultTemporalUpscaler* upscaler = m_SceneRenderer->GetTemporalUpscaler();
			if (upscaler == nullptr || !upscaler->IsR11G11B10HistorySupported())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("unsupported");
			}
			ImGui::Checkbox("Allow Downsampling", &p.bTemporalAAAllowDownsampling);
			ImGui::SameLine();
			ImGui::TextDisabled("(Quality 0)");
		}
	}

	// ---- Spatial Upscale ----
	if (ImGui::CollapsingHeader("Spatial Upscale"))
	{
		ImGui::Combo("Spatial Upscale", &p.UpscaleQuality,
			[](void*, int i, const char** out) { *out = GetUpscaleMethodName(i); return true; }, nullptr, (int)EUpscaleMethod::Count);
		ImGui::SliderFloat("Softness", &p.UpscaleSoftness, kUpscaleSoftnessMin, kUpscaleSoftnessMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SameLine();
		ImGui::TextDisabled("(Gaussian Unsharp)");
		static const char* kMergeNames[] = { "Off", "Always", "Threshold" };
		ImGui::Combo("Merge With Tonemapper", &p.TonemapperMergeWithUpscaleMode, kMergeNames, IM_ARRAYSIZE(kMergeNames));
		ImGui::SliderFloat("Merge Threshold", &p.TonemapperMergeWithUpscaleThreshold, kMergeThresholdMin, kMergeThresholdMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	}

	// ---- Sharpen (r.Tonemapper.Sharpen: トーンマップ内の HDR アンシャープ。解像度 / AA 手法に依らず効く) ----
	if (ImGui::CollapsingHeader("Sharpen"))
	{
		ImGui::SliderFloat("Sharpen", &p.TonemapperSharpen, kTonemapperSharpenMin, kTonemapperSharpenMax, "%.2f", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
		ImGui::SameLine();
		ImGui::TextDisabled("(0 = off, 0.5-1.0 typical)");
	}

	// ---- Texture Mip Bias ----
	if (ImGui::CollapsingHeader("Texture Mip Bias"))
	{
		ImGui::SliderFloat("Mip Bias Offset", &p.ViewTextureMipBiasOffset, kMipBiasOffsetMin, kMipBiasOffsetMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SameLine();
		ImGui::TextDisabled("(bias %.3f)", V.MaterialTextureMipBias);
		ImGui::SliderFloat("Mip Bias Min", &p.ViewTextureMipBiasMin, kMipBiasMinMin, kMipBiasMinMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	}

	// ---- カメラカット / 大きなカメラ移動 ----
	if (ImGui::CollapsingHeader("Camera (Cut / Large Movement)"))
	{
		ImGui::SliderFloat("Rotation Threshold", &p.CameraRotationThreshold,
			kCameraRotationThresholdMin, kCameraRotationThresholdMax, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
		if (ImGui::DragFloat("Translation Threshold", &p.CameraTranslationThreshold, 1.0f,
			kCameraTranslationThresholdMin, kCameraTranslationThresholdMax, "%.1f m", ImGuiSliderFlags_AlwaysClamp))
		{
			p.CameraTranslationThreshold = std::clamp(p.CameraTranslationThreshold, kCameraTranslationThresholdMin, kCameraTranslationThresholdMax);
		}
		if (ImGui::Button("Camera Cut Now"))
		{
			m_World->RequestCameraCut();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("(discards Lumen / fog / TAA history)");
	}

	// ---- デバッグ (非永続) ----
	if (ImGui::CollapsingHeader("Debug (not saved)"))
	{
		{
			static const char* kViewNames[] =
			{
				"Off", "1 MotionVectors", "2 VelocityMask", "3 InputOutputSplit", "4 TemporalUpscalerIO",
				"5 BlendFinal", "6 Rejection", "7 HistoryClamp", "8 ReprojectionError", "9 FilteredTemporalWeight",
				"10 ClosestDepthOffset", "11 ResponsiveMask", "12 DynamicAntiGhost", "13 InputSampleAlignment",
			};
			static_assert(IM_ARRAYSIZE(kViewNames) == (int)ETemporalAADebugView::Count, "debug view names");
			const int current = std::clamp((int)d.DebugView, 0, (int)ETemporalAADebugView::Count - 1);
			if (ImGui::BeginCombo("Visualize", kViewNames[current]))
			{
				for (int i = 0; i < IM_ARRAYSIZE(kViewNames); ++i)
				{
					if (ImGui::Selectable(kViewNames[i], current == i))
					{
						d.DebugView = (ETemporalAADebugView)i;
					}
				}
				ImGui::EndCombo();
			}
			NotSavedTag();
			ImGui::SliderFloat("Visualize Scale", &d.VisualizeScale, kVisualizeScaleMin, kVisualizeScaleMax, "%.2f", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
			NotSavedTag();
		}
		{
			const int maxIndex = (std::max)(0, V.TemporalJitterSequenceLength - 1);
			ImGui::SliderInt("Override Temporal Index", &d.OverrideTemporalIndex, -1, maxIndex, "%d", ImGuiSliderFlags_AlwaysClamp);
			NotSavedTag();
			ImGui::Checkbox("Force Jitter Without TAA", &d.bForceJitterWithoutTAA);
			NotSavedTag();
			ImGui::Checkbox("Disable Jitter", &d.bDisableJitter);
			NotSavedTag();
		}
		{
			static const char* kFTWNames[] = { "Sum", "Nearest", "One" };
			static_assert(IM_ARRAYSIZE(kFTWNames) == kFilteredTemporalWeightModeMax + 1, "FTW mode names");
			ImGui::Combo("Filtered Temporal Weight", &d.FilteredTemporalWeightMode, kFTWNames, IM_ARRAYSIZE(kFTWNames));
			NotSavedTag();
		}
		ImGui::Checkbox("Force Velocity Pass", &d.bForceVelocityPass);
		NotSavedTag();
		ImGui::Checkbox("Disable Velocity Small Object Cull", &d.bDisableVelocitySmallObjectCull);
		NotSavedTag();
		ImGui::Checkbox("Force Responsive AA", &d.bForceResponsiveAA);
		NotSavedTag();

		// ワンショット要求 (次の BeginFrame / CalcSceneView で処理される)
		if (ImGui::Button("Reset History"))
		{
			d.bRequestHistoryReset = true;			// カメラカット扱い
		}
		NotSavedTag();
		if (ImGui::Button("Run Self Test"))
		{
			d.bRequestSelfTest = true;				// 次の BeginFrame 先頭で実行 (ImGui 構築中には走らせない)
		}
		NotSavedTag();
		if (ImGui::Button("Reallocate Render Targets"))
		{
			d.bRequestReallocate = true;
		}
		NotSavedTag();
		if (ImGui::Button("Capture Screenshot (F9)"))
		{
			m_SceneRenderer->RequestScreenshot("");
		}
	}

	ImGui::Separator();
	if (ImGui::Button("Reset to Default"))
	{
		m_Settings->ResetAntiAliasing();
	}

	// ---- TemporalUpscalerIO (可視化 4) の 4 象限ラベル ----
	// 可視化パス (VisualizeTemporalAAPS) がバックバッファ (出力解像度 O) に描いた 2x2 グリッドの各象限の
	// 左上へ、前面描画リストで解像度 / パス / 品質を書く。象限の境界は ImGui の DisplaySize の半分をそのまま使う
	// (O との比では写さない。クライアント領域 = バックバッファ O の大きさであることが前提)
	if (d.DebugView == ETemporalAADebugView::TemporalUpscalerIO && F.OutputExtent.x > 0 && F.OutputExtent.y > 0)
	{
		ImDrawList* drawList = ImGui::GetForegroundDrawList();
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		const float halfX = 0.5f * display.x, halfY = 0.5f * display.y;
		const float margin = 6.0f;
		const float topInset = ImGui::GetFrameHeight();			// メインメニューバーの下へ
		auto label = [&](float X, float Y, const char* Text)
			{
				const ImVec2 size = ImGui::CalcTextSize(Text);
				const ImVec2 p0(X + margin, Y + margin);
				drawList->AddRectFilled(ImVec2(p0.x - 3.0f, p0.y - 2.0f), ImVec2(p0.x + size.x + 3.0f, p0.y + size.y + 2.0f), IM_COL32(0, 0, 0, 170));
				drawList->AddText(p0, IM_COL32(255, 255, 255, 255), Text);
			};

		char text[160];
		sprintf_s(text, "Input %ux%u (%.1f %%)  jitter #%d/%d", F.RenderExtent.x, F.RenderExtent.y,
			F.EffectivePrimaryResolutionFraction * 100.0f, V.TemporalJitterIndex, V.TemporalJitterSequenceLength);
		label(0.0f, topInset, text);
		label(halfX, topInset, "Depth (LinearDepth)");
		sprintf_s(text, "Motion (scale %.2f)", d.VisualizeScale);
		label(0.0f, halfY, text);
		if (s.bTAARanThisFrame)
		{
			sprintf_s(text, "Output %ux%u  history %ux%u  %s / %s", s.PostExtent.x, s.PostExtent.y,
				s.HistoryExtent.x, s.HistoryExtent.y, GetTAAPassConfigName(F.TAAPass), GetTAAQualityName(F.TAAQuality));
		}
		else
		{
			sprintf_s(text, "Output %ux%u  (TAA not run)", s.PostExtent.x, s.PostExtent.y);
		}
		label(halfX, halfY, text);
	}

	ImGui::End();
}


void ImGuiManager::CullingWindow()
{
	ImGui::Begin("Culling", &m_Layout.bShowCulling);

	// ---- 制御 ----
	FSceneRenderer::FCullingParams& params = m_SceneRenderer->GetCullingParams();

	ImGui::Checkbox("Frustum Culling", &params.bEnableFrustumCulling);
	if (!params.bEnableFrustumCulling)
	{
		ImGui::SameLine();
		ImGui::TextDisabled("(disabled: draw everything)");
	}

	ImGui::Checkbox("Freeze Frustum", &params.bFreezeFrustum);
	ImGui::SameLine();
	ImGui::TextDisabled(params.bFreezeFrustum
		? "(frozen: fly the camera to inspect culling)"
		: "(freeze the culling frustum)");

	ImGui::Separator();

	// ---- ビュー統計 (ComputeViewVisibility が毎フレーム更新) ----
	const FSceneRenderer::FCullingStats& stats = m_SceneRenderer->GetCullingStats();
	ImGui::Text("Primitives Processed : %d", stats.NumProcessed);
	ImGui::Text("  Visible            : %d", stats.NumVisible);
	ImGui::Text("  Frustum Culled     : %d", stats.NumFrustumCulled);
	ImGui::Text("  Distance Culled    : %d", stats.NumDistanceCulled);

	// ---- シャドウ統計 (全シャドウビュー累積) ----
	if (FShadowSceneRenderer* shadowRenderer = m_SceneRenderer->GetShadowRenderer())
	{
		const FShadowSceneRenderer::FShadowCullingStats& shadowStats =
			shadowRenderer->GetCullingStats();

		ImGui::Separator();
		ImGui::Text("Shadow Views         : %d", shadowStats.NumViews);
		ImGui::Text("  Casters Processed  : %d", shadowStats.NumProcessed);
		ImGui::Text("  Casters Drawn      : %d", shadowStats.NumDrawn);
		ImGui::Text("  Casters Culled     : %d", shadowStats.NumCulled);
	}

	ImGui::End();
}

// ============================================================
//  Outliner / Details 統合ウィンドウ
//  上段: Outliner (アクター一覧)  下段: Details (選択アクター)
//  2 つの子領域を縦に並べ、間の水平スプリッタをドラッグで
//  高さ比 (m_Layout.OutlinerSplitRatio) を変更する。
// ============================================================
void ImGuiManager::OutlinerWindow()
{
	ValidateSelection();

	Begin("Outliner", &m_Layout.bShowOutliner);

	const ImGuiStyle& style = GetStyle();
	const float splitterHeight = 4.0f;
	const float minPaneHeight = GetFrameHeightWithSpacing() * 3.0f;   // 各ペインの最小高さ
	const float availHeight = GetContentRegionAvail().y;

	// ---- 上下ペインの高さ計算 (比率 → ピクセル、両端は最小高さでクランプ) ----
	float outlinerHeight = availHeight * m_Layout.OutlinerSplitRatio;
	const float maxOutlinerHeight = availHeight - splitterHeight - style.ItemSpacing.y * 2.0f - minPaneHeight;
	if (maxOutlinerHeight > minPaneHeight)
	{
		outlinerHeight = (std::max)(minPaneHeight, (std::min)(outlinerHeight, maxOutlinerHeight));
	}

	// ---- 上段: Outliner ----
	TextDisabled("Outliner");
	BeginChild("##OutlinerPane", ImVec2(0.0f, outlinerHeight), true);
	DrawOutlinerSection();
	EndChild();

	// ---- スプリッタ (見えないボタンをドラッグして比率を変更) ----
	InvisibleButton("##OutlinerDetailsSplitter", ImVec2(-1.0f, splitterHeight));
	if (IsItemHovered() || IsItemActive())
	{
		SetMouseCursor(ImGuiMouseCursor_ResizeNS);
	}
	if (IsItemActive() && availHeight > 0.0f)
	{
		outlinerHeight += GetIO().MouseDelta.y;
		if (maxOutlinerHeight > minPaneHeight)
		{
			outlinerHeight = (std::max)(minPaneHeight, (std::min)(outlinerHeight, maxOutlinerHeight));
		}
		m_Layout.OutlinerSplitRatio = outlinerHeight / availHeight;
	}
	// スプリッタの視覚表示 (ホバー / ドラッグ中は強調)
	{
		const ImVec2 min = GetItemRectMin();
		const ImVec2 max = GetItemRectMax();
		const ImU32  col = GetColorU32(IsItemActive() ? ImGuiCol_SeparatorActive :
			IsItemHovered() ? ImGuiCol_SeparatorHovered :
			ImGuiCol_Separator);
		const float  midY = (min.y + max.y) * 0.5f;
		GetWindowDrawList()->AddLine(ImVec2(min.x, midY), ImVec2(max.x, midY), col, 1.0f);
	}

	// ---- 下段: Details (残り全部) ----
	TextDisabled("Details");
	BeginChild("##DetailsPane", ImVec2(0.0f, 0.0f), true);
	DrawDetailsSection();
	EndChild();

	End();
}

// ============================================================
//  Outliner セクション (統合ウィンドウ上段)
//  ワールド内の全アクターをスポーン順に列挙する
//  (World Outliner 相当)。行クリックで Details の対象を選択。
// ============================================================
void ImGuiManager::DrawOutlinerSection()
{
	// ---- Add / New Folder / Delete (レベルへのアクターの登録 / 削除) ----
	if (Button("Add"))
	{
		OpenPopup("##AddActorPopup");
	}
	DrawAddActorPopup();
	SameLine();
	if (Button("New Folder"))
	{
		// 選択中のフォルダの中 (無ければ選択アクターのフォルダ、それも無ければルート)
		CreateFolder(!m_SelectedFolder.empty() ? m_SelectedFolder : (m_SelectedActor ? m_SelectedActor->GetFolderPath() : std::string()));
	}
	if (IsItemHovered()) SetTooltip("Create an Outliner folder (UE World Outliner folder).\nDrag actors onto a folder to move them into it, onto an actor to attach them.");
	SameLine();
	{
		const bool canDelete = (m_SelectedActor != nullptr) || !m_SelectedFolder.empty();
		if (!canDelete) PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
		if (Button("Delete") && canDelete)
		{
			if (m_SelectedActor) DeleteActor(m_SelectedActor);
			else { m_World->DeleteFolder(m_SelectedFolder); m_SelectedFolder.clear(); MarkLevelDirty(); }
		}
		if (!canDelete) PopStyleVar();
	}
	SameLine();
	TextDisabled("%d actors", m_World->GetNumActors());

	// Delete キー (Outliner ウィンドウにフォーカスがあり、テキスト入力中でないとき)
	if (IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !GetIO().WantTextInput && IsKeyPressed(VK_DELETE, false))
	{
		if (m_SelectedActor) DeleteActor(m_SelectedActor);
		else if (!m_SelectedFolder.empty()) { m_World->DeleteFolder(m_SelectedFolder); m_SelectedFolder.clear(); MarkLevelDirty(); }
	}

	// ---- 検索フィルタ (ラベル / クラス名の部分一致) ----
	static char filter[64] = {};
	PushItemWidth(-60);
	InputText("Filter", filter, sizeof(filter));
	PopItemWidth();

	Separator();

	// フィルタが空ならフォルダ + アタッチ階層のツリー、入力中は平らな一覧 (UE と同じ)
	if (filter[0] == '\0')
	{
		DrawOutlinerTree();
		return;
	}

	const auto& actors = m_World->GetActors();
	for (int index = 0; index < (int)actors.size(); ++index)
	{
		AActor* actor = actors[index].get();
		if (actor->IsPendingKill())
		{
			continue;
		}

		const std::string& label = actor->GetActorLabel();
		std::string typeName = UWorld::GetClassDisplayName(actor);

		if (!ContainsCaseInsensitive(label, filter) &&
			!ContainsCaseInsensitive(typeName, filter))
		{
			continue;
		}

		PushID(index);

		// ---- 行本体 (ラベル + クラス名) ----
		char row[256];
		sprintf_s(row, "%s  (%s)", label.c_str(), typeName.c_str());

		bool selected = (actor == m_SelectedActor);
		if (Selectable(row, selected))
		{
			SelectActor(actor);
		}

		// 右クリック: コンテキストメニュー (Delete)
		if (BeginPopupContextItem("##ActorContext"))
		{
			if (MenuItem("Delete"))
			{
				DeleteActor(actor);
			}
			EndPopup();
		}

		PopID();
	}
}

// ============================================================
//  Outliner のツリー (フォルダ + アタッチ階層 + ドラッグ & ドロップ)
// ============================================================
const char* ImGuiManager::OutlinerActorPayload = "OUTLINER_ACTOR";
const char* ImGuiManager::OutlinerFolderPayload = "OUTLINER_FOLDER";

struct ImGuiManager::FOutlinerFolderNode
{
	std::string Path;
	std::string Name;
	std::vector<FOutlinerFolderNode> Children;
	std::vector<AActor*> Actors;		// このフォルダ直下のルートアクター (他アクターにアタッチされていないもの)

	FOutlinerFolderNode& GetOrAddChild(const std::string& ChildPath, const std::string& ChildName)
	{
		for (FOutlinerFolderNode& child : Children)
		{
			if (child.Path == ChildPath) return child;
		}
		Children.push_back({ ChildPath, ChildName, {}, {} });
		return Children.back();
	}
};

void ImGuiManager::MarkLevelDirty()
{
	GameManager::GetInstance()->MarkLevelDirty();
}

void ImGuiManager::DrawOutlinerTree()
{
	// ---- フォルダツリーの構築 (明示フォルダ + アクターの FolderPath) ----
	FOutlinerFolderNode root;
	std::set<std::string> folders;
	m_World->CollectAllFolders(folders);	// ソート済み・祖先込み ("A" は "A/B" より前)

	auto findOrCreate = [&root](const std::string& Path) -> FOutlinerFolderNode&
		{
			FOutlinerFolderNode* node = &root;
			size_t start = 0;
			while (!Path.empty() && start <= Path.size())
			{
				const size_t end = Path.find('/', start);
				const std::string name = Path.substr(start, end == std::string::npos ? std::string::npos : end - start);
				const std::string prefix = Path.substr(0, end == std::string::npos ? Path.size() : end);
				node = &node->GetOrAddChild(prefix, name);
				if (end == std::string::npos) break;
				start = end + 1;
			}
			return *node;
		};
	for (const std::string& folder : folders) findOrCreate(folder);

	// ---- アクターの振り分け: アタッチ子は親の下、それ以外はフォルダへ ----
	std::unordered_map<AActor*, std::vector<AActor*>> childMap;
	for (const auto& actorPtr : m_World->GetActors())
	{
		AActor* actor = actorPtr.get();
		if (actor->IsPendingKill()) continue;

		AActor* parent = actor->GetAttachParentActor();
		if (parent != nullptr && !parent->IsPendingKill() && m_World->ContainsActor(parent))
		{
			childMap[parent].push_back(actor);
		}
		else
		{
			findOrCreate(UWorld::NormalizeFolderPath(actor->GetFolderPath())).Actors.push_back(actor);
		}
	}

	// ---- 描画 ----
	for (const FOutlinerFolderNode& child : root.Children)
	{
		DrawOutlinerFolderNode(child);
	}
	for (AActor* actor : root.Actors)
	{
		auto it = childMap.find(actor);
		DrawOutlinerActorNode(actor, it != childMap.end() ? &it->second : nullptr, childMap);
	}

	// ---- 残りの空き領域 = ルートへのドロップ先 / 右クリックで New Folder ----
	{
		const float remaining = (std::max)(GetContentRegionAvail().y, GetFrameHeight() * 1.5f);
		InvisibleButton("##OutlinerRootDrop", ImVec2(-1.0f, remaining));
		const ImGuiPayload* dragging = GetDragDropPayload();
		if (dragging && (dragging->IsDataType(OutlinerActorPayload) || dragging->IsDataType(OutlinerFolderPayload)))
		{
			const ImVec2 mn = GetItemRectMin();
			GetWindowDrawList()->AddText(ImVec2(mn.x + 8.0f, mn.y + 4.0f), GetColorU32(ImGuiCol_TextDisabled), "Drop here: move to root (detach)");
		}
		AcceptOutlinerDropOnFolder("");
		if (IsItemClicked(0) || IsItemClicked(1))
		{
			// 空き領域のクリックで選択解除 (フォルダ)
			m_SelectedFolder.clear();
		}
		if (BeginPopupContextItem("##OutlinerRootContext"))
		{
			if (MenuItem("New Folder")) CreateFolder("");
			EndPopup();
		}
	}
}

void ImGuiManager::DrawOutlinerFolderNode(const FOutlinerFolderNode& Node)
{
	PushID(Node.Path.c_str());

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
		ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
	if (Node.Children.empty() && Node.Actors.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
	if (m_SelectedFolder == Node.Path) flags |= ImGuiTreeNodeFlags_Selected;

	// フォルダは黄系の文字色 (UE のフォルダアイコンの色)
	int count = (int)Node.Actors.size();
	PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.80f, 0.40f, 1.0f));
	const bool open = TreeNodeEx("##folder", flags, "%s  (%d)", Node.Name.c_str(), count);
	PopStyleColor();

	if (IsItemClicked(0) && !IsItemToggledOpen())
	{
		m_SelectedFolder = Node.Path;
		SelectActor(nullptr);
	}

	// ドラッグ元 (フォルダの移動)
	if (BeginDragDropSource())
	{
		SetDragDropPayload(OutlinerFolderPayload, Node.Path.c_str(), Node.Path.size() + 1);
		Text("Folder: %s", Node.Path.c_str());
		EndDragDropSource();
	}
	// ドロップ先 (アクターをこのフォルダへ / フォルダをこの中へ)
	AcceptOutlinerDropOnFolder(Node.Path);

	if (BeginPopupContextItem("##FolderContext"))
	{
		m_SelectedFolder = Node.Path;
		DrawOutlinerFolderContextMenu(Node.Path);
		EndPopup();
	}
	if (IsItemHovered() && !IsPopupOpen("##FolderContext"))
	{
		SetTooltip("Folder %s\nDrop actors here to move them into this folder, drop a folder to nest it.", Node.Path.c_str());
	}

	if (open)
	{
		for (const FOutlinerFolderNode& child : Node.Children)
		{
			DrawOutlinerFolderNode(child);
		}
		// このフォルダ直下のアクター (アタッチ子は DrawOutlinerActorNode が出す)
		std::unordered_map<AActor*, std::vector<AActor*>> childMap;
		for (AActor* actor : Node.Actors)
		{
			// 子リストはツリー全体のものが必要なので、ここでは都度集める (アクター数は少ない)
			std::vector<AActor*> children;
			for (const auto& other : m_World->GetActors())
			{
				if (!other->IsPendingKill() && other->GetAttachParentActor() == actor) children.push_back(other.get());
			}
			childMap[actor] = std::move(children);
		}
		for (AActor* actor : Node.Actors)
		{
			auto it = childMap.find(actor);
			DrawOutlinerActorNode(actor, (it != childMap.end() && !it->second.empty()) ? &it->second : nullptr, childMap);
		}
		TreePop();
	}

	PopID();
}

void ImGuiManager::DrawOutlinerActorNode(AActor* Actor, const std::vector<AActor*>* Children,
	const std::unordered_map<AActor*, std::vector<AActor*>>& ChildMap)
{
	PushID(Actor);

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
	const bool hasChildren = (Children != nullptr && !Children->empty());
	if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf;
	if (Actor == m_SelectedActor) flags |= ImGuiTreeNodeFlags_Selected;

	const std::string typeName = UWorld::GetClassDisplayName(Actor);
	const bool open = TreeNodeEx("##actor", flags, "%s  (%s)", Actor->GetActorLabel().c_str(), typeName.c_str());

	if (IsItemClicked(0) && !IsItemToggledOpen())
	{
		SelectActor(Actor);
		m_SelectedFolder.clear();
	}

	// ドラッグ元 (アタッチ / フォルダ移動)
	if (BeginDragDropSource())
	{
		SetDragDropPayload(OutlinerActorPayload, &Actor, sizeof(AActor*));
		Text("%s  (%s)", Actor->GetActorLabel().c_str(), typeName.c_str());
		TextDisabled("Drop on an actor = attach, on a folder = move, below = root");
		EndDragDropSource();
	}
	// ドロップ先 (他のアクターをこのアクターの子にする)
	AcceptOutlinerDropOnActor(Actor);

	if (BeginPopupContextItem("##ActorContext"))
	{
		if (m_SelectedActor != Actor) { SelectActor(Actor); m_SelectedFolder.clear(); }
		DrawOutlinerActorContextMenu(Actor);
		EndPopup();
	}

	if (open)
	{
		if (hasChildren)
		{
			for (AActor* child : *Children)
			{
				// 子の子 (ツリー全体の子マップから。フォルダ内の都度集計では見つからないので世界から拾う)
				auto it = ChildMap.find(child);
				std::vector<AActor*> grandchildren;
				if (it == ChildMap.end())
				{
					for (const auto& other : m_World->GetActors())
					{
						if (!other->IsPendingKill() && other->GetAttachParentActor() == child) grandchildren.push_back(other.get());
					}
				}
				const std::vector<AActor*>* gc = (it != ChildMap.end()) ? &it->second : &grandchildren;
				DrawOutlinerActorNode(child, gc->empty() ? nullptr : gc, ChildMap);
			}
		}
		TreePop();
	}

	PopID();
}

bool ImGuiManager::AcceptOutlinerDropOnActor(AActor* Target)
{
	if (!BeginDragDropTarget())
		return false;

	bool accepted = false;
	if (const ImGuiPayload* payload = AcceptDragDropPayload(OutlinerActorPayload))
	{
		AActor* dragged = *static_cast<AActor* const*>(payload->Data);
		if (dragged && dragged != Target && m_World->ContainsActor(dragged) && !Target->IsAttachedTo(dragged))
		{
			if (dragged->AttachToActor(Target, true))
			{
				MarkLevelDirty();
				accepted = true;
			}
		}
	}
	EndDragDropTarget();
	return accepted;
}

bool ImGuiManager::AcceptOutlinerDropOnFolder(const std::string& FolderPath)
{
	if (!BeginDragDropTarget())
		return false;

	bool accepted = false;
	if (const ImGuiPayload* payload = AcceptDragDropPayload(OutlinerActorPayload))
	{
		AActor* dragged = *static_cast<AActor* const*>(payload->Data);
		if (dragged && m_World->ContainsActor(dragged))
		{
			// アタッチされていたら外して (ワールド変換維持) フォルダへ
			dragged->DetachFromActor(true);
			dragged->SetFolderPath(FolderPath);
			MarkLevelDirty();
			accepted = true;
		}
	}
	else if (const ImGuiPayload* folderPayload = AcceptDragDropPayload(OutlinerFolderPayload))
	{
		const std::string from(static_cast<const char*>(folderPayload->Data));
		const std::string to = FolderPath.empty() ? UWorld::GetFolderLeafName(from) : FolderPath + "/" + UWorld::GetFolderLeafName(from);
		if (from != to && m_World->MoveFolder(from, to))
		{
			if (m_SelectedFolder == from) m_SelectedFolder = to;
			MarkLevelDirty();
			accepted = true;
		}
	}
	EndDragDropTarget();
	return accepted;
}

void ImGuiManager::DrawMoveToFolderMenu(AActor* Actor)
{
	if (!BeginMenu("Move to Folder"))
		return;

	const std::string current = UWorld::NormalizeFolderPath(Actor->GetFolderPath());
	if (MenuItem("(Root)", nullptr, current.empty()))
	{
		Actor->SetFolderPath("");
		MarkLevelDirty();
	}
	std::set<std::string> folders;
	m_World->CollectAllFolders(folders);
	for (const std::string& folder : folders)
	{
		if (MenuItem(folder.c_str(), nullptr, folder == current))
		{
			Actor->SetFolderPath(folder);
			MarkLevelDirty();
		}
	}
	Separator();
	if (MenuItem("New Folder..."))
	{
		const std::string path = m_World->CreateUniqueFolder(current);
		Actor->SetFolderPath(path);
		MarkLevelDirty();
		RequestRenameFolder(path);
	}
	ImGui::EndMenu();
}

void ImGuiManager::DrawOutlinerActorContextMenu(AActor* Actor)
{
	TextDisabled("%s  (%s)", Actor->GetActorLabel().c_str(), UWorld::GetClassDisplayName(Actor).c_str());
	Separator();

	if (AActor* parent = Actor->GetAttachParentActor())
	{
		char label[256];
		sprintf_s(label, "Detach from '%s'", parent->GetActorLabel().c_str());
		if (MenuItem(label))
		{
			Actor->DetachFromActor(true);
			MarkLevelDirty();
		}
	}
	else
	{
		TextDisabled("Drag onto another actor to attach");
	}

	DrawMoveToFolderMenu(Actor);

	Separator();
	if (MenuItem("Delete"))
	{
		DeleteActor(Actor);
	}
}

void ImGuiManager::DrawOutlinerFolderContextMenu(const std::string& FolderPath)
{
	TextDisabled("Folder: %s", FolderPath.c_str());
	Separator();
	if (MenuItem("New Subfolder"))
	{
		CreateFolder(FolderPath);
	}
	if (MenuItem("Rename..."))
	{
		RequestRenameFolder(FolderPath);
	}
	if (MenuItem("Delete Folder (keep actors)"))
	{
		m_World->DeleteFolder(FolderPath);
		if (m_SelectedFolder == FolderPath) m_SelectedFolder.clear();
		MarkLevelDirty();
	}
	if (IsItemHovered()) SetTooltip("Actors and subfolders move up to the parent folder.");
}

void ImGuiManager::CreateFolder(const std::string& Parent)
{
	const std::string path = m_World->CreateUniqueFolder(Parent);
	m_SelectedFolder = path;
	SelectActor(nullptr);
	MarkLevelDirty();
	RequestRenameFolder(path);
}

void ImGuiManager::RequestRenameFolder(const std::string& FolderPath)
{
	m_RenameFolderTarget = FolderPath;
	strncpy_s(m_FolderNameBuffer, UWorld::GetFolderLeafName(FolderPath).c_str(), _TRUNCATE);
	m_bRequestRenameFolderDialog = true;
}

// "Rename Folder" のモーダル (Draw のルートから毎フレーム。メニュー内の OpenPopup は届かないので要求フラグ方式)
void ImGuiManager::OutlinerDialogs()
{
	if (m_bRequestRenameFolderDialog)
	{
		m_bRequestRenameFolderDialog = false;
		OpenPopup("Rename Folder");
	}
	if (BeginPopupModal("Rename Folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		const std::string parent = UWorld::GetFolderParent(m_RenameFolderTarget);
		TextDisabled("%s%s", parent.empty() ? "" : parent.c_str(), parent.empty() ? "(root)" : "/");
		if (!IsAnyItemActive() && !IsMouseClicked(0))
			SetKeyboardFocusHere();
		const bool enter = InputText("Name", m_FolderNameBuffer, sizeof(m_FolderNameBuffer), ImGuiInputTextFlags_EnterReturnsTrue);

		std::string newName = UWorld::NormalizeFolderPath(m_FolderNameBuffer);
		const bool valid = !newName.empty() && newName.find('/') == std::string::npos;
		if (!valid) TextDisabled("Enter a name without '/'");

		if ((Button("Rename", ImVec2(120, 0)) || enter) && valid)
		{
			const std::string to = parent.empty() ? newName : parent + "/" + newName;
			if (to != m_RenameFolderTarget && m_World->MoveFolder(m_RenameFolderTarget, to))
			{
				if (m_SelectedFolder == m_RenameFolderTarget) m_SelectedFolder = to;
				MarkLevelDirty();
			}
			CloseCurrentPopup();
		}
		SameLine();
		if (Button("Cancel", ImVec2(120, 0)))
		{
			CloseCurrentPopup();
		}
		EndPopup();
	}
}

// ------------------------------------------------------------
//  Add Actor: FActorClassRegistry の登録順にクラスを並べ、選んだクラスを
//  スポーンして選択する (Place Actors 相当)。新しいアクターはカメラの前 3 m に置く
// ------------------------------------------------------------
void ImGuiManager::DrawAddActorPopup()
{
	if (!BeginPopup("##AddActorPopup"))
		return;

	TextDisabled("Add Actor");
	Separator();

	for (const std::string& className : FActorClassRegistry::GetClassNames())
	{
		if (!MenuItem(className.c_str()))
			continue;

		AActor* actor = m_World->SpawnActorByClassName(className);
		if (actor == nullptr)
			continue;

		// カメラの前に置く (ルートコンポーネントがあれば)。カメラが無ければクラス既定の位置
		// (Content Drawer の Place in Level と同じ規則)
		FContentDrawer::PlaceInFrontOfCamera(m_World, actor);

		// 選択中のフォルダ (またはアクターのフォルダ) に入れる
		if (!m_SelectedFolder.empty()) actor->SetFolderPath(m_SelectedFolder);
		else if (m_SelectedActor) actor->SetFolderPath(m_SelectedActor->GetFolderPath());

		SelectActor(actor);
		GameManager::GetInstance()->MarkLevelDirty();
	}

	EndPopup();
}

void ImGuiManager::DeleteActor(AActor* Actor)
{
	if (Actor == nullptr || !m_World->ContainsActor(Actor))
		return;

	// 破棄は次の World.Tick で実行される (PendingKill)。選択は ValidateSelection が外す
	m_World->DestroyActor(Actor);
	if (Actor == m_SelectedActor)
	{
		SelectActor(nullptr);
	}
	GameManager::GetInstance()->MarkLevelDirty();
}

// ============================================================
//  Details セクション (統合ウィンドウ下段)
//  選択アクターのラベル / コンポーネントツリー / 選択
//  コンポーネントのプロパティを編集する (Details パネル相当)。
//  編集は全て公開セッター経由 (マテリアルのみ直接編集 +
//  MarkRenderStateDirty) なので次フレームのプロキシへ反映される。
// ============================================================
void ImGuiManager::DrawDetailsSection()
{
	if (!m_SelectedActor)
	{
		TextDisabled("Select an actor in the Outliner.");
		return;
	}

	AActor* actor = m_SelectedActor;

	// ---- アクターヘッダ ----
	Text("Class : %s", UWorld::GetClassDisplayName(actor).c_str());

	if (InputText("Label", m_LabelBuffer, sizeof(m_LabelBuffer),
		ImGuiInputTextFlags_EnterReturnsTrue) ||
		IsItemDeactivatedAfterEdit())
	{
		if (m_LabelBuffer[0] != '\0')
		{
			actor->SetActorLabel(m_LabelBuffer);
		}
	}

	// Outliner フォルダ / アタッチ先
	{
		const std::string& folder = actor->GetFolderPath();
		TextDisabled("Folder : %s", folder.empty() ? "(root)" : folder.c_str());
		if (AActor* parent = actor->GetAttachParentActor())
		{
			TextDisabled("Attached to : %s  (transform is relative to the parent)", parent->GetActorLabel().c_str());
			SameLine();
			if (SmallButton("Detach"))
			{
				actor->DetachFromActor(true);
				MarkLevelDirty();
			}
		}
	}

	if (Button("Save Settings"))
	{
		m_Settings->SaveCurrent();
	}
	SameLine();
	if (Button("Reset Actor"))
	{
		m_Settings->ResetActor(actor);
		strncpy_s(m_LabelBuffer, actor->GetActorLabel().c_str(), _TRUNCATE);
	}
	SameLine();
	if (Button("Delete Actor"))
	{
		DeleteActor(actor);
		return;	// 選択が外れたので以降は描かない
	}

	Separator();

	// ---- コンポーネントツリー ----
	DrawComponentTree(actor);

	Separator();

	// ---- 選択コンポーネントのプロパティ ----
	if (UActorComponent* component = m_SelectedComponent)
	{
		Text("%s", UWorld::GetClassDisplayName(component).c_str());
		Separator();

		if (auto* scene = dynamic_cast<USceneComponent*>(component))
		{
			DrawTransformSection(scene);
		}

		if (auto* light = dynamic_cast<ULightComponent*>(component))
		{
			if (CollapsingHeader("Light", ImGuiTreeNodeFlags_DefaultOpen))
			{
				DrawLightComponentSection(light);
			}
		}

		if (auto* camera = dynamic_cast<UCameraComponent*>(component))
		{
			DrawCameraSection(camera);
		}

		if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(component))
		{
			DrawPrimitiveSection(primitive);
		}

		if (auto* mesh = dynamic_cast<UStaticMeshComponent*>(component))
		{
			DrawStaticMeshSection(mesh);
		}

		if (auto* skeletal = dynamic_cast<USkeletalMeshComponent*>(component))
		{
			DrawSkeletalMeshSection(skeletal);
		}

		if (auto* quad = dynamic_cast<UFieldQuadComponent*>(component))
		{
			DrawFieldQuadSection(quad);
		}

		if (auto* polygon = dynamic_cast<UPolygon2DComponent*>(component))
		{
			DrawPolygon2DSection(polygon);
		}

		if (auto* fog = dynamic_cast<UExponentialHeightFogComponent*>(component))
		{
			DrawExponentialHeightFogSection(fog);
		}

		if (auto* heterogeneousVolume = dynamic_cast<UHeterogeneousVolumeComponent*>(component))
		{
			DrawHeterogeneousVolumeSection(heterogeneousVolume);
		}
	}

	// ---- アクター固有プロパティ (選択コンポーネントに依らず表示) ----
	if (auto* volume = dynamic_cast<APostProcessVolume*>(actor))
	{
		DrawPostProcessVolumeSection(volume);
	}

	if (auto* fog = dynamic_cast<AExponentialHeightFog*>(actor))
	{
		DrawExponentialHeightFogActorSection(fog);
	}

	if (auto* tree = dynamic_cast<ATree*>(actor))
	{
		DrawProceduralTreeSection(tree);
	}

	if (auto* terrain = dynamic_cast<ATerrain*>(actor))
	{
		DrawProceduralTerrainSection(terrain);
	}

	if (auto* sea = dynamic_cast<ASea*>(actor))
	{
		DrawSeaSection(sea);
	}

	if (auto* manny = dynamic_cast<AManny*>(actor))
	{
		DrawMannySection(manny);
	}

	if (auto* campfire = dynamic_cast<ACampfire*>(actor))
	{
		DrawCampfireSection(campfire);
	}

	// ---- ビューポート操作設定 ----
	if (auto* camera = dynamic_cast<ACameraActor*>(actor))
	{
		DrawViewportControlsSection(camera);
	}
}

// ------------------------------------------------------------
//  選択管理
// ------------------------------------------------------------
void ImGuiManager::SelectActor(AActor* Actor)
{
	m_SelectedActor = Actor;
	m_SelectedComponent = nullptr;
	m_LabelBuffer[0] = '\0';

	if (Actor)
	{
		m_SelectedComponent = GetDefaultSelectedComponent(Actor);

		strncpy_s(m_LabelBuffer, Actor->GetActorLabel().c_str(), _TRUNCATE);
	}
}

void ImGuiManager::ValidateSelection()
{
	if (!m_SelectedActor)
	{
		m_SelectedComponent = nullptr;
		return;
	}

	// アクターの生存確認 (Destroy 済み / ワールド外なら選択解除)
	if (!m_World->ContainsActor(m_SelectedActor) || m_SelectedActor->IsPendingKill())
	{
		SelectActor(nullptr);
		return;
	}

	// 選択コンポーネントが選択アクターの所有物か確認
	bool owned = false;
	if (m_SelectedComponent)
	{
		for (const auto& component : m_SelectedActor->GetComponents())
		{
			if (component.get() == m_SelectedComponent)
			{
				owned = true;
				break;
			}
		}
	}

	if (!owned)
	{
		m_SelectedComponent = GetDefaultSelectedComponent(m_SelectedActor);
	}
}

// ------------------------------------------------------------
//  コンポーネントツリー
//  Root 以下のアタッチ階層をツリー表示し、Root ツリーに
//  属さないコンポーネント (未アタッチ Scene / 非 Scene) は
//  フラットに並べる。
// ------------------------------------------------------------
void ImGuiManager::DrawComponentTree(AActor* Actor)
{
	TextDisabled("Components");

	USceneComponent* root = Actor->GetRootComponent();
	if (root)
	{
		DrawComponentTreeNode(root);
	}

	for (const auto& componentPtr : Actor->GetComponents())
	{
		UActorComponent* component = componentPtr.get();
		auto* scene = dynamic_cast<USceneComponent*>(component);

		// Root ツリーで描画済みのものはスキップ
		if (scene && (scene == root || scene->GetAttachParent() != nullptr))
		{
			continue;
		}

		if (scene)
		{
			// 未アタッチの SceneComponent は独立ツリーとして描画
			DrawComponentTreeNode(scene);
		}
		else
		{
			// 非 Scene コンポーネントは葉として描画
			ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Leaf;
			if (component == m_SelectedComponent)
			{
				flags |= ImGuiTreeNodeFlags_Selected;
			}

			std::string name = UWorld::GetClassDisplayName(component);
			bool open = TreeNodeEx((void*)component, flags, "%s", name.c_str());
			if (IsItemClicked())
			{
				m_SelectedComponent = component;
			}
			if (open)
			{
				TreePop();
			}
		}
	}

	if (Actor->GetComponents().empty())
	{
		TextDisabled("(no components)");
	}
}

void ImGuiManager::DrawComponentTreeNode(USceneComponent* Component)
{
	const auto& children = Component->GetAttachChildren();

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen;
	if (children.empty())
	{
		flags |= ImGuiTreeNodeFlags_Leaf;
	}
	if (Component == m_SelectedComponent)
	{
		flags |= ImGuiTreeNodeFlags_Selected;
	}

	std::string name = UWorld::GetClassDisplayName(Component);
	bool open = TreeNodeEx((void*)Component, flags, "%s", name.c_str());
	if (IsItemClicked())
	{
		m_SelectedComponent = Component;
	}

	if (open)
	{
		for (USceneComponent* child : children)
		{
			DrawComponentTreeNode(child);
		}
		TreePop();
	}
}

// ------------------------------------------------------------
//  Details セクション描画
// ------------------------------------------------------------
void ImGuiManager::DrawTransformSection(USceneComponent* Component)
{
	if (!CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	XMFLOAT3 location = Component->GetRelativeLocation();
	if (DragFloat3("Location (m)", &location.x, 0.1f))
	{
		Component->SetRelativeLocation(location);
	}

	XMFLOAT3 rotation = Component->GetRelativeRotation();
	XMFLOAT3 rotationDeg = {
		XMConvertToDegrees(rotation.x),
		XMConvertToDegrees(rotation.y),
		XMConvertToDegrees(rotation.z) };
	if (DragFloat3("Rotation (deg)", &rotationDeg.x, 1.0f))
	{
		Component->SetRelativeRotation({
			XMConvertToRadians(rotationDeg.x),
			XMConvertToRadians(rotationDeg.y),
			XMConvertToRadians(rotationDeg.z) });
	}

	XMFLOAT3 scale = Component->GetRelativeScale3D();
	if (DragFloat3("Scale", &scale.x, 0.01f))
	{
		Component->SetRelativeScale3D(scale);
	}
}

void ImGuiManager::DrawPrimitiveSection(UPrimitiveComponent* Component)
{
	if (!CollapsingHeader("Rendering", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	bool visible = Component->IsVisible();
	if (Checkbox("Visible", &visible))
	{
		Component->SetVisibility(visible);
	}

	bool castShadow = Component->GetCastShadow();
	if (Checkbox("Cast Shadow", &castShadow))
	{
		Component->SetCastShadow(castShadow);
	}

	bool affectDF = Component->GetAffectDistanceFieldLighting();
	if (Checkbox("Affect Distance Field", &affectDF))
	{
		Component->SetAffectDistanceFieldLighting(affectDF);
	}

	// ---- 描画距離カリング (0 = 無制限) ----
	float minDraw = Component->GetMinDrawDistance();
	if (DragFloat("Min Draw Distance", &minDraw, 0.1f, 0.0f, 100000.0f, "%.1f m"))
	{
		Component->SetMinDrawDistance(fmaxf(minDraw, 0.0f));
	}

	float maxDraw = Component->GetCachedMaxDrawDistance();
	if (DragFloat("Max Draw Distance", &maxDraw, 0.1f, 0.0f, 100000.0f, "%.1f m"))
	{
		Component->SetCachedMaxDrawDistance(fmaxf(maxDraw, 0.0f));
	}

	// ---- Translucency Sort Priority (UPrimitiveComponent 同名) ----
	// 低い値が奥、高い値が手前。同値内はソートポリシー (FSceneRenderer::
	// FTranslucencyParams::SortPolicy / INI [Translucency]) で後→前に並ぶ。不透明では無視される。既定 0。
	int sortPriority = Component->GetTranslucentSortPriority();
	if (DragInt("Translucency Sort Priority", &sortPriority, 0.1f))
	{
		Component->SetTranslucentSortPriority(sortPriority);
	}

	// ---- ワールド境界 (CalcBounds の結果。ダーティ時に SendRenderTransform が更新) ----
	const FBoxSphereBounds& bounds = Component->GetBounds();
	TextDisabled("Bounds Origin  (%.2f, %.2f, %.2f)",
		bounds.Origin.x, bounds.Origin.y, bounds.Origin.z);
	TextDisabled("Bounds Extent  (%.2f, %.2f, %.2f)",
		bounds.BoxExtent.x, bounds.BoxExtent.y, bounds.BoxExtent.z);
	TextDisabled("Sphere Radius  %.2f m", bounds.SphereRadius);
}

void ImGuiManager::DrawCameraSection(UCameraComponent* Component)
{
	if (!CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	float fov = Component->GetFieldOfView();
	if (SliderFloat("Field of View (deg)", &fov, 5.0f, 120.0f))
	{
		Component->SetFieldOfView(fov);
	}

	float nearClip = Component->GetNearClip();
	if (DragFloat("Near Clip (m)", &nearClip, 0.01f, 0.001f, 10.0f))
	{
		Component->SetNearClip(nearClip);
	}

	float farClip = Component->GetFarClip();
	if (DragFloat("Far Clip (m)", &farClip, 1.0f, 10.0f, 100000.0f))
	{
		Component->SetFarClip(farClip);
	}
}

// フライト速度 / ホイールドリー / マウス感度 / スムージング。
// 値は ACameraActor が毎 Tick 参照するので、編集はそのまま次フレームから効く。
void ImGuiManager::DrawViewportControlsSection(ACameraActor* Camera)
{
	if (!CollapsingHeader("Viewport Controls", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	ACameraActor::FLevelEditorViewportSettings& s = Camera->GetViewportSettings();

	// ---- 操作一覧 ----
	TextDisabled("RMB drag: Look   MMB drag: Pan   Wheel: Dolly (zoom)");
	TextDisabled("W/S A/D E/Q: Fly   RMB + Wheel: Camera Speed");

	Separator();

	// ---- フライト ----
	SliderInt("Camera Speed", &s.CameraSpeed, 1, ACameraActor::MaxCameraSpeeds);
	DragFloat("Camera Speed Scalar", &s.CameraSpeedScalar, 0.01f, 0.1f, 10.0f, "%.2f");
	s.CameraSpeedScalar = std::clamp(s.CameraSpeedScalar, 0.1f, 10.0f);
	TextDisabled("Flight speed  %.2f m/s (accel 0.1s)", Camera->GetFlightSpeed());

	// ---- ホイールドリー ----
	SliderInt("Mouse Scroll Camera Speed", &s.MouseScrollCameraSpeed, 1, ACameraActor::MaxMouseScrollCameraSpeed);
	TextDisabled("Dolly  %.2f m / notch", Camera->GetScrollDollyDistance());

	// ---- マウス ----
	SliderFloat("Mouse Sensitivity (deg/count)", &s.MouseSensitivity, 0.02f, 0.5f, "%.3f");
	Checkbox("Invert Mouse Look Y Axis", &s.bInvertMouseLookYAxis);
	SliderFloat("Pan Sensitivity (m/count)", &s.PanSensitivity, 0.001f, 0.05f, "%.4f");

	// ---- スムージング ----
	Checkbox("Smooth Mouse Look", &s.bSmoothMouseLook);
	if (s.bSmoothMouseLook)
	{
		SliderFloat("Mouse Look Smoothing Rate (1/s)", &s.MouseLookSmoothingRate, 5.0f, 60.0f, "%.0f");
	}
	Checkbox("Smooth Pan / Dolly", &s.bSmoothPanAndDolly);
	if (s.bSmoothPanAndDolly)
	{
		SliderFloat("Pan / Dolly Smoothing Rate (1/s)", &s.PanDollySmoothingRate, 5.0f, 40.0f, "%.0f");
	}
}

void ImGuiManager::DrawStaticMeshSection(UStaticMeshComponent* Component)
{
	// ---- Static Mesh アセット (UStaticMeshComponent::StaticMesh の Details 行) ----
	if (CollapsingHeader("Static Mesh", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const std::shared_ptr<FBXModel>& mesh = Component->GetStaticMesh();
		const std::string current = mesh ? mesh->GetSourcePath() : std::string();
		if (mesh && current.empty())
		{
			TextDisabled("%s", mesh->IsLoaded() ? "Procedural mesh (not an asset on disk)" : "Mesh failed to load");
		}
		const std::string picked = DrawMeshAssetRow("##StaticMeshAsset", current, EContentAssetType::StaticMesh);
		if (!picked.empty() && picked != current)
		{
			Component->SetStaticMesh(picked.c_str());
		}
	}

	if (!CollapsingHeader("Materials", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const unsigned int num = Component->GetNumMaterialSlots();
	bool changed = false;

	for (unsigned int i = 0; i < num; ++i)
	{
		PushID((int)i);

		char slotName[32];
		sprintf_s(slotName, "Slot %u", i);
		if (TreeNodeEx(slotName, i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
		{
			changed |= DrawMaterialEditor(Component->GetMaterial(i));
			TreePop();
		}

		PopID();
	}

	// GetMaterial() 経由の直接編集はプロキシに自動反映されないため、
	// 変更があったらレンダーステートをダーティにして再生成させる
	if (changed)
	{
		Component->MarkRenderStateDirty();
	}
}

// ------------------------------------------------------------
//  Skeletal Mesh (USkeletalMeshComponent)
//  マテリアルスロット (スタティックメッシュと同じ) と、単一ノード再生
//  (UAnimSingleNodeInstance) の操作: アセット選択 / Play / Pause / Stop /
//  Play Rate / Position / Loop / Pause Anims / Global Anim Rate Scale。
//  アセットは FAssetManager に登録済みの UAnimSequence から選ぶ
// ------------------------------------------------------------
void ImGuiManager::DrawSkeletalMeshSection(USkeletalMeshComponent* Component)
{
	// 直前の項目にホバーしたときのツールチップ (DrawProceduralTreeSection と同じ)
	auto Tip = [](const char* Text)
		{
			if (IsItemHovered())
			{
				SetTooltip("%s", Text);
			}
		};

	// ---- Skeletal Mesh アセット (USkeletalMeshComponent::SkeletalMesh の Details 行) ----
	if (CollapsingHeader("Skeletal Mesh", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const std::shared_ptr<USkeletalMesh>& skeletalMesh = Component->GetSkeletalMesh();
		const std::string current = skeletalMesh ? skeletalMesh->GetSourcePath() : std::string();
		if (skeletalMesh && current.empty())
		{
			TextDisabled("%s", skeletalMesh->IsLoaded() ? "Procedural skeletal mesh (not an asset on disk)" : "Mesh failed to load");
		}
		const std::string picked = DrawMeshAssetRow("##SkeletalMeshAsset", current, EContentAssetType::SkeletalMesh);
		if (!picked.empty() && picked != current)
		{
			// 差し替え = SetSkeletalMesh (InitAnim し直し。AnimationBlueprint モードの UAnimInstance も再初期化される)
			Component->SetSkeletalMesh(picked.c_str());
		}
	}

	if (CollapsingHeader("Materials", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const unsigned int num = Component->GetNumMaterialSlots();
		bool changed = false;

		for (unsigned int i = 0; i < num; ++i)
		{
			PushID((int)i);

			char slotName[32];
			sprintf_s(slotName, "Slot %u", i);
			if (TreeNodeEx(slotName, i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
			{
				changed |= DrawMaterialEditor(Component->GetMaterial(i));
				TreePop();
			}

			PopID();
		}

		if (changed)
		{
			Component->MarkRenderStateDirty();
		}
	}

	if (!CollapsingHeader("Animation", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const std::shared_ptr<USkeletalMesh>& mesh = Component->GetSkeletalMesh();
	if (!mesh || !mesh->IsLoaded())
	{
		TextDisabled("No skeletal mesh");
		return;
	}

	TextDisabled("Mesh: %s  (%d bones, %u sections)", mesh->GetName().c_str(), mesh->GetNumBones(), mesh->GetNumSections());

	// ---- アニメーションインスタンス / ルートモーション ----
	// 単一ノード再生 (PlayAnimation) 以外 = SetAnimInstanceClass で載せた UAnimInstance 派生
	// (AManny の Idle / Run グラフなど) は、アセット選択 / 再生操作の対象外
	const bool bSingleNode = (Component->GetAnimationMode() == EAnimationMode::AnimationSingleNode);
	if (!bSingleNode)
	{
		TextDisabled("Animation Mode: AnimationBlueprint (custom UAnimInstance)");
	}
	if (UAnimInstance* instance = Component->GetAnimInstance())
	{
		static const char* const kRootMotionModes[] =
		{
			"No Root Motion Extraction", "Ignore Root Motion", "Root Motion From Everything", "Root Motion From Montages Only",
		};
		int mode = static_cast<int>(instance->RootMotionMode);
		if (Combo("Root Motion Mode", &mode, kRootMotionModes, IM_ARRAYSIZE(kRootMotionModes)))
		{
			instance->SetRootMotionMode(static_cast<ERootMotionMode>(mode));
		}
		Tip("UAnimInstance::RootMotionMode.\nNo Extraction: the root bone moves as authored.\nIgnore: root motion is extracted (root bone locked) but not applied.\nFrom Everything: extracted from every asset, blended, and applied to the actor.\nFrom Montages Only: not extracted (no montages in this engine).");

		Checkbox("Apply Root Motion To Owner", &Component->bApplyRootMotionToOwner);
		const XMFLOAT3& step = Component->GetLastRootMotionWorldDelta();
		TextDisabled("Root motion this frame (%.4f, %.4f, %.4f) m", step.x, step.y, step.z);
	}

	// ---- アニメーションアセット (FAssetManager に登録済みのもの) ----
	if (bSingleNode)
	{
		std::vector<std::string> names;
		FAssetManager::GetInstance()->GetAnimSequenceNames(names);

		const std::shared_ptr<UAnimSequenceBase> current = Component->GetCurrentAnimation();
		const std::string currentLabel = current ? current->GetName() : std::string("None");

		if (BeginCombo("Animation", currentLabel.c_str()))
		{
			for (const std::string& name : names)
			{
				std::shared_ptr<UAnimSequence> sequence = FAssetManager::GetInstance()->FindAnimSequence(name);
				if (!sequence) continue;
				if (!sequence->IsCompatibleWith(mesh->GetSkeleton().get())) continue;

				const bool selected = (current == sequence);
				if (Selectable(name.c_str(), selected))
				{
					const bool bLooping = Component->IsLooping();
					Component->PlayAnimation(sequence, bLooping);
				}
			}
			EndCombo();
		}
		Tip("UAnimSequence registered in FAssetManager that is compatible with this mesh's skeleton.\nSelecting one calls USkeletalMeshComponent::PlayAnimation.");
	}

	// ---- 再生操作 ----
	if (bSingleNode)
	{
		const bool bPlaying = Component->IsPlaying();
		if (Button(bPlaying ? "Pause" : "Play"))
		{
			if (bPlaying) Component->Stop();
			else          Component->Play(Component->IsLooping());
		}
		SameLine();
		if (Button("Stop"))
		{
			Component->Stop();
			Component->SetPosition(0.0f);
		}
		SameLine();
		bool bLoop = Component->IsLooping();
		if (Checkbox("Loop", &bLoop))
		{
			if (Component->IsPlaying()) Component->Play(bLoop);
			else                        Component->SetLooping(bLoop);
		}

		float rate = Component->GetPlayRate();
		if (DragFloat("Play Rate", &rate, 0.01f, -4.0f, 4.0f, "%.2f"))
		{
			Component->SetPlayRate(rate);
		}

		const std::shared_ptr<UAnimSequenceBase> current = Component->GetCurrentAnimation();
		const float length = current ? current->GetPlayLength() : 0.0f;
		float position = Component->GetPosition();
		if (SliderFloat("Position", &position, 0.0f, fmaxf(length, 0.0f), "%.3f s"))
		{
			Component->SetPosition(position);
		}
		TextDisabled("Length %.3f s", length);
	}

	Separator();

	// ---- USkeletalMeshComponent のフラグ ----
	Checkbox("Pause Anims", &Component->bPauseAnims);
	Tip("bPauseAnims: stops TickAnimation (the pose stays at the current position).");
	DragFloat("Global Anim Rate Scale", &Component->GlobalAnimRateScale, 0.01f, 0.0f, 4.0f, "%.2f");
	Checkbox("No Skeleton Update", &Component->bNoSkeletonUpdate);
	Tip("bNoSkeletonUpdate: skips RefreshBoneTransforms (bone matrices stay as they are).");
	DragFloat("Bounds Scale", &Component->BoundsScale, 0.01f, 0.1f, 10.0f, "%.2f");
}

// ------------------------------------------------------------
//  AManny (プレイヤーポーン相当)
// ------------------------------------------------------------
void ImGuiManager::DrawMannySection(AManny* Manny)
{
	if (!Manny)
		return;
	if (!CollapsingHeader("Character (Manny)", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	bool bInput = Manny->IsInputEnabled();
	if (Checkbox("Player Input (WASD)", &bInput))
	{
		Manny->SetInputEnabled(bInput);
	}
	if (IsItemHovered())
	{
		SetTooltip("W / A / S / D: run in that direction (camera relative), release: idle.\nWhile enabled, the camera's WASD / QE only work during right-drag (flight mode).");
	}

	DragFloat("Rotation Rate (deg/s)", &Manny->RotationRate, 1.0f, 0.0f, 3600.0f, "%.0f");

	if (const UMannyAnimInstance* anim = Manny->GetMannyAnimInstance())
	{
		const float scale = Manny->GetActorScale3D().x;
		const float speed = Manny->GetRunRootMotionSpeed();
		TextDisabled("State: %s  (Run weight %.2f)", Manny->IsMoving() ? "Run" : "Idle", anim->GetRunWeight());
		TextDisabled("Run root motion: %.1f cm/s x scale %.3f = %.2f m/s", speed, scale, speed * scale);
	}
	else
	{
		TextDisabled("Idle / Run graph: not active (single node playback)");
	}
}

void ImGuiManager::DrawFieldQuadSection(UFieldQuadComponent* Component)
{
	if (!CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	if (DrawMaterialEditor(Component->GetMaterial()))
	{
		Component->MarkRenderStateDirty();
	}
}

void ImGuiManager::DrawPolygon2DSection(UPolygon2DComponent* Component)
{
	if (!CollapsingHeader("Polygon 2D", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	XMFLOAT4 color = Component->GetVertexColor();
	if (ColorEdit4("Vertex Color", &color.x, ImGuiColorEditFlags_Float))
	{
		Component->SetVertexColor(color);
	}
}

void ImGuiManager::DrawPostProcessVolumeSection(APostProcessVolume* Volume)
{
	if (!CollapsingHeader("Post Process Volume", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	PP_SETTINGS& s = Volume->Settings();

	// ---- 永続化 (Saved/Config/EngineSettings.ini) ----
	// 値は終了時に自動保存され、次回起動時に復元される。
	// Reset to Default はこのセクションの内容 (PP 設定 + EV +
	// Artist LUT + AutoExposure) をコード初期値へ戻す。
	if (ImGui::Button("Reset to Default"))
	{
		m_Settings->ResetPostProcess();
		m_Settings->ResetAutoExposure();
	}
	ImGui::TextDisabled("Auto-saved on exit -> %s", SettingsManager::GetConfigPath());
	ImGui::Separator();

	auto flagCheckbox = [&](const char* label, PP_FLAG flag)
		{
			bool on = Volume->HasFlag(flag);
			if (ImGui::Checkbox(label, &on))
				Volume->SetFlag(flag, on);
		};

	// ---- Exposure / Tonemapper ----
	if (ImGui::CollapsingHeader("Exposure / Film", ImGuiTreeNodeFlags_DefaultOpen))
	{
		// Exposure
		ImGui::SliderFloat("Exposure (EV)", &Volume->EV(), -8.0f, 8.0f);
		ImGui::Text("Linear: %.3f", s.Exposure);

		// Tonemapper
		const char* modes[] = { "ACES (Narkowicz)", "ACES (Hill)", "None" };
		int mode = (int)s.TonemapperMode;
		if (ImGui::Combo("Tonemapper", &mode, modes, IM_ARRAYSIZE(modes)))
			s.TonemapperMode = (unsigned int)mode;
	}

	// ---- Auto Exposure ----
	if (ImGui::CollapsingHeader("Auto Exposure (Eye Adaptation)"))
	{
		flagCheckbox("Enable Auto Exposure", PP_FLAG_AUTO_EXPOSURE);
		if (m_AutoExposure)
		{
			m_AutoExposure->UpdateReadback();
			if (Volume->HasFlag(PP_FLAG_AUTO_EXPOSURE))
			{
				ImGui::Separator();
				ImGui::Text("Current Exposure : %.4f  (%.2f EV)",
					m_AutoExposure->GetCurrentExposure(),
					m_AutoExposure->GetCurrentExposureEV());
				ImGui::Text("Avg Luminance    : %.4f",
					m_AutoExposure->GetCurrentAvgLuminance());
				ImGui::Separator();
			}
			auto& p = m_AutoExposure->GetParams();
			ImGui::SliderFloat("Min Log Luminance", &p.MinLogLuminance, -20.0f, 20.0f);
			ImGui::SliderFloat("Max Log Luminance", &p.MaxLogLuminance, -20.0f, 20.0f);
			ImGui::SliderFloat("Low Percent", &p.LowPercent, 0.0f, 1.0f);
			ImGui::SliderFloat("High Percent", &p.HighPercent, 0.0f, 1.0f);
			ImGui::SliderFloat("Min Brightness", &p.MinBrightness, 0.0f, 1.0f);
			ImGui::SliderFloat("Max Brightness", &p.MaxBrightness, 0.1f, 1.0f);
			ImGui::SliderFloat("Speed Up", &p.SpeedUp, 0.1f, 20.0f);
			ImGui::SliderFloat("Speed Down", &p.SpeedDown, 0.1f, 20.0f);
			ImGui::SliderFloat("Exposure Compensation", &p.ExposureCompensation, -10.0f, 10.0f);
			ImGui::TextDisabled("Manual EV is bypassed while Auto Exposure is on.");
			if (ImGui::Button("Reset Auto Exposure"))
				m_Settings->ResetAutoExposure();
		}
	}

	// ---- Bloom ----
	if (ImGui::CollapsingHeader("Bloom", ImGuiTreeNodeFlags_DefaultOpen))
	{
		flagCheckbox("Enable Bloom", PP_FLAG_BLOOM);
		ImGui::SliderFloat("Intensity", &s.BloomIntensity, 0.0f, 4.0f);
		ImGui::SliderFloat("Threshold", &s.BloomThreshold, 0.0f, 8.0f);
	}

	// ---- White Balance ----
	if (ImGui::CollapsingHeader("White Balance"))
	{
		flagCheckbox("Enable White Balance", PP_FLAG_WHITE_BALANCE);
		ImGui::SliderFloat("Temp (K)", &s.WhiteTemp, 1500.0f, 15000.0f);
		ImGui::SliderFloat("Tint", &s.WhiteTint, -1.0f, 1.0f);
	}

	// ---- Color Grading ----
	if (ImGui::CollapsingHeader("Color Grading"))
	{
		flagCheckbox("Enable Color Grading", PP_FLAG_COLOR_GRADING);
		ImGui::PushItemWidth(220);
		ImGui::ColorEdit4("Saturation", &s.ColorSaturation.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::ColorEdit4("Contrast", &s.ColorContrast.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::ColorEdit4("Gamma", &s.ColorGamma.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::ColorEdit4("Gain", &s.ColorGain.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::ColorEdit4("Offset", &s.ColorOffset.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::PopItemWidth();
		if (ImGui::Button("Reset Grading"))
		{
			s.ColorSaturation = { 1,1,1,1 };
			s.ColorContrast = { 1,1,1,1 };
			s.ColorGamma = { 1,1,1,1 };
			s.ColorGain = { 1,1,1,1 };
			s.ColorOffset = { 0,0,0,1 };
		}


		// ---- Artist LUT ----
		ImGui::Separator();
		ImGui::TextUnformatted("LUT");
		if (m_LUTBaker)
		{
			namespace fs = std::filesystem;
			const char* lutDir = "Asset/Texture/LUTs";

			// フォルダ内の .dds を毎フレーム列挙するのは無駄なので静的にキャッシュ。
			// 「Refresh」ボタンで再スキャンできる。
			static std::vector<std::string> lutFiles;
			static bool scanned = false;
			auto rescan = [&]()
				{
					lutFiles.clear();
					std::error_code ec;
					if (fs::exists(lutDir, ec))
					{
						for (auto& e : fs::directory_iterator(lutDir, ec))
						{
							if (!e.is_regular_file()) continue;
							std::string ext = e.path().extension().string();
							for (auto& c : ext) c = (char)tolower(c);
							if (ext == ".dds")
							{
								// LUT らしきものだけに絞りたい場合はファイル名で
								// フィルタしてもよい（例: 先頭が "LUT_"）。
								lutFiles.push_back(e.path().string());
							}
						}
					}
					scanned = true;
				};
			if (!scanned) rescan();

			// 現在の選択インデックスを求める。
			const std::string& cur = m_LUTBaker->GetArtistLUTPath();
			int curIdx = -1;
			std::error_code ec;
			const fs::path curCanonical = fs::weakly_canonical(cur, ec);
			for (int i = 0; i < (int)lutFiles.size(); ++i)
			{
				// パス表記の差異を吸収するため weakly_canonical で比較。
				if (fs::weakly_canonical(lutFiles[i], ec) == curCanonical)
				{
					curIdx = i;
					break;
				}
			}

			// プレビュー文字列（ファイル名のみ表示）。
			auto fileName = [](const std::string& p)
				{
					return fs::path(p).filename().string();
				};
			std::string preview = (curIdx >= 0)
				? fileName(lutFiles[curIdx])
				: (cur.empty() ? "(none)" : fileName(cur));

			if (ImGui::BeginCombo("LUT File", preview.c_str()))
			{
				// 「なし」を選べるようにする。
				bool noneSel = cur.empty();
				if (ImGui::Selectable("(none)", noneSel))
					m_LUTBaker->ClearArtistLUT();
				if (noneSel) ImGui::SetItemDefaultFocus();

				for (int i = 0; i < (int)lutFiles.size(); ++i)
				{
					bool sel = (i == curIdx);
					if (ImGui::Selectable(fileName(lutFiles[i]).c_str(), sel))
					{
						if (i != curIdx)
							m_LUTBaker->LoadArtistLUT(lutFiles[i].c_str());
					}
					if (sel) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::SameLine();
			if (ImGui::Button("Refresh"))
				rescan();

			// ロード済みなら Weight を出す。
			if (m_LUTBaker->HasArtistLUT())
			{
				ImGui::SliderFloat("LUT Weight",
					&m_LUTBaker->ArtistLUTWeight(), 0.0f, 1.0f);
			}
			else
			{
				ImGui::TextDisabled("(no LUT loaded)");
			}
		}
	}

	// ---- Lens effects ----
	if (ImGui::CollapsingHeader("Lens"))
	{
		flagCheckbox("Enable Vignette", PP_FLAG_VIGNETTE);
		ImGui::SliderFloat("Vignette", &s.VignetteIntensity, 0.0f, 1.0f);

		flagCheckbox("Enable Chromatic Aberration", PP_FLAG_CHROMATIC);
		ImGui::SliderFloat("CA Strength", &s.ChromaticAberration, 0.0f, 2.0f);

		flagCheckbox("Enable Film Grain", PP_FLAG_GRAIN);
		ImGui::SliderFloat("Grain", &s.FilmGrainIntensity, 0.0f, 0.5f);
	}

	// ---- Depth of Field (Gaussian) ----
	if (ImGui::CollapsingHeader("Depth of Field"))
	{
		flagCheckbox("Enable Depth of Field", PP_FLAG_DOF);
		ImGui::SliderFloat("Focal Distance (m)", &s.FocalDistance, 0.1f, 200.0f);
		ImGui::SliderFloat("Focal Region (m)", &s.FocalRegion, 0.0f, 100.0f);
		ImGui::SliderFloat("Near Transition (m)", &s.NearTransitionRange, 0.1f, 200.0f);
		ImGui::SliderFloat("Far Transition (m)", &s.FarTransitionRange, 0.1f, 400.0f);
		ImGui::Separator();
		ImGui::SliderFloat("Max Blur Size (px)", &s.MaxBlurSize, 1.0f, 16.0f);
		ImGui::SliderFloat("Near Blur Scale", &s.NearBlurScale, 0.0f, 10.0f);
		ImGui::SliderFloat("Far Blur Scale", &s.FarBlurScale, 0.0f, 10.0f);
	}

}

// ============================================================
//  ライト共通プロパティ (Details の "Light" セクション)
//  (明るさ / 色は即時更新、それ以外は MarkRenderStateDirty -> プロキシ再生成)。
// ============================================================

// ライトの色は線形で保持する。ピッカーは sRGB で編集する
static float LightColorLinearToSRGB(float Linear)
{
	Linear = (Linear < 0.0f) ? 0.0f : Linear;
	return (Linear <= 0.0031308f) ? Linear * 12.92f : 1.055f * powf(Linear, 1.0f / 2.4f) - 0.055f;
}

static float LightColorSRGBToLinear(float SRGB)
{
	SRGB = (SRGB < 0.0f) ? 0.0f : SRGB;
	return (SRGB <= 0.04045f) ? SRGB / 12.92f : powf((SRGB + 0.055f) / 1.055f, 2.4f);
}

void ImGuiManager::DrawLightComponentSection(ULightComponent* Light)
{
	if (!Light)
		return;

	ULightComponent* light = Light;

	// ---- 可視性 / ワールドへの影響 (CreateRenderState の条件) ----
	bool visible = light->IsVisible();
	if (Checkbox("Visible", &visible))
	{
		light->SetVisibility(visible);
	}

	bool affectsWorld = light->GetAffectsWorld();
	if (Checkbox("Affects World", &affectsWorld))
	{
		light->SetAffectsWorld(affectsWorld);
	}

	// ---- 明るさ / 色 ----
	float intensity = light->GetIntensity();
	if (DragFloat("Intensity", &intensity, 10.0f, 0.0f, 1000000.0f))
	{
		light->SetIntensity(intensity);
	}

	{
		// 線形色を sRGB で編集する 
		XMFLOAT4 linearColor = light->GetLightColor();
		float srgb[3] = {
			LightColorLinearToSRGB(linearColor.x),
			LightColorLinearToSRGB(linearColor.y),
			LightColorLinearToSRGB(linearColor.z) };
		if (ColorEdit3("Light Color", srgb))
		{
			light->SetLightColor({
				LightColorSRGBToLinear(srgb[0]),
				LightColorSRGBToLinear(srgb[1]),
				LightColorSRGBToLinear(srgb[2]),
				linearColor.w });
		}
	}

	bool useTemperature = light->GetUseTemperature();
	if (Checkbox("Use Temperature", &useTemperature))
	{
		light->SetUseTemperature(useTemperature);
	}
	if (useTemperature)
	{
		float temperature = light->GetTemperature();
		if (SliderFloat("Temperature (K)", &temperature, 1500.0f, 15000.0f))
		{
			light->SetTemperature(temperature);
		}
	}

	// ---- 直接光 / 間接光の倍率 ----
	float specularScale = light->GetSpecularScale();
	if (SliderFloat("Specular Scale", &specularScale, 0.0f, 1.0f))
	{
		light->SetSpecularScale(specularScale);
	}

	float diffuseScale = light->GetDiffuseScale();
	if (SliderFloat("Diffuse Scale", &diffuseScale, 0.0f, 1.0f))
	{
		light->SetDiffuseScale(diffuseScale);
	}

	// Lumen の Surface Cache に積むときの倍率 (ULightComponentBase 同名)
	float indirectIntensity = light->GetIndirectLightingIntensity();
	if (DragFloat("Indirect Lighting Intensity", &indirectIntensity, 0.01f, 0.0f, 6.0f))
	{
		light->SetIndirectLightingIntensity(indirectIntensity);
	}

	// Volumetric Fog へのこのライトの散乱寄与 (ULightComponentBase 同名)
	float volumetricScattering = light->GetVolumetricScatteringIntensity();
	if (DragFloat("Volumetric Scattering Intensity", &volumetricScattering, 0.01f, 0.0f, 100.0f))
	{
		light->SetVolumetricScatteringIntensity(volumetricScattering);
	}

	bool affectTranslucent = light->GetAffectTranslucentLighting();
	if (Checkbox("Affect Translucent Lighting", &affectTranslucent))
	{
		light->SetAffectTranslucentLighting(affectTranslucent);
	}

	bool affectGI = light->GetAffectGlobalIllumination();
	if (Checkbox("Affect Global Illumination", &affectGI))
	{
		light->SetAffectGlobalIllumination(affectGI);
	}

	// ---- 描画距離 (Performance。ローカルライトのみ意味を持つ) ----
	if (dynamic_cast<ULocalLightComponent*>(light))
	{
		float maxDrawDistance = light->GetMaxDrawDistance();
		if (DragFloat("Max Draw Distance (m)", &maxDrawDistance, 0.1f, 0.0f, 10000.0f))
		{
			light->SetMaxDrawDistance(maxDrawDistance);
		}
		if (maxDrawDistance > 0.0f)
		{
			float fadeRange = light->GetMaxDistanceFadeRange();
			if (DragFloat("Max Distance Fade Range (m)", &fadeRange, 0.1f, 0.0f, 10000.0f))
			{
				light->SetMaxDistanceFadeRange(fadeRange);
			}
		}
	}

	// ---- シャドウ (全ライト共通) ----
	Separator();

	bool castShadows = light->GetCastShadows();
	if (Checkbox("Cast Shadows", &castShadows))
	{
		light->SetCastShadows(castShadows);
	}
	if (castShadows)
	{
		bool castDynamicShadows = light->GetCastDynamicShadows();
		if (Checkbox("Cast Dynamic Shadows", &castDynamicShadows))
		{
			light->SetCastDynamicShadows(castDynamicShadows);
		}

		float shadowBias = light->GetShadowBias();
		if (DragFloat("Shadow Bias", &shadowBias, 0.01f, 0.0f, 10.0f))
		{
			light->SetShadowBias(shadowBias);
		}

		float shadowSlopeBias = light->GetShadowSlopeBias();
		if (DragFloat("Shadow Slope Bias", &shadowSlopeBias, 0.01f, 0.0f, 10.0f))
		{
			light->SetShadowSlopeBias(shadowSlopeBias);
		}

		bool dfShadows = light->GetUseRayTracedDistanceFieldShadows();
		if (Checkbox("RayTraced DF Shadows", &dfShadows))
		{
			light->SetUseRayTracedDistanceFieldShadows(dfShadows);
		}

		// Volumetric Fog の中で影を落とすか (ディレクショナル = true, ローカル = false)
		bool castVolumetricShadow = light->GetCastVolumetricShadow();
		if (Checkbox("Cast Volumetric Shadow", &castVolumetricShadow))
		{
			light->SetCastVolumetricShadow(castVolumetricShadow);
		}

		// コンタクトシャドウ (デファードのスクリーン空間レイマーチ)
		float contactLength = light->GetContactShadowLength();
		if (DragFloat("Contact Shadow Length", &contactLength, 0.001f, 0.0f, 10.0f, "%.4f"))
		{
			light->SetContactShadowLength(contactLength);
		}
		if (contactLength > 0.0f)
		{
			bool contactInWS = light->GetContactShadowLengthInWS();
			if (Checkbox("Contact Shadow Length In WS", &contactInWS))
			{
				light->SetContactShadowLengthInWS(contactInWS);
			}

			float castingIntensity = light->GetContactShadowCastingIntensity();
			if (SliderFloat("Contact Shadow Casting Intensity", &castingIntensity, 0.0f, 1.0f))
			{
				light->SetContactShadowCastingIntensity(castingIntensity);
			}

			float nonCastingIntensity = light->GetContactShadowNonCastingIntensity();
			if (SliderFloat("Contact Shadow Non Casting Intensity", &nonCastingIntensity, 0.0f, 1.0f))
			{
				light->SetContactShadowNonCastingIntensity(nonCastingIntensity);
			}
		}
	}

	// ---- Directional ----
	if (auto* directional = dynamic_cast<UDirectionalLightComponent*>(light))
	{
		Separator();

		// 見かけの大きさ (スペキュラの広がり + DF シャドウの半影)
		float srcAngle = directional->GetLightSourceAngle();
		if (DragFloat("Light Source Angle (deg)", &srcAngle, 0.01f, 0.0f, 20.0f))
		{
			directional->SetLightSourceAngle(srcAngle);
		}

		float srcSoftAngle = directional->GetLightSourceSoftAngle();
		if (DragFloat("Light Source Soft Angle (deg)", &srcSoftAngle, 0.01f, 0.0f, 20.0f))
		{
			directional->SetLightSourceSoftAngle(srcSoftAngle);
		}

		// フォワード (半透明 / Volumetric Fog) と CSM が使う 1 灯の選択順位
		int priority = directional->GetForwardShadingPriority();
		if (DragInt("Forward Shading Priority", &priority, 1.0f, -100, 100))
		{
			directional->SetForwardShadingPriority(priority);
		}

		bool atmosphereSun = directional->GetAtmosphereSunLight();
		if (Checkbox("Atmosphere Sun Light", &atmosphereSun))
		{
			directional->SetAtmosphereSunLight(atmosphereSun);
		}
		if (atmosphereSun)
		{
			int sunIndex = (int)directional->GetAtmosphereSunLightIndex();
			if (SliderInt("Atmosphere Sun Light Index", &sunIndex, 0, NUM_ATMOSPHERE_LIGHTS - 1))
			{
				directional->SetAtmosphereSunLightIndex(sunIndex);
			}
		}

		if (directional->GetCastShadows())
		{
			float shadowDistance = directional->GetDynamicShadowDistanceMovableLight();
			if (DragFloat("Dynamic Shadow Distance (m)", &shadowDistance, 1.0f, 5.0f, 500.0f))
			{
				directional->SetDynamicShadowDistanceMovableLight(shadowDistance);
			}

			int cascades = directional->GetDynamicShadowCascades();
			if (SliderInt("Shadow Cascades", &cascades, 1, 4))
			{
				directional->SetDynamicShadowCascades(cascades);
			}

			float exponent = directional->GetCascadeDistributionExponent();
			if (DragFloat("Cascade Distribution Exponent", &exponent, 0.05f, 1.0f, 5.0f))
			{
				directional->SetCascadeDistributionExponent(exponent);
			}

			float fade = directional->GetShadowDistanceFadeoutFraction();
			if (SliderFloat("Shadow Fade Fraction", &fade, 0.0f, 0.5f))
			{
				directional->SetShadowDistanceFadeoutFraction(fade);
			}

			if (directional->GetUseRayTracedDistanceFieldShadows())
			{
				float dfDistance = directional->GetDistanceFieldShadowDistance();
				if (DragFloat("DF Shadow Distance (m)", &dfDistance, 1.0f, 10.0f, 2000.0f))
				{
					directional->SetDistanceFieldShadowDistance(dfDistance);
				}

				float dfTrace = directional->GetTraceDistance();
				if (DragFloat("DF Trace Distance (m)", &dfTrace, 1.0f, 1.0f, 1000.0f))
				{
					directional->SetTraceDistance(dfTrace);
				}
			}
		}
	}

	// ---- ローカルライト共通 (Point / Spot / Rect) ----
	if (auto* local = dynamic_cast<ULocalLightComponent*>(light))
	{
		Separator();

		float radius = local->GetAttenuationRadius();
		if (DragFloat("Attenuation Radius (m)", &radius, 0.1f, 0.01f, 1000.0f))
		{
			local->SetAttenuationRadius(radius);
		}

		const char* unitNames[] = { "Unitless", "Candelas", "Lumens", "EV" };
		int units = (int)local->GetIntensityUnits();
		if (Combo("Intensity Units", &units, unitNames, IM_ARRAYSIZE(unitNames)))
		{
			local->SetIntensityUnits((ELightUnits)units);
		}
	}

	// ---- Point / Spot ----
	if (auto* point = dynamic_cast<UPointLightComponent*>(light))
	{
		float sourceRadius = point->GetSourceRadius();
		if (DragFloat("Source Radius (m)", &sourceRadius, 0.01f, 0.0f, 10.0f))
		{
			point->SetSourceRadius(sourceRadius);
		}

		float softRadius = point->GetSoftSourceRadius();
		if (DragFloat("Soft Source Radius (m)", &softRadius, 0.01f, 0.0f, 10.0f))
		{
			point->SetSoftSourceRadius(softRadius);
		}

		float sourceLength = point->GetSourceLength();
		if (DragFloat("Source Length (m)", &sourceLength, 0.01f, 0.0f, 10.0f))
		{
			point->SetSourceLength(sourceLength);
		}

		bool inverseSquared = point->GetUseInverseSquaredFalloff();
		if (Checkbox("Use Inverse Squared Falloff", &inverseSquared))
		{
			point->SetUseInverseSquaredFalloff(inverseSquared);
		}
		if (!inverseSquared)
		{
			float exponent = point->GetLightFalloffExponent();
			if (DragFloat("Light Falloff Exponent", &exponent, 0.1f, 1.0f, 16.0f))
			{
				point->SetLightFalloffExponent(exponent);
			}
		}
	}

	// ---- Spot ----
	if (auto* spot = dynamic_cast<USpotLightComponent*>(light))
	{
		float inner = spot->GetInnerConeAngle();
		if (SliderFloat("Inner Cone Angle", &inner, 0.0f, 80.0f))
		{
			spot->SetInnerConeAngle(inner);
		}

		float outer = spot->GetOuterConeAngle();
		if (SliderFloat("Outer Cone Angle", &outer, 1.0f, 80.0f))
		{
			spot->SetOuterConeAngle(outer);
		}
	}

	// ---- Rect ----
	if (auto* rect = dynamic_cast<URectLightComponent*>(light))
	{
		float width = rect->GetSourceWidth();
		if (DragFloat("Source Width (m)", &width, 0.01f, 0.01f, 20.0f))
		{
			rect->SetSourceWidth(width);
		}

		float height = rect->GetSourceHeight();
		if (DragFloat("Source Height (m)", &height, 0.01f, 0.01f, 20.0f))
		{
			rect->SetSourceHeight(height);
		}

		float barnAngle = rect->GetBarnDoorAngle();
		if (SliderFloat("Barn Door Angle", &barnAngle, 0.0f, 88.0f))
		{
			rect->SetBarnDoorAngle(barnAngle);
		}

		float barnLength = rect->GetBarnDoorLength();
		if (DragFloat("Barn Door Length (m)", &barnLength, 0.01f, 0.0f, 10.0f))
		{
			rect->SetBarnDoorLength(barnLength);
		}
	}
}

// ============================================================
//  Exponential Height Fog (Details)
//  UExponentialHeightFogComponent の全プロパティ  + Volumetric Fog + レンダラ設定。
//  編集は全て公開セッター経由 -> MarkRenderStateDirty -> 次フレームに
//  FScene の SceneInfo が再スナップショットされる。
// ============================================================
// ------------------------------------------------------------
//  Heterogeneous Volume (UHeterogeneousVolumeComponent)
//  ボリュームの設定 / 雲の形 (密度ベイクの入力) / マテリアル / レンダラ設定。
//  形の変更は密度の再ベイク + ライティングキャッシュの更新を起こす
//  (どちらもコンピュートなのでドラッグ中も追従する)。
// ------------------------------------------------------------
void ImGuiManager::DrawHeterogeneousVolumeSection(UHeterogeneousVolumeComponent* Component)
{
	if (!Component)
		return;

	if (!CollapsingHeader("Heterogeneous Volume", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	TextDisabled("Unit box [-1,1]^3. Scale = half extents [m]. Lit by the sun + sky.");

	// ---- 密度のソース (Sparse Volume Texture の代わり) ----
	{
		static const char* sourceNames[] = { "Procedural Cloud (static)", "Procedural Fire (animated)" };
		int source = (int)Component->GetVolumeSource();
		if (Combo("Volume Source", &source, sourceNames, IM_ARRAYSIZE(sourceNames)))
		{
			Component->SetVolumeSource((EHeterogeneousVolumeSource)source);
		}
	}
	const bool bFireSource = (Component->GetVolumeSource() == EHeterogeneousVolumeSource::ProceduralFire);

	// ---- UHeterogeneousVolumeComponent の同名プロパティ ----
	{
		const XMUINT3 resolution = Component->GetVolumeResolution();
		int r[3] = { (int)resolution.x, (int)resolution.y, (int)resolution.z };
		// 入力確定時だけ反映する (テクスチャを作り直すため)
		if (InputInt3("Volume Resolution", r, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			Component->SetVolumeResolution(XMUINT3(
				(unsigned int)(r[0] < 16 ? 16 : r[0]),
				(unsigned int)(r[1] < 16 ? 16 : r[1]),
				(unsigned int)(r[2] < 16 ? 16 : r[2])));
		}

		float stepFactor = Component->GetStepFactor();
		if (DragFloat("Step Factor", &stepFactor, 0.01f, 0.25f, 8.0f))
		{
			Component->SetStepFactor(stepFactor);
		}

		float shadowStepFactor = Component->GetShadowStepFactor();
		if (DragFloat("Shadow Step Factor", &shadowStepFactor, 0.01f, 0.25f, 8.0f))
		{
			Component->SetShadowStepFactor(shadowStepFactor);
		}

		float shadowBiasFactor = Component->GetShadowBiasFactor();
		if (DragFloat("Shadow Bias Factor", &shadowBiasFactor, 0.01f, 0.0f, 4.0f))
		{
			Component->SetShadowBiasFactor(shadowBiasFactor);
		}

		float lightingDownsample = Component->GetLightingDownsampleFactor();
		if (DragFloat("Lighting Downsample Factor", &lightingDownsample, 0.05f, 1.0f, 8.0f))
		{
			Component->SetLightingDownsampleFactor(lightingDownsample);
		}
	}

	// ---- 炎の形と動き (密度 + 熱のベイクの入力。毎フレームベイクされる) ----
	if (bFireSource && TreeNodeEx("Fire Shape (procedural density + heat)", ImGuiTreeNodeFlags_DefaultOpen))
	{
		FProceduralFireParams fire = Component->GetFireParams();
		bool changed = false;

		int seed = (int)fire.Seed;
		if (InputInt("Seed", &seed))
		{
			fire.Seed = (unsigned int)(seed < 0 ? 0 : seed);
			changed = true;
		}

		bool animate = (fire.bAnimate != 0);
		if (Checkbox("Animate", &animate))
		{
			fire.bAnimate = animate ? 1 : 0;
			changed = true;
		}

		Separator(); TextDisabled("Shape (box space: bottom = fire bed)");
		changed |= SliderFloat("Base Radius", &fire.BaseRadius, 0.05f, 1.0f);
		changed |= SliderFloat("Tip Radius Scale", &fire.TipRadiusScale, 0.0f, 1.0f);
		changed |= SliderFloat("Taper Power", &fire.TaperPower, 0.05f, 4.0f);
		changed |= SliderFloat("Flame Height", &fire.FlameHeight, 0.05f, 1.0f);
		changed |= SliderFloat("Turbulence (sway)", &fire.Turbulence, 0.0f, 1.0f);

		Separator(); TextDisabled("Erosion noise (4D Perlin FBM)");
		changed |= DragFloat("Noise Frequency [1/m]", &fire.NoiseFrequency, 0.02f, 0.05f, 32.0f);
		changed |= SliderInt("Noise Octaves", &fire.NoiseOctaves, 1, 5);
		changed |= SliderFloat("Noise Strength", &fire.NoiseStrength, 0.0f, 3.0f);
		changed |= SliderFloat("Height Erosion", &fire.HeightErosion, 0.0f, 6.0f);

		Separator(); TextDisabled("Motion");
		changed |= DragFloat("Rise Speed [m/s]", &fire.RiseSpeed, 0.02f, 0.0f, 20.0f);
		changed |= DragFloat("Evolution Speed [1/s]", &fire.EvolutionSpeed, 0.02f, 0.0f, 20.0f);

		Separator(); TextDisabled("Heat / soot / smoke");
		changed |= SliderFloat("Heat Gain", &fire.HeatGain, 0.0f, 6.0f);
		changed |= SliderFloat("Flame Opacity", &fire.FlameOpacity, 0.0f, 3.0f);
		changed |= SliderFloat("Smoke Density", &fire.SmokeDensity, 0.0f, 2.0f);
		changed |= SliderFloat("Smoke Start", &fire.SmokeStart, 0.0f, 1.0f);

		if (changed)
		{
			Component->SetFireParams(fire);
		}
		TreePop();
	}

	// ---- 雲の形 (密度ベイクの入力) ----
	if (!bFireSource && TreeNodeEx("Cloud Shape (procedural density)", ImGuiTreeNodeFlags_DefaultOpen))
	{
		FProceduralCloudParams cloud = Component->GetCloudParams();
		bool changed = false;

		int seed = (int)cloud.Seed;
		if (InputInt("Seed", &seed))
		{
			cloud.Seed = (unsigned int)(seed < 0 ? 0 : seed);
			changed = true;
		}
		SameLine();
		if (Button("Randomize"))
		{
			cloud.Seed = cloud.Seed * 747796405u + 2891336453u;
			cloud.Seed = (cloud.Seed >> 8) & 0xFFFFu;
			changed = true;
		}

		changed |= SliderInt("Puffs", &cloud.NumPuffs, 1, (int)FProceduralCloudParams::MaxPuffs);
		changed |= DragFloatRange2("Puff Radius Min / Max", &cloud.PuffRadiusMin, &cloud.PuffRadiusMax, 0.005f, 0.05f, 1.0f);
		changed |= SliderFloat("Spread", &cloud.Spread, 0.0f, 1.0f);
		changed |= SliderFloat("Tower Height", &cloud.TowerHeight, 0.0f, 1.0f);
		changed |= SliderFloat("Bottom Height", &cloud.BottomHeight, -1.0f, 0.5f);
		changed |= SliderFloat("Bottom Softness", &cloud.BottomSoftness, 0.001f, 0.3f);
		changed |= SliderFloat("Smooth Union", &cloud.SmoothUnion, 0.001f, 0.4f);
		changed |= SliderFloat("Edge Softness", &cloud.EdgeSoftness, 0.002f, 0.3f);

		Separator(); TextDisabled("Billow (Worley / Perlin)");
		changed |= DragFloat("Billow Frequency", &cloud.BillowFrequency, 0.02f, 0.1f, 32.0f);
		changed |= SliderFloat("Billow Strength", &cloud.BillowStrength, 0.0f, 0.3f);
		changed |= SliderInt("Billow Octaves", &cloud.BillowOctaves, 1, 5);
		changed |= SliderFloat("Billow Perlin Mix", &cloud.BillowPerlinMix, 0.0f, 1.0f);

		Separator(); TextDisabled("Detail erosion (Worley)");
		changed |= DragFloat("Detail Frequency", &cloud.DetailFrequency, 0.05f, 0.1f, 64.0f);
		changed |= SliderFloat("Detail Strength", &cloud.DetailStrength, 0.0f, 0.15f);
		changed |= SliderInt("Detail Octaves", &cloud.DetailOctaves, 1, 4);

		changed |= SliderFloat("Density Variation", &cloud.DensityVariation, 0.0f, 1.0f);

		if (changed)
		{
			Component->SetCloudParams(cloud);
		}
		TreePop();
	}

	// ---- マテリアル (Volume ドメイン) ----
	if (TreeNodeEx("Material (Volume domain)", ImGuiTreeNodeFlags_DefaultOpen))
	{
		FHeterogeneousVolumeMaterial material = Component->GetVolumeMaterial();
		bool changed = false;

		changed |= ColorEdit3("Albedo", &material.Albedo.x, ImGuiColorEditFlags_Float);
		changed |= DragFloat("Extinction [1/m]", &material.Extinction, 0.01f, 0.0f, 100.0f);
		changed |= ColorEdit3("Emissive Color [/m]", &material.Emissive.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);

		// 黒体放射: 密度ボリュームの熱 (炎のソースだけが持つ) を温度へ写して発光させる
		Separator(); TextDisabled("Blackbody emission (heat channel -> temperature)");
		changed |= DragFloatRange2("Temperature Min / Max [K]", &material.BlackbodyTemperatureMin, &material.BlackbodyTemperatureMax,
			5.0f, 300.0f, 12000.0f, "%.0f");
		changed |= DragFloat("Blackbody Intensity [/m]", &material.BlackbodyIntensity, 0.1f, 0.0f, 10000.0f);

		Separator(); TextDisabled("Phase function (dual-lobe HG)");
		changed |= SliderFloat("Phase G Forward", &material.PhaseGForward, 0.0f, 0.95f);
		changed |= SliderFloat("Phase G Backward", &material.PhaseGBackward, -0.95f, 0.0f);
		changed |= SliderFloat("Forward Lobe Weight", &material.PhaseForwardWeight, 0.0f, 1.0f);

		Separator(); TextDisabled("Multiple scattering (octaves)");
		changed |= SliderInt("Octaves", &material.MultiScatteringOctaves, 1, 4);
		changed |= SliderFloat("Contribution", &material.MultiScatteringContribution, 0.0f, 1.0f);
		changed |= SliderFloat("Occlusion", &material.MultiScatteringOcclusion, 0.0f, 1.0f);
		changed |= SliderFloat("Eccentricity", &material.MultiScatteringEccentricity, 0.0f, 1.0f);

		Separator(); TextDisabled("Lighting");
		changed |= DragFloat("Directional Light Intensity Scale", &material.DirectionalLightIntensityScale, 0.01f, 0.0f, 100.0f);
		changed |= DragFloat("Ambient Intensity (Sky/IBL)", &material.AmbientIntensity, 0.01f, 0.0f, 100.0f);
		changed |= SliderFloat("Ambient Occlusion Scale", &material.AmbientOcclusionScale, 0.0f, 2.0f);
		changed |= SliderFloat("Ground Bounce", &material.GroundBounce, 0.0f, 1.0f);

		if (changed)
		{
			Component->SetVolumeMaterial(material);
		}
		TreePop();
	}

	// ---- レンダラ設定 (r.HeterogeneousVolumes.*) ----
	FHeterogeneousVolumeRenderer* renderer = m_SceneRenderer ? m_SceneRenderer->GetHeterogeneousVolumeRenderer() : nullptr;
	if (renderer && TreeNodeEx("Renderer", 0))
	{
		FHeterogeneousVolumeRenderer::Params& params = renderer->GetParams();
		const FHeterogeneousVolumeRenderer::Stats& stats = renderer->GetStats();

		Text("Volumes drawn : %u", stats.NumVolumes);
		Text("Volume Memory : %.1f MB (density R16F + lighting cache RGBA16F)",
			(double)stats.VolumeMemoryBytes / (1024.0 * 1024.0));
		Text("Density bakes : %u (this frame %u)", stats.TotalDensityBakes, stats.NumDensityBakes);
		Text("Lighting cache updates : %u (this frame %u)", stats.TotalLightingCacheUpdates, stats.NumLightingCacheUpdates);

		Checkbox("Enable", &params.bEnable);
		Checkbox("Jitter", &params.bJitter);
		SliderInt("Max Step Count", &params.MaxStepCount, 8, 512);
		SliderInt("Max Shadow Step Count", &params.MaxShadowStepCount, 4, 128);
		SliderInt("Ambient Step Count", &params.AmbientStepCount, 2, 32);
		Checkbox("Indirect Lighting (Sky)", &params.bIndirectLighting);
		Checkbox("Apply Height Fog / Volumetric Fog", &params.bApplyFog);

		TreePop();
	}
}

// ------------------------------------------------------------
//  焚き火 (ACampfire): ライトのゆらぎ。炎は C1 (Heterogeneous Volume)、
//  明かりは C2 (Point Light) のコンポーネントを選んで編集する
// ------------------------------------------------------------
void ImGuiManager::DrawSeaSection(ASea* Sea)
{
	if (!Sea)
		return;

	if (!CollapsingHeader("Sea (7c)", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	FSeaParams p = Sea->GetSeaParams();
	bool changed = false;
	TextDisabled("Translucent plane at the terrain sea level. Colour / opacity / roughness: material slot 0 of C0.");
	TextDisabled("Water level: %.2f m", Sea->GetWaterLevelWorldY());
	changed |= ImGui::Checkbox("Follow Terrain Sea Level", &p.bFollowTerrain);
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Use the first ATerrain's Sea Level (world Y). Off = Height below.");
	if (!p.bFollowTerrain)
	{
		changed |= ImGui::DragFloat("Height (m)", &p.Height, 0.05f, -1000.0f, 1000.0f, "%.2f");
	}
	changed |= ImGui::DragFloat("Size (m)", &p.Size, 1.0f, 0.0f, 100000.0f, "%.0f");
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Side length of the water plane. 0 = 1.5 x the terrain.");
	int sub = static_cast<int>(p.Subdivisions);
	if (ImGui::SliderInt("Subdivisions", &sub, 1, 1024)) { p.Subdivisions = static_cast<unsigned int>(sub); changed = true; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Grid resolution. The water depth is baked per vertex (shoreline fade / deep tint).");
	changed |= ImGui::SliderFloat("Depth Fade (m)", &p.DepthFade, 0.01f, 20.0f, "%.2f");
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Opacity ramps from 0 at the shoreline to full at this water depth.");
	changed |= ImGui::SliderFloat("Deep Depth (m)", &p.DeepDepth, 0.01f, 100.0f, "%.1f");
	changed |= ImGui::ColorEdit3("Deep Tint", &p.DeepTint.x, ImGuiColorEditFlags_Float);
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Vertex colour reached at Deep Depth (multiplies the material base colour).");
	changed |= ImGui::DragFloat("Wave Tiling", &p.WaveTiling, 0.1f, 0.0f, 10000.0f, "%.1f");
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Repeats of the ripple normal map across the whole plane.");
	if (changed)
	{
		Sea->SetSeaParams(p);
	}
	if (ImGui::Button("Reset Material"))
	{
		Sea->ApplyDefaultMaterial();
	}
}

void ImGuiManager::DrawCampfireSection(ACampfire* Campfire)
{
	if (!Campfire)
		return;

	if (!CollapsingHeader("Campfire", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	TextDisabled("C0 = wood + stones, C1 = flame (Heterogeneous Volume), C2 = light.");

	float flickerAmount = Campfire->GetFlickerAmount();
	if (SliderFloat("Light Flicker Amount", &flickerAmount, 0.0f, 0.95f))
	{
		Campfire->SetFlickerAmount(flickerAmount);
	}

	float flickerSpeed = Campfire->GetFlickerSpeed();
	if (DragFloat("Light Flicker Speed [rad/s]", &flickerSpeed, 0.05f, 0.0f, 60.0f))
	{
		Campfire->SetFlickerSpeed(flickerSpeed);
	}
}

void ImGuiManager::DrawExponentialHeightFogActorSection(AExponentialHeightFog* Fog)
{
	if (!Fog)
		return;

	// AExponentialHeightFog::bEnabled (コンポーネントの可視性 = FScene 登録に委譲)
	bool enabled = Fog->IsEnabled();
	if (Checkbox("Enabled (Fog Actor)", &enabled))
	{
		Fog->SetEnabled(enabled);
	}
}

void ImGuiManager::DrawExponentialHeightFogSection(UExponentialHeightFogComponent* Component)
{
	if (!Component)
		return;

	UExponentialHeightFogComponent* fog = Component;

	// ---- Exponential Height Fog Component ----
	if (CollapsingHeader("Exponential Height Fog", ImGuiTreeNodeFlags_DefaultOpen))
	{
		TextDisabled("Fog height = component world Y. Values are in meters.");

		float density = fog->GetFogDensity();
		if (DragFloat("Fog Density", &density, 0.001f, 0.0f, 10.0f, "%.4f"))
		{
			fog->SetFogDensity(density);
		}

		float falloff = fog->GetFogHeightFalloff();
		if (DragFloat("Fog Height Falloff", &falloff, 0.001f, 0.0f, 10.0f, "%.4f"))
		{
			fog->SetFogHeightFalloff(falloff);
		}

		// ---- Second Fog Data ----
		if (TreeNodeEx("Second Fog Data", ImGuiTreeNodeFlags_DefaultOpen))
		{
			const FExponentialHeightFogData& second = fog->GetSecondFogData();

			float density2 = second.FogDensity;
			if (DragFloat("Fog Density##2", &density2, 0.001f, 0.0f, 10.0f, "%.4f"))
			{
				fog->SetSecondFogDensity(density2);
			}

			float falloff2 = second.FogHeightFalloff;
			if (DragFloat("Fog Height Falloff##2", &falloff2, 0.001f, 0.0f, 10.0f, "%.4f"))
			{
				fog->SetSecondFogHeightFalloff(falloff2);
			}

			float offset2 = second.FogHeightOffset;
			if (DragFloat("Fog Height Offset (m)##2", &offset2, 0.1f, -10000.0f, 10000.0f))
			{
				fog->SetSecondFogHeightOffset(offset2);
			}

			TreePop();
		}

		XMFLOAT3 inscattering = fog->GetFogInscatteringLuminance();
		if (ColorEdit3("Fog Inscattering Luminance", &inscattering.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
		{
			fog->SetFogInscatteringLuminance(inscattering);
		}

		// ---- Inscattering Texture (キューブマップ = IBL の空) ----
		bool useCubemap = fog->GetInscatteringColorCubemap();
		if (Checkbox("Inscattering Color Cubemap (IBL Sky)", &useCubemap))
		{
			fog->SetInscatteringColorCubemap(useCubemap);
		}
		if (useCubemap)
		{
			float angle = fog->GetInscatteringColorCubemapAngle();
			if (SliderFloat("Inscattering Color Cubemap Angle", &angle, 0.0f, 360.0f))
			{
				fog->SetInscatteringColorCubemapAngle(angle);
			}

			XMFLOAT3 tint = fog->GetInscatteringTextureTint();
			if (ColorEdit3("Inscattering Texture Tint", &tint.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
			{
				fog->SetInscatteringTextureTint(tint);
			}

			float fullyDir = fog->GetFullyDirectionalInscatteringColorDistance();
			if (DragFloat("Fully Directional Inscattering Color Distance (m)", &fullyDir, 1.0f, 0.0f, 100000.0f))
			{
				fog->SetFullyDirectionalInscatteringColorDistance(fullyDir);
			}

			float nonDir = fog->GetNonDirectionalInscatteringColorDistance();
			if (DragFloat("Non Directional Inscattering Color Distance (m)", &nonDir, 0.1f, 0.0f, 100000.0f))
			{
				fog->SetNonDirectionalInscatteringColorDistance(nonDir);
			}

			TextDisabled("(Directional Inscattering is disabled while the cubemap is used)");
		}
	}

	// ---- Directional Inscattering ----
	if (CollapsingHeader("Directional Inscattering", ImGuiTreeNodeFlags_DefaultOpen))
	{
		float exponent = fog->GetDirectionalInscatteringExponent();
		if (DragFloat("Directional Inscattering Exponent", &exponent, 0.1f, 0.0f, 1000.0f))
		{
			fog->SetDirectionalInscatteringExponent(exponent);
		}

		float startDistance = fog->GetDirectionalInscatteringStartDistance();
		if (DragFloat("Directional Inscattering Start Distance (m)", &startDistance, 0.5f, 0.0f, 100000.0f))
		{
			fog->SetDirectionalInscatteringStartDistance(startDistance);
		}

		XMFLOAT3 luminance = fog->GetDirectionalInscatteringLuminance();
		if (ColorEdit3("Directional Inscattering Luminance", &luminance.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
		{
			fog->SetDirectionalInscatteringLuminance(luminance);
		}
	}

	// ---- Distance ----
	if (CollapsingHeader("Distance", ImGuiTreeNodeFlags_DefaultOpen))
	{
		float maxOpacity = fog->GetFogMaxOpacity();
		if (SliderFloat("Fog Max Opacity", &maxOpacity, 0.0f, 1.0f))
		{
			fog->SetFogMaxOpacity(maxOpacity);
		}

		float startDistance = fog->GetStartDistance();
		if (DragFloat("Start Distance (m)", &startDistance, 0.5f, 0.0f, 100000.0f))
		{
			fog->SetStartDistance(startDistance);
		}

		float endDistance = fog->GetEndDistance();
		if (DragFloat("End Distance (m, 0 = off)", &endDistance, 0.5f, 0.0f, 100000.0f))
		{
			fog->SetEndDistance(endDistance);
		}

		float cutoff = fog->GetFogCutoffDistance();
		if (DragFloat("Fog Cutoff Distance (m, 0 = off)", &cutoff, 0.5f, 0.0f, 100000.0f))
		{
			fog->SetFogCutoffDistance(cutoff);
		}
	}

	// ---- Volumetric Fog ----
	if (CollapsingHeader("Volumetric Fog", ImGuiTreeNodeFlags_DefaultOpen))
	{
		// ラベルは CollapsingHeader ("Volumetric Fog") と ID が衝突しないよう別名にする
		bool volumetric = fog->GetVolumetricFog();
		if (Checkbox("Enable Volumetric Fog", &volumetric))
		{
			fog->SetVolumetricFog(volumetric);
		}

		if (volumetric)
		{
			float g = fog->GetVolumetricFogScatteringDistribution();
			if (SliderFloat("Scattering Distribution (g)", &g, -0.99f, 0.99f))
			{
				fog->SetVolumetricFogScatteringDistribution(g);
			}

			XMFLOAT3 albedo = fog->GetVolumetricFogAlbedo();
			if (ColorEdit3("Albedo", &albedo.x, ImGuiColorEditFlags_Float))
			{
				fog->SetVolumetricFogAlbedo(albedo);
			}

			XMFLOAT3 emissive = fog->GetVolumetricFogEmissive();
			if (ColorEdit3("Emissive", &emissive.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
			{
				fog->SetVolumetricFogEmissive(emissive);
			}

			float extinction = fog->GetVolumetricFogExtinctionScale();
			if (DragFloat("Extinction Scale", &extinction, 0.01f, 0.0f, 100.0f))
			{
				fog->SetVolumetricFogExtinctionScale(extinction);
			}

			float viewDistance = fog->GetVolumetricFogDistance();
			if (DragFloat("View Distance (m)", &viewDistance, 0.5f, 1.0f, 10000.0f))
			{
				fog->SetVolumetricFogDistance(viewDistance);
			}

			float vStart = fog->GetVolumetricFogStartDistance();
			if (DragFloat("Start Distance (m)##vf", &vStart, 0.1f, 0.0f, 10000.0f))
			{
				fog->SetVolumetricFogStartDistance(vStart);
			}

			float nearFade = fog->GetVolumetricFogNearFadeInDistance();
			if (DragFloat("Near Fade In Distance (m)", &nearFade, 0.1f, 0.0f, 10000.0f))
			{
				fog->SetVolumetricFogNearFadeInDistance(nearFade);
			}

			float staticScattering = fog->GetVolumetricFogStaticLightingScatteringIntensity();
			if (DragFloat("Static Lighting Scattering Intensity (Sky/IBL)", &staticScattering, 0.01f, 0.0f, 100.0f))
			{
				fog->SetVolumetricFogStaticLightingScatteringIntensity(staticScattering);
			}

			bool overrideColors = fog->GetOverrideLightColorsWithFogInscatteringColors();
			if (Checkbox("Override Light Colors With Fog Inscattering Colors", &overrideColors))
			{
				fog->SetOverrideLightColorsWithFogInscatteringColors(overrideColors);
			}

			// ---- レンダラ設定 ([VolumetricFog] に永続化) ----
			FFogSceneRenderer* fogRenderer = m_SceneRenderer->GetFogRenderer();
			FVolumetricFog* volumetricFog = fogRenderer ? fogRenderer->GetVolumetricFog() : nullptr;
			if (volumetricFog && TreeNodeEx("Renderer", 0))
			{
				FVolumetricFog::Params& params = volumetricFog->GetParams();
				const FVolumetricFog::Stats& stats = volumetricFog->GetStats();

				Text("Froxel Grid : %u x %u x %u (%u froxels, %u px tiles)",
					stats.GridSizeX, stats.GridSizeY, stats.GridSizeZ, stats.NumFroxels,
					VOLUMETRIC_FOG_GRID_PIXEL_SIZE);
				Text("Volume Memory : %.1f MB (5 x RGBA16F)",
					(double)stats.NumFroxels * 8.0 * 5.0 / (1024.0 * 1024.0));
				TextDisabled(stats.bDispatchedThisFrame ? "Status: active" : "Status: idle");
				Text("Volume Materials : %u element(s) voxelized (max %u)",
					stats.NumVoxelizedElements, MAX_VOXELIZE_VOLUME_ELEMENTS);

				Checkbox("Temporal Reprojection", &params.bTemporalReprojection);
				Checkbox("Jitter", &params.bJitter);
				SliderFloat("History Weight", &params.HistoryWeight, 0.0f, 0.99f);
				SliderFloat("Inverse Squared Light Distance Bias Scale", &params.InverseSquaredLightDistanceBiasScale, 0.0f, 10.0f);

				if (Button("Reset Renderer Settings"))
				{
					m_Settings->ResetVolumetricFog();
				}

				TreePop();
			}
		}
	}
}

bool ImGuiManager::DrawMaterialEditor(Material& Mat)
{
	bool changed = false;

	// ---- Material Domain (UMaterial::MaterialDomain) ----
	// Surface はサーフェス系のパス、Volume は Volumetric Fog へのボクセル化
	// (FVolumetricFog::VoxelizeFogVolumePrimitives)。Volume のときは Volume 用の
	// 入力だけを出す (Blend Mode / BaseColor などサーフェスの入力は使われない)
	static const char* domainNames[] = { "Surface", "Volume" };
	int domain = (int)Mat.GetMaterialDomain();
	if (Combo("Material Domain", &domain, domainNames, IM_ARRAYSIZE(domainNames)))
	{
		Mat.SetMaterialDomain((EMaterialDomain)domain);
		changed = true;
	}

	if (Mat.IsVolumeDomain())
	{
		TextDisabled("Voxelized into Volumetric Fog (needs Exponential Height Fog with Volumetric Fog on)");

		FVolumeMaterialParameters& v = Mat.VolumeParams;

		// 形状 (EVolumeShape): プリミティブの境界ボックス (OBB) か境界球
		static const char* shapeNames[] = { "Box (Bounds)", "Sphere (Bounds)" };
		int shape = (int)Mat.GetVolumeShape();
		if (Combo("Volume Shape", &shape, shapeNames, IM_ARRAYSIZE(shapeNames)))
		{
			Mat.SetVolumeShape((EVolumeShape)shape);
			changed = true;
		}

		// ---- Material 出力ピン (Albedo / Emissive Color / Extinction / Ambient Occlusion) ----
		changed |= ColorEdit3("Albedo (Color)", &v.Albedo.x, ImGuiColorEditFlags_Float);
		changed |= ColorEdit3("Emissive Color [/m]", &v.Emissive.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		changed |= DragFloat("Extinction [1/m]", &v.ExtinctionParams.x, 0.01f, 0.0f, 100.0f);
		changed |= SliderFloat("Ambient Occlusion", &v.Albedo.w, 0.0f, 1.0f);
		changed |= SliderFloat("Edge Falloff", &v.ExtinctionParams.w, 0.0f, 1.0f);

		// ---- Fbm Perlin noise (マテリアル関数) -> Multiply -> Power -> Extinction ----
		if (TreeNodeEx("Noise (Fbm Perlin noise)", ImGuiTreeNodeFlags_DefaultOpen))
		{
			bool useNoise = v.NoiseParams.w > 0.5f;
			if (Checkbox("Use Noise", &useNoise))
			{
				v.NoiseParams.w = useNoise ? 1.0f : 0.0f;
				changed = true;
			}

			static const char* dimensionNames[] = { "2D (XZ plane)", "3D", "4D (3D + Evolution)" };
			int dimension = Mat.GetVolumeNoiseDimension() - 2;
			if (Combo("Dimension", &dimension, dimensionNames, IM_ARRAYSIZE(dimensionNames)))
			{
				Mat.SetVolumeNoiseDimension(dimension + 2);
				changed = true;
			}

			// Position = (WorldPos + OffsetSpeed x Time) x Scale がそのままノイズ空間 (格子 1 セル = 1.0)
			changed |= DragFloat3("Scale [1/m] (lattice cells per meter)", &v.NoiseScale.x, 0.01f, 0.0f, 100.0f);
			changed |= DragFloat3("Offset Speed [m/s]", &v.NoiseOffsetSpeed.x, 0.01f, -10.0f, 10.0f);
			changed |= DragFloat("Evolution Speed [1/s]", &v.NoiseOffsetSpeed.w, 0.01f, 0.0f, 100.0f);

			int octaves = (int)(v.NoiseParams.x + 0.5f);
			if (SliderInt("Octaves", &octaves, 1, 8))
			{
				v.NoiseParams.x = (float)octaves;
				changed = true;
			}
			changed |= DragFloat("Lacunarity", &v.NoiseParams.y, 0.01f, 1.0f, 8.0f);
			changed |= SliderFloat("Gain", &v.NoiseScale.w, 0.0f, 1.0f);

			changed |= DragFloat("Multiply", &v.ExtinctionParams.y, 0.01f, 0.0f, 10.0f);
			changed |= DragFloat("Power", &v.ExtinctionParams.z, 0.01f, 0.01f, 16.0f);

			TreePop();
		}

		return changed;
	}

	// ---- Blend Mode / Two Sided ----
	// Opaque / Masked はベースパス (G-Buffer)、Translucent / Additive は
	// トランスルーセンシーパス (SceneColor へフォワード合成) で描かれる。
	static const char* blendModeNames[] = { "Opaque", "Masked", "Translucent", "Additive" };
	int blendMode = (int)Mat.Params.BlendMode;
	if (Combo("Blend Mode", &blendMode, blendModeNames, IM_ARRAYSIZE(blendModeNames)))
	{
		Mat.Params.BlendMode = (EBlendMode)blendMode;
		changed = true;
	}

	bool twoSided = Mat.IsTwoSided();
	if (Checkbox("Two Sided", &twoSided))
	{
		Mat.SetTwoSided(twoSided);
		changed = true;
	}

	// ---- Responsive AA (UMaterial::bEnableResponsiveAA) ----
	// Translucent / Additive のみ: TAA が Responsive AA マスクの画素の現フレーム重みを 0.25 に上げ、
	// 動く半透明 (深度もベロシティも書かない) の残像を短くする。変更は呼び出し側がプロキシを再生成する
	if (IsTranslucentBlendMode(Mat.Params.BlendMode))
	{
		bool responsiveAA = Mat.ShouldEnableResponsiveAA();
		if (Checkbox("Responsive AA", &responsiveAA))
		{
			Mat.SetEnableResponsiveAA(responsiveAA);
			changed = true;
		}
	}
	else
	{
		TextDisabled("Responsive AA (Translucent / Additive only)");
	}

	// Masked のみ: OpacityMask の clip しきい値
	if (IsMaskedBlendMode(Mat.Params.BlendMode))
	{
		changed |= SliderFloat("Opacity Mask Clip Value", &Mat.Params.OpacityMaskClipValue, 0.0f, 1.0f);
	}

	// Translucent / Additive のみ: 不透明度
	if (IsTranslucentBlendMode(Mat.Params.BlendMode))
	{
		changed |= SliderFloat("Opacity", &Mat.Params.Opacity, 0.0f, 1.0f);
	}

	changed |= ColorEdit4("Base Color", &Mat.Params.BaseColor.x, ImGuiColorEditFlags_Float);
	changed |= ColorEdit4("Emission", &Mat.Params.EmissionColor.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
	changed |= SliderFloat("Metallic", &Mat.Params.Metallic, 0.0f, 1.0f);
	changed |= SliderFloat("Specular", &Mat.Params.Specular, 0.0f, 1.0f);
	changed |= SliderFloat("Roughness", &Mat.Params.Roughness, 0.0f, 1.0f);
	changed |= SliderFloat("Normal Weight", &Mat.Params.NormalWeight, 0.0f, 2.0f);

	bool unlit = (Mat.Params.Unlit != FALSE);
	if (Checkbox("Unlit", &unlit))
	{
		Mat.Params.Unlit = unlit ? TRUE : FALSE;
		changed = true;
	}

	// ============================================================
	//  Substrate Slab BSDF
	//  bUseSubstrate で Slab ワークフローに切り替える。レガシーの
	//  Metallic / Specular は無視され、F0 / F90 が界面を定義する。
	// ============================================================
	if (CollapsingHeader("Substrate (Slab BSDF)"))
	{
		bool useSubstrate = Mat.IsSubstrateEnabled();
		if (Checkbox("Use Substrate", &useSubstrate))
		{
			Mat.SetUseSubstrate(useSubstrate);
			changed = true;
		}

		if (Mat.IsSubstrateEnabled())
		{
			changed |= ColorEdit3("Diffuse Albedo", &Mat.Params.SubstrateDiffuseAlbedo.x, ImGuiColorEditFlags_Float);
			changed |= ColorEdit3("F0", &Mat.Params.SubstrateF0.x, ImGuiColorEditFlags_Float);
			changed |= ColorEdit3("F90", &Mat.Params.SubstrateF90.x, ImGuiColorEditFlags_Float);
			changed |= SliderFloat("Anisotropy", &Mat.Params.SubstrateAnisotropy, -1.0f, 1.0f);

			// ---- Sub-Surface (SUBSTRATE_SSS_TYPE_* と 1:1) ----
			// Diffusion / Diffusion Profile はスクリーン空間拡散パス
			// 非対応環境のため非散乱にフォールバックする。
			static const char* sssTypeNames[] =
			{
				"None", "Wrap", "Two Sided Wrap",
				"Diffusion", "Diffusion Profile", "Simple Volume",
			};
			int sssType = (int)Mat.Params.SubstrateSSSType;
			if (Combo("Sub-Surface Type", &sssType, sssTypeNames, IM_ARRAYSIZE(sssTypeNames)))
			{
				Mat.SetSubstrateSSSType((ESubstrateSSSType)sssType);
				changed = true;
			}

			if (Mat.Params.SubstrateSSSType != ESubstrateSSSType::None)
			{
				// MFP は Transmittance Color + Thickness から導出される
				// (TransmittanceToMeanFreePath, Substrate.hlsl)
				// Transmittance Color = 「参照厚 1cm を通過したときの透過率」。
				// Thickness が濃度スケール: 1cm でこの色が厳密に実現され、
				// 2cm で T^2 (濃い)、0.5cm で √T (透ける)
				changed |= ColorEdit3("Transmittance Color", &Mat.Params.SubstrateTransmittanceColor.x, ImGuiColorEditFlags_Float);
				changed |= SliderFloat("Phase Anisotropy (g)", &Mat.Params.SubstrateSSSPhaseAnisotropy, -0.99f, 0.99f);
			}

			// 下限 0.001cm はシェーダ側 SUBSTRATE_MIN_THICKNESS_CM と同値
			changed |= DragFloat("Thickness (cm)", &Mat.Params.SubstrateThickness, 0.001f, 0.001f, 100.0f, "%.4f");

			bool isThin = (Mat.Params.SubstrateIsThin != FALSE);
			if (Checkbox("Is Thin Surface", &isThin))
			{
				Mat.Params.SubstrateIsThin = isThin ? TRUE : FALSE;
				changed = true;
			}

			// ---- 第 2 スペキュラローブ ----
			changed |= SliderFloat("Second Roughness", &Mat.Params.SubstrateSecondRoughness, 0.0f, 1.0f);
			changed |= SliderFloat("Second Roughness Weight", &Mat.Params.SubstrateSecondRoughnessWeight, 0.0f, 1.0f);

			// ---- ファズ (布・産毛) ----
			changed |= SliderFloat("Fuzz Amount", &Mat.Params.SubstrateFuzzColor.w, 0.0f, 1.0f);
			changed |= ColorEdit3("Fuzz Color", &Mat.Params.SubstrateFuzzColor.x, ImGuiColorEditFlags_Float);
			changed |= SliderFloat("Fuzz Roughness", &Mat.Params.SubstrateFuzzRoughness, 0.01f, 1.0f);
		}
	}

	// ============================================================
	//  Refraction
	//  BLEND_Translucent のみ有効 (Additive は対象外)。
	// ============================================================
	if (CollapsingHeader("Refraction"))
	{
		static const char* refractionNames[] =
		{
			"None", "Index Of Refraction", "Pixel Normal Offset", "2D Offset",
		};
		int refractionMethod = (int)Mat.Params.RefractionMethod;
		if (Combo("Refraction Method", &refractionMethod, refractionNames, IM_ARRAYSIZE(refractionNames)))
		{
			Mat.SetRefractionMethod((ERefractionMethod)refractionMethod);
			changed = true;
		}

		if (Mat.Params.RefractionMethod != ERefractionMethod::None)
		{
			if (Mat.Params.BlendMode != EBlendMode::BLEND_Translucent)
			{
				TextDisabled("(requires Blend Mode = Translucent)");
			}

			switch (Mat.Params.RefractionMethod)
			{
			case ERefractionMethod::IndexOfRefraction:
			{
				// ---- Index Of Refraction From F0 ----
				// Substrate では界面を F0 が定義するため、IOR も同じ F0
				// から導出して整合させられる (誘電体逆変換)
				bool useF0 = Mat.IsRefractionUseF0();
				if (Checkbox("Index Of Refraction From F0", &useF0))
				{
					Mat.SetRefractionUseF0(useF0);
					changed = true;
				}

				if (Mat.IsRefractionUseF0())
				{
					if (Mat.IsSubstrateEnabled())
					{
						// シェーダと同一式: DielectricF0ToIor(F0RGBToF0(F0))
						const XMFLOAT4& f0 = Mat.Params.SubstrateF0;
						float f0Avg = (f0.x + f0.y + f0.z) / 3.0f;
						f0Avg = (f0Avg < 0.0f) ? 0.0f : ((f0Avg > 0.99f) ? 0.99f : f0Avg);
						const float sqrtF0 = sqrtf(f0Avg);
						const float derivedIOR = (1.0f + sqrtF0) / (1.0f - sqrtF0);
						Text("Derived IOR: %.3f (from Substrate F0)", derivedIOR);
					}
					else
					{
						// レガシー経路は Slab F0 を持たないため手入力値のまま
						TextDisabled("(requires Use Substrate; manual IOR is used)");
						changed |= SliderFloat("Index Of Refraction", &Mat.Params.RefractionData.x, 1.0f, 3.0f);
					}
				}
				else
				{
					// 1.0 = 空気 (無屈折), 1.33 = 水, 1.52 = ガラス
					changed |= SliderFloat("Index Of Refraction", &Mat.Params.RefractionData.x, 1.0f, 3.0f);
				}
				break;
			}
			case ERefractionMethod::PixelNormalOffset:
				changed |= SliderFloat("Refraction Strength", &Mat.Params.RefractionData.x, 0.0f, 3.0f);
				break;
			case ERefractionMethod::Offset2D:
				changed |= DragFloat2("Screen Offset (pixel)", &Mat.Params.RefractionData.x, 0.1f, -128.0f, 128.0f);
				break;
			default:
				break;
			}

			// 屈折先が「面の深度 + バイアス」より手前なら棄却する
			changed |= DragFloat("Refraction Depth Bias (m)", &Mat.Params.RefractionDepthBias, 0.01f, 0.0f, 10.0f);
		}
	}

	return changed;
}

// ============================================================
//  Procedural Tree (ATree)
//  FProceduralTreeParams を編集する。スライダー / 入力は離した時
//  (IsItemDeactivatedAfterEdit)、チェックボックス / コンボ / ボタンは
//  押した時に RequestRebuild() で再生成を予約する。実際の生成は次の Tick
//  (描画の外。メッシュ構築はコマンドリストをフラッシュするため)。
//  値はその場でアクターへ書き込まれるので Save Settings / INI には
//  編集中の値がそのまま入る。
//
//  グループ: 全体 (Seed / Preset) -> Crown -> Trunk & Bark -> Leaves ->
//  Clusters -> Leaf Shading -> Level 0..N。スライダーの範囲は
//  FProceduralTreeParams::Sanitize の丸め範囲に合わせてあるが、
//  CTRL+クリックの直接入力は AlwaysClamp を付けた項目 (Levels / Segments /
//  Radial Segments) 以外では範囲外も通る。それらは次の Tick の Sanitize で
//  丸まるだけで、この関数内で配列の添字になる値は Levels だけ
//  (表示数は shownLevels で別途 MaxLevels に丸める)。
// ============================================================
void ImGuiManager::DrawProceduralTreeSection(ATree* Tree)
{
	if (!Tree)
		return;
	if (!ImGui::CollapsingHeader("Procedural Tree", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	FProceduralTreeParams& p = Tree->GetTreeParams();
	const FProceduralTreeStats& stats = Tree->GetTreeStats();

	ImGui::Text("Stems %u (twig %u)  Leaves %u  Clusters %u  Tris %u (DF %u)  Gen %.1f ms  Rebuild %.1f ms",
		stats.NumStems, stats.NumTwigStems, stats.NumLeaves, stats.NumClusters, stats.NumTriangles,
		stats.NumDistanceFieldTriangles, stats.GenerateMs, stats.RebuildMs);
	if (Tree->IsRebuildPending())
	{
		ImGui::SameLine();
		ImGui::TextDisabled("(rebuilding...)");
	}

	bool rebuild = false;
	bool force = false;
	// Leaf Tint の ColorEdit を触ったアクター (比較にだけ使う。再生成は手が離れた後にまとめて 1 回)
	static ATree* s_LeafTintDirtyTree = nullptr;
	// スライダー / 入力用: 離した時に再生成
	auto Commit = [&]()
		{
			if (ImGui::IsItemDeactivatedAfterEdit())
				rebuild = true;
		};
	// 直前の項目にホバーしたときの説明
	auto Tip = [](const char* Text)
		{
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", Text);
		};

	// ---- 全体 ----
	{
		int seed = static_cast<int>(p.Seed);
		if (ImGui::InputInt("Seed", &seed))
		{
			p.Seed = static_cast<unsigned int>((seed < 0) ? 0 : seed);
		}
		Commit();
		ImGui::SameLine();
		if (ImGui::Button("Random"))
		{
			p.Seed = (static_cast<unsigned int>(GetTickCount()) ^ (p.Seed * 2654435761u + 0x9E3779B9u)) & 0x7FFFFFFFu;
			rebuild = true;
		}
	}
	{
		// Preset: 選ぶと Seed 以外の全パラメータを MakePreset の値に置き換えて再生成する。
		// パラメータ構造体に「現在のプリセット」は無いので、Seed を揃えたハッシュ比較で
		// 一致するプリセット名をプレビューに出す (どれとも一致しなければ Custom)
		static const char* const kPresetNames[static_cast<int>(ETreePreset::MAX)] = { "Oak 5 m", "Sapling (v1)" };
		const unsigned long long currentHash = p.ComputeHash();
		const char* preview = "Custom";
		for (int i = 0; i < static_cast<int>(ETreePreset::MAX); ++i)
		{
			FProceduralTreeParams preset = FProceduralTreeParams::MakePreset(static_cast<ETreePreset>(i));
			preset.Seed = p.Seed;
			if (preset.ComputeHash() == currentHash)
			{
				preview = kPresetNames[i];
				break;
			}
		}
		if (ImGui::BeginCombo("Preset", preview))
		{
			for (int i = 0; i < static_cast<int>(ETreePreset::MAX); ++i)
			{
				if (ImGui::Selectable(kPresetNames[i], preview == kPresetNames[i]))
				{
					const unsigned int keepSeed = p.Seed;
					p = FProceduralTreeParams::MakePreset(static_cast<ETreePreset>(i));
					p.Seed = keepSeed;
					rebuild = true;
				}
			}
			ImGui::EndCombo();
		}
		Tip("Replaces every Tree.* parameter except Seed with the preset and rebuilds.\nOak 5 m = v2 defaults (4 levels), Sapling = the v1 defaults with all v2 features neutral.\nShows Custom once any value differs from the presets.");
	}
	if (ImGui::Button("Rebuild"))
	{
		rebuild = true;
		force = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Reset Tree Materials"))
	{
		Tree->ApplyDefaultMaterials();	// 4 スロットをコンストラクタの既定値 (葉の Substrate 等) に戻す
	}
	ImGui::SameLine();
	ImGui::TextDisabled("applies on release / saved as Tree.* in INI");

	// ---- 樹冠 ----
	if (ImGui::TreeNodeEx("Crown", ImGuiTreeNodeFlags_DefaultOpen))
	{
		// CTRL+クリック入力は AlwaysClamp 無しだと範囲外を許すので必須 (この後 Level[Levels] を参照する)
		ImGui::SliderInt("Levels", &p.Levels, 1, FProceduralTreeParams::MaxLevels, "%d", ImGuiSliderFlags_AlwaysClamp); Commit();

		static const char* const kCrownShapeNames[static_cast<int>(ECrownShape::MAX)] =
		{
			"Conical", "Spherical", "Hemispherical", "Cylindrical",
			"Tapered Cylindrical", "Flame", "Inverse Conical", "Tend Flame",
		};
		int shape = static_cast<int>(p.CrownShape);
		if (shape < 0 || shape >= static_cast<int>(ECrownShape::MAX))
			shape = static_cast<int>(ECrownShape::Hemispherical);
		if (ImGui::Combo("Crown Shape", &shape, kCrownShapeNames, IM_ARRAYSIZE(kCrownShapeNames)))
		{
			p.CrownShape = static_cast<ECrownShape>(shape);
			rebuild = true;
		}
		Tip("Weber & Penn ShapeRatio: length distribution of the Level 1 branches along the trunk.");

		ImGui::SliderFloat("Prune Ratio", &p.PruneRatio, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("How much branches that leave the crown envelope are shortened (0 = never, 1 = clipped to the envelope). Branches are never removed.");
		ImGui::SliderFloat("Prune Width", &p.PruneWidth, 0.1f, 1.5f, "%.2f"); Commit();
		Tip("Maximum envelope radius as a fraction of the crown height.");
		ImGui::SliderFloat("Prune Width Peak", &p.PruneWidthPeak, 0.05f, 0.95f, "%.2f"); Commit();
		Tip("Height (fraction of the crown) where the envelope is widest.");
		ImGui::SliderFloat("Prune Power Low", &p.PrunePowerLow, 0.1f, 3.0f, "%.2f"); Commit();
		Tip("Envelope shape above the peak (power).");
		ImGui::SliderFloat("Prune Power High", &p.PrunePowerHigh, 0.1f, 3.0f, "%.2f"); Commit();
		Tip("Envelope shape below the peak (power).");
		ImGui::TreePop();
	}

	// ---- 幹 / 樹皮 ----
	if (ImGui::TreeNodeEx("Trunk & Bark", 0))
	{
		ImGui::SliderFloat("Trunk Flare", &p.TrunkFlare, 0.0f, 2.0f, "%.2f"); Commit();
		Tip("Base radius multiplier - 1 at the ground (fades out over Trunk Flare Height).");
		ImGui::SliderFloat("Trunk Flare Height", &p.TrunkFlareHeight, 0.02f, 0.6f, "%.2f"); Commit();
		Tip("Fraction of the trunk length over which the flare disappears (keep it below the Level 0 Child Base Offset).");
		ImGui::SliderFloat("Ground Offset (m)", &p.GroundOffset, 0.0f, 0.5f, "%.3f"); Commit();
		Tip("Sinks the trunk base below the origin so the flare sits in the ground.");
		// Sanitize は 0 < n < 1 を 1 に丸めるので、次の Tick で跳ばないよう UI 側でも同じ区間を 0 / 1 に寄せる
		if (ImGui::SliderFloat("Pipe Exponent", &p.PipeExponent, 0.0f, 3.0f, "%.2f") && p.PipeExponent > 0.0f && p.PipeExponent < 1.0f)
			p.PipeExponent = (p.PipeExponent < 0.5f) ? 0.0f : 1.0f;
		Commit();
		Tip("Pipe model: parent^n = tip^n + sum(children^n). 2 = da Vinci rule, 0 = off (linear taper); values between 0 and 1 snap to 0 or 1.\nThe base radius is kept; Taper becomes a lower bound on the tip radius.");
		ImGui::SliderFloat("Junction Sink", &p.JunctionSink, 0.0f, 0.9f, "%.2f"); Commit();
		Tip("How deep a child's root ring is sunk into its parent (fraction of the child radius).");
		ImGui::SliderFloat("Junction Collar", &p.JunctionCollar, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Bulge of the child's root ring (radius multiplier - 1).");
		ImGui::SliderFloat("Twig Radius Threshold (m)", &p.TwigRadiusThreshold, 0.0f, 0.1f, "%.4f"); Commit();
		Tip("Stems thinner than this at the base go to the twig section (material slot 3, excluded from the distance field).\n0 restores v1 behaviour (everything in the SDF).");
		ImGui::SliderFloat("Bark UV Tiles / m", &p.BarkUVTilesPerMeter, 0.1f, 10.0f, "%.2f"); Commit();
		Tip("Bark texture tiles per metre (rounded to an integer around the base circumference; V uses the same density).");
		ImGui::SliderFloat("Bark AO Inner", &p.BarkAOInner, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Darkening of bark inside the crown (vertex colour multiplier, 1 = none).");
		ImGui::SliderFloat("Bark Moss", &p.BarkMoss, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Green tint on upward facing bark (vertex colour).");
		ImGui::SliderFloat("Tropism Scale", &p.TropismScale, -5.0f, 5.0f, "%.2f"); Commit();
		Tip("Multiplies every level's Tropism (degrees of bend for a horizontal branch).");
		ImGui::SliderInt("Base Splits", &p.BaseSplits, 0, 3); Commit();
		Tip("Number of extra leaders the trunk splits into at the first segment above Child Base Offset (0 = single trunk).");
		ImGui::TreePop();
	}

	// ---- 葉 ----
	if (ImGui::TreeNodeEx("Leaves", 0))
	{
		if (ImGui::Checkbox("Generate Leaves", &p.bGenerateLeaves))
			rebuild = true;
		ImGui::SliderInt("Leaves / Branch", &p.LeavesPerBranch, 0, 64); Commit();
		Tip("Leaves on each deepest-level stem (includes the terminal leaves).");
		ImGui::SliderInt("Leaves On Parent Level", &p.LeavesOnParentLevel, 0, 32); Commit();
		Tip("Leaves on the second-to-last level (outer 40 % of each stem).");
		ImGui::SliderFloat("Leaf Size (m)", &p.LeafSize, 0.01f, 1.0f, "%.3f"); Commit();
		ImGui::SliderFloat("Leaf Size Variance", &p.LeafSizeVariance, 0.0f, 0.95f, "%.2f"); Commit();
		ImGui::SliderFloat("Leaf Aspect (W/L)", &p.LeafAspect, 0.1f, 3.0f, "%.2f"); Commit();
		ImGui::SliderFloat("Leaf Angle (deg)", &p.LeafAngle, 0.0f, 180.0f, "%.0f"); Commit();
		ImGui::SliderFloat("Leaf Angle Variance", &p.LeafAngleVariance, 0.0f, 90.0f, "%.0f"); Commit();
		ImGui::SliderFloat("Leaf Tip Bias", &p.LeafTipBias, 0.0f, 4.0f, "%.2f"); Commit();
		Tip("Pushes leaves toward the stem tip (0 = uniform along the stem).");
		ImGui::SliderInt("Leaf Terminal Count", &p.LeafTerminalCount, 0, 4); Commit();
		Tip("Leaves placed along the tangent at the very tip of each stem (part of Leaves / Branch, at most 4).");
		ImGui::SliderFloat("Bare Twig Fraction", &p.LeafBareTwigFraction, 0.0f, 0.5f, "%.2f"); Commit();
		Tip("Fraction of twigs that get no leaves (random draws are still consumed).");
		ImGui::SliderFloat("Petiole Length (m)", &p.LeafPetioleLength, 0.0f, 0.1f, "%.3f"); Commit();
		Tip("Gap between the stem surface and the leaf blade (clamped to the stem radius).");
		ImGui::SliderFloat("Leaf Droop (deg)", &p.LeafDroop, 0.0f, 55.0f, "%.0f"); Commit();
		Tip("Tilts the tip-side normals downward (normals only, the card stays flat).");
		ImGui::SliderFloat("Leaf Cup (deg)", &p.LeafCup, 0.0f, 40.0f, "%.0f"); Commit();
		Tip("Tilts the side-edge normals inward (dish-like shading).");
		ImGui::TreePop();
	}

	// ---- 葉の房カード ----
	if (ImGui::TreeNodeEx("Clusters", 0))
	{
		ImGui::SliderInt("Clusters / Twig", &p.ClustersPerTwig, 0, 8); Commit();
		Tip("Cluster cards (material slot 2, 2x2 atlas) on the outer part of each deepest-level stem. 0 = none.");
		ImGui::SliderInt("Terminal Clusters", &p.TerminalClusters, 0, 3); Commit();
		Tip("Cluster cards along the tangent at the stem tip (each rotated 90 deg around it).");
		ImGui::SliderFloat("Cluster Size (m)", &p.ClusterSize, 0.05f, 2.0f, "%.3f"); Commit();
		ImGui::SliderFloat("Cluster Aspect (W/L)", &p.ClusterAspect, 0.3f, 3.0f, "%.2f"); Commit();
		ImGui::TreePop();
	}

	// ---- 葉のシェーディング (頂点カラー / 頂点法線) ----
	if (ImGui::TreeNodeEx("Leaf Shading", 0))
	{
		ImGui::SliderFloat("Normal Blend", &p.LeafNormalBlend, 0.0f, 0.85f, "%.2f"); Commit();
		Tip("Bends leaf normals toward the direction from the crown centre (0 = card normal). Capped at 0.85 to keep the winding valid.");
		ImGui::SliderFloat("Normal Up Bias", &p.LeafNormalUpBias, 0.0f, 1.0f, "%.2f"); Commit();
		ImGui::SliderFloat("AO Inner", &p.LeafAOInner, 0.1f, 1.0f, "%.2f"); Commit();
		Tip("Darkness of leaves deep inside the crown (1 = none).");
		ImGui::SliderFloat("AO Bottom", &p.LeafAOBottom, 0.1f, 1.0f, "%.2f"); Commit();
		Tip("Darkness of leaves at the bottom of the crown (1 = none).");
		ImGui::SliderFloat("AO Falloff", &p.LeafAOFalloff, 0.0f, 3.0f, "%.2f"); Commit();
		Tip("Optical thickness of the leaf density grid (per m^2 of leaf area in a cell column).");
		ImGui::SliderFloat("Hue Variance", &p.LeafHueVariance, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Sunlit = yellow-green / shaded = blue-green hue spread.");
		ImGui::SliderFloat("Branch Variance", &p.LeafBranchVariance, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Per Level 1 branch hue offset (leaves on one limb look alike).");
		ImGui::SliderFloat("Dead Fraction", &p.LeafDeadFraction, 0.0f, 0.3f, "%.2f"); Commit();
		ImGui::SliderFloat("Tint Variance", &p.LeafTintVariance, 0.0f, 1.0f, "%.2f"); Commit();
		ImGui::SliderFloat("Erosion", &p.LeafErosion, 0.0f, 0.3f, "%.2f"); Commit();
		Tip("Per-leaf edge erosion through vertex alpha (alpha = 1 - Erosion x hash). Calibrated for OpacityMaskClipValue 0.3333.");

		// ColorEdit3 はピッカーのポップアップ内で編集されると親項目の Deactivated が立たないので、
		// 「どのアクターを編集したか」を覚えておき、全ての項目から手が離れたときに再生成する
		// (判定はノードの外。閉じられても予約が消えないように)。HDR で Sanitize と同じ 0..2 を許す
		if (ImGui::ColorEdit3("Leaf Tint", &p.LeafTint.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
			s_LeafTintDirtyTree = Tree;
		Tip("Multiplies every leaf colour, 0..2 per channel (season / species adjustment without re-baking textures).");
		ImGui::TreePop();
	}
	if (s_LeafTintDirtyTree == Tree && !ImGui::IsAnyItemActive())
	{
		s_LeafTintDirtyTree = nullptr;
		rebuild = true;
	}

	// ---- 階層 (Levels 分だけ表示) ----
	static const char* const levelNames[FProceduralTreeParams::MaxLevels] =
	{
		"Level 0 (Trunk)", "Level 1 (Branches)", "Level 2 (Twigs)", "Level 3 (Twigs 2)"
	};
	// INI から読んだ直後など Sanitize 前の Levels でも配列の外に出ないよう、表示数はここでも丸める
	const int shownLevels = (p.Levels < 1) ? 1 : (p.Levels > FProceduralTreeParams::MaxLevels) ? FProceduralTreeParams::MaxLevels : p.Levels;
	for (int i = 0; i < shownLevels; ++i)
	{
		ImGui::PushID(i);
		if (ImGui::TreeNodeEx(levelNames[i], 0))
		{
			FProceduralTreeLevelParams& l = p.Level[i];

			// 形 (長さ / 半径 / 本数)
			if (i == 0)
			{
				ImGui::SliderFloat("Length (m)", &l.Length, 0.1f, 30.0f, "%.2f"); Commit();
				ImGui::SliderFloat("Radius (m)", &l.Radius, 0.01f, 2.0f, "%.3f"); Commit();
			}
			else
			{
				ImGui::SliderInt("Branches", &l.Branches, 0, 64); Commit();
				Tip("Children per parent stem (shared between the pieces of a split parent in proportion to their segments).");
				ImGui::SliderFloat("Length (x parent)", &l.Length, 0.05f, 1.5f, "%.2f"); Commit();
				ImGui::SliderFloat("Length Shape (at tip)", &l.LengthShape, 0.05f, 2.0f, "%.2f"); Commit();
				Tip((i == 1) ? "Multiplier on the Crown Shape ratio for branches near the trunk tip."
					: "Length multiplier for children near the parent tip.");
				ImGui::SliderFloat("Radius (x parent)", &l.Radius, 0.05f, 1.0f, "%.2f"); Commit();
				Tip("Upper bound of the child radius as a fraction of the parent's base radius (see Ratio Power).");
				ImGui::SliderFloat("Ratio Power", &l.RatioPower, 0.5f, 1.5f, "%.2f"); Commit();
				Tip("Child radius = parent radius x (child length / parent length)^RatioPower, clamped by Radius x parent.");
			}
			ImGui::SliderFloat("Length Variance", &l.LengthVariance, 0.0f, 0.95f, "%.2f"); Commit();
			ImGui::SliderFloat("Taper (tip / base)", &l.Taper, 0.0f, 1.0f, "%.2f"); Commit();
			Tip("Tip radius / base radius (never below the minimum tip radius; a lower bound when the pipe model is on).");
			ImGui::SliderFloat("Tip Round", &l.TipRound, 0.0f, 1.0f, "%.2f"); Commit();
			Tip("Hemispherical tip cap (0 = flat fan, 1 = full hemisphere of the tip radius).");

			// 親への付き方 (Level 0 には親が無いので隠す)
			if (i > 0)
			{
				ImGui::SliderFloat("Down Angle (deg)", &l.DownAngle, 0.0f, 180.0f, "%.0f"); Commit();
				ImGui::SliderFloat("Down Angle Variance", &l.DownAngleVariance, 0.0f, 90.0f, "%.0f"); Commit();
				ImGui::SliderFloat("Down Angle Shape (deg)", &l.DownAngleShape, -60.0f, 60.0f, "%.0f"); Commit();
				Tip("Position-dependent Down Angle: +Shape near the parent base (flatter) to -0.6 x Shape near the tip (steeper).");
				if (ImGui::Checkbox("Alternate", &l.bAlternate))
					rebuild = true;
				Tip("Children alternate left / right in a plane (flat sprays) instead of spiralling; Rotate is then the angle off that plane.");
				ImGui::SliderFloat(l.bAlternate ? "Rotate (deg off plane)##Rotate" : "Rotate (deg)##Rotate", &l.Rotate, -360.0f, 360.0f, "%.1f"); Commit();
				ImGui::SliderFloat("Rotate Variance", &l.RotateVariance, 0.0f, 180.0f, "%.0f"); Commit();
				ImGui::SliderFloat("Tip Bias", &l.TipBias, 0.0f, 3.0f, "%.2f"); Commit();
				Tip("Pushes children toward the parent tip (0 = evenly spaced; t = u^(1 / (1 + TipBias))).");
			}

			// 曲がり
			ImGui::SliderFloat("Curve (deg, + up)", &l.Curve, -180.0f, 180.0f, "%.0f"); Commit();
			Tip("Bend over the whole stem; with Curve Back != 0 only the first half.");
			ImGui::SliderFloat("Curve Back (deg)", &l.CurveBack, -180.0f, 180.0f, "%.0f"); Commit();
			Tip("Bend of the second half (0 = Curve is spread over the whole stem; otherwise an S shape).");
			ImGui::SliderFloat("Curve Variance (deg)", &l.CurveVariance, 0.0f, 180.0f, "%.0f"); Commit();
			Tip("Random low-passed wobble over the whole stem.");
			ImGui::SliderFloat("Tropism (deg)", &l.Tropism, -90.0f, 90.0f, "%.1f"); Commit();
			Tip("Total bend of a horizontal stem toward +Y (+) or down (-), times Tropism Scale; weaker for vertical stems.");

			// 分岐
			ImGui::SliderFloat("Seg Splits", &l.SegSplits, 0.0f, 1.0f, "%.2f"); Commit();
			Tip("Expected forks per segment (0..1, error diffused so it stays deterministic). Not applied to the deepest level when the stem budget is exceeded.");
			ImGui::SliderFloat("Split Angle (deg)", &l.SplitAngle, 8.0f, 90.0f, "%.0f"); Commit();
			Tip("Angle the clones open from the original tangent (larger for near-vertical stems).");
			ImGui::SliderFloat("Split Angle Variance", &l.SplitAngleVariance, 0.0f, 45.0f, "%.0f"); Commit();

			// 子 / 分割 / UV (Level 0 の BaseOffset は BaseSplits の位置にも使うので子階層が無くても表示)
			if (i == 0 || i + 1 < shownLevels)
			{
				ImGui::SliderFloat("Child Base Offset", &l.BaseOffset, 0.0f, 0.95f, "%.2f"); Commit();
				Tip((i == 0) ? "Fraction of the trunk with no children; Base Splits fork at the first segment above it."
					: "Fraction of the stem (from the base) that carries no children.");
			}
			ImGui::SliderInt("Segments", &l.Segments, 1, 32, "%d", ImGuiSliderFlags_AlwaysClamp); Commit();
			ImGui::SliderInt("Radial Segments", &l.RadialSegments, 3, 32, "%d", ImGuiSliderFlags_AlwaysClamp); Commit();
			ImGui::SliderFloat("Bark UV Scale", &l.BarkUVScale, 0.1f, 10.0f, "%.2f"); Commit();
			Tip("Multiplier on the bark tile density for this level (finer pattern on thin stems).");

			ImGui::TreePop();
		}
		ImGui::PopID();
	}

	if (rebuild)
	{
		Tree->RequestRebuild(force);
	}
}

// ============================================================
//  Procedural Terrain (ATerrain)
//  FProceduralTerrainParams を編集する。規約は DrawProceduralTreeSection と同じ:
//  スライダー / 入力は離した時 (IsItemDeactivatedAfterEdit)、チェックボックス /
//  ボタンは押した時に RequestRebuild() で再生成を予約し、次の Tick で生成する。
//  値はその場でアクターへ書き込まれるので Save Level / INI には編集中の値が入る。
//  範囲外の値は次の Tick の Sanitize で丸まる (配列の添字になる値は無い)
// ============================================================
void ImGuiManager::DrawProceduralTerrainSection(ATerrain* Terrain)
{
	if (!Terrain)
		return;
	if (!ImGui::CollapsingHeader("Procedural Terrain", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	FProceduralTerrainParams& p = Terrain->GetTerrainParams();
	const FProceduralTerrainStats& stats = Terrain->GetTerrainStats();

	ImGui::Text("Vertices %u  Tris %u  Height %.2f .. %.2f m  Gen %.1f ms  Rebuild %.1f ms",
		stats.NumVertices, stats.NumTriangles, stats.MinHeight, stats.MaxHeight, stats.GenerateMs, stats.RebuildMs);
	if (Terrain->IsRebuildPending())
	{
		ImGui::SameLine();
		ImGui::TextDisabled("(rebuilding...)");
	}
	{
		char hist[128] = "";
		size_t n = 0;
		for (unsigned int k = 0; k < stats.NumLODs && k < FProceduralTerrainParams::MaxLODs && n < sizeof(hist) - 16; ++k)
			n += snprintf(hist + n, sizeof(hist) - n, "%sL%u:%u", (k ? " " : ""), k, stats.LODHistogram[k]);
		ImGui::Text("Chunks %u (%u x %u)  LODs %u  LOD0 tris %u  Drawn tris %u  [%s]",
			stats.NumChunks, p.ChunksX, p.ChunksZ, stats.NumLODs, stats.LOD0Triangles, stats.DrawnTriangles, hist);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Drawn = triangles of the currently selected LOD of every chunk (skirts included, before frustum culling). [Lk:n] = chunks at LOD k.");
	}

	// カメラの足元の地表高さ (GetHeightAt の動作確認)
	if (ACameraActor* camera = (m_World != nullptr) ? m_World->GetActorOfClass<ACameraActor>() : nullptr)
	{
		const XMFLOAT3 camPos = camera->GetActorLocation();
		float ground = 0.0f;
		if (Terrain->GetHeightAt(camPos.x, camPos.z, ground))
			ImGui::Text("Ground under camera: %.2f m (camera %.2f m)", ground, camPos.y);
		else
			ImGui::TextDisabled("Ground under camera: outside terrain");
	}

	bool rebuild = false;
	bool force = false;
	auto Commit = [&]()
		{
			if (ImGui::IsItemDeactivatedAfterEdit())
				rebuild = true;
		};
	auto Tip = [](const char* Text)
		{
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", Text);
		};

	// ---- 全体 ----
	{
		int seed = static_cast<int>(p.Seed);
		if (ImGui::InputInt("Seed", &seed))
		{
			p.Seed = static_cast<unsigned int>((seed < 0) ? 0 : seed);
		}
		Commit();
		ImGui::SameLine();
		if (ImGui::Button("Random"))
		{
			p.Seed = (static_cast<unsigned int>(GetTickCount()) ^ (p.Seed * 2654435761u + 0x9E3779B9u)) & 0x7FFFFFFFu;
			rebuild = true;
		}
	}
	if (ImGui::Button("Rebuild"))
	{
		rebuild = true;
		force = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Reset Material"))
	{
		Terrain->ApplyDefaultMaterial();
	}
	ImGui::SameLine();
	ImGui::TextDisabled("applies on release / saved as Terrain.* in the level");

	// ---- 大きさ / 分割 ----
	if (ImGui::TreeNodeEx("Size & Resolution", ImGuiTreeNodeFlags_DefaultOpen))
	{
		float size[2] = { p.Width, p.Depth };
		if (ImGui::DragFloat2("Width / Depth (m)", size, 1.0f, 1.0f, 100000.0f, "%.0f"))
		{
			p.Width = size[0];
			p.Depth = size[1];
		}
		Commit();
		int subdiv[2] = { static_cast<int>(p.SubdivisionsX), static_cast<int>(p.SubdivisionsZ) };
		if (ImGui::DragInt2("Subdivisions X / Z", subdiv, 1.0f, 1, static_cast<int>(FProceduralTerrainParams::MaxSubdivisions)))
		{
			p.SubdivisionsX = static_cast<unsigned int>((subdiv[0] < 1) ? 1 : subdiv[0]);
			p.SubdivisionsZ = static_cast<unsigned int>((subdiv[1] < 1) ? 1 : subdiv[1]);
		}
		Commit();
		Tip("Quads per axis. Vertices = (X + 1) x (Z + 1); 200 x 200 on 200 m = a 1 m grid.");
		float tiling[2] = { p.UVTiling.x, p.UVTiling.y };
		if (ImGui::DragFloat2("UV Tiling", tiling, 0.5f, 0.01f, 100000.0f, "%.1f"))
		{
			p.UVTiling = { tiling[0], tiling[1] };
		}
		Commit();
		Tip("Texture repeats across the whole terrain (Width / tiling = metres per tile).");
		ImGui::TreePop();
	}

	// ---- 起伏 ----
	if (ImGui::TreeNodeEx("Relief", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("Height Scale (m)", &p.HeightScale, 0.0f, 50.0f, "%.2f"); Commit();
		Tip("fBm [-1, 1] -> height. Hills rise and sink by about this amount.");
		ImGui::SliderFloat("Frequency (1/m)", &p.Frequency, 0.001f, 0.5f, "%.4f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("Base noise frequency. 1 / Frequency is the size of the largest features in metres.");
		int octaves = static_cast<int>(p.Octaves);
		if (ImGui::SliderInt("Octaves", &octaves, 1, static_cast<int>(FProceduralTerrainParams::MaxOctaves)))
		{
			p.Octaves = static_cast<unsigned int>(octaves);
		}
		Commit();
		ImGui::SliderFloat("Lacunarity", &p.Lacunarity, 1.0f, 4.0f, "%.2f"); Commit();
		Tip("Frequency multiplier per octave.");
		ImGui::SliderFloat("Persistence", &p.Persistence, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Amplitude multiplier per octave (lower = smoother).");
		float offset[2] = { p.NoiseOffset.x, p.NoiseOffset.y };
		if (ImGui::DragFloat2("Noise Offset (m)", offset, 0.5f))
		{
			p.NoiseOffset = { offset[0], offset[1] };
		}
		Commit();
		Tip("Shifts the noise field under the terrain (same Seed, different slice).");
		ImGui::TreePop();
	}

	// ---- ドメインワープ ----
	if (ImGui::TreeNodeEx("Domain Warp", 0))
	{
		ImGui::SliderFloat("Warp Strength", &p.WarpStrength, 0.0f, 2.0f, "%.2f"); Commit();
		Tip("Bends the noise coordinates with a low-frequency fBm so hills stop looking like a grid. Units of 1 / Frequency metres; 0 = off.");
		ImGui::SliderFloat("Warp Scale", &p.WarpScale, 0.05f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("Frequency of the warp field relative to the base Frequency (smaller = broader bends).");
		ImGui::TreePop();
	}

	// ---- 尾根 ----
	if (ImGui::TreeNodeEx("Ridges", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("Ridge Height (m)", &p.RidgeHeight, 0.0f, 100.0f, "%.1f"); Commit();
		Tip("Ridged multifractal added on top of the hills (0 = off). Sharp crests, soft valleys.");
		ImGui::SliderFloat("Ridge Frequency (1/m)", &p.RidgeFrequency, 0.001f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("Spacing of the ridges. Independent of the base Frequency.");
		int ridgeOctaves = static_cast<int>(p.RidgeOctaves);
		if (ImGui::SliderInt("Ridge Octaves", &ridgeOctaves, 1, static_cast<int>(FProceduralTerrainParams::MaxOctaves)))
		{
			p.RidgeOctaves = static_cast<unsigned int>(ridgeOctaves);
		}
		Commit();
		ImGui::Separator();
		ImGui::TextDisabled("Mountain Mask");
		ImGui::SliderFloat("Mask Frequency (1/m)", &p.RidgeMaskFrequency, 0.0005f, 0.05f, "%.4f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("Low-frequency fBm that decides where mountains are. 0 = ridges everywhere.");
		ImGui::SliderFloat("Mask Threshold", &p.RidgeMaskThreshold, -1.0f, 1.0f, "%.2f"); Commit();
		Tip("Mask noise above this value becomes mountains. Lower = more of the map is mountainous.");
		ImGui::SliderFloat("Mask Softness", &p.RidgeMaskSoftness, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Width of the blend from plains to mountains around the threshold.");
		ImGui::SliderFloat("Ridge Baseline", &p.RidgeBaseline, 0.0f, 0.95f, "%.2f"); Commit();
		Tip("Subtracted from the ridged signal (mean ~0.6) before scaling, so only the crests rise instead of the whole mountain area lifting by half the Ridge Height. 0 = old look.");
		ImGui::TreePop();
	}

	// ---- v5: 形 ----
	if (ImGui::TreeNodeEx("Shape (v5)", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("Valley Flattening", &p.ValleyFlattening, 0.0f, 3.0f, "%.2f"); Commit();
		Tip("Power curve on the height (normalised by Height Scale + Ridge Height). Low ground gets flatter, peaks stay sharp. 0 = off.");
		ImGui::SliderFloat("Flat Irregularity", &p.FlatIrregularity, 0.0f, 2.0f, "%.2f"); Commit();
		Tip("Stretches the flat centre outwards by up to this fraction of Flat Radius, varying with direction, so the clearing is not a perfect circle. Props inside Flat Radius stay level.");
		ImGui::Separator();
		ImGui::TextDisabled("Slope detail (added to the grid before erosion)");
		ImGui::SliderFloat("Detail Height (m)", &p.DetailHeight, 0.0f, 10.0f, "%.2f"); Commit();
		Tip("Small-scale fBm added on top (0 = off).");
		ImGui::SliderFloat("Detail Frequency (1/m)", &p.DetailFrequency, 0.01f, 2.0f, "%.3f", ImGuiSliderFlags_Logarithmic); Commit();
		int detailOctaves = static_cast<int>(p.DetailOctaves);
		if (ImGui::SliderInt("Detail Octaves", &detailOctaves, 1, static_cast<int>(FProceduralTerrainParams::MaxOctaves)))
			p.DetailOctaves = static_cast<unsigned int>(detailOctaves);
		Commit();
		ImGui::SliderFloat("Detail Slope Bias", &p.DetailSlopeBias, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("How much the detail prefers slopes: 0 = same everywhere, 1 = only on slopes (flat ground stays smooth).");
		ImGui::Separator();
		ImGui::TextDisabled("Thermal erosion (after hydraulic)");
		int thermal = static_cast<int>(p.ThermalIterations);
		if (ImGui::SliderInt("Thermal Iterations", &thermal, 0, static_cast<int>(FProceduralTerrainParams::MaxThermalIterations)))
			p.ThermalIterations = static_cast<unsigned int>((thermal < 0) ? 0 : thermal);
		Commit();
		Tip("Slopes steeper than the talus angle crumble and pile up at their foot (0 = off).");
		ImGui::SliderFloat("Talus Angle (deg)", &p.TalusAngle, 5.0f, 89.0f, "%.1f"); Commit();
		ImGui::SliderFloat("Thermal Rate", &p.ThermalRate, 0.0f, 1.0f, "%.2f"); Commit();
		ImGui::Separator();
		ImGui::TextDisabled("Flow (D8 drainage) and channels");
		ImGui::SliderFloat("Flow Threshold (cells)", &p.FlowThreshold, 1.0f, 5000.0f, "%.0f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("Drainage area (in cells) at which a channel starts.");
		ImGui::SliderFloat("Flow Carve Depth (m)", &p.FlowCarveDepth, 0.0f, 10.0f, "%.2f"); Commit();
		Tip("Depth cut along channels (scaled by log drainage area). 0 = off.");
		ImGui::SliderFloat("Flow Sand Amount", &p.FlowSandAmount, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Sand layer weight laid along channels (Layer Blend only). 0 = off.");
		ImGui::TreePop();
	}

	// ---- v6: 河川侵食 ----
	if (ImGui::TreeNodeEx("Rivers (v6)", ImGuiTreeNodeFlags_DefaultOpen))
	{
		int fluvial = static_cast<int>(p.FluvialIterations);
		if (ImGui::SliderInt("Fluvial Iterations", &fluvial, 0, static_cast<int>(FProceduralTerrainParams::MaxFluvialIterations)))
			p.FluvialIterations = static_cast<unsigned int>((fluvial < 0) ? 0 : fluvial);
		Commit();
		Tip("Stream power erosion (uplift + river incision + hillslope diffusion) run before the other passes. Carves branching valley networks. 0 = off.");
		ImGui::SliderFloat("Uplift", &p.FluvialUplift, 0.0f, 0.02f, "%.4f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("Uplift per iteration at the highest point, as a fraction of the relief. Higher = taller, steeper mountains.");
		ImGui::SliderFloat("Erosion (K)", &p.FluvialErosion, 0.0f, 3.0f, "%.3f", ImGuiSliderFlags_Logarithmic); Commit();
		Tip("River incision rate. Higher = lower, gentler valleys and faster convergence.");
		ImGui::SliderFloat("Area Exponent (m)", &p.FluvialExponent, 0.2f, 1.0f, "%.2f"); Commit();
		Tip("How strongly drainage area boosts incision. 0.5 is the usual value.");
		ImGui::SliderFloat("Diffusion", &p.FluvialDiffusion, 0.0f, 0.2f, "%.3f"); Commit();
		Tip("Hillslope diffusion per iteration: rounds ridges and fills tiny gullies.");
		ImGui::Checkbox("Sea Level", &p.bSeaLevel); Commit();
		Tip("Enable the sea: rivers drain to it, and the Coast tree shapes shore, beaches, cliffs and seabed below it.");
		if (p.bSeaLevel)
		{
			ImGui::SliderFloat("Sea Level (m)", &p.SeaLevel, -50.0f, 50.0f, "%.2f"); Commit();
		}
		ImGui::TreePop();
	}

	// ---- v7: 海岸 ----
	if (ImGui::TreeNodeEx("Coast (v7)", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("Coast", &p.bCoast); Commit();
		Tip("Tilt the land towards the sea along Coast Angle so one side of the terrain is below Sea Level.");
		if (p.bCoast)
		{
			ImGui::SliderFloat("Coast Angle (deg)", &p.CoastAngle, -180.0f, 180.0f, "%.0f"); Commit();
			Tip("Direction of the sea in XZ: 0 = +X, 90 = +Z.");
			ImGui::SliderFloat("Coast Distance (m)", &p.CoastDistance, 10.0f, 1000.0f, "%.0f", ImGuiSliderFlags_Logarithmic); Commit();
			Tip("Distance from the origin to the shoreline (kept outside the flat centre + beach).");
			ImGui::SliderFloat("Ramp Width (m)", &p.CoastRampWidth, 1.0f, 500.0f, "%.0f", ImGuiSliderFlags_Logarithmic); Commit();
			ImGui::SliderFloat("Coast Drop (m)", &p.CoastDrop, 0.0f, 50.0f, "%.1f"); Commit();
			Tip("How far the land is lowered on the sea side of the shoreline.");
			ImGui::SliderFloat("Bay Frequency (1/m)", &p.CoastNoiseFrequency, 0.001f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic); Commit();
			ImGui::SliderFloat("Bay Amplitude (m)", &p.CoastNoiseAmplitude, 0.0f, 100.0f, "%.0f"); Commit();
			Tip("Bays and headlands: how far the shoreline wanders from a straight line.");
			ImGui::SliderFloat("Shelf Width (m)", &p.ShelfWidth, 1.0f, 500.0f, "%.0f", ImGuiSliderFlags_Logarithmic); Commit();
			ImGui::SliderFloat("Shelf Depth (m)", &p.ShelfDepth, 0.0f, 50.0f, "%.1f"); Commit();
			Tip("Offshore the seabed is held below a shelf that deepens from Sea Level to Shelf Depth over Shelf Width.");
		}
		ImGui::Separator();
		ImGui::TextDisabled("Shore passes (need Sea Level)");
		ImGui::SliderFloat("Coastal Plain Slope", &p.CoastPlainSlope, 0.0f, 0.2f, "%.3f"); Commit();
		Tip("Rivers cannot cut the land below Sea Level + this slope x distance from the sea, so the lowland rises gently from the shore instead of becoming a plain at sea level.");
		int waves = static_cast<int>(p.WaveErosionIterations);
		if (ImGui::SliderInt("Wave Iterations", &waves, 0, static_cast<int>(FProceduralTerrainParams::MaxWaveIterations)))
			p.WaveErosionIterations = static_cast<unsigned int>((waves < 0) ? 0 : waves);
		Commit();
		Tip("Steep shore within Wave Reach and below Sea Level + Wave Height is cut back to the sea: cliffs retreat, gentle shores are left for the beach. 0 = off.");
		ImGui::SliderFloat("Wave Reach (m)", &p.WaveReach, 0.0f, 50.0f, "%.1f"); Commit();
		ImGui::SliderFloat("Wave Height (m)", &p.WaveHeight, 0.0f, 10.0f, "%.2f"); Commit();
		ImGui::SliderFloat("Beach Width (m)", &p.BeachWidth, 0.0f, 200.0f, "%.0f"); Commit();
		Tip("Gentle shore within this distance is filled up to a beach profile. 0 = off.");
		ImGui::SliderFloat("Beach Slope", &p.BeachSlope, 0.0f, 0.3f, "%.3f"); Commit();
		if (p.bCoast)
		{
			ImGui::SliderFloat("Cliff Beach Width (m)", &p.CliffBeachWidth, 0.0f, 500.0f, "%.0f"); Commit();
			Tip("Cliff coast: land within this distance of the shoreline is cut down to a flat beach (Sea Level + 0.3 m + Beach Slope x distance), so the plateau ends in a cliff; river valleys stay as gaps in the cliff. 0 = off.");
			if (p.CliffBeachWidth > 0.0f)
			{
				ImGui::SliderFloat("Cliff Noise Frequency (1/m)", &p.CliffNoiseFrequency, 0.001f, 0.2f, "%.3f", ImGuiSliderFlags_Logarithmic); Commit();
				ImGui::SliderFloat("Cliff Noise Amplitude (m)", &p.CliffNoiseAmplitude, 0.0f, 50.0f, "%.1f"); Commit();
				Tip("Small coves and headlands added to the cliff line only (the shoreline keeps the Bay noise). 0 = off.");
				ImGui::SliderFloat("Beach Upper Width (m)", &p.BeachUpperWidth, 0.0f, 200.0f, "%.0f"); Commit();
				ImGui::SliderFloat("Beach Upper Slope", &p.BeachUpperSlope, 0.0f, 0.3f, "%.3f"); Commit();
				Tip("Two-part beach profile: the strip next to the cliff foot is this wide and this steep, the tidal flat towards the sea uses Beach Slope.");
				ImGui::SliderFloat("Beach Relief (m)", &p.BeachRelief, 0.0f, 2.0f, "%.2f"); Commit();
				Tip("Sand bars and runnels parallel to the shoreline on the tidal flat (fades out at the cliff foot and the shoreline). 0 = off.");
				ImGui::Separator(); ImGui::TextDisabled("Cliff Face");
				ImGui::SliderFloat("Cliff Slope Noise", &p.CliffSlopeNoise, 0.0f, 1.0f, "%.2f"); Commit();
				Tip("Varies the width of the cliff cut (3 cells x 1..4) with low-frequency noise so vertical and ~60 degree faces alternate. 0 = constant.");
				ImGui::SliderFloat("Cliff Top Round (m)", &p.CliffTopRound, 0.0f, 20.0f, "%.1f"); Commit();
				Tip("Rounds the top edge of the cliff with this radius (soil cover). Weaker where the cliff is lower than 4x the radius. 0 = off.");
				ImGui::SliderFloat("Cliff Stack Density", &p.CliffStackDensity, 0.0f, 1.0f, "%.2f"); Commit();
				Tip("Sea stacks and fallen blocks left standing within 40 m of the cliff foot (70% of the cliff height). 0 = off.");
				ImGui::SliderFloat("Cliff Talus Height (m)", &p.CliffTalusHeight, 0.0f, 30.0f, "%.1f"); Commit();
				Tip("Scree apron (35 degrees) at the cliff foot, broken up by noise and smaller under low cliffs. 0 = off.");
				ImGui::Separator(); ImGui::TextDisabled("Cliff Foot");
				ImGui::SliderFloat("Shore Platform Width (m)", &p.ShorePlatformWidth, 0.0f, 100.0f, "%.0f"); Commit();
				Tip("Wave-cut rock platform this wide at the cliff foot: painted with the rock layer, no beach relief. 0 = off.");
				ImGui::SliderFloat("Beach Berm Height (m)", &p.BeachBermHeight, 0.0f, 5.0f, "%.2f"); Commit();
				ImGui::SliderFloat("Beach Berm Width (m)", &p.BeachBermWidth, 1.0f, 50.0f, "%.0f"); Commit();
				Tip("Shingle ridge on the seaward side of the platform (rock 60% + sand). Height 0 = off.");
				ImGui::Separator(); ImGui::TextDisabled("Beach");
				ImGui::SliderFloat("Beach Stream Depth (m)", &p.BeachStreamDepth, 0.0f, 3.0f, "%.2f"); Commit();
				ImGui::SliderFloat("Beach Stream Width (m)", &p.BeachStreamWidth, 1.0f, 30.0f, "%.0f"); Commit();
				Tip("Rivers cut off by the cliff line are re-carved across the beach along their flow (meandering, braided width, small fan at the shoreline). Needs Flow. Depth 0 = off.");
				ImGui::SliderFloat("Dune Height (m)", &p.DuneHeight, 0.0f, 10.0f, "%.1f"); Commit();
				ImGui::SliderFloat("Dune Width (m)", &p.DuneWidth, 0.0f, 200.0f, "%.0f"); Commit();
				Tip("Rows of dunes (15 m apart, parallel to the shoreline) at the back of the beach where the cliff is low (valley mouths), avoiding stream tracks. Height 0 = off.");
			}
		}
		ImGui::SliderFloat("Estuary Width (m)", &p.EstuaryWidth, 0.0f, 100.0f, "%.0f"); Commit();
		Tip("River channels (and their sand) continue this far into the sea, fading out, and the seabed is carved by Flow Carve Depth. 0 = off.");
		ImGui::SliderFloat("Max Depth (m)", &p.MaxDepth, 0.0f, 100.0f, "%.1f"); Commit();
		ImGui::SliderFloat("Seabed Relief", &p.SeabedRelief, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("How much of the land relief survives under water (0 = smooth seabed, 1 = unchanged).");
		ImGui::Separator();
		ImGui::TextDisabled("Wet sand / strandline (7b)");
		ImGui::SliderFloat("Wet Sand Height (m)", &p.WetSandHeight, 0.0f, 5.0f, "%.2f"); Commit();
		Tip("Sand up to this height above Sea Level is wet (darker, glossier; baked into the vertex alpha). Also the high-tide line for the strandline. 0 = off.");
		ImGui::SliderFloat("Wet Sand Distance (m)", &p.WetSandDistance, 1.0f, 300.0f, "%.0f"); Commit();
		Tip("Wetness fades out this far from the shoreline (cells at or below Sea Level, including stream beds).");
		ImGui::SliderFloat("Strandline Amount", &p.StrandlineAmount, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Band of pebbles / debris (layer 3) along the high-tide line (Sea Level + Wet Sand Height), broken up by noise. 0 = off.");
		ImGui::TreePop();
	}

	// ---- 段丘 ----
	if (ImGui::TreeNodeEx("Terraces", 0))
	{
		ImGui::SliderFloat("Terrace Height (m)", &p.TerraceHeight, 0.0f, 20.0f, "%.1f"); Commit();
		Tip("Quantises the height into steps of this size (0 = off).");
		ImGui::SliderFloat("Terrace Sharpness", &p.TerraceSharpness, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("0 = linear slopes (no visible steps), 1 = near-vertical risers with flat treads.");
		ImGui::TreePop();
	}

	// ---- 水食 ----
	if (ImGui::TreeNodeEx("Hydraulic Erosion", ImGuiTreeNodeFlags_DefaultOpen))
	{
		int droplets = static_cast<int>(p.ErosionDroplets);
		if (ImGui::DragInt("Droplets", &droplets, 500.0f, 0, static_cast<int>(FProceduralTerrainParams::MaxErosionDroplets)))
		{
			p.ErosionDroplets = static_cast<unsigned int>((droplets < 0) ? 0 : droplets);
		}
		Commit();
		Tip("Number of rain droplets simulated on the height grid (0 = off). Each carves a path downhill and deposits in valleys. Cost is linear in this count.");
		ImGui::SliderFloat("Erosion Strength", &p.ErosionStrength, 0.0f, 1.0f, "%.2f"); Commit();
		Tip("Scales how fast droplets erode and deposit per step.");
		int radius = static_cast<int>(p.ErosionRadius);
		if (ImGui::SliderInt("Erosion Radius (cells)", &radius, 1, static_cast<int>(FProceduralTerrainParams::MaxErosionRadius)))
		{
			p.ErosionRadius = static_cast<unsigned int>(radius);
		}
		Commit();
		Tip("Brush radius for erosion, in grid cells. Larger = wider, smoother gullies.");
		ImGui::TreePop();
	}

	// ---- 平坦化 ----
	if (ImGui::TreeNodeEx("Flat Centre", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("Flat Radius (m)", &p.FlatRadius, 0.0f, 100.0f, "%.1f"); Commit();
		Tip("Height is forced to 0 inside this radius around the actor origin (0 = off). Keeps the picnic table and props on level ground.");
		ImGui::SliderFloat("Flat Falloff (m)", &p.FlatFalloff, 0.0f, 100.0f, "%.1f"); Commit();
		Tip("Width of the smoothstep band from flat ground to full relief.");
		ImGui::TreePop();
	}

	// ---- チャンク / LOD ----
	if (ImGui::TreeNodeEx("Chunks & LOD", ImGuiTreeNodeFlags_DefaultOpen))
	{
		int chunks[2] = { static_cast<int>(p.ChunksX), static_cast<int>(p.ChunksZ) };
		if (ImGui::DragInt2("Chunks X / Z", chunks, 0.1f, 1, static_cast<int>(FProceduralTerrainParams::MaxChunksPerAxis)))
		{
			p.ChunksX = static_cast<unsigned int>((chunks[0] < 1) ? 1 : chunks[0]);
			p.ChunksZ = static_cast<unsigned int>((chunks[1] < 1) ? 1 : chunks[1]);
		}
		Commit();
		Tip("The grid is split into this many mesh components per axis. Each chunk is frustum-culled and LOD-selected on its own (1 x 1 = one mesh).");
		int lods = static_cast<int>(p.NumLODs);
		if (ImGui::SliderInt("Num LODs", &lods, 1, static_cast<int>(FProceduralTerrainParams::MaxLODs)))
			p.NumLODs = static_cast<unsigned int>((lods < 1) ? 1 : lods);
		Commit();
		Tip("LOD k samples the grid every 2^k cells (1 = full resolution only). Chunk edges keep their end vertices so borders line up.");
		ImGui::SliderFloat("Skirt Depth (m)", &p.SkirtDepth, 0.0f, 20.0f, "%.1f"); Commit();
		Tip("Vertical band hung below every chunk edge to hide the T-junction cracks between chunks at different LODs (0 = none).");

		ImGui::Separator();
		ImGui::TextDisabled("Render only (no rebuild)");
		ImGui::SliderFloat("LOD 0 Distance (m)", &p.LOD0Distance, 1.0f, 2000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
		Tip("Chunks closer than this (camera to chunk box) use LOD 0. Each further LOD covers LOD Distance Factor times the previous distance.");
		ImGui::SliderFloat("LOD Distance Factor", &p.LODDistanceFactor, 1.0f, 8.0f, "%.2f");
		{
			char label[32];
			snprintf(label, sizeof(label), "%s", (p.ForceLOD < 0) ? "Auto" : "");
			if (p.ForceLOD >= 0) snprintf(label, sizeof(label), "LOD %d", p.ForceLOD);
			if (ImGui::BeginCombo("Force LOD", label))
			{
				if (ImGui::Selectable("Auto", p.ForceLOD < 0)) p.ForceLOD = -1;
				for (int k = 0; k < static_cast<int>(p.NumLODs); ++k)
				{
					char item[16];
					snprintf(item, sizeof(item), "LOD %d", k);
					if (ImGui::Selectable(item, p.ForceLOD == k)) p.ForceLOD = k;
				}
				ImGui::EndCombo();
			}
			Tip("Debug: draw every chunk at this LOD regardless of distance.");
		}
		ImGui::TreePop();
	}

	// ---- マテリアルレイヤー (草 / 岩 / 砂) ----
	if (ImGui::TreeNodeEx("Material Layers", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (ImGui::Checkbox("Layer Blend", &p.bLayerBlend))
			rebuild = true;
		Tip("Bakes grass / rock / sand weights into the vertex colour (from slope and height) and draws with the 3-layer terrain shader (BasePassTerrain). Off = the single sand texture.");
		if (p.bLayerBlend)
		{
			ImGui::SliderFloat("Rock Slope Start (deg)", &p.RockSlopeStart, 0.0f, 90.0f, "%.1f"); Commit();
			Tip("Slope angle where rock starts to show.");
			ImGui::SliderFloat("Rock Slope End (deg)", &p.RockSlopeEnd, 0.0f, 90.0f, "%.1f"); Commit();
			Tip("Slope angle where the surface is all rock.");
			ImGui::SliderFloat("Sand Height Start (m)", &p.SandHeightStart, -20.0f, 40.0f, "%.2f"); Commit();
			Tip("At or below this height the ground is all sand. The flat centre (Flat Radius) is always sand regardless of height.");
			ImGui::SliderFloat("Sand Height End (m)", &p.SandHeightEnd, -20.0f, 40.0f, "%.2f"); Commit();
			Tip("Above this height there is no sand (grass, or rock on slopes).");
			ImGui::SliderFloat("Layer Noise Frequency (1/m)", &p.LayerNoiseFrequency, 0.005f, 1.0f, "%.3f", ImGuiSliderFlags_Logarithmic); Commit();
			Tip("fBm that jitters the slope / height thresholds so the transitions are not contour lines.");
			ImGui::SliderFloat("Layer Noise Amount", &p.LayerNoiseAmount, 0.0f, 1.0f, "%.2f"); Commit();
			Tip("Jitter amplitude: x 10 degrees for the slope, x (Sand End - Sand Start) for the height.");

			ImGui::Separator();
			ImGui::TextDisabled("Render only (no rebuild): grass / rock / sand");
			ImGui::DragFloat3("Layer Tiling", &p.LayerTiling.x, 0.01f, 0.001f, 1000.0f, "%.2f");
			Tip("UV multiplier per layer on top of UV Tiling (Width / UV Tiling / this = metres per texture repeat).");
			ImGui::SliderFloat3("Layer Roughness", &p.LayerRoughness.x, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Blend Sharpness", &p.LayerBlendSharpness, 1.0f, 16.0f, "%.1f");
			Tip("Exponent applied to the interpolated weights (1 = linear blend, higher = crisper borders).");
			ImGui::SliderFloat("Layer Normal Strength", &p.LayerNormalStrength, 0.0f, 4.0f, "%.2f");
			ImGui::SliderFloat("Triplanar Sharpness", &p.LayerTriplanarSharpness, 0.0f, 16.0f, "%.1f");
			Tip("Steep faces (cliffs) blend in side projections of the textures instead of stretching the top-down UVs. 0 = off, higher = narrower transition.");
			ImGui::Separator();
			ImGui::TextDisabled("Render only: pebbles (layer 3) / chalk strata / wet sand");
			ImGui::DragFloat("Pebble Tiling", &p.LayerPebbleTiling, 0.01f, 0.001f, 1000.0f, "%.2f");
			Tip("UV multiplier of the pebble layer (shore platform berm and strandline).");
			ImGui::SliderFloat("Pebble Roughness", &p.LayerPebbleRoughness, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Chalk Strata", &p.ChalkStrata, 0.0f, 1.0f, "%.2f");
			Tip("Steep rock faces are tinted chalk-white with dark flint bands drawn by world height (D3). 0 = off.");
			ImGui::SliderFloat("Chalk Strata Spacing (m)", &p.ChalkStrataSpacing, 0.2f, 20.0f, "%.1f");
			ImGui::SliderFloat("Wet Sand Darkening", &p.WetSandDarkening, 0.0f, 1.0f, "%.2f");
			Tip("How much darker fully wet sand is (vertex alpha from Wet Sand Height / Distance).");
			ImGui::SliderFloat("Wet Sand Roughness", &p.WetSandRoughness, 0.0f, 1.0f, "%.2f");
		}
		ImGui::TreePop();
	}

	// ---- 頂点カラー (レイヤーブレンド中は頂点カラーが重みなので無効) ----
	if (!p.bLayerBlend && ImGui::TreeNodeEx("Vertex Colour", 0))
	{
		if (ImGui::Checkbox("Colour By Height", &p.bColorByHeight))
			rebuild = true;
		Tip("Tints the vertex colour from Low Colour (lowest point) to High Colour (highest point). Multiplies the base colour texture.");
		if (p.bColorByHeight)
		{
			ImGui::ColorEdit4("Low Colour", &p.LowColor.x, ImGuiColorEditFlags_Float); Commit();
			ImGui::ColorEdit4("High Colour", &p.HighColor.x, ImGuiColorEditFlags_Float); Commit();
		}
		ImGui::TreePop();
	}

	if (rebuild)
	{
		Terrain->RequestRebuild(force);
	}
}
