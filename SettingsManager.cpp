#include "Main.h"
#include "SettingsManager.h"
#include "ConfigFile.h"
#include "World.h"
#include "SceneRenderer.h"
#include "LumenScene.h"
#include "ImGuiManager.h"
#include "PostProcessVolume.h"
#include "ColorGradingLUTBaker.h"
#include "Light.h"
#include "LightComponent.h"
#include "DirectionalLightComponent.h"
#include "PointLightComponent.h"
#include "SpotLightComponent.h"
#include "RectLightComponent.h"
#include "ExponentialHeightFog.h"
#include "ExponentialHeightFogComponent.h"
#include "FogRendering.h"
#include "VolumetricFog.h"
#include "StaticMeshComponent.h"
#include "SkeletalMeshComponent.h"
#include "Field.h"
#include "Polygon2D.h"
#include "Camera.h"
#include "CameraComponent.h"
#include "Tree.h"
#include "Terrain.h"
#include "Sea.h"
#include "Campfire.h"
#include "PointLightComponent.h"
#include "DirectionalLight.h"
#include "PointLight.h"
#include "SpotLight.h"
#include "RectLight.h"
#include "StaticMeshActor.h"
#include "SkeletalMeshActor.h"
#include "HeterogeneousVolume.h"

#include <filesystem>
#include <cmath>

// ============================================================
//  SettingsManager : ImGui パラメータの永続化 (Saved/Config INI)。
//  ワールド内の全アクターを [Actor.N] セクションへ書き出す。
// ============================================================

// 保存先
static const char* CONFIG_PATH = "Saved/Config/EngineSettings.ini";

// ------------------------------------------------------------
//  INI の [Actor.N] の Class とスポーン中のアクターが対応するか。
//  同名に加え、シーンの物体を専用クラスへ移す前の INI (2026-11-16 以前) との
//  互換のため、保存されたクラスが基底クラス名 (AStaticMeshActor / ADirectionalLight ...)
//  で、今のアクターがその派生なら受け入れる。コンポーネントの構成は派生でも
//  同じ (基底のコンストラクタが作る) なので、保存値をそのまま適用できる
// ------------------------------------------------------------
static bool IsSavedActorClassCompatible(const std::string& SavedClass, AActor* Actor)
{
	if (SavedClass == UWorld::GetClassDisplayName(Actor))
		return true;

	if (SavedClass == "AStaticMeshActor")      return dynamic_cast<AStaticMeshActor*>(Actor) != nullptr;
	if (SavedClass == "ASkeletalMeshActor")    return dynamic_cast<ASkeletalMeshActor*>(Actor) != nullptr;
	if (SavedClass == "AHeterogeneousVolume")  return dynamic_cast<AHeterogeneousVolume*>(Actor) != nullptr;
	if (SavedClass == "AExponentialHeightFog") return dynamic_cast<AExponentialHeightFog*>(Actor) != nullptr;
	if (SavedClass == "ADirectionalLight")     return dynamic_cast<ADirectionalLight*>(Actor) != nullptr;
	if (SavedClass == "APointLight")           return dynamic_cast<APointLight*>(Actor) != nullptr;
	if (SavedClass == "ASpotLight")            return dynamic_cast<ASpotLight*>(Actor) != nullptr;
	if (SavedClass == "ARectLight")            return dynamic_cast<ARectLight*>(Actor) != nullptr;
	return false;
}

const char* SettingsManager::GetConfigPath()
{
	return CONFIG_PATH;
}

// ------------------------------------------------------------
//  初期化: Default スナップショット -> INI 読み込み -> 適用
// ------------------------------------------------------------
void SettingsManager::Initialize(UWorld* World, FSceneRenderer* Renderer, ImGuiManager* InImGui)
{
	m_World = World;
	m_PostProcess = World ? World->GetActorOfClass<APostProcessVolume>() : nullptr;
	m_AutoExposure = Renderer ? Renderer->GetAutoExposure() : nullptr;
	m_LUTBaker = Renderer ? Renderer->GetColorGradingLUTBaker() : nullptr;
	m_SceneRenderer = Renderer;
	m_Lumen = Renderer ? Renderer->GetLumenScene() : nullptr;
	m_ImGui = InImGui;
	m_CameraActor = World ? World->GetActorOfClass<ACameraActor>() : nullptr;

	// 実行時の Add / Delete に Default スナップショットを追従させる
	if (World)
	{
		World->OnActorSpawned = [this](AActor* Actor)
			{
				if (Actor) m_DefaultActors[Actor] = CaptureActor(Actor);
			};
		World->OnActorDestroyed = [this](AActor* Actor)
			{
				m_DefaultActors.erase(Actor);
				if (Actor == m_PostProcess) m_PostProcess = nullptr;
				if (Actor == m_CameraActor) m_CameraActor = nullptr;
			};
	}

	// INI を適用する「前」に必ずスナップショットする。
	// これが Reset to Default の戻り先 (= コード上の初期値) になる。
	CaptureDefaults();
	LoadAndApply();

	m_Initialized = true;
}

// ------------------------------------------------------------
//  レベル (ULevel) 連携
// ------------------------------------------------------------
std::string SettingsManager::ReadStartupLevel()
{
	ConfigFile ini;
	if (!ini.Load(CONFIG_PATH))
		return std::string();

	std::string level;
	ini.GetString("Level", "StartupLevel", level);
	return level;
}

void SettingsManager::OnPreLevelChange()
{
	if (m_CameraActor)
	{
		m_PendingViewport = m_CameraActor->GetViewportSettings();
		m_bHasPendingViewport = true;
	}
	m_PostProcess = nullptr;
	m_CameraActor = nullptr;
	m_DefaultActors.clear();
}

void SettingsManager::OnLevelChanged()
{
	if (!m_World)
		return;

	m_PostProcess = m_World->GetActorOfClass<APostProcessVolume>();
	m_CameraActor = m_World->GetActorOfClass<ACameraActor>();

	// カメラの操作設定はレベルではなくエディタの設定なので引き継ぐ
	if (m_CameraActor && m_bHasPendingViewport)
	{
		m_CameraActor->GetViewportSettings() = m_PendingViewport;
	}
	m_bHasPendingViewport = false;

	// Reset to Default (アクター) の戻り先 = レベルを開いた直後の値
	RecaptureActorDefaults();
}

void SettingsManager::RecaptureActorDefaults()
{
	m_DefaultActors.clear();
	if (m_World)
	{
		for (const auto& actor : m_World->GetActors())
		{
			m_DefaultActors[actor.get()] = CaptureActor(actor.get());
		}
	}
}

void SettingsManager::WriteActorSection(ConfigFile& Ini, const std::string& Section, AActor* Actor)
{
	if (Actor == nullptr)
		return;
	WriteActor(Ini, Section, CaptureActor(Actor));
}

bool SettingsManager::ReadActorSection(const ConfigFile& Ini, const std::string& Section, AActor* Actor)
{
	if (Actor == nullptr || !Ini.HasSection(Section))
		return false;

	std::string savedClass;
	Ini.GetString(Section, "Class", savedClass);
	if (!IsSavedActorClassCompatible(savedClass, Actor))
		return false;

	// 現在値をベースに、在るキーだけ上書きして適用
	ActorSnapshot snap = CaptureActor(Actor);
	ReadActor(Ini, Section, snap);
	ApplyActor(Actor, snap);
	return true;
}

void SettingsManager::CaptureDefaults()
{
	if (m_ImGui)
	{
		m_DefaultLayout = m_ImGui->GetLayoutSettings();
	}

	if (m_PostProcess)
	{
		m_DefaultPP = m_PostProcess->Settings();
		m_DefaultEV = m_PostProcess->EV();
	}

	if (m_AutoExposure)
	{
		m_DefaultAE = m_AutoExposure->GetParams();
	}

	if (m_LUTBaker)
	{
		m_DefaultLUTPath = m_LUTBaker->GetArtistLUTPath();
		m_DefaultLUTWeight = m_LUTBaker->ArtistLUTWeight();
	}

	if (m_Lumen)
	{
		m_DefaultLumen = m_Lumen->GetParams();
	}

	if (m_VolumetricFog)
	{
		m_DefaultVolumetricFog = m_VolumetricFog->GetParams();
	}

	if (m_CameraActor)
	{
		m_DefaultViewport = m_CameraActor->GetViewportSettings();
	}

	if (m_SceneRenderer)
	{
		m_DefaultAntiAliasing = m_SceneRenderer->GetAntiAliasingParams();
	}

	// ---- ワールド内全アクター (アクターのポインタで同定) ----
	RecaptureActorDefaults();
}

void SettingsManager::LoadAndApply()
{
	ConfigFile ini;
	if (!ini.Load(CONFIG_PATH))
		return;	// 初回起動などファイルが無ければコード初期値のまま

	// ---- ImGui レイアウト (ウィンドウ表示フラグ / スプリッタ比率) ----
	if (m_ImGui && ini.HasSection("ImGui"))
	{
		ReadImGuiLayout(ini, m_ImGui->GetLayoutSettings());
	}

	// ---- PostProcess (PP_SETTINGS + EV) ----
	if (m_PostProcess && ini.HasSection("PostProcess"))
	{
		PP_SETTINGS& s = m_PostProcess->Settings();
		float ev = m_PostProcess->EV();
		ReadPostProcess(ini, s, ev);
		m_PostProcess->EV() = ev;
		// Tick 前の最初のフレームでも正しい値になるよう即時反映
		s.Exposure = powf(2.0f, ev);
	}

	// ---- Translucency (ソートポリシー / 軸) ----
	if (m_SceneRenderer && ini.HasSection("Translucency"))
	{
		FSceneRenderer::FTranslucencyParams& t = m_SceneRenderer->GetTranslucencyParams();

		int policy = (int)t.SortPolicy;
		ini.GetInt("Translucency", "SortPolicy", policy);
		if (policy < 0 || policy >(int)FSceneRenderer::ETranslucentSortPolicy::SortAlongAxis)
			policy = (int)FSceneRenderer::ETranslucentSortPolicy::SortByDistance;
		t.SortPolicy = (FSceneRenderer::ETranslucentSortPolicy)policy;

		ini.GetFloat3("Translucency", "SortAxis", t.SortAxis);
	}

	// ---- Anti-Aliasing / Screen Percentage ----
	// 範囲外 / NaN / 未実装の AA 手法は ReadAntiAliasing が丸める
	if (m_SceneRenderer && ini.HasSection("AntiAliasing"))
	{
		ReadAntiAliasing(ini, m_SceneRenderer->GetAntiAliasingParams());
	}

	// ---- Auto Exposure ----
	if (m_AutoExposure && ini.HasSection("AutoExposure"))
	{
		AutoExposure::Params& p = m_AutoExposure->GetParams();
		ini.GetFloat("AutoExposure", "MinLogLuminance", p.MinLogLuminance);
		ini.GetFloat("AutoExposure", "MaxLogLuminance", p.MaxLogLuminance);
		ini.GetFloat("AutoExposure", "LowPercent", p.LowPercent);
		ini.GetFloat("AutoExposure", "HighPercent", p.HighPercent);
		ini.GetFloat("AutoExposure", "MinBrightness", p.MinBrightness);
		ini.GetFloat("AutoExposure", "MaxBrightness", p.MaxBrightness);
		ini.GetFloat("AutoExposure", "SpeedUp", p.SpeedUp);
		ini.GetFloat("AutoExposure", "SpeedDown", p.SpeedDown);
		ini.GetFloat("AutoExposure", "ExposureCompensation", p.ExposureCompensation);
	}

	// ---- Artist LUT ----
	if (m_LUTBaker && ini.HasSection("ArtistLUT"))
	{
		std::string path = m_LUTBaker->GetArtistLUTPath();
		float weight = m_LUTBaker->ArtistLUTWeight();
		ini.GetString("ArtistLUT", "Path", path);
		ini.GetFloat("ArtistLUT", "Weight", weight);

		std::error_code ec;
		if (path.empty())
		{
			m_LUTBaker->ClearArtistLUT();
			m_LUTBaker->ArtistLUTWeight() = weight;
		}
		else if (std::filesystem::exists(path, ec))
		{
			if (path != m_LUTBaker->GetArtistLUTPath())
				m_LUTBaker->LoadArtistLUT(path.c_str());
			m_LUTBaker->ArtistLUTWeight() = weight;
		}
		// パスが記録されているのにファイルが消えている場合は
		// 何もしない (既定のまま)。
	}

	// ---- Lumen (Params 一式。DebugMode はコード初期値 = Off のまま) ----
	if (m_Lumen && ini.HasSection("Lumen"))
	{
		ReadLumen(ini, m_Lumen->GetParams());
	}

	// ---- Volumetric Fog (レンダラ設定) ----
	if (m_VolumetricFog && ini.HasSection("VolumetricFog"))
	{
		ReadVolumetricFog(ini, m_VolumetricFog->GetParams());
	}

	// ---- ビューポート操作設定 ----
	if (m_CameraActor && ini.HasSection("EditorViewport"))
	{
		ReadEditorViewport(ini, m_CameraActor->GetViewportSettings());
	}

	// ---- 全アクター ([Actor.N] セクション、スポーン順で同定) ----
	if (m_World)
	{
		const auto& actors = m_World->GetActors();
		for (int i = 0; i < (int)actors.size(); ++i)
		{
			char section[32];
			sprintf_s(section, "Actor.%d", i);
			if (!ini.HasSection(section))
				continue;

			AActor* actor = actors[i].get();

			// クラス名の一致チェック (レベル構成が変わった後の安全弁。
			// 専用クラス化する前の基底クラス名で保存されたセクションも受け入れる)
			std::string savedClass;
			ini.GetString(section, "Class", savedClass);
			if (!IsSavedActorClassCompatible(savedClass, actor))
				continue;

			// 現在値をベースに、INI に在るキーだけ上書きして適用
			ActorSnapshot snap = CaptureActor(actor);
			ReadActor(ini, section, snap);
			ApplyActor(actor, snap);
		}
	}
}

// ------------------------------------------------------------
//  保存: 現在値 -> INI
// ------------------------------------------------------------
bool SettingsManager::SaveCurrent() const
{
	// テストドライバ実行中 (SetSaveEnabled(false)) は INI を書き換えない
	if (!m_bSaveEnabled)
		return false;

	if (!m_Initialized)
		return false;

	ConfigFile ini;

	// ---- 次回起動時に開くレベル (GameManager が開いているレベルを渡す) ----
	if (!m_StartupLevel.empty())
	{
		ini.SetString("Level", "StartupLevel", m_StartupLevel);
	}

	if (m_ImGui)
	{
		WriteImGuiLayout(ini, m_ImGui->GetLayoutSettings());
	}

	if (m_PostProcess)
	{
		WritePostProcess(ini, m_PostProcess->Settings(), m_PostProcess->EV());
	}

	if (m_AutoExposure)
	{
		const AutoExposure::Params& p = m_AutoExposure->GetParams();
		ini.SetFloat("AutoExposure", "MinLogLuminance", p.MinLogLuminance);
		ini.SetFloat("AutoExposure", "MaxLogLuminance", p.MaxLogLuminance);
		ini.SetFloat("AutoExposure", "LowPercent", p.LowPercent);
		ini.SetFloat("AutoExposure", "HighPercent", p.HighPercent);
		ini.SetFloat("AutoExposure", "MinBrightness", p.MinBrightness);
		ini.SetFloat("AutoExposure", "MaxBrightness", p.MaxBrightness);
		ini.SetFloat("AutoExposure", "SpeedUp", p.SpeedUp);
		ini.SetFloat("AutoExposure", "SpeedDown", p.SpeedDown);
		ini.SetFloat("AutoExposure", "ExposureCompensation", p.ExposureCompensation);
	}

	if (m_LUTBaker)
	{
		ini.SetString("ArtistLUT", "Path", m_LUTBaker->GetArtistLUTPath());
		ini.SetFloat("ArtistLUT", "Weight", m_LUTBaker->ArtistLUTWeight());
	}

	if (m_SceneRenderer)
	{
		const FSceneRenderer::FTranslucencyParams& t = m_SceneRenderer->GetTranslucencyParams();
		ini.SetInt("Translucency", "SortPolicy", (int)t.SortPolicy);
		ini.SetFloat3("Translucency", "SortAxis", t.SortAxis);

		WriteAntiAliasing(ini, m_SceneRenderer->GetAntiAliasingParams());
	}

	if (m_Lumen)
	{
		WriteLumen(ini, m_Lumen->GetParams());
	}

	if (m_VolumetricFog)
	{
		WriteVolumetricFog(ini, m_VolumetricFog->GetParams());
	}

	if (m_CameraActor)
	{
		WriteEditorViewport(ini, m_CameraActor->GetViewportSettings());
	}

	if (m_World)
	{
		const auto& actors = m_World->GetActors();
		for (int i = 0; i < (int)actors.size(); ++i)
		{
			char section[32];
			sprintf_s(section, "Actor.%d", i);
			WriteActor(ini, section, CaptureActor(actors[i].get()));
		}
	}

	// Saved/Config ディレクトリを掘ってから書き出し
	std::error_code ec;
	std::filesystem::create_directories(
		std::filesystem::path(CONFIG_PATH).parent_path(), ec);

	return ini.Save(CONFIG_PATH);
}

// ------------------------------------------------------------
//  Reset 系: Default スナップショットへ巻き戻す
// ------------------------------------------------------------
void SettingsManager::ResetImGuiLayout()
{
	if (m_ImGui)
	{
		m_ImGui->GetLayoutSettings() = m_DefaultLayout;
	}
}

void SettingsManager::ResetPostProcess()
{
	if (m_PostProcess)
	{
		// グレイン時刻はランタイム値なので現在値を引き継ぐ
		const float grainTime = m_PostProcess->Settings().FilmGrainTime;
		m_PostProcess->Settings() = m_DefaultPP;
		m_PostProcess->Settings().FilmGrainTime = grainTime;
		m_PostProcess->EV() = m_DefaultEV;
		m_PostProcess->Settings().Exposure = powf(2.0f, m_DefaultEV);
	}

	// Artist LUT も Details の Post Process Volume セクション配下なので一緒に戻す。
	// グレーディング値の変化は ColorGradingLUTBaker::UpdateIfDirty の
	// ParamsChanged が検出するので、明示的な MarkDirty は不要。
	if (m_LUTBaker)
	{
		std::error_code ec;
		if (!m_DefaultLUTPath.empty() && std::filesystem::exists(m_DefaultLUTPath, ec))
		{
			if (m_LUTBaker->GetArtistLUTPath() != m_DefaultLUTPath)
				m_LUTBaker->LoadArtistLUT(m_DefaultLUTPath.c_str());
		}
		else
		{
			m_LUTBaker->ClearArtistLUT();
		}
		m_LUTBaker->ArtistLUTWeight() = m_DefaultLUTWeight;
	}
}

void SettingsManager::ResetAutoExposure()
{
	if (m_AutoExposure)
	{
		m_AutoExposure->GetParams() = m_DefaultAE;
	}
}

void SettingsManager::ResetActor(AActor* Actor)
{
	if (!m_World || Actor == nullptr)
		return;

	// アクターのポインタで Default スナップショットと対応付ける
	// (無い = スナップショットの外でスポーンされたアクター。戻す値が無いので何もしない)
	auto it = m_DefaultActors.find(Actor);
	if (it == m_DefaultActors.end())
		return;

	// 構成が変わっている (クラス名不一致) 場合は ApplyActor 側で何もしない
	ApplyActor(Actor, it->second);
}

void SettingsManager::ResetAllActors()
{
	if (!m_World)
		return;

	const auto& actors = m_World->GetActors();
	for (const auto& actor : actors)
	{
		ResetActor(actor.get());
	}
}

void SettingsManager::ResetLight(int Index)
{
	if (!m_World || Index < 0)
		return;

	std::vector<ALight*> lights;
	m_World->GetActorsOfClass<ALight>(lights);
	if (Index >= (int)lights.size())
		return;

	ResetActor(lights[Index]);
}

void SettingsManager::ResetAllLights()
{
	if (!m_World)
		return;

	std::vector<ALight*> lights;
	m_World->GetActorsOfClass<ALight>(lights);
	for (ALight* light : lights)
	{
		ResetActor(light);
	}
}

void SettingsManager::ResetLumen()
{
	if (m_Lumen)
	{
		// Debug View は永続化対象外のランタイム値なので現在の表示を維持する
		FLumenSceneData::Params& p = m_Lumen->GetParams();
		const unsigned int debugMode = p.DebugMode;
		p = m_DefaultLumen;
		p.DebugMode = debugMode;
	}
}

void SettingsManager::ResetVolumetricFog()
{
	if (m_VolumetricFog)
	{
		m_VolumetricFog->GetParams() = m_DefaultVolumetricFog;
	}
}

void SettingsManager::ResetEditorViewport()
{
	if (m_CameraActor)
	{
		m_CameraActor->GetViewportSettings() = m_DefaultViewport;
	}
}

void SettingsManager::ResetAntiAliasing()
{
	if (m_SceneRenderer)
	{
		// FTemporalAADebugSettings (可視化 / ジッタ / ワンショット要求) は別構造体なので触れない
		m_SceneRenderer->GetAntiAliasingParams() = m_DefaultAntiAliasing;
	}
}

void SettingsManager::ResetAll()
{
	ResetImGuiLayout();
	ResetPostProcess();
	ResetAutoExposure();
	ResetAllActors();
	ResetLumen();
	ResetVolumetricFog();
	ResetEditorViewport();
	ResetAntiAliasing();
}

int SettingsManager::GetDefaultLightCount() const
{
	int count = 0;
	for (const auto& pair : m_DefaultActors)
	{
		const ActorSnapshot& actor = pair.second;
		for (const ComponentSnapshot& component : actor.Components)
		{
			if (component.bLight)
			{
				++count;
				break;
			}
		}
	}
	return count;
}

// ------------------------------------------------------------
//  アクターのキャプチャ / 適用
// ------------------------------------------------------------
SettingsManager::ActorSnapshot SettingsManager::CaptureActor(AActor* Actor)
{
	ActorSnapshot snap;
	if (Actor == nullptr)
		return snap;

	snap.ClassName = UWorld::GetClassDisplayName(Actor);
	snap.Label = Actor->GetActorLabel();

	if (auto* volume = dynamic_cast<APostProcessVolume*>(Actor))
	{
		snap.bPostProcessVolume = true;
		snap.PPEnabled = volume->bEnabled;
		snap.PPUnbound = volume->bUnbound;
		snap.PPBlendWeight = volume->BlendWeight;
	}

	if (auto* tree = dynamic_cast<ATree*>(Actor))
	{
		snap.bTree = true;
		snap.Tree = tree->GetTreeParams();
		snap.TreeMaterialPreset = ATree::MaterialPresetVersion;
	}

	if (auto* terrain = dynamic_cast<ATerrain*>(Actor))
	{
		snap.bTerrain = true;
		snap.Terrain = terrain->GetTerrainParams();
	}

	if (auto* sea = dynamic_cast<ASea*>(Actor))
	{
		snap.bSea = true;
		snap.Sea = sea->GetSeaParams();
	}

	for (const auto& component : Actor->GetComponents())
	{
		snap.Components.push_back(CaptureComponent(component.get()));
	}

	// ACampfire: ライトの Intensity はゆらぎ込みで毎フレーム変わるので、ゆらぎの中心を保存する
	// (保存した瞬間の位相で INI の値がぶれない)
	if (auto* campfire = dynamic_cast<ACampfire*>(Actor))
	{
		snap.bCampfire = true;
		snap.CampfireFlickerAmount = campfire->GetFlickerAmount();
		snap.CampfireFlickerSpeed = campfire->GetFlickerSpeed();

		const float flicker = campfire->GetCurrentFlicker();
		const auto& components = Actor->GetComponents();
		for (size_t i = 0; i < components.size() && i < snap.Components.size(); ++i)
		{
			if (components[i].get() == campfire->GetLightComponent() && flicker > 1e-3f)
			{
				snap.Components[i].Intensity /= flicker;
			}
		}
	}

	return snap;
}

void SettingsManager::ApplyActor(AActor* Actor, const ActorSnapshot& Snap)
{
	if (Actor == nullptr)
		return;
	if (Snap.ClassName != UWorld::GetClassDisplayName(Actor))
		return;

	if (!Snap.Label.empty())
	{
		Actor->SetActorLabel(Snap.Label);
	}

	if (auto* volume = dynamic_cast<APostProcessVolume*>(Actor))
	{
		if (Snap.bPostProcessVolume)
		{
			volume->bEnabled = Snap.PPEnabled;
			volume->bUnbound = Snap.PPUnbound;
			volume->BlendWeight = Snap.PPBlendWeight;
		}
	}

	if (auto* fog = dynamic_cast<AExponentialHeightFog*>(Actor))
	{
		if (Snap.bExponentialHeightFogActor)
		{
			fog->SetEnabled(Snap.FogEnabled);
		}
	}

	if (auto* tree = dynamic_cast<ATree*>(Actor))
	{
		if (Snap.bTree)
		{
			tree->SetTreeParams(Snap.Tree);	// 次の Tick で再生成 (ハッシュが同じなら何もしない)
		}
	}

	if (auto* terrain = dynamic_cast<ATerrain*>(Actor))
	{
		if (Snap.bTerrain)
		{
			terrain->SetTerrainParams(Snap.Terrain);	// 次の Tick で再生成 (ハッシュが同じなら何もしない)
		}
	}

	if (auto* sea = dynamic_cast<ASea*>(Actor))
	{
		if (Snap.bSea)
		{
			sea->SetSeaParams(Snap.Sea);	// 次の Tick で再生成
		}
	}

	if (auto* campfire = dynamic_cast<ACampfire*>(Actor))
	{
		if (Snap.bCampfire)
		{
			campfire->SetFlickerAmount(Snap.CampfireFlickerAmount);
			campfire->SetFlickerSpeed(Snap.CampfireFlickerSpeed);
		}
		// この後のコンポーネント適用でライトの Intensity (ゆらぎの中心) が入るので、
		// 「入れた値 = 中心」として扱わせる
		campfire->ResetFlicker();
	}

	// コンポーネントは生成順インデックスで対応付け、
	// クラス名が一致するものだけ適用する
	const auto& components = Actor->GetComponents();
	const size_t count = std::min<size_t>(components.size(), Snap.Components.size());
	for (size_t i = 0; i < count; ++i)
	{
		UActorComponent* component = components[i].get();
		if (Snap.Components[i].ClassName != UWorld::GetClassDisplayName(component))
			continue;

		ApplyComponent(component, Snap.Components[i]);
	}

	// ATree: 保存されたマテリアルがコンストラクタの既定値 (葉の Substrate 等) より古い
	// 版のものなら、既定値で上書きする (旧 INI の C0.M1.* が新しい見た目を隠さないように)。
	// 同じ版で保存されたユーザーの編集はそのまま残る
	if (auto* tree = dynamic_cast<ATree*>(Actor))
	{
		if (Snap.bTree && Snap.TreeMaterialPreset < ATree::MaterialPresetVersion)
		{
			tree->ApplyDefaultMaterials();
		}
	}
}

// ------------------------------------------------------------
//  コンポーネントのキャプチャ / 適用
// ------------------------------------------------------------
SettingsManager::ComponentSnapshot SettingsManager::CaptureComponent(UActorComponent* Component)
{
	ComponentSnapshot snap;
	if (Component == nullptr)
		return snap;

	snap.ClassName = UWorld::GetClassDisplayName(Component);

	if (auto* scene = dynamic_cast<USceneComponent*>(Component))
	{
		snap.bScene = true;
		snap.Location = scene->GetRelativeLocation();
		snap.Rotation = scene->GetRelativeRotation();
		snap.Scale = scene->GetRelativeScale3D();
	}

	if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(Component))
	{
		snap.bPrimitive = true;
		snap.Visible = primitive->IsVisible();
		snap.CastShadow = primitive->GetCastShadow();
		snap.AffectDistanceField = primitive->GetAffectDistanceFieldLighting();
		snap.MinDrawDistance = primitive->GetMinDrawDistance();
		snap.MaxDrawDistance = primitive->GetCachedMaxDrawDistance();
		snap.TranslucencySortPriority = primitive->GetTranslucentSortPriority();
	}

	if (auto* camera = dynamic_cast<UCameraComponent*>(Component))
	{
		snap.bCamera = true;
		snap.FOV = camera->GetFieldOfView();
		snap.NearClip = camera->GetNearClip();
		snap.FarClip = camera->GetFarClip();
	}

	if (auto* polygon = dynamic_cast<UPolygon2DComponent*>(Component))
	{
		snap.bPolygon2D = true;
		snap.VertexColor = polygon->GetVertexColor();
	}

	// マテリアルスロット (StaticMesh は全スロット / FieldQuad は 1 枚)
	if (auto* mesh = dynamic_cast<UStaticMeshComponent*>(Component))
	{
		// メッシュアセット (ディスクのファイルのみ。プロシージャルは空)
		if (mesh->GetStaticMesh())
		{
			snap.StaticMeshPath = mesh->GetStaticMesh()->GetSourcePath();
		}

		const unsigned int num = mesh->GetNumMaterialSlots();
		snap.Materials.resize(num);
		for (unsigned int i = 0; i < num; ++i)
		{
			snap.Materials[i] = CaptureMaterial(mesh->GetMaterial(i));
		}
	}
	else if (auto* skinned = dynamic_cast<USkinnedMeshComponent*>(Component))
	{
		if (skinned->GetSkeletalMesh())
		{
			snap.SkeletalMeshPath = skinned->GetSkeletalMesh()->GetSourcePath();
		}

		const unsigned int num = skinned->GetNumMaterialSlots();
		snap.Materials.resize(num);
		for (unsigned int i = 0; i < num; ++i)
		{
			snap.Materials[i] = CaptureMaterial(skinned->GetMaterial(i));
		}
	}
	else if (auto* quad = dynamic_cast<UFieldQuadComponent*>(Component))
	{
		snap.Materials.resize(1);
		snap.Materials[0] = CaptureMaterial(quad->GetMaterial());
	}

	if (auto* skeletal = dynamic_cast<USkeletalMeshComponent*>(Component))
	{
		snap.bSkeletalMesh = true;
		snap.AnimPlayRate = skeletal->GetPlayRate();
		snap.AnimLooping = skeletal->IsLooping();
		snap.AnimPlaying = skeletal->IsPlaying();
		snap.AnimPauseAnims = skeletal->bPauseAnims;
		snap.AnimGlobalRateScale = skeletal->GlobalAnimRateScale;
		snap.AnimBoundsScale = skeletal->BoundsScale;
	}

	if (auto* light = dynamic_cast<ULightComponent*>(Component))
	{
		snap.bLight = true;
		CaptureLightComponent(light, snap);
	}

	if (auto* fog = dynamic_cast<UExponentialHeightFogComponent*>(Component))
	{
		snap.bExponentialHeightFog = true;
		CaptureFogComponent(fog, snap);
	}

	if (auto* heterogeneousVolume = dynamic_cast<UHeterogeneousVolumeComponent*>(Component))
	{
		snap.bHeterogeneousVolume = true;
		snap.HVVolumeResolution = heterogeneousVolume->GetVolumeResolution();
		snap.HVStepFactor = heterogeneousVolume->GetStepFactor();
		snap.HVShadowStepFactor = heterogeneousVolume->GetShadowStepFactor();
		snap.HVShadowBiasFactor = heterogeneousVolume->GetShadowBiasFactor();
		snap.HVLightingDownsampleFactor = heterogeneousVolume->GetLightingDownsampleFactor();
		snap.HVSource = (int)heterogeneousVolume->GetVolumeSource();
		snap.HVCloud = heterogeneousVolume->GetCloudParams();
		snap.HVFire = heterogeneousVolume->GetFireParams();
		snap.HVMaterial = heterogeneousVolume->GetVolumeMaterial();
	}

	return snap;
}

void SettingsManager::ApplyComponent(UActorComponent* Component, const ComponentSnapshot& Snap)
{
	if (Component == nullptr)
		return;

	if (auto* scene = dynamic_cast<USceneComponent*>(Component))
	{
		if (Snap.bScene)
		{
			scene->SetRelativeLocation(Snap.Location);
			scene->SetRelativeRotation(Snap.Rotation);
			scene->SetRelativeScale3D(Snap.Scale);
		}
	}

	if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(Component))
	{
		if (Snap.bPrimitive)
		{
			primitive->SetVisibility(Snap.Visible);
			primitive->SetCastShadow(Snap.CastShadow);
			primitive->SetAffectDistanceFieldLighting(Snap.AffectDistanceField);
			primitive->SetMinDrawDistance(Snap.MinDrawDistance);
			primitive->SetCachedMaxDrawDistance(Snap.MaxDrawDistance);
			primitive->SetTranslucentSortPriority(Snap.TranslucencySortPriority);
		}

		// 適用 (起動時の INI 読み込み / Reset / Details の Reset Actor) はテレポート扱い (bTeleport):
		// 次のトランスフォームプッシュで前フレーム変換 = 今の変換にし、ベロシティを出さない。
		// ApplyComponent は static なのでワールドへはコンポーネント経由で辿る
		if (UWorld* world = primitive->GetWorld())
		{
			world->GetScene()->MarkPrimitiveTeleported(primitive);
		}
	}

	if (auto* camera = dynamic_cast<UCameraComponent*>(Component))
	{
		if (Snap.bCamera)
		{
			camera->SetFieldOfView(Snap.FOV);
			camera->SetNearClip(Snap.NearClip);
			camera->SetFarClip(Snap.FarClip);
		}

		// 適用 (起動時の INI 読み込み / Reset / Details の Reset Actor) はテレポート扱い:
		// ラッチを立てる -> ACameraActor::Tick がコントローラの慣性を捨て、
		// UWorld::CalcSceneView が消費して FSceneView::bCameraCut (前フレーム情報の破棄) になる
		camera->NotifyCameraCut();
	}

	if (auto* polygon = dynamic_cast<UPolygon2DComponent*>(Component))
	{
		if (Snap.bPolygon2D)
		{
			polygon->SetVertexColor(Snap.VertexColor);
		}
	}

	// メッシュアセット (Content Drawer で差し替えた / 配置したもの)。今と同じパスなら触らない。
	// マテリアルより先に適用する (スケルタルはスロット数がメッシュで広がる)
	if (auto* mesh = dynamic_cast<UStaticMeshComponent*>(Component))
	{
		const std::string current = mesh->GetStaticMesh() ? mesh->GetStaticMesh()->GetSourcePath() : std::string();
		if (!Snap.StaticMeshPath.empty() && Snap.StaticMeshPath != current)
		{
			mesh->SetStaticMesh(Snap.StaticMeshPath.c_str());
		}
	}
	else if (auto* skinned = dynamic_cast<USkinnedMeshComponent*>(Component))
	{
		const std::string current = skinned->GetSkeletalMesh() ? skinned->GetSkeletalMesh()->GetSourcePath() : std::string();
		if (!Snap.SkeletalMeshPath.empty() && Snap.SkeletalMeshPath != current)
		{
			skinned->SetSkeletalMesh(Snap.SkeletalMeshPath.c_str());
		}
	}

	// マテリアル (直接代入なので明示的に MarkRenderStateDirty する)
	if (auto* mesh = dynamic_cast<UStaticMeshComponent*>(Component))
	{
		const unsigned int num = std::min<unsigned int>(
			mesh->GetNumMaterialSlots(), (unsigned int)Snap.Materials.size());
		for (unsigned int i = 0; i < num; ++i)
		{
			ApplyMaterial(mesh->GetMaterial(i), Snap.Materials[i]);
		}
		if (num > 0)
		{
			mesh->MarkRenderStateDirty();
		}
	}
	else if (auto* skinned = dynamic_cast<USkinnedMeshComponent*>(Component))
	{
		const unsigned int num = std::min<unsigned int>(
			skinned->GetNumMaterialSlots(), (unsigned int)Snap.Materials.size());
		for (unsigned int i = 0; i < num; ++i)
		{
			ApplyMaterial(skinned->GetMaterial(i), Snap.Materials[i]);
		}
		if (num > 0)
		{
			skinned->MarkRenderStateDirty();
		}
	}
	else if (auto* quad = dynamic_cast<UFieldQuadComponent*>(Component))
	{
		if (!Snap.Materials.empty())
		{
			ApplyMaterial(quad->GetMaterial(), Snap.Materials[0]);
			quad->MarkRenderStateDirty();
		}
	}

	if (auto* skeletal = dynamic_cast<USkeletalMeshComponent*>(Component))
	{
		if (Snap.bSkeletalMesh)
		{
			skeletal->SetPlayRate(Snap.AnimPlayRate);
			skeletal->SetLooping(Snap.AnimLooping);
			if (Snap.AnimPlaying) skeletal->Play(Snap.AnimLooping);
			else                  skeletal->Stop();
			skeletal->bPauseAnims = Snap.AnimPauseAnims;
			skeletal->GlobalAnimRateScale = Snap.AnimGlobalRateScale;
			skeletal->BoundsScale = Snap.AnimBoundsScale;
		}
	}

	if (auto* light = dynamic_cast<ULightComponent*>(Component))
	{
		if (Snap.bLight)
		{
			ApplyLightComponent(light, Snap);
		}
	}

	if (auto* fog = dynamic_cast<UExponentialHeightFogComponent*>(Component))
	{
		if (Snap.bExponentialHeightFog)
		{
			ApplyFogComponent(fog, Snap);
		}
	}

	if (auto* heterogeneousVolume = dynamic_cast<UHeterogeneousVolumeComponent*>(Component))
	{
		if (Snap.bHeterogeneousVolume)
		{
			// セッター経由 (MarkRenderStateDirty 込み。範囲外の値はセッター / Sanitize が丸める)
			heterogeneousVolume->SetVolumeResolution(Snap.HVVolumeResolution);
			heterogeneousVolume->SetStepFactor(Snap.HVStepFactor);
			heterogeneousVolume->SetShadowStepFactor(Snap.HVShadowStepFactor);
			heterogeneousVolume->SetShadowBiasFactor(Snap.HVShadowBiasFactor);
			heterogeneousVolume->SetLightingDownsampleFactor(Snap.HVLightingDownsampleFactor);
			int source = Snap.HVSource;
			if (source < 0 || source >= (int)EHeterogeneousVolumeSource::MAX)
				source = (int)EHeterogeneousVolumeSource::ProceduralCloud;
			heterogeneousVolume->SetVolumeSource((EHeterogeneousVolumeSource)source);
			heterogeneousVolume->SetCloudParams(Snap.HVCloud);
			heterogeneousVolume->SetFireParams(Snap.HVFire);
			heterogeneousVolume->SetVolumeMaterial(Snap.HVMaterial);
		}
	}
}

// ------------------------------------------------------------
//  マテリアルのキャプチャ / 適用
// ------------------------------------------------------------
SettingsManager::MaterialSnapshot SettingsManager::CaptureMaterial(const Material& Mat)
{
	MaterialSnapshot snap;
	snap.BaseColor = Mat.Params.BaseColor;
	snap.EmissionColor = Mat.Params.EmissionColor;
	snap.Metallic = Mat.Params.Metallic;
	snap.Specular = Mat.Params.Specular;
	snap.Roughness = Mat.Params.Roughness;
	snap.NormalWeight = Mat.Params.NormalWeight;
	snap.Unlit = (Mat.Params.Unlit != FALSE);

	snap.BlendMode = (int)Mat.Params.BlendMode;
	snap.TwoSided = Mat.IsTwoSided();
	snap.EnableResponsiveAA = Mat.ShouldEnableResponsiveAA();
	snap.Opacity = Mat.Params.Opacity;
	snap.OpacityMaskClipValue = Mat.Params.OpacityMaskClipValue;

	// ---- Substrate Slab BSDF ----
	snap.bUseSubstrate = Mat.IsSubstrateEnabled();
	snap.SubstrateDiffuseAlbedo = Mat.Params.SubstrateDiffuseAlbedo;
	snap.SubstrateF0 = Mat.Params.SubstrateF0;
	snap.SubstrateF90 = Mat.Params.SubstrateF90;
	snap.SubstrateTransmittanceColor = Mat.Params.SubstrateTransmittanceColor;
	snap.SubstrateFuzzColor = Mat.Params.SubstrateFuzzColor;
	snap.SubstrateAnisotropy = Mat.Params.SubstrateAnisotropy;
	snap.SubstrateSSSPhaseAnisotropy = Mat.Params.SubstrateSSSPhaseAnisotropy;
	snap.SubstrateThickness = Mat.Params.SubstrateThickness;
	snap.SubstrateSSSType = (int)Mat.Params.SubstrateSSSType;
	snap.SubstrateSecondRoughness = Mat.Params.SubstrateSecondRoughness;
	snap.SubstrateSecondRoughnessWeight = Mat.Params.SubstrateSecondRoughnessWeight;
	snap.SubstrateFuzzRoughness = Mat.Params.SubstrateFuzzRoughness;
	snap.SubstrateIsThin = (Mat.Params.SubstrateIsThin != FALSE);

	// ---- Refraction ----
	snap.RefractionMethod = (int)Mat.Params.RefractionMethod;
	snap.RefractionUseF0 = Mat.IsRefractionUseF0();
	snap.RefractionDataX = Mat.Params.RefractionData.x;
	snap.RefractionDataY = Mat.Params.RefractionData.y;
	snap.RefractionDepthBias = Mat.Params.RefractionDepthBias;

	// ---- Material Domain / Volume ----
	snap.MaterialDomain = (int)Mat.GetMaterialDomain();
	snap.VolumeAlbedo = Mat.VolumeParams.Albedo;
	snap.VolumeEmissive = Mat.VolumeParams.Emissive;
	snap.VolumeExtinctionParams = Mat.VolumeParams.ExtinctionParams;
	snap.VolumeNoiseScale = Mat.VolumeParams.NoiseScale;
	snap.VolumeNoiseOffsetSpeed = Mat.VolumeParams.NoiseOffsetSpeed;
	snap.VolumeNoiseParams = Mat.VolumeParams.NoiseParams;
	return snap;
}

void SettingsManager::ApplyMaterial(Material& Mat, const MaterialSnapshot& Snap)
{
	Mat.Params.BaseColor = Snap.BaseColor;
	Mat.Params.EmissionColor = Snap.EmissionColor;
	Mat.Params.Metallic = Snap.Metallic;
	Mat.Params.Specular = Snap.Specular;
	Mat.Params.Roughness = Snap.Roughness;
	Mat.Params.NormalWeight = Snap.NormalWeight;
	Mat.Params.Unlit = Snap.Unlit ? TRUE : FALSE;

	// ---- Blend Mode / Two Sided (範囲外値は Opaque に丸める) ----
	int blendMode = Snap.BlendMode;
	if (blendMode < 0 || blendMode >= (int)EBlendMode::BLEND_MAX)
		blendMode = (int)EBlendMode::BLEND_Opaque;
	Mat.Params.BlendMode = (EBlendMode)blendMode;

	Mat.SetTwoSided(Snap.TwoSided);
	Mat.SetEnableResponsiveAA(Snap.EnableResponsiveAA);
	Mat.Params.Opacity = Snap.Opacity;
	Mat.Params.OpacityMaskClipValue = Snap.OpacityMaskClipValue;

	// ---- Substrate Slab BSDF ----
	Mat.SetUseSubstrate(Snap.bUseSubstrate);
	Mat.Params.SubstrateDiffuseAlbedo = Snap.SubstrateDiffuseAlbedo;
	Mat.Params.SubstrateF0 = Snap.SubstrateF0;
	Mat.Params.SubstrateF90 = Snap.SubstrateF90;
	Mat.Params.SubstrateTransmittanceColor = Snap.SubstrateTransmittanceColor;
	Mat.Params.SubstrateFuzzColor = Snap.SubstrateFuzzColor;
	Mat.Params.SubstrateAnisotropy = Snap.SubstrateAnisotropy;
	Mat.Params.SubstrateSSSPhaseAnisotropy = Snap.SubstrateSSSPhaseAnisotropy;
	Mat.Params.SubstrateThickness = Snap.SubstrateThickness;

	// SSSType (範囲外値は None に丸める)
	int sssType = Snap.SubstrateSSSType;
	if (sssType < 0 || sssType >= (int)ESubstrateSSSType::MAX)
		sssType = (int)ESubstrateSSSType::None;
	Mat.SetSubstrateSSSType((ESubstrateSSSType)sssType);

	Mat.Params.SubstrateSecondRoughness = Snap.SubstrateSecondRoughness;
	Mat.Params.SubstrateSecondRoughnessWeight = Snap.SubstrateSecondRoughnessWeight;
	Mat.Params.SubstrateFuzzRoughness = Snap.SubstrateFuzzRoughness;
	Mat.Params.SubstrateIsThin = Snap.SubstrateIsThin ? TRUE : FALSE;

	// ---- Refraction (範囲外値は None に丸める) ----
	int refractionMethod = Snap.RefractionMethod;
	if (refractionMethod < 0 || refractionMethod >= (int)ERefractionMethod::MAX)
		refractionMethod = (int)ERefractionMethod::None;
	Mat.SetRefractionMethod((ERefractionMethod)refractionMethod);

	Mat.Params.RefractionData = { Snap.RefractionDataX, Snap.RefractionDataY };
	Mat.Params.RefractionDepthBias = Snap.RefractionDepthBias;

	// ---- Material Domain / Volume (範囲外値は Surface に丸める) ----
	int domain = Snap.MaterialDomain;
	if (domain < 0 || domain >= (int)EMaterialDomain::MD_MAX)
		domain = (int)EMaterialDomain::MD_Surface;
	Mat.SetMaterialDomain((EMaterialDomain)domain);
	Mat.VolumeParams.Albedo = Snap.VolumeAlbedo;
	Mat.VolumeParams.Emissive = Snap.VolumeEmissive;
	Mat.VolumeParams.ExtinctionParams = Snap.VolumeExtinctionParams;
	Mat.VolumeParams.NoiseScale = Snap.VolumeNoiseScale;
	Mat.VolumeParams.NoiseOffsetSpeed = Snap.VolumeNoiseOffsetSpeed;
	Mat.VolumeParams.NoiseParams = Snap.VolumeNoiseParams;
	Mat.SetRefractionUseF0(Snap.RefractionUseF0);
}

// ------------------------------------------------------------
//  ライトコンポーネントのキャプチャ / 適用
// ------------------------------------------------------------
const char* SettingsManager::LightTypeNameOf(const ULightComponent* Light)
{
	if (!Light)
		return "None";

	switch (Light->GetLightType())
	{
	case LightType_Directional:	return "Directional";
	case LightType_Point:		return "Point";
	case LightType_Spot:		return "Spot";
	case LightType_Rect:		return "Rect";
	default:					break;
	}
	return "None";
}

void SettingsManager::CaptureLightComponent(const ULightComponent* Light, ComponentSnapshot& InOut)
{
	if (!Light)
		return;

	InOut.LightTypeName = LightTypeNameOf(Light);

	InOut.Visible = Light->IsVisible();
	InOut.AffectsWorld = Light->GetAffectsWorld();
	InOut.Intensity = Light->GetIntensity();
	InOut.LightColor = Light->GetLightColor();
	InOut.UseTemperature = Light->GetUseTemperature();
	InOut.Temperature = Light->GetTemperature();
	InOut.SpecularScale = Light->GetSpecularScale();
	InOut.DiffuseScale = Light->GetDiffuseScale();
	InOut.IndirectLightingIntensity = Light->GetIndirectLightingIntensity();
	InOut.AffectTranslucentLighting = Light->GetAffectTranslucentLighting();
	InOut.AffectGlobalIllumination = Light->GetAffectGlobalIllumination();
	InOut.MaxDrawDistance = Light->GetMaxDrawDistance();
	InOut.MaxDistanceFadeRange = Light->GetMaxDistanceFadeRange();

	InOut.CastShadows = Light->GetCastShadows();
	InOut.CastDynamicShadows = Light->GetCastDynamicShadows();
	InOut.ShadowBias = Light->GetShadowBias();
	InOut.ShadowSlopeBias = Light->GetShadowSlopeBias();
	InOut.UseRayTracedDistanceFieldShadows = Light->GetUseRayTracedDistanceFieldShadows();
	InOut.CastVolumetricShadow = Light->GetCastVolumetricShadow();
	InOut.ContactShadowLength = Light->GetContactShadowLength();
	InOut.ContactShadowLengthInWS = Light->GetContactShadowLengthInWS();
	InOut.ContactShadowCastingIntensity = Light->GetContactShadowCastingIntensity();
	InOut.ContactShadowNonCastingIntensity = Light->GetContactShadowNonCastingIntensity();
	InOut.VolumetricScatteringIntensity = Light->GetVolumetricScatteringIntensity();

	if (auto* directional = dynamic_cast<const UDirectionalLightComponent*>(Light))
	{
		InOut.DynamicShadowDistance = directional->GetDynamicShadowDistanceMovableLight();
		InOut.DynamicShadowCascades = directional->GetDynamicShadowCascades();
		InOut.CascadeDistributionExponent = directional->GetCascadeDistributionExponent();
		InOut.ShadowDistanceFadeoutFraction = directional->GetShadowDistanceFadeoutFraction();
		InOut.DistanceFieldShadowDistance = directional->GetDistanceFieldShadowDistance();
		InOut.DistanceFieldTraceDistance = directional->GetTraceDistance();
		InOut.LightSourceAngle = directional->GetLightSourceAngle();
		InOut.LightSourceSoftAngle = directional->GetLightSourceSoftAngle();
		InOut.ForwardShadingPriority = directional->GetForwardShadingPriority();
		InOut.AtmosphereSunLight = directional->GetAtmosphereSunLight();
		InOut.AtmosphereSunLightIndex = (int)directional->GetAtmosphereSunLightIndex();
	}

	if (auto* local = dynamic_cast<const ULocalLightComponent*>(Light))
	{
		InOut.AttenuationRadius = local->GetAttenuationRadius();
		InOut.IntensityUnits = (int)local->GetIntensityUnits();
	}

	if (auto* point = dynamic_cast<const UPointLightComponent*>(Light))
	{
		InOut.SourceRadius = point->GetSourceRadius();
		InOut.SoftSourceRadius = point->GetSoftSourceRadius();
		InOut.SourceLength = point->GetSourceLength();
		InOut.LightFalloffExponent = point->GetLightFalloffExponent();
		InOut.UseInverseSquaredFalloff = point->GetUseInverseSquaredFalloff();
	}

	if (auto* spot = dynamic_cast<const USpotLightComponent*>(Light))
	{
		InOut.InnerConeAngle = spot->GetInnerConeAngle();
		InOut.OuterConeAngle = spot->GetOuterConeAngle();
	}

	if (auto* rect = dynamic_cast<const URectLightComponent*>(Light))
	{
		InOut.SourceWidth = rect->GetSourceWidth();
		InOut.SourceHeight = rect->GetSourceHeight();
		InOut.BarnDoorAngle = rect->GetBarnDoorAngle();
		InOut.BarnDoorLength = rect->GetBarnDoorLength();
	}
}

void SettingsManager::ApplyLightComponent(ULightComponent* Light, const ComponentSnapshot& Snap)
{
	if (!Light)
		return;

	// セッター経由なので変更は自動で MarkRenderStateDirty され、
	// 次フレームのプロキシ再生成に乗る。
	Light->SetVisibility(Snap.Visible);
	Light->SetAffectsWorld(Snap.AffectsWorld);
	Light->SetIntensity(Snap.Intensity);
	Light->SetLightColor(Snap.LightColor);
	Light->SetUseTemperature(Snap.UseTemperature);
	Light->SetTemperature(Snap.Temperature);
	Light->SetSpecularScale(Snap.SpecularScale);
	Light->SetDiffuseScale(Snap.DiffuseScale);
	Light->SetIndirectLightingIntensity(Snap.IndirectLightingIntensity);
	Light->SetAffectTranslucentLighting(Snap.AffectTranslucentLighting);
	Light->SetAffectGlobalIllumination(Snap.AffectGlobalIllumination);
	Light->SetMaxDrawDistance(Snap.MaxDrawDistance);
	Light->SetMaxDistanceFadeRange(Snap.MaxDistanceFadeRange);

	Light->SetCastShadows(Snap.CastShadows);
	Light->SetCastDynamicShadows(Snap.CastDynamicShadows);
	Light->SetShadowBias(Snap.ShadowBias);
	Light->SetShadowSlopeBias(Snap.ShadowSlopeBias);
	Light->SetUseRayTracedDistanceFieldShadows(Snap.UseRayTracedDistanceFieldShadows);
	Light->SetCastVolumetricShadow(Snap.CastVolumetricShadow);
	Light->SetContactShadowLength(Snap.ContactShadowLength);
	Light->SetContactShadowLengthInWS(Snap.ContactShadowLengthInWS);
	Light->SetContactShadowCastingIntensity(Snap.ContactShadowCastingIntensity);
	Light->SetContactShadowNonCastingIntensity(Snap.ContactShadowNonCastingIntensity);
	Light->SetVolumetricScatteringIntensity(Snap.VolumetricScatteringIntensity);

	if (auto* directional = dynamic_cast<UDirectionalLightComponent*>(Light))
	{
		directional->SetDynamicShadowDistanceMovableLight(Snap.DynamicShadowDistance);
		directional->SetDynamicShadowCascades(Snap.DynamicShadowCascades);
		directional->SetCascadeDistributionExponent(Snap.CascadeDistributionExponent);
		directional->SetShadowDistanceFadeoutFraction(Snap.ShadowDistanceFadeoutFraction);
		directional->SetDistanceFieldShadowDistance(Snap.DistanceFieldShadowDistance);
		directional->SetTraceDistance(Snap.DistanceFieldTraceDistance);
		directional->SetLightSourceAngle(Snap.LightSourceAngle);
		directional->SetLightSourceSoftAngle(Snap.LightSourceSoftAngle);
		directional->SetForwardShadingPriority(Snap.ForwardShadingPriority);
		directional->SetAtmosphereSunLight(Snap.AtmosphereSunLight);
		directional->SetAtmosphereSunLightIndex(Snap.AtmosphereSunLightIndex);
	}

	if (auto* local = dynamic_cast<ULocalLightComponent*>(Light))
	{
		local->SetAttenuationRadius(Snap.AttenuationRadius);
		local->SetIntensityUnits((ELightUnits)Snap.IntensityUnits);
	}

	if (auto* point = dynamic_cast<UPointLightComponent*>(Light))
	{
		point->SetSourceRadius(Snap.SourceRadius);
		point->SetSoftSourceRadius(Snap.SoftSourceRadius);
		point->SetSourceLength(Snap.SourceLength);
		point->SetLightFalloffExponent(Snap.LightFalloffExponent);
		point->SetUseInverseSquaredFalloff(Snap.UseInverseSquaredFalloff);
	}

	if (auto* spot = dynamic_cast<USpotLightComponent*>(Light))
	{
		spot->SetInnerConeAngle(Snap.InnerConeAngle);
		spot->SetOuterConeAngle(Snap.OuterConeAngle);
	}

	if (auto* rect = dynamic_cast<URectLightComponent*>(Light))
	{
		rect->SetSourceWidth(Snap.SourceWidth);
		rect->SetSourceHeight(Snap.SourceHeight);
		rect->SetBarnDoorAngle(Snap.BarnDoorAngle);
		rect->SetBarnDoorLength(Snap.BarnDoorLength);
	}
}

// ------------------------------------------------------------
//  Exponential Height Fog コンポーネントのキャプチャ / 適用
// ------------------------------------------------------------
void SettingsManager::CaptureFogComponent(const UExponentialHeightFogComponent* Fog, ComponentSnapshot& InOut)
{
	if (!Fog)
		return;

	InOut.FogDensity = Fog->GetFogDensity();
	InOut.FogHeightFalloff = Fog->GetFogHeightFalloff();
	InOut.SecondFogDensity = Fog->GetSecondFogData().FogDensity;
	InOut.SecondFogHeightFalloff = Fog->GetSecondFogData().FogHeightFalloff;
	InOut.SecondFogHeightOffset = Fog->GetSecondFogData().FogHeightOffset;
	InOut.FogInscatteringLuminance = Fog->GetFogInscatteringLuminance();

	InOut.InscatteringColorCubemap = Fog->GetInscatteringColorCubemap();
	InOut.InscatteringColorCubemapAngle = Fog->GetInscatteringColorCubemapAngle();
	InOut.InscatteringTextureTint = Fog->GetInscatteringTextureTint();
	InOut.FullyDirectionalInscatteringColorDistance = Fog->GetFullyDirectionalInscatteringColorDistance();
	InOut.NonDirectionalInscatteringColorDistance = Fog->GetNonDirectionalInscatteringColorDistance();

	InOut.DirectionalInscatteringExponent = Fog->GetDirectionalInscatteringExponent();
	InOut.DirectionalInscatteringStartDistance = Fog->GetDirectionalInscatteringStartDistance();
	InOut.DirectionalInscatteringLuminance = Fog->GetDirectionalInscatteringLuminance();

	InOut.FogMaxOpacity = Fog->GetFogMaxOpacity();
	InOut.StartDistance = Fog->GetStartDistance();
	InOut.EndDistance = Fog->GetEndDistance();
	InOut.FogCutoffDistance = Fog->GetFogCutoffDistance();

	InOut.EnableVolumetricFog = Fog->GetVolumetricFog();
	InOut.VolumetricFogScatteringDistribution = Fog->GetVolumetricFogScatteringDistribution();
	InOut.VolumetricFogAlbedo = Fog->GetVolumetricFogAlbedo();
	InOut.VolumetricFogEmissive = Fog->GetVolumetricFogEmissive();
	InOut.VolumetricFogExtinctionScale = Fog->GetVolumetricFogExtinctionScale();
	InOut.VolumetricFogDistance = Fog->GetVolumetricFogDistance();
	InOut.VolumetricFogStartDistance = Fog->GetVolumetricFogStartDistance();
	InOut.VolumetricFogNearFadeInDistance = Fog->GetVolumetricFogNearFadeInDistance();
	InOut.VolumetricFogStaticLightingScatteringIntensity = Fog->GetVolumetricFogStaticLightingScatteringIntensity();
	InOut.OverrideLightColorsWithFogInscatteringColors = Fog->GetOverrideLightColorsWithFogInscatteringColors();
}

void SettingsManager::ApplyFogComponent(UExponentialHeightFogComponent* Fog, const ComponentSnapshot& Snap)
{
	if (!Fog)
		return;

	// セッター経由なので変更は自動で MarkRenderStateDirty され、
	// 次フレームの SceneInfo 再スナップショットに乗る。
	Fog->SetFogDensity(Snap.FogDensity);
	Fog->SetFogHeightFalloff(Snap.FogHeightFalloff);
	Fog->SetSecondFogDensity(Snap.SecondFogDensity);
	Fog->SetSecondFogHeightFalloff(Snap.SecondFogHeightFalloff);
	Fog->SetSecondFogHeightOffset(Snap.SecondFogHeightOffset);
	Fog->SetFogInscatteringLuminance(Snap.FogInscatteringLuminance);

	Fog->SetInscatteringColorCubemap(Snap.InscatteringColorCubemap);
	Fog->SetInscatteringColorCubemapAngle(Snap.InscatteringColorCubemapAngle);
	Fog->SetInscatteringTextureTint(Snap.InscatteringTextureTint);
	Fog->SetFullyDirectionalInscatteringColorDistance(Snap.FullyDirectionalInscatteringColorDistance);
	Fog->SetNonDirectionalInscatteringColorDistance(Snap.NonDirectionalInscatteringColorDistance);

	Fog->SetDirectionalInscatteringExponent(Snap.DirectionalInscatteringExponent);
	Fog->SetDirectionalInscatteringStartDistance(Snap.DirectionalInscatteringStartDistance);
	Fog->SetDirectionalInscatteringLuminance(Snap.DirectionalInscatteringLuminance);

	Fog->SetFogMaxOpacity(Snap.FogMaxOpacity);
	Fog->SetStartDistance(Snap.StartDistance);
	Fog->SetEndDistance(Snap.EndDistance);
	Fog->SetFogCutoffDistance(Snap.FogCutoffDistance);

	Fog->SetVolumetricFog(Snap.EnableVolumetricFog);
	Fog->SetVolumetricFogScatteringDistribution(Snap.VolumetricFogScatteringDistribution);
	Fog->SetVolumetricFogAlbedo(Snap.VolumetricFogAlbedo);
	Fog->SetVolumetricFogEmissive(Snap.VolumetricFogEmissive);
	Fog->SetVolumetricFogExtinctionScale(Snap.VolumetricFogExtinctionScale);
	Fog->SetVolumetricFogDistance(Snap.VolumetricFogDistance);
	Fog->SetVolumetricFogStartDistance(Snap.VolumetricFogStartDistance);
	Fog->SetVolumetricFogNearFadeInDistance(Snap.VolumetricFogNearFadeInDistance);
	Fog->SetVolumetricFogStaticLightingScatteringIntensity(Snap.VolumetricFogStaticLightingScatteringIntensity);
	Fog->SetOverrideLightColorsWithFogInscatteringColors(Snap.OverrideLightColorsWithFogInscatteringColors);
}

// ------------------------------------------------------------
//  FProceduralTreeParams <-> INI キー群 ([Actor.N] 内の "Tree.*")
//  階層は MaxLevels 分すべて書く (Levels を増やしたときに値が残るように)。
//  キー名はフィールド名と一致させる (bool は SetBool、enum は int)
// ------------------------------------------------------------
static void WriteTreeParams(ConfigFile& Ini, const std::string& Section, const FProceduralTreeParams& P)
{
	const std::string t = "Tree.";
	Ini.SetUInt(Section, t + "Seed", P.Seed);
	Ini.SetInt(Section, t + "Levels", P.Levels);
	Ini.SetFloat(Section, t + "TropismScale", P.TropismScale);
	Ini.SetFloat(Section, t + "BarkUVTilesPerMeter", P.BarkUVTilesPerMeter);
	Ini.SetInt(Section, t + "BaseSplits", P.BaseSplits);

	Ini.SetInt(Section, t + "CrownShape", static_cast<int>(P.CrownShape));
	Ini.SetFloat(Section, t + "PruneRatio", P.PruneRatio);
	Ini.SetFloat(Section, t + "PruneWidth", P.PruneWidth);
	Ini.SetFloat(Section, t + "PruneWidthPeak", P.PruneWidthPeak);
	Ini.SetFloat(Section, t + "PrunePowerLow", P.PrunePowerLow);
	Ini.SetFloat(Section, t + "PrunePowerHigh", P.PrunePowerHigh);

	Ini.SetFloat(Section, t + "TrunkFlare", P.TrunkFlare);
	Ini.SetFloat(Section, t + "TrunkFlareHeight", P.TrunkFlareHeight);
	Ini.SetFloat(Section, t + "GroundOffset", P.GroundOffset);
	Ini.SetFloat(Section, t + "PipeExponent", P.PipeExponent);
	Ini.SetFloat(Section, t + "JunctionSink", P.JunctionSink);
	Ini.SetFloat(Section, t + "JunctionCollar", P.JunctionCollar);
	Ini.SetFloat(Section, t + "TwigRadiusThreshold", P.TwigRadiusThreshold);
	Ini.SetFloat(Section, t + "BarkAOInner", P.BarkAOInner);
	Ini.SetFloat(Section, t + "BarkMoss", P.BarkMoss);

	Ini.SetBool(Section, t + "GenerateLeaves", P.bGenerateLeaves);
	Ini.SetInt(Section, t + "LeavesPerBranch", P.LeavesPerBranch);
	Ini.SetInt(Section, t + "LeavesOnParentLevel", P.LeavesOnParentLevel);
	Ini.SetFloat(Section, t + "LeafSize", P.LeafSize);
	Ini.SetFloat(Section, t + "LeafSizeVariance", P.LeafSizeVariance);
	Ini.SetFloat(Section, t + "LeafAspect", P.LeafAspect);
	Ini.SetFloat(Section, t + "LeafAngle", P.LeafAngle);
	Ini.SetFloat(Section, t + "LeafAngleVariance", P.LeafAngleVariance);
	Ini.SetFloat(Section, t + "LeafTipBias", P.LeafTipBias);
	Ini.SetInt(Section, t + "LeafTerminalCount", P.LeafTerminalCount);
	Ini.SetFloat(Section, t + "LeafBareTwigFraction", P.LeafBareTwigFraction);
	Ini.SetFloat(Section, t + "LeafPetioleLength", P.LeafPetioleLength);
	Ini.SetFloat(Section, t + "LeafDroop", P.LeafDroop);
	Ini.SetFloat(Section, t + "LeafCup", P.LeafCup);

	Ini.SetInt(Section, t + "ClustersPerTwig", P.ClustersPerTwig);
	Ini.SetInt(Section, t + "TerminalClusters", P.TerminalClusters);
	Ini.SetFloat(Section, t + "ClusterSize", P.ClusterSize);
	Ini.SetFloat(Section, t + "ClusterAspect", P.ClusterAspect);

	Ini.SetFloat(Section, t + "LeafNormalBlend", P.LeafNormalBlend);
	Ini.SetFloat(Section, t + "LeafNormalUpBias", P.LeafNormalUpBias);
	Ini.SetFloat(Section, t + "LeafAOInner", P.LeafAOInner);
	Ini.SetFloat(Section, t + "LeafAOBottom", P.LeafAOBottom);
	Ini.SetFloat(Section, t + "LeafAOFalloff", P.LeafAOFalloff);
	Ini.SetFloat(Section, t + "LeafHueVariance", P.LeafHueVariance);
	Ini.SetFloat(Section, t + "LeafBranchVariance", P.LeafBranchVariance);
	Ini.SetFloat(Section, t + "LeafDeadFraction", P.LeafDeadFraction);
	Ini.SetFloat(Section, t + "LeafTintVariance", P.LeafTintVariance);
	Ini.SetFloat(Section, t + "LeafErosion", P.LeafErosion);
	Ini.SetFloat3(Section, t + "LeafTint", P.LeafTint);

	for (int i = 0; i < FProceduralTreeParams::MaxLevels; ++i)
	{
		const std::string l = t + "L" + std::to_string(i) + ".";
		const FProceduralTreeLevelParams& lp = P.Level[i];
		Ini.SetInt(Section, l + "Branches", lp.Branches);
		Ini.SetFloat(Section, l + "Length", lp.Length);
		Ini.SetFloat(Section, l + "LengthVariance", lp.LengthVariance);
		Ini.SetFloat(Section, l + "LengthShape", lp.LengthShape);
		Ini.SetFloat(Section, l + "Radius", lp.Radius);
		Ini.SetFloat(Section, l + "Taper", lp.Taper);
		Ini.SetFloat(Section, l + "DownAngle", lp.DownAngle);
		Ini.SetFloat(Section, l + "DownAngleVariance", lp.DownAngleVariance);
		Ini.SetFloat(Section, l + "Rotate", lp.Rotate);
		Ini.SetFloat(Section, l + "RotateVariance", lp.RotateVariance);
		Ini.SetFloat(Section, l + "Curve", lp.Curve);
		Ini.SetFloat(Section, l + "CurveVariance", lp.CurveVariance);
		Ini.SetFloat(Section, l + "BaseOffset", lp.BaseOffset);
		Ini.SetInt(Section, l + "Segments", lp.Segments);
		Ini.SetInt(Section, l + "RadialSegments", lp.RadialSegments);

		Ini.SetFloat(Section, l + "Tropism", lp.Tropism);
		Ini.SetFloat(Section, l + "CurveBack", lp.CurveBack);
		Ini.SetFloat(Section, l + "DownAngleShape", lp.DownAngleShape);
		Ini.SetFloat(Section, l + "TipBias", lp.TipBias);
		Ini.SetBool(Section, l + "Alternate", lp.bAlternate);
		Ini.SetFloat(Section, l + "RatioPower", lp.RatioPower);
		Ini.SetFloat(Section, l + "TipRound", lp.TipRound);
		Ini.SetFloat(Section, l + "SegSplits", lp.SegSplits);
		Ini.SetFloat(Section, l + "SplitAngle", lp.SplitAngle);
		Ini.SetFloat(Section, l + "SplitAngleVariance", lp.SplitAngleVariance);
		Ini.SetFloat(Section, l + "BarkUVScale", lp.BarkUVScale);
	}
}

static void ReadTreeParams(const ConfigFile& Ini, const std::string& Section, FProceduralTreeParams& P)
{
	// 在るキーだけ上書き (P は呼び出し側で現在値に初期化済み)
	const std::string t = "Tree.";
	Ini.GetUInt(Section, t + "Seed", P.Seed);
	Ini.GetInt(Section, t + "Levels", P.Levels);
	Ini.GetFloat(Section, t + "BarkUVTilesPerMeter", P.BarkUVTilesPerMeter);
	Ini.GetInt(Section, t + "BaseSplits", P.BaseSplits);

	int crownShape = static_cast<int>(P.CrownShape);
	if (Ini.GetInt(Section, t + "CrownShape", crownShape))
	{
		P.CrownShape = static_cast<ECrownShape>(crownShape);
	}
	Ini.GetFloat(Section, t + "PruneRatio", P.PruneRatio);
	Ini.GetFloat(Section, t + "PruneWidth", P.PruneWidth);
	Ini.GetFloat(Section, t + "PruneWidthPeak", P.PruneWidthPeak);
	Ini.GetFloat(Section, t + "PrunePowerLow", P.PrunePowerLow);
	Ini.GetFloat(Section, t + "PrunePowerHigh", P.PrunePowerHigh);

	Ini.GetFloat(Section, t + "TrunkFlare", P.TrunkFlare);
	Ini.GetFloat(Section, t + "TrunkFlareHeight", P.TrunkFlareHeight);
	Ini.GetFloat(Section, t + "GroundOffset", P.GroundOffset);
	Ini.GetFloat(Section, t + "PipeExponent", P.PipeExponent);
	Ini.GetFloat(Section, t + "JunctionSink", P.JunctionSink);
	Ini.GetFloat(Section, t + "JunctionCollar", P.JunctionCollar);
	Ini.GetFloat(Section, t + "TwigRadiusThreshold", P.TwigRadiusThreshold);
	Ini.GetFloat(Section, t + "BarkAOInner", P.BarkAOInner);
	Ini.GetFloat(Section, t + "BarkMoss", P.BarkMoss);

	Ini.GetBool(Section, t + "GenerateLeaves", P.bGenerateLeaves);
	Ini.GetInt(Section, t + "LeavesPerBranch", P.LeavesPerBranch);
	Ini.GetInt(Section, t + "LeavesOnParentLevel", P.LeavesOnParentLevel);
	Ini.GetFloat(Section, t + "LeafSize", P.LeafSize);
	Ini.GetFloat(Section, t + "LeafSizeVariance", P.LeafSizeVariance);
	Ini.GetFloat(Section, t + "LeafAspect", P.LeafAspect);
	Ini.GetFloat(Section, t + "LeafAngle", P.LeafAngle);
	Ini.GetFloat(Section, t + "LeafAngleVariance", P.LeafAngleVariance);
	Ini.GetFloat(Section, t + "LeafTipBias", P.LeafTipBias);
	Ini.GetInt(Section, t + "LeafTerminalCount", P.LeafTerminalCount);
	Ini.GetFloat(Section, t + "LeafBareTwigFraction", P.LeafBareTwigFraction);
	Ini.GetFloat(Section, t + "LeafPetioleLength", P.LeafPetioleLength);
	Ini.GetFloat(Section, t + "LeafDroop", P.LeafDroop);
	Ini.GetFloat(Section, t + "LeafCup", P.LeafCup);

	Ini.GetInt(Section, t + "ClustersPerTwig", P.ClustersPerTwig);
	Ini.GetInt(Section, t + "TerminalClusters", P.TerminalClusters);
	Ini.GetFloat(Section, t + "ClusterSize", P.ClusterSize);
	Ini.GetFloat(Section, t + "ClusterAspect", P.ClusterAspect);

	Ini.GetFloat(Section, t + "LeafNormalBlend", P.LeafNormalBlend);
	Ini.GetFloat(Section, t + "LeafNormalUpBias", P.LeafNormalUpBias);
	Ini.GetFloat(Section, t + "LeafAOInner", P.LeafAOInner);
	Ini.GetFloat(Section, t + "LeafAOBottom", P.LeafAOBottom);
	Ini.GetFloat(Section, t + "LeafAOFalloff", P.LeafAOFalloff);
	Ini.GetFloat(Section, t + "LeafHueVariance", P.LeafHueVariance);
	Ini.GetFloat(Section, t + "LeafBranchVariance", P.LeafBranchVariance);
	Ini.GetFloat(Section, t + "LeafDeadFraction", P.LeafDeadFraction);
	Ini.GetFloat(Section, t + "LeafTintVariance", P.LeafTintVariance);
	Ini.GetFloat(Section, t + "LeafErosion", P.LeafErosion);
	Ini.GetFloat3(Section, t + "LeafTint", P.LeafTint);

	// 階層ごとのキー。Tropism は v1 の単位なしの値 (Tree.Tropism) を [deg] へ読み替える:
	// Tree.TropismScale が無く Tree.Tropism が在る旧 INI では、各階層に Tree.L<i>.Tropism が
	// 無い限り Level[i].Tropism = 旧値 x 57.3 (全長で接線に足していた量 ≒ 角度) にする
	bool bHasLevelTropism[FProceduralTreeParams::MaxLevels] = {};
	for (int i = 0; i < FProceduralTreeParams::MaxLevels; ++i)
	{
		const std::string l = t + "L" + std::to_string(i) + ".";
		FProceduralTreeLevelParams& lp = P.Level[i];
		Ini.GetInt(Section, l + "Branches", lp.Branches);
		Ini.GetFloat(Section, l + "Length", lp.Length);
		Ini.GetFloat(Section, l + "LengthVariance", lp.LengthVariance);
		Ini.GetFloat(Section, l + "LengthShape", lp.LengthShape);
		Ini.GetFloat(Section, l + "Radius", lp.Radius);
		Ini.GetFloat(Section, l + "Taper", lp.Taper);
		Ini.GetFloat(Section, l + "DownAngle", lp.DownAngle);
		Ini.GetFloat(Section, l + "DownAngleVariance", lp.DownAngleVariance);
		Ini.GetFloat(Section, l + "Rotate", lp.Rotate);
		Ini.GetFloat(Section, l + "RotateVariance", lp.RotateVariance);
		Ini.GetFloat(Section, l + "Curve", lp.Curve);
		Ini.GetFloat(Section, l + "CurveVariance", lp.CurveVariance);
		Ini.GetFloat(Section, l + "BaseOffset", lp.BaseOffset);
		Ini.GetInt(Section, l + "Segments", lp.Segments);
		Ini.GetInt(Section, l + "RadialSegments", lp.RadialSegments);

		bHasLevelTropism[i] = Ini.GetFloat(Section, l + "Tropism", lp.Tropism);
		Ini.GetFloat(Section, l + "CurveBack", lp.CurveBack);
		Ini.GetFloat(Section, l + "DownAngleShape", lp.DownAngleShape);
		Ini.GetFloat(Section, l + "TipBias", lp.TipBias);
		Ini.GetBool(Section, l + "Alternate", lp.bAlternate);
		Ini.GetFloat(Section, l + "RatioPower", lp.RatioPower);
		Ini.GetFloat(Section, l + "TipRound", lp.TipRound);
		Ini.GetFloat(Section, l + "SegSplits", lp.SegSplits);
		Ini.GetFloat(Section, l + "SplitAngle", lp.SplitAngle);
		Ini.GetFloat(Section, l + "SplitAngleVariance", lp.SplitAngleVariance);
		Ini.GetFloat(Section, l + "BarkUVScale", lp.BarkUVScale);
	}

	float legacyTropism = 0.0f;
	if (!Ini.GetFloat(Section, t + "TropismScale", P.TropismScale)
		&& Ini.GetFloat(Section, t + "Tropism", legacyTropism))
	{
		P.TropismScale = 1.0f;
		for (int i = 0; i < FProceduralTreeParams::MaxLevels; ++i)
		{
			if (!bHasLevelTropism[i])
			{
				P.Level[i].Tropism = legacyTropism * 57.2957795f;
			}
		}
	}

	// 手編集された INI の範囲外の値を生成可能な範囲へ
	P.Sanitize();
}

// ------------------------------------------------------------
//  FProceduralTerrainParams <-> INI キー群 ([Actor.N] 内の "Terrain.*")
//  キー名はフィールド名と一致させる (bool は SetBool)
// ------------------------------------------------------------
static void WriteTerrainParams(ConfigFile& Ini, const std::string& Section, const FProceduralTerrainParams& P)
{
	const std::string t = "Terrain.";
	Ini.SetFloat(Section, t + "Width", P.Width);
	Ini.SetFloat(Section, t + "Depth", P.Depth);
	Ini.SetUInt(Section, t + "SubdivisionsX", P.SubdivisionsX);
	Ini.SetUInt(Section, t + "SubdivisionsZ", P.SubdivisionsZ);
	Ini.SetFloat(Section, t + "HeightScale", P.HeightScale);
	Ini.SetFloat(Section, t + "Frequency", P.Frequency);
	Ini.SetUInt(Section, t + "Octaves", P.Octaves);
	Ini.SetFloat(Section, t + "Lacunarity", P.Lacunarity);
	Ini.SetFloat(Section, t + "Persistence", P.Persistence);
	Ini.SetUInt(Section, t + "Seed", P.Seed);
	Ini.SetFloat3(Section, t + "NoiseOffset", { P.NoiseOffset.x, P.NoiseOffset.y, 0.0f });
	Ini.SetFloat3(Section, t + "UVTiling", { P.UVTiling.x, P.UVTiling.y, 0.0f });
	Ini.SetFloat(Section, t + "FlatRadius", P.FlatRadius);
	Ini.SetFloat(Section, t + "FlatFalloff", P.FlatFalloff);
	// v2
	Ini.SetFloat(Section, t + "WarpStrength", P.WarpStrength);
	Ini.SetFloat(Section, t + "WarpScale", P.WarpScale);
	Ini.SetFloat(Section, t + "RidgeHeight", P.RidgeHeight);
	Ini.SetFloat(Section, t + "RidgeFrequency", P.RidgeFrequency);
	Ini.SetUInt(Section, t + "RidgeOctaves", P.RidgeOctaves);
	Ini.SetFloat(Section, t + "RidgeMaskFrequency", P.RidgeMaskFrequency);
	Ini.SetFloat(Section, t + "RidgeMaskThreshold", P.RidgeMaskThreshold);
	Ini.SetFloat(Section, t + "RidgeMaskSoftness", P.RidgeMaskSoftness);
	Ini.SetFloat(Section, t + "TerraceHeight", P.TerraceHeight);
	Ini.SetFloat(Section, t + "TerraceSharpness", P.TerraceSharpness);
	Ini.SetUInt(Section, t + "ErosionDroplets", P.ErosionDroplets);
	Ini.SetFloat(Section, t + "ErosionStrength", P.ErosionStrength);
	Ini.SetUInt(Section, t + "ErosionRadius", P.ErosionRadius);
	// v5
	Ini.SetFloat(Section, t + "RidgeBaseline", P.RidgeBaseline);
	Ini.SetFloat(Section, t + "ValleyFlattening", P.ValleyFlattening);
	Ini.SetFloat(Section, t + "FlatIrregularity", P.FlatIrregularity);
	Ini.SetFloat(Section, t + "DetailHeight", P.DetailHeight);
	Ini.SetFloat(Section, t + "DetailFrequency", P.DetailFrequency);
	Ini.SetUInt(Section, t + "DetailOctaves", P.DetailOctaves);
	Ini.SetFloat(Section, t + "DetailSlopeBias", P.DetailSlopeBias);
	Ini.SetUInt(Section, t + "ThermalIterations", P.ThermalIterations);
	Ini.SetFloat(Section, t + "TalusAngle", P.TalusAngle);
	Ini.SetFloat(Section, t + "ThermalRate", P.ThermalRate);
	Ini.SetFloat(Section, t + "FlowThreshold", P.FlowThreshold);
	Ini.SetFloat(Section, t + "FlowCarveDepth", P.FlowCarveDepth);
	Ini.SetFloat(Section, t + "FlowSandAmount", P.FlowSandAmount);
	// v6
	Ini.SetUInt(Section, t + "FluvialIterations", P.FluvialIterations);
	Ini.SetFloat(Section, t + "FluvialUplift", P.FluvialUplift);
	Ini.SetFloat(Section, t + "FluvialErosion", P.FluvialErosion);
	Ini.SetFloat(Section, t + "FluvialExponent", P.FluvialExponent);
	Ini.SetFloat(Section, t + "FluvialDiffusion", P.FluvialDiffusion);
	Ini.SetBool(Section, t + "SeaLevelEnabled", P.bSeaLevel);
	Ini.SetFloat(Section, t + "SeaLevel", P.SeaLevel);
	// v7
	Ini.SetBool(Section, t + "CoastEnabled", P.bCoast);
	Ini.SetFloat(Section, t + "CoastAngle", P.CoastAngle);
	Ini.SetFloat(Section, t + "CoastDistance", P.CoastDistance);
	Ini.SetFloat(Section, t + "CoastRampWidth", P.CoastRampWidth);
	Ini.SetFloat(Section, t + "CoastDrop", P.CoastDrop);
	Ini.SetFloat(Section, t + "CoastNoiseFrequency", P.CoastNoiseFrequency);
	Ini.SetFloat(Section, t + "CoastNoiseAmplitude", P.CoastNoiseAmplitude);
	Ini.SetFloat(Section, t + "CoastPlainSlope", P.CoastPlainSlope);
	Ini.SetFloat(Section, t + "ShelfWidth", P.ShelfWidth);
	Ini.SetFloat(Section, t + "ShelfDepth", P.ShelfDepth);
	Ini.SetFloat(Section, t + "MaxDepth", P.MaxDepth);
	Ini.SetFloat(Section, t + "SeabedRelief", P.SeabedRelief);
	Ini.SetUInt(Section, t + "WaveErosionIterations", P.WaveErosionIterations);
	Ini.SetFloat(Section, t + "WaveReach", P.WaveReach);
	Ini.SetFloat(Section, t + "WaveHeight", P.WaveHeight);
	Ini.SetFloat(Section, t + "BeachWidth", P.BeachWidth);
	Ini.SetFloat(Section, t + "BeachSlope", P.BeachSlope);
	Ini.SetFloat(Section, t + "EstuaryWidth", P.EstuaryWidth);
	Ini.SetFloat(Section, t + "CliffBeachWidth", P.CliffBeachWidth);
	Ini.SetFloat(Section, t + "CliffNoiseFrequency", P.CliffNoiseFrequency);
	Ini.SetFloat(Section, t + "CliffNoiseAmplitude", P.CliffNoiseAmplitude);
	Ini.SetFloat(Section, t + "BeachUpperWidth", P.BeachUpperWidth);
	Ini.SetFloat(Section, t + "BeachUpperSlope", P.BeachUpperSlope);
	Ini.SetFloat(Section, t + "BeachRelief", P.BeachRelief);
	Ini.SetFloat(Section, t + "CliffSlopeNoise", P.CliffSlopeNoise);
	Ini.SetFloat(Section, t + "CliffTopRound", P.CliffTopRound);
	Ini.SetFloat(Section, t + "CliffStackDensity", P.CliffStackDensity);
	Ini.SetFloat(Section, t + "CliffTalusHeight", P.CliffTalusHeight);
	Ini.SetFloat(Section, t + "ShorePlatformWidth", P.ShorePlatformWidth);
	Ini.SetFloat(Section, t + "BeachBermHeight", P.BeachBermHeight);
	Ini.SetFloat(Section, t + "BeachBermWidth", P.BeachBermWidth);
	Ini.SetFloat(Section, t + "BeachStreamDepth", P.BeachStreamDepth);
	Ini.SetFloat(Section, t + "BeachStreamWidth", P.BeachStreamWidth);
	Ini.SetFloat(Section, t + "DuneHeight", P.DuneHeight);
	Ini.SetFloat(Section, t + "DuneWidth", P.DuneWidth);
	// 7b
	Ini.SetFloat(Section, t + "WetSandHeight", P.WetSandHeight);
	Ini.SetFloat(Section, t + "WetSandDistance", P.WetSandDistance);
	Ini.SetFloat(Section, t + "StrandlineAmount", P.StrandlineAmount);
	// v3
	Ini.SetBool(Section, t + "LayerBlend", P.bLayerBlend);
	Ini.SetFloat(Section, t + "RockSlopeStart", P.RockSlopeStart);
	Ini.SetFloat(Section, t + "RockSlopeEnd", P.RockSlopeEnd);
	Ini.SetFloat(Section, t + "SandHeightStart", P.SandHeightStart);
	Ini.SetFloat(Section, t + "SandHeightEnd", P.SandHeightEnd);
	Ini.SetFloat(Section, t + "LayerNoiseFrequency", P.LayerNoiseFrequency);
	Ini.SetFloat(Section, t + "LayerNoiseAmount", P.LayerNoiseAmount);
	Ini.SetFloat3(Section, t + "LayerTiling", P.LayerTiling);
	Ini.SetFloat3(Section, t + "LayerRoughness", P.LayerRoughness);
	Ini.SetFloat(Section, t + "LayerBlendSharpness", P.LayerBlendSharpness);
	Ini.SetFloat(Section, t + "LayerNormalStrength", P.LayerNormalStrength);
	Ini.SetFloat(Section, t + "LayerTriplanarSharpness", P.LayerTriplanarSharpness);
	// D2 / D3 / D4 (描画のみ)
	Ini.SetFloat(Section, t + "LayerPebbleTiling", P.LayerPebbleTiling);
	Ini.SetFloat(Section, t + "LayerPebbleRoughness", P.LayerPebbleRoughness);
	Ini.SetFloat(Section, t + "ChalkStrata", P.ChalkStrata);
	Ini.SetFloat(Section, t + "ChalkStrataSpacing", P.ChalkStrataSpacing);
	Ini.SetFloat(Section, t + "WetSandDarkening", P.WetSandDarkening);
	Ini.SetFloat(Section, t + "WetSandRoughness", P.WetSandRoughness);
	Ini.SetBool(Section, t + "ColorByHeight", P.bColorByHeight);
	Ini.SetFloat4(Section, t + "LowColor", P.LowColor);
	Ini.SetFloat4(Section, t + "HighColor", P.HighColor);
	// v4
	Ini.SetUInt(Section, t + "ChunksX", P.ChunksX);
	Ini.SetUInt(Section, t + "ChunksZ", P.ChunksZ);
	Ini.SetUInt(Section, t + "NumLODs", P.NumLODs);
	Ini.SetFloat(Section, t + "SkirtDepth", P.SkirtDepth);
	Ini.SetFloat(Section, t + "LOD0Distance", P.LOD0Distance);
	Ini.SetFloat(Section, t + "LODDistanceFactor", P.LODDistanceFactor);
	Ini.SetInt(Section, t + "ForceLOD", P.ForceLOD);
}

static void WriteSeaParams(ConfigFile& Ini, const std::string& Section, const FSeaParams& P)
{
	const std::string t = "Sea.";
	Ini.SetBool(Section, t + "FollowTerrain", P.bFollowTerrain);
	Ini.SetFloat(Section, t + "Height", P.Height);
	Ini.SetFloat(Section, t + "Size", P.Size);
	Ini.SetUInt(Section, t + "Subdivisions", P.Subdivisions);
	Ini.SetFloat(Section, t + "DepthFade", P.DepthFade);
	Ini.SetFloat(Section, t + "DeepDepth", P.DeepDepth);
	Ini.SetFloat3(Section, t + "DeepTint", P.DeepTint);
	Ini.SetFloat(Section, t + "WaveTiling", P.WaveTiling);
}

static void ReadSeaParams(const ConfigFile& Ini, const std::string& Section, FSeaParams& P)
{
	// 在るキーだけ上書き
	const std::string t = "Sea.";
	Ini.GetBool(Section, t + "FollowTerrain", P.bFollowTerrain);
	Ini.GetFloat(Section, t + "Height", P.Height);
	Ini.GetFloat(Section, t + "Size", P.Size);
	Ini.GetUInt(Section, t + "Subdivisions", P.Subdivisions);
	Ini.GetFloat(Section, t + "DepthFade", P.DepthFade);
	Ini.GetFloat(Section, t + "DeepDepth", P.DeepDepth);
	Ini.GetFloat3(Section, t + "DeepTint", P.DeepTint);
	Ini.GetFloat(Section, t + "WaveTiling", P.WaveTiling);
	P.Sanitize();
}

static void ReadTerrainParams(const ConfigFile& Ini, const std::string& Section, FProceduralTerrainParams& P)
{
	// 在るキーだけ上書き (P は呼び出し側で現在値に初期化済み)
	const std::string t = "Terrain.";
	Ini.GetFloat(Section, t + "Width", P.Width);
	Ini.GetFloat(Section, t + "Depth", P.Depth);
	Ini.GetUInt(Section, t + "SubdivisionsX", P.SubdivisionsX);
	Ini.GetUInt(Section, t + "SubdivisionsZ", P.SubdivisionsZ);
	Ini.GetFloat(Section, t + "HeightScale", P.HeightScale);
	Ini.GetFloat(Section, t + "Frequency", P.Frequency);
	Ini.GetUInt(Section, t + "Octaves", P.Octaves);
	Ini.GetFloat(Section, t + "Lacunarity", P.Lacunarity);
	Ini.GetFloat(Section, t + "Persistence", P.Persistence);
	Ini.GetUInt(Section, t + "Seed", P.Seed);
	XMFLOAT3 v3;
	if (Ini.GetFloat3(Section, t + "NoiseOffset", v3)) P.NoiseOffset = { v3.x, v3.y };
	if (Ini.GetFloat3(Section, t + "UVTiling", v3))    P.UVTiling = { v3.x, v3.y };
	Ini.GetFloat(Section, t + "FlatRadius", P.FlatRadius);
	Ini.GetFloat(Section, t + "FlatFalloff", P.FlatFalloff);
	// v2 (v1 のファイルにはキーが無いので、呼び出し側の現在値 = コンストラクタ既定が残る)
	Ini.GetFloat(Section, t + "WarpStrength", P.WarpStrength);
	Ini.GetFloat(Section, t + "WarpScale", P.WarpScale);
	Ini.GetFloat(Section, t + "RidgeHeight", P.RidgeHeight);
	Ini.GetFloat(Section, t + "RidgeFrequency", P.RidgeFrequency);
	Ini.GetUInt(Section, t + "RidgeOctaves", P.RidgeOctaves);
	Ini.GetFloat(Section, t + "RidgeMaskFrequency", P.RidgeMaskFrequency);
	Ini.GetFloat(Section, t + "RidgeMaskThreshold", P.RidgeMaskThreshold);
	Ini.GetFloat(Section, t + "RidgeMaskSoftness", P.RidgeMaskSoftness);
	Ini.GetFloat(Section, t + "TerraceHeight", P.TerraceHeight);
	Ini.GetFloat(Section, t + "TerraceSharpness", P.TerraceSharpness);
	Ini.GetUInt(Section, t + "ErosionDroplets", P.ErosionDroplets);
	Ini.GetFloat(Section, t + "ErosionStrength", P.ErosionStrength);
	Ini.GetUInt(Section, t + "ErosionRadius", P.ErosionRadius);
	// v5 (古いファイルにはキーが無いので、呼び出し側の現在値 = コンストラクタ既定が残る)
	Ini.GetFloat(Section, t + "RidgeBaseline", P.RidgeBaseline);
	Ini.GetFloat(Section, t + "ValleyFlattening", P.ValleyFlattening);
	Ini.GetFloat(Section, t + "FlatIrregularity", P.FlatIrregularity);
	Ini.GetFloat(Section, t + "DetailHeight", P.DetailHeight);
	Ini.GetFloat(Section, t + "DetailFrequency", P.DetailFrequency);
	Ini.GetUInt(Section, t + "DetailOctaves", P.DetailOctaves);
	Ini.GetFloat(Section, t + "DetailSlopeBias", P.DetailSlopeBias);
	Ini.GetUInt(Section, t + "ThermalIterations", P.ThermalIterations);
	Ini.GetFloat(Section, t + "TalusAngle", P.TalusAngle);
	Ini.GetFloat(Section, t + "ThermalRate", P.ThermalRate);
	Ini.GetFloat(Section, t + "FlowThreshold", P.FlowThreshold);
	Ini.GetFloat(Section, t + "FlowCarveDepth", P.FlowCarveDepth);
	Ini.GetFloat(Section, t + "FlowSandAmount", P.FlowSandAmount);
	// v6
	Ini.GetUInt(Section, t + "FluvialIterations", P.FluvialIterations);
	Ini.GetFloat(Section, t + "FluvialUplift", P.FluvialUplift);
	Ini.GetFloat(Section, t + "FluvialErosion", P.FluvialErosion);
	Ini.GetFloat(Section, t + "FluvialExponent", P.FluvialExponent);
	Ini.GetFloat(Section, t + "FluvialDiffusion", P.FluvialDiffusion);
	Ini.GetBool(Section, t + "SeaLevelEnabled", P.bSeaLevel);
	Ini.GetFloat(Section, t + "SeaLevel", P.SeaLevel);
	// v7
	Ini.GetBool(Section, t + "CoastEnabled", P.bCoast);
	Ini.GetFloat(Section, t + "CoastAngle", P.CoastAngle);
	Ini.GetFloat(Section, t + "CoastDistance", P.CoastDistance);
	Ini.GetFloat(Section, t + "CoastRampWidth", P.CoastRampWidth);
	Ini.GetFloat(Section, t + "CoastDrop", P.CoastDrop);
	Ini.GetFloat(Section, t + "CoastNoiseFrequency", P.CoastNoiseFrequency);
	Ini.GetFloat(Section, t + "CoastNoiseAmplitude", P.CoastNoiseAmplitude);
	Ini.GetFloat(Section, t + "CoastPlainSlope", P.CoastPlainSlope);
	Ini.GetFloat(Section, t + "ShelfWidth", P.ShelfWidth);
	Ini.GetFloat(Section, t + "ShelfDepth", P.ShelfDepth);
	Ini.GetFloat(Section, t + "MaxDepth", P.MaxDepth);
	Ini.GetFloat(Section, t + "SeabedRelief", P.SeabedRelief);
	Ini.GetUInt(Section, t + "WaveErosionIterations", P.WaveErosionIterations);
	Ini.GetFloat(Section, t + "WaveReach", P.WaveReach);
	Ini.GetFloat(Section, t + "WaveHeight", P.WaveHeight);
	Ini.GetFloat(Section, t + "BeachWidth", P.BeachWidth);
	Ini.GetFloat(Section, t + "BeachSlope", P.BeachSlope);
	Ini.GetFloat(Section, t + "EstuaryWidth", P.EstuaryWidth);
	Ini.GetFloat(Section, t + "CliffBeachWidth", P.CliffBeachWidth);
	Ini.GetFloat(Section, t + "CliffNoiseFrequency", P.CliffNoiseFrequency);
	Ini.GetFloat(Section, t + "CliffNoiseAmplitude", P.CliffNoiseAmplitude);
	Ini.GetFloat(Section, t + "BeachUpperWidth", P.BeachUpperWidth);
	Ini.GetFloat(Section, t + "BeachUpperSlope", P.BeachUpperSlope);
	Ini.GetFloat(Section, t + "BeachRelief", P.BeachRelief);
	Ini.GetFloat(Section, t + "CliffSlopeNoise", P.CliffSlopeNoise);
	Ini.GetFloat(Section, t + "CliffTopRound", P.CliffTopRound);
	Ini.GetFloat(Section, t + "CliffStackDensity", P.CliffStackDensity);
	Ini.GetFloat(Section, t + "CliffTalusHeight", P.CliffTalusHeight);
	Ini.GetFloat(Section, t + "ShorePlatformWidth", P.ShorePlatformWidth);
	Ini.GetFloat(Section, t + "BeachBermHeight", P.BeachBermHeight);
	Ini.GetFloat(Section, t + "BeachBermWidth", P.BeachBermWidth);
	Ini.GetFloat(Section, t + "BeachStreamDepth", P.BeachStreamDepth);
	Ini.GetFloat(Section, t + "BeachStreamWidth", P.BeachStreamWidth);
	Ini.GetFloat(Section, t + "DuneHeight", P.DuneHeight);
	Ini.GetFloat(Section, t + "DuneWidth", P.DuneWidth);
	// 7b
	Ini.GetFloat(Section, t + "WetSandHeight", P.WetSandHeight);
	Ini.GetFloat(Section, t + "WetSandDistance", P.WetSandDistance);
	Ini.GetFloat(Section, t + "StrandlineAmount", P.StrandlineAmount);
	// v3 (v1 / v2 のファイルにはキーが無いので、呼び出し側の現在値 = コンストラクタ既定が残る)
	Ini.GetBool(Section, t + "LayerBlend", P.bLayerBlend);
	Ini.GetFloat(Section, t + "RockSlopeStart", P.RockSlopeStart);
	Ini.GetFloat(Section, t + "RockSlopeEnd", P.RockSlopeEnd);
	Ini.GetFloat(Section, t + "SandHeightStart", P.SandHeightStart);
	Ini.GetFloat(Section, t + "SandHeightEnd", P.SandHeightEnd);
	Ini.GetFloat(Section, t + "LayerNoiseFrequency", P.LayerNoiseFrequency);
	Ini.GetFloat(Section, t + "LayerNoiseAmount", P.LayerNoiseAmount);
	Ini.GetFloat3(Section, t + "LayerTiling", P.LayerTiling);
	Ini.GetFloat3(Section, t + "LayerRoughness", P.LayerRoughness);
	Ini.GetFloat(Section, t + "LayerBlendSharpness", P.LayerBlendSharpness);
	Ini.GetFloat(Section, t + "LayerNormalStrength", P.LayerNormalStrength);
	Ini.GetFloat(Section, t + "LayerTriplanarSharpness", P.LayerTriplanarSharpness);
	// D2 / D3 / D4 (描画のみ)
	Ini.GetFloat(Section, t + "LayerPebbleTiling", P.LayerPebbleTiling);
	Ini.GetFloat(Section, t + "LayerPebbleRoughness", P.LayerPebbleRoughness);
	Ini.GetFloat(Section, t + "ChalkStrata", P.ChalkStrata);
	Ini.GetFloat(Section, t + "ChalkStrataSpacing", P.ChalkStrataSpacing);
	Ini.GetFloat(Section, t + "WetSandDarkening", P.WetSandDarkening);
	Ini.GetFloat(Section, t + "WetSandRoughness", P.WetSandRoughness);
	Ini.GetBool(Section, t + "ColorByHeight", P.bColorByHeight);
	Ini.GetFloat4(Section, t + "LowColor", P.LowColor);
	Ini.GetFloat4(Section, t + "HighColor", P.HighColor);
	// v4 (v1 〜 v3 のファイルにはキーが無いので、呼び出し側の現在値 = コンストラクタ既定が残る)
	Ini.GetUInt(Section, t + "ChunksX", P.ChunksX);
	Ini.GetUInt(Section, t + "ChunksZ", P.ChunksZ);
	Ini.GetUInt(Section, t + "NumLODs", P.NumLODs);
	Ini.GetFloat(Section, t + "SkirtDepth", P.SkirtDepth);
	Ini.GetFloat(Section, t + "LOD0Distance", P.LOD0Distance);
	Ini.GetFloat(Section, t + "LODDistanceFactor", P.LODDistanceFactor);
	Ini.GetInt(Section, t + "ForceLOD", P.ForceLOD);
}

// ------------------------------------------------------------
//  ActorSnapshot <-> INI セクション ([Actor.N])
// ------------------------------------------------------------
void SettingsManager::WriteActor(ConfigFile& Ini, const std::string& Section, const ActorSnapshot& Snap)
{
	Ini.SetString(Section, "Class", Snap.ClassName);
	Ini.SetString(Section, "Label", Snap.Label);

	if (Snap.bPostProcessVolume)
	{
		Ini.SetBool(Section, "Enabled", Snap.PPEnabled);
		Ini.SetBool(Section, "Unbound", Snap.PPUnbound);
		Ini.SetFloat(Section, "BlendWeight", Snap.PPBlendWeight);
	}

	if (Snap.bExponentialHeightFogActor)
	{
		Ini.SetBool(Section, "Enabled", Snap.FogEnabled);
	}

	if (Snap.bCampfire)
	{
		Ini.SetFloat(Section, "Campfire.FlickerAmount", Snap.CampfireFlickerAmount);
		Ini.SetFloat(Section, "Campfire.FlickerSpeed", Snap.CampfireFlickerSpeed);
	}

	if (Snap.bTree)
	{
		WriteTreeParams(Ini, Section, Snap.Tree);
		Ini.SetUInt(Section, "Tree.MaterialPreset", Snap.TreeMaterialPreset);
	}

	if (Snap.bTerrain)
	{
		WriteTerrainParams(Ini, Section, Snap.Terrain);
	}

	if (Snap.bSea)
	{
		WriteSeaParams(Ini, Section, Snap.Sea);
	}

	Ini.SetInt(Section, "NumComponents", (int)Snap.Components.size());

	for (size_t i = 0; i < Snap.Components.size(); ++i)
	{
		const std::string prefix = "C" + std::to_string(i) + ".";
		WriteComponent(Ini, Section, prefix, Snap.Components[i]);
	}
}

void SettingsManager::ReadActor(const ConfigFile& Ini, const std::string& Section, ActorSnapshot& InOut)
{
	// 在るキーだけ上書き (InOut は呼び出し側で現在値に初期化済み)
	Ini.GetString(Section, "Label", InOut.Label);

	if (InOut.bPostProcessVolume)
	{
		Ini.GetBool(Section, "Enabled", InOut.PPEnabled);
		Ini.GetBool(Section, "Unbound", InOut.PPUnbound);
		Ini.GetFloat(Section, "BlendWeight", InOut.PPBlendWeight);
	}

	if (InOut.bExponentialHeightFogActor)
	{
		Ini.GetBool(Section, "Enabled", InOut.FogEnabled);
	}

	if (InOut.bCampfire)
	{
		Ini.GetFloat(Section, "Campfire.FlickerAmount", InOut.CampfireFlickerAmount);
		Ini.GetFloat(Section, "Campfire.FlickerSpeed", InOut.CampfireFlickerSpeed);
	}

	if (InOut.bTree)
	{
		ReadTreeParams(Ini, Section, InOut.Tree);
		InOut.TreeMaterialPreset = 0;	// キーが無い = 旧 INI (マテリアル既定値で上書きされる)
		Ini.GetUInt(Section, "Tree.MaterialPreset", InOut.TreeMaterialPreset);
	}

	if (InOut.bTerrain)
	{
		ReadTerrainParams(Ini, Section, InOut.Terrain);
	}

	if (InOut.bSea)
	{
		ReadSeaParams(Ini, Section, InOut.Sea);
	}

	for (size_t i = 0; i < InOut.Components.size(); ++i)
	{
		const std::string prefix = "C" + std::to_string(i) + ".";

		// コンポーネント単位のクラス名一致チェック (構成変更後の安全弁)
		std::string savedClass;
		if (!Ini.GetString(Section, prefix + "Class", savedClass))
			continue;
		if (savedClass != InOut.Components[i].ClassName)
			continue;

		ReadComponent(Ini, Section, prefix, InOut.Components[i]);
	}
}

// ------------------------------------------------------------
//  ComponentSnapshot <-> INI キー群 (Prefix = "C<i>.")
// ------------------------------------------------------------
void SettingsManager::WriteComponent(ConfigFile& Ini, const std::string& Section, const std::string& Prefix, const ComponentSnapshot& Snap)
{
	Ini.SetString(Section, Prefix + "Class", Snap.ClassName);

	if (Snap.bScene)
	{
		Ini.SetFloat3(Section, Prefix + "Location", Snap.Location);
		Ini.SetFloat3(Section, Prefix + "Rotation", Snap.Rotation);
		Ini.SetFloat3(Section, Prefix + "Scale", Snap.Scale);
	}

	if (Snap.bPrimitive)
	{
		Ini.SetBool(Section, Prefix + "Visible", Snap.Visible);
		Ini.SetBool(Section, Prefix + "CastShadow", Snap.CastShadow);
		Ini.SetBool(Section, Prefix + "AffectDistanceField", Snap.AffectDistanceField);
		Ini.SetFloat(Section, Prefix + "MinDrawDistance", Snap.MinDrawDistance);
		Ini.SetFloat(Section, Prefix + "MaxDrawDistance", Snap.MaxDrawDistance);
		Ini.SetInt(Section, Prefix + "TranslucencySortPriority", Snap.TranslucencySortPriority);
	}

	if (Snap.bCamera)
	{
		Ini.SetFloat(Section, Prefix + "FOV", Snap.FOV);
		Ini.SetFloat(Section, Prefix + "NearClip", Snap.NearClip);
		Ini.SetFloat(Section, Prefix + "FarClip", Snap.FarClip);
	}

	if (Snap.bPolygon2D)
	{
		Ini.SetFloat4(Section, Prefix + "VertexColor", Snap.VertexColor);
	}

	// メッシュアセット (ディスクのファイルのときだけ。Content Drawer の差し替え / 配置をレベルに残す)
	if (!Snap.StaticMeshPath.empty())
	{
		Ini.SetString(Section, Prefix + "StaticMesh", Snap.StaticMeshPath);
	}
	if (!Snap.SkeletalMeshPath.empty())
	{
		Ini.SetString(Section, Prefix + "SkeletalMesh", Snap.SkeletalMeshPath);
	}

	if (Snap.bSkeletalMesh)
	{
		Ini.SetFloat(Section, Prefix + "Anim.PlayRate", Snap.AnimPlayRate);
		Ini.SetBool(Section, Prefix + "Anim.Looping", Snap.AnimLooping);
		Ini.SetBool(Section, Prefix + "Anim.Playing", Snap.AnimPlaying);
		Ini.SetBool(Section, Prefix + "Anim.PauseAnims", Snap.AnimPauseAnims);
		Ini.SetFloat(Section, Prefix + "Anim.GlobalRateScale", Snap.AnimGlobalRateScale);
		Ini.SetFloat(Section, Prefix + "Anim.BoundsScale", Snap.AnimBoundsScale);
	}

	if (!Snap.Materials.empty())
	{
		Ini.SetInt(Section, Prefix + "NumMaterials", (int)Snap.Materials.size());
		for (size_t i = 0; i < Snap.Materials.size(); ++i)
		{
			const std::string mp = Prefix + "M" + std::to_string(i) + ".";
			const MaterialSnapshot& mat = Snap.Materials[i];

			Ini.SetFloat4(Section, mp + "BaseColor", mat.BaseColor);
			Ini.SetFloat4(Section, mp + "EmissionColor", mat.EmissionColor);
			Ini.SetFloat(Section, mp + "Metallic", mat.Metallic);
			Ini.SetFloat(Section, mp + "Specular", mat.Specular);
			Ini.SetFloat(Section, mp + "Roughness", mat.Roughness);
			Ini.SetFloat(Section, mp + "NormalWeight", mat.NormalWeight);
			Ini.SetBool(Section, mp + "Unlit", mat.Unlit);

			Ini.SetInt(Section, mp + "BlendMode", mat.BlendMode);
			Ini.SetBool(Section, mp + "TwoSided", mat.TwoSided);
			Ini.SetBool(Section, mp + "EnableResponsiveAA", mat.EnableResponsiveAA);
			Ini.SetFloat(Section, mp + "Opacity", mat.Opacity);
			Ini.SetFloat(Section, mp + "OpacityMaskClipValue", mat.OpacityMaskClipValue);

			// ---- Substrate Slab BSDF ----
			Ini.SetBool(Section, mp + "UseSubstrate", mat.bUseSubstrate);
			Ini.SetFloat4(Section, mp + "SubstrateDiffuseAlbedo", mat.SubstrateDiffuseAlbedo);
			Ini.SetFloat4(Section, mp + "SubstrateF0", mat.SubstrateF0);
			Ini.SetFloat4(Section, mp + "SubstrateF90", mat.SubstrateF90);
			Ini.SetFloat4(Section, mp + "SubstrateTransmittanceColor", mat.SubstrateTransmittanceColor);
			Ini.SetFloat4(Section, mp + "SubstrateFuzzColor", mat.SubstrateFuzzColor);
			Ini.SetFloat(Section, mp + "SubstrateAnisotropy", mat.SubstrateAnisotropy);
			Ini.SetFloat(Section, mp + "SubstratePhaseAnisotropy", mat.SubstrateSSSPhaseAnisotropy);
			Ini.SetFloat(Section, mp + "SubstrateThickness", mat.SubstrateThickness);
			Ini.SetInt(Section, mp + "SubstrateSSSType", mat.SubstrateSSSType);
			Ini.SetFloat(Section, mp + "SubstrateSecondRoughness", mat.SubstrateSecondRoughness);
			Ini.SetFloat(Section, mp + "SubstrateSecondRoughnessWeight", mat.SubstrateSecondRoughnessWeight);
			Ini.SetFloat(Section, mp + "SubstrateFuzzRoughness", mat.SubstrateFuzzRoughness);
			Ini.SetBool(Section, mp + "SubstrateIsThin", mat.SubstrateIsThin);

			// ---- Refraction ----
			Ini.SetInt(Section, mp + "RefractionMethod", mat.RefractionMethod);
			Ini.SetBool(Section, mp + "RefractionUseF0", mat.RefractionUseF0);
			Ini.SetFloat(Section, mp + "RefractionDataX", mat.RefractionDataX);
			Ini.SetFloat(Section, mp + "RefractionDataY", mat.RefractionDataY);
			Ini.SetFloat(Section, mp + "RefractionDepthBias", mat.RefractionDepthBias);

			// ---- Material Domain / Volume ----
			Ini.SetInt(Section, mp + "MaterialDomain", mat.MaterialDomain);
			Ini.SetFloat4(Section, mp + "Volume.Albedo", mat.VolumeAlbedo);
			Ini.SetFloat4(Section, mp + "Volume.Emissive", mat.VolumeEmissive);
			Ini.SetFloat4(Section, mp + "Volume.ExtinctionParams", mat.VolumeExtinctionParams);
			Ini.SetFloat4(Section, mp + "Volume.NoiseScale", mat.VolumeNoiseScale);
			Ini.SetFloat4(Section, mp + "Volume.NoiseOffsetSpeed", mat.VolumeNoiseOffsetSpeed);
			Ini.SetFloat4(Section, mp + "Volume.NoiseParams", mat.VolumeNoiseParams);
		}
	}

	if (Snap.bLight)
	{
		// 型に関係するキーだけ書き出す (Directional に半径は書かない)
		const bool isDirectional = (Snap.LightTypeName == "Directional");
		const bool isLocal = (Snap.LightTypeName != "Directional");
		const bool isPoint = (Snap.LightTypeName == "Point" || Snap.LightTypeName == "Spot");
		const bool isSpot = (Snap.LightTypeName == "Spot");
		const bool isRect = (Snap.LightTypeName == "Rect");

		Ini.SetString(Section, Prefix + "LightType", Snap.LightTypeName);

		// キー名はプロパティ名 (先頭の b は付けない。既存キーと同じ流儀)
		Ini.SetBool(Section, Prefix + "Visible", Snap.Visible);
		Ini.SetBool(Section, Prefix + "AffectsWorld", Snap.AffectsWorld);
		Ini.SetFloat(Section, Prefix + "Intensity", Snap.Intensity);
		Ini.SetFloat4(Section, Prefix + "LightColor", Snap.LightColor);
		Ini.SetBool(Section, Prefix + "UseTemperature", Snap.UseTemperature);
		Ini.SetFloat(Section, Prefix + "Temperature", Snap.Temperature);
		Ini.SetFloat(Section, Prefix + "SpecularScale", Snap.SpecularScale);
		Ini.SetFloat(Section, Prefix + "DiffuseScale", Snap.DiffuseScale);
		Ini.SetFloat(Section, Prefix + "IndirectLightingIntensity", Snap.IndirectLightingIntensity);
		Ini.SetBool(Section, Prefix + "AffectTranslucentLighting", Snap.AffectTranslucentLighting);
		Ini.SetBool(Section, Prefix + "AffectGlobalIllumination", Snap.AffectGlobalIllumination);

		Ini.SetBool(Section, Prefix + "CastShadows", Snap.CastShadows);
		Ini.SetBool(Section, Prefix + "CastDynamicShadows", Snap.CastDynamicShadows);
		Ini.SetFloat(Section, Prefix + "ShadowBias", Snap.ShadowBias);
		Ini.SetFloat(Section, Prefix + "ShadowSlopeBias", Snap.ShadowSlopeBias);
		Ini.SetBool(Section, Prefix + "UseRayTracedDFShadows", Snap.UseRayTracedDistanceFieldShadows);
		Ini.SetBool(Section, Prefix + "CastVolumetricShadow", Snap.CastVolumetricShadow);
		Ini.SetFloat(Section, Prefix + "ContactShadowLength", Snap.ContactShadowLength);
		Ini.SetBool(Section, Prefix + "ContactShadowLengthInWS", Snap.ContactShadowLengthInWS);
		Ini.SetFloat(Section, Prefix + "ContactShadowCastingIntensity", Snap.ContactShadowCastingIntensity);
		Ini.SetFloat(Section, Prefix + "ContactShadowNonCastingIntensity", Snap.ContactShadowNonCastingIntensity);
		Ini.SetFloat(Section, Prefix + "VolumetricScatteringIntensity", Snap.VolumetricScatteringIntensity);

		if (isDirectional)
		{
			Ini.SetFloat(Section, Prefix + "DynamicShadowDistance", Snap.DynamicShadowDistance);
			Ini.SetInt(Section, Prefix + "DynamicShadowCascades", Snap.DynamicShadowCascades);
			Ini.SetFloat(Section, Prefix + "CascadeDistributionExponent", Snap.CascadeDistributionExponent);
			Ini.SetFloat(Section, Prefix + "ShadowDistanceFadeoutFraction", Snap.ShadowDistanceFadeoutFraction);
			Ini.SetFloat(Section, Prefix + "DistanceFieldShadowDistance", Snap.DistanceFieldShadowDistance);
			Ini.SetFloat(Section, Prefix + "DistanceFieldTraceDistance", Snap.DistanceFieldTraceDistance);
			Ini.SetFloat(Section, Prefix + "LightSourceAngle", Snap.LightSourceAngle);
			Ini.SetFloat(Section, Prefix + "LightSourceSoftAngle", Snap.LightSourceSoftAngle);
			Ini.SetInt(Section, Prefix + "ForwardShadingPriority", Snap.ForwardShadingPriority);
			Ini.SetBool(Section, Prefix + "AtmosphereSunLight", Snap.AtmosphereSunLight);
			Ini.SetInt(Section, Prefix + "AtmosphereSunLightIndex", Snap.AtmosphereSunLightIndex);
		}

		if (isLocal)
		{
			Ini.SetFloat(Section, Prefix + "AttenuationRadius", Snap.AttenuationRadius);
			Ini.SetInt(Section, Prefix + "IntensityUnits", Snap.IntensityUnits);
			Ini.SetFloat(Section, Prefix + "MaxDrawDistance", Snap.MaxDrawDistance);
			Ini.SetFloat(Section, Prefix + "MaxDistanceFadeRange", Snap.MaxDistanceFadeRange);
		}

		if (isPoint)
		{
			Ini.SetFloat(Section, Prefix + "SourceRadius", Snap.SourceRadius);
			Ini.SetFloat(Section, Prefix + "SoftSourceRadius", Snap.SoftSourceRadius);
			Ini.SetFloat(Section, Prefix + "SourceLength", Snap.SourceLength);
			Ini.SetFloat(Section, Prefix + "LightFalloffExponent", Snap.LightFalloffExponent);
			Ini.SetBool(Section, Prefix + "UseInverseSquaredFalloff", Snap.UseInverseSquaredFalloff);
		}

		if (isSpot)
		{
			Ini.SetFloat(Section, Prefix + "InnerConeAngle", Snap.InnerConeAngle);
			Ini.SetFloat(Section, Prefix + "OuterConeAngle", Snap.OuterConeAngle);
		}

		if (isRect)
		{
			Ini.SetFloat(Section, Prefix + "SourceWidth", Snap.SourceWidth);
			Ini.SetFloat(Section, Prefix + "SourceHeight", Snap.SourceHeight);
			Ini.SetFloat(Section, Prefix + "BarnDoorAngle", Snap.BarnDoorAngle);
			Ini.SetFloat(Section, Prefix + "BarnDoorLength", Snap.BarnDoorLength);
		}
	}

	if (Snap.bHeterogeneousVolume)
	{
		// ---- UHeterogeneousVolumeComponent ("HV.*") ----
		const std::string hv = Prefix + "HV.";
		Ini.SetUInt(Section, hv + "VolumeResolutionX", Snap.HVVolumeResolution.x);
		Ini.SetUInt(Section, hv + "VolumeResolutionY", Snap.HVVolumeResolution.y);
		Ini.SetUInt(Section, hv + "VolumeResolutionZ", Snap.HVVolumeResolution.z);
		Ini.SetFloat(Section, hv + "StepFactor", Snap.HVStepFactor);
		Ini.SetFloat(Section, hv + "ShadowStepFactor", Snap.HVShadowStepFactor);
		Ini.SetFloat(Section, hv + "ShadowBiasFactor", Snap.HVShadowBiasFactor);
		Ini.SetFloat(Section, hv + "LightingDownsampleFactor", Snap.HVLightingDownsampleFactor);
		Ini.SetInt(Section, hv + "Source", Snap.HVSource);

		const FProceduralFireParams& fire = Snap.HVFire;
		const std::string f = hv + "Fire.";
		Ini.SetUInt(Section, f + "Seed", fire.Seed);
		Ini.SetBool(Section, f + "Animate", fire.bAnimate != 0);
		Ini.SetFloat(Section, f + "BaseRadius", fire.BaseRadius);
		Ini.SetFloat(Section, f + "TipRadiusScale", fire.TipRadiusScale);
		Ini.SetFloat(Section, f + "TaperPower", fire.TaperPower);
		Ini.SetFloat(Section, f + "FlameHeight", fire.FlameHeight);
		Ini.SetFloat(Section, f + "Turbulence", fire.Turbulence);
		Ini.SetFloat(Section, f + "NoiseFrequency", fire.NoiseFrequency);
		Ini.SetInt(Section, f + "NoiseOctaves", fire.NoiseOctaves);
		Ini.SetFloat(Section, f + "NoiseStrength", fire.NoiseStrength);
		Ini.SetFloat(Section, f + "HeightErosion", fire.HeightErosion);
		Ini.SetFloat(Section, f + "RiseSpeed", fire.RiseSpeed);
		Ini.SetFloat(Section, f + "EvolutionSpeed", fire.EvolutionSpeed);
		Ini.SetFloat(Section, f + "HeatGain", fire.HeatGain);
		Ini.SetFloat(Section, f + "FlameOpacity", fire.FlameOpacity);
		Ini.SetFloat(Section, f + "SmokeDensity", fire.SmokeDensity);
		Ini.SetFloat(Section, f + "SmokeStart", fire.SmokeStart);

		const FProceduralCloudParams& cloud = Snap.HVCloud;
		const std::string c = hv + "Cloud.";
		Ini.SetUInt(Section, c + "Seed", cloud.Seed);
		Ini.SetInt(Section, c + "NumPuffs", cloud.NumPuffs);
		Ini.SetFloat(Section, c + "PuffRadiusMin", cloud.PuffRadiusMin);
		Ini.SetFloat(Section, c + "PuffRadiusMax", cloud.PuffRadiusMax);
		Ini.SetFloat(Section, c + "Spread", cloud.Spread);
		Ini.SetFloat(Section, c + "TowerHeight", cloud.TowerHeight);
		Ini.SetFloat(Section, c + "BottomHeight", cloud.BottomHeight);
		Ini.SetFloat(Section, c + "BottomSoftness", cloud.BottomSoftness);
		Ini.SetFloat(Section, c + "SmoothUnion", cloud.SmoothUnion);
		Ini.SetFloat(Section, c + "EdgeSoftness", cloud.EdgeSoftness);
		Ini.SetFloat(Section, c + "BillowFrequency", cloud.BillowFrequency);
		Ini.SetFloat(Section, c + "BillowStrength", cloud.BillowStrength);
		Ini.SetInt(Section, c + "BillowOctaves", cloud.BillowOctaves);
		Ini.SetFloat(Section, c + "BillowPerlinMix", cloud.BillowPerlinMix);
		Ini.SetFloat(Section, c + "DetailFrequency", cloud.DetailFrequency);
		Ini.SetFloat(Section, c + "DetailStrength", cloud.DetailStrength);
		Ini.SetInt(Section, c + "DetailOctaves", cloud.DetailOctaves);
		Ini.SetFloat(Section, c + "DensityVariation", cloud.DensityVariation);
		Ini.SetFloat(Section, c + "BorderFade", cloud.BorderFade);

		const FHeterogeneousVolumeMaterial& material = Snap.HVMaterial;
		const std::string m = hv + "Material.";
		Ini.SetFloat3(Section, m + "Albedo", material.Albedo);
		Ini.SetFloat(Section, m + "Extinction", material.Extinction);
		Ini.SetFloat3(Section, m + "Emissive", material.Emissive);
		Ini.SetFloat(Section, m + "PhaseGForward", material.PhaseGForward);
		Ini.SetFloat(Section, m + "PhaseGBackward", material.PhaseGBackward);
		Ini.SetFloat(Section, m + "PhaseForwardWeight", material.PhaseForwardWeight);
		Ini.SetInt(Section, m + "MultiScatteringOctaves", material.MultiScatteringOctaves);
		Ini.SetFloat(Section, m + "MultiScatteringContribution", material.MultiScatteringContribution);
		Ini.SetFloat(Section, m + "MultiScatteringOcclusion", material.MultiScatteringOcclusion);
		Ini.SetFloat(Section, m + "MultiScatteringEccentricity", material.MultiScatteringEccentricity);
		Ini.SetFloat(Section, m + "AmbientIntensity", material.AmbientIntensity);
		Ini.SetFloat(Section, m + "AmbientOcclusionScale", material.AmbientOcclusionScale);
		Ini.SetFloat(Section, m + "GroundBounce", material.GroundBounce);
		Ini.SetFloat(Section, m + "DirectionalLightIntensityScale", material.DirectionalLightIntensityScale);
		Ini.SetFloat(Section, m + "BlackbodyTemperatureMin", material.BlackbodyTemperatureMin);
		Ini.SetFloat(Section, m + "BlackbodyTemperatureMax", material.BlackbodyTemperatureMax);
		Ini.SetFloat(Section, m + "BlackbodyIntensity", material.BlackbodyIntensity);
	}

	if (Snap.bExponentialHeightFog)
	{
		// キー名は UExponentialHeightFogComponent のプロパティ名と一致させる
		Ini.SetFloat(Section, Prefix + "FogDensity", Snap.FogDensity);
		Ini.SetFloat(Section, Prefix + "FogHeightFalloff", Snap.FogHeightFalloff);
		Ini.SetFloat(Section, Prefix + "SecondFogDensity", Snap.SecondFogDensity);
		Ini.SetFloat(Section, Prefix + "SecondFogHeightFalloff", Snap.SecondFogHeightFalloff);
		Ini.SetFloat(Section, Prefix + "SecondFogHeightOffset", Snap.SecondFogHeightOffset);
		Ini.SetFloat3(Section, Prefix + "FogInscatteringLuminance", Snap.FogInscatteringLuminance);

		Ini.SetBool(Section, Prefix + "InscatteringColorCubemap", Snap.InscatteringColorCubemap);
		Ini.SetFloat(Section, Prefix + "InscatteringColorCubemapAngle", Snap.InscatteringColorCubemapAngle);
		Ini.SetFloat3(Section, Prefix + "InscatteringTextureTint", Snap.InscatteringTextureTint);
		Ini.SetFloat(Section, Prefix + "FullyDirectionalInscatteringColorDistance", Snap.FullyDirectionalInscatteringColorDistance);
		Ini.SetFloat(Section, Prefix + "NonDirectionalInscatteringColorDistance", Snap.NonDirectionalInscatteringColorDistance);

		Ini.SetFloat(Section, Prefix + "DirectionalInscatteringExponent", Snap.DirectionalInscatteringExponent);
		Ini.SetFloat(Section, Prefix + "DirectionalInscatteringStartDistance", Snap.DirectionalInscatteringStartDistance);
		Ini.SetFloat3(Section, Prefix + "DirectionalInscatteringLuminance", Snap.DirectionalInscatteringLuminance);

		Ini.SetFloat(Section, Prefix + "FogMaxOpacity", Snap.FogMaxOpacity);
		Ini.SetFloat(Section, Prefix + "StartDistance", Snap.StartDistance);
		Ini.SetFloat(Section, Prefix + "EndDistance", Snap.EndDistance);
		Ini.SetFloat(Section, Prefix + "FogCutoffDistance", Snap.FogCutoffDistance);

		Ini.SetBool(Section, Prefix + "bEnableVolumetricFog", Snap.EnableVolumetricFog);
		Ini.SetFloat(Section, Prefix + "VolumetricFogScatteringDistribution", Snap.VolumetricFogScatteringDistribution);
		Ini.SetFloat3(Section, Prefix + "VolumetricFogAlbedo", Snap.VolumetricFogAlbedo);
		Ini.SetFloat3(Section, Prefix + "VolumetricFogEmissive", Snap.VolumetricFogEmissive);
		Ini.SetFloat(Section, Prefix + "VolumetricFogExtinctionScale", Snap.VolumetricFogExtinctionScale);
		Ini.SetFloat(Section, Prefix + "VolumetricFogDistance", Snap.VolumetricFogDistance);
		Ini.SetFloat(Section, Prefix + "VolumetricFogStartDistance", Snap.VolumetricFogStartDistance);
		Ini.SetFloat(Section, Prefix + "VolumetricFogNearFadeInDistance", Snap.VolumetricFogNearFadeInDistance);
		Ini.SetFloat(Section, Prefix + "VolumetricFogStaticLightingScatteringIntensity", Snap.VolumetricFogStaticLightingScatteringIntensity);
		Ini.SetBool(Section, Prefix + "bOverrideLightColorsWithFogInscatteringColors", Snap.OverrideLightColorsWithFogInscatteringColors);
	}
}

void SettingsManager::ReadComponent(const ConfigFile& Ini, const std::string& Section, const std::string& Prefix, ComponentSnapshot& InOut)
{
	// 在るキーだけ上書き (InOut は呼び出し側で現在値に初期化済み)
	Ini.GetFloat3(Section, Prefix + "Location", InOut.Location);
	Ini.GetFloat3(Section, Prefix + "Rotation", InOut.Rotation);
	Ini.GetFloat3(Section, Prefix + "Scale", InOut.Scale);

	Ini.GetBool(Section, Prefix + "Visible", InOut.Visible);
	Ini.GetBool(Section, Prefix + "CastShadow", InOut.CastShadow);
	Ini.GetBool(Section, Prefix + "AffectDistanceField", InOut.AffectDistanceField);
	Ini.GetFloat(Section, Prefix + "MinDrawDistance", InOut.MinDrawDistance);
	Ini.GetFloat(Section, Prefix + "MaxDrawDistance", InOut.MaxDrawDistance);
	Ini.GetInt(Section, Prefix + "TranslucencySortPriority", InOut.TranslucencySortPriority);

	Ini.GetFloat(Section, Prefix + "FOV", InOut.FOV);
	Ini.GetFloat(Section, Prefix + "NearClip", InOut.NearClip);
	Ini.GetFloat(Section, Prefix + "FarClip", InOut.FarClip);

	Ini.GetFloat4(Section, Prefix + "VertexColor", InOut.VertexColor);

	Ini.GetString(Section, Prefix + "StaticMesh", InOut.StaticMeshPath);
	Ini.GetString(Section, Prefix + "SkeletalMesh", InOut.SkeletalMeshPath);

	Ini.GetFloat(Section, Prefix + "Anim.PlayRate", InOut.AnimPlayRate);
	Ini.GetBool(Section, Prefix + "Anim.Looping", InOut.AnimLooping);
	Ini.GetBool(Section, Prefix + "Anim.Playing", InOut.AnimPlaying);
	Ini.GetBool(Section, Prefix + "Anim.PauseAnims", InOut.AnimPauseAnims);
	Ini.GetFloat(Section, Prefix + "Anim.GlobalRateScale", InOut.AnimGlobalRateScale);
	Ini.GetFloat(Section, Prefix + "Anim.BoundsScale", InOut.AnimBoundsScale);

	// マテリアル: 現在のスロット数を超える保存分は読み飛ばす
	for (size_t i = 0; i < InOut.Materials.size(); ++i)
	{
		const std::string mp = Prefix + "M" + std::to_string(i) + ".";
		MaterialSnapshot& mat = InOut.Materials[i];

		Ini.GetFloat4(Section, mp + "BaseColor", mat.BaseColor);
		Ini.GetFloat4(Section, mp + "EmissionColor", mat.EmissionColor);
		Ini.GetFloat(Section, mp + "Metallic", mat.Metallic);
		Ini.GetFloat(Section, mp + "Specular", mat.Specular);
		Ini.GetFloat(Section, mp + "Roughness", mat.Roughness);
		Ini.GetFloat(Section, mp + "NormalWeight", mat.NormalWeight);
		Ini.GetBool(Section, mp + "Unlit", mat.Unlit);

		Ini.GetInt(Section, mp + "BlendMode", mat.BlendMode);
		Ini.GetBool(Section, mp + "TwoSided", mat.TwoSided);
		Ini.GetBool(Section, mp + "EnableResponsiveAA", mat.EnableResponsiveAA);	// キーが無い (旧 INI) なら既定 false のまま
		Ini.GetFloat(Section, mp + "Opacity", mat.Opacity);
		Ini.GetFloat(Section, mp + "OpacityMaskClipValue", mat.OpacityMaskClipValue);

		// ---- Substrate Slab BSDF ----
		// キーが無い場合は既定値のまま (旧 INI との後方互換)
		Ini.GetBool(Section, mp + "UseSubstrate", mat.bUseSubstrate);
		Ini.GetFloat4(Section, mp + "SubstrateDiffuseAlbedo", mat.SubstrateDiffuseAlbedo);
		Ini.GetFloat4(Section, mp + "SubstrateF0", mat.SubstrateF0);
		Ini.GetFloat4(Section, mp + "SubstrateF90", mat.SubstrateF90);
		Ini.GetFloat4(Section, mp + "SubstrateTransmittanceColor", mat.SubstrateTransmittanceColor);
		Ini.GetFloat4(Section, mp + "SubstrateFuzzColor", mat.SubstrateFuzzColor);
		Ini.GetFloat(Section, mp + "SubstrateAnisotropy", mat.SubstrateAnisotropy);
		Ini.GetFloat(Section, mp + "SubstratePhaseAnisotropy", mat.SubstrateSSSPhaseAnisotropy);
		Ini.GetFloat(Section, mp + "SubstrateThickness", mat.SubstrateThickness);
		Ini.GetInt(Section, mp + "SubstrateSSSType", mat.SubstrateSSSType);
		Ini.GetFloat(Section, mp + "SubstrateSecondRoughness", mat.SubstrateSecondRoughness);
		Ini.GetFloat(Section, mp + "SubstrateSecondRoughnessWeight", mat.SubstrateSecondRoughnessWeight);
		Ini.GetFloat(Section, mp + "SubstrateFuzzRoughness", mat.SubstrateFuzzRoughness);
		Ini.GetBool(Section, mp + "SubstrateIsThin", mat.SubstrateIsThin);

		// ---- Refraction ----
		Ini.GetInt(Section, mp + "RefractionMethod", mat.RefractionMethod);
		Ini.GetBool(Section, mp + "RefractionUseF0", mat.RefractionUseF0);
		Ini.GetFloat(Section, mp + "RefractionDataX", mat.RefractionDataX);
		Ini.GetFloat(Section, mp + "RefractionDataY", mat.RefractionDataY);
		Ini.GetFloat(Section, mp + "RefractionDepthBias", mat.RefractionDepthBias);

		// ---- Material Domain / Volume (キーが無い旧 INI は Surface のまま) ----
		Ini.GetInt(Section, mp + "MaterialDomain", mat.MaterialDomain);
		Ini.GetFloat4(Section, mp + "Volume.Albedo", mat.VolumeAlbedo);
		Ini.GetFloat4(Section, mp + "Volume.Emissive", mat.VolumeEmissive);
		Ini.GetFloat4(Section, mp + "Volume.ExtinctionParams", mat.VolumeExtinctionParams);
		Ini.GetFloat4(Section, mp + "Volume.NoiseScale", mat.VolumeNoiseScale);
		Ini.GetFloat4(Section, mp + "Volume.NoiseOffsetSpeed", mat.VolumeNoiseOffsetSpeed);
		if (!Ini.GetFloat4(Section, mp + "Volume.NoiseParams", mat.VolumeNoiseParams))
		{
			// 旧レイアウト (2026-11-09 以前) の INI: Octaves = NoiseSize.w, Lacunarity = NoiseOffset.w,
			// UseNoise / Dimension = NoiseFlags.xy から移行する (Size / Offset の xyz は廃止)
			XMFLOAT4 oldSize, oldOffset, oldFlags;
			if (Ini.GetFloat4(Section, mp + "Volume.NoiseSize", oldSize))
				mat.VolumeNoiseParams.x = oldSize.w;
			if (Ini.GetFloat4(Section, mp + "Volume.NoiseOffset", oldOffset))
				mat.VolumeNoiseParams.y = oldOffset.w;
			if (Ini.GetFloat4(Section, mp + "Volume.NoiseFlags", oldFlags))
			{
				mat.VolumeNoiseParams.w = oldFlags.x;
				mat.VolumeNoiseParams.z = oldFlags.y;
			}
		}
	}

	// ライト (クラス名一致は呼び出し側で確認済み = 型も一致)。
	// 無いキー (旧 INI) は現在値 = コンポーネントの既定値のまま
	// (Visible / MaxDrawDistance は上のプリミティブ共通キーで読み込み済み)
	Ini.GetBool(Section, Prefix + "AffectsWorld", InOut.AffectsWorld);
	Ini.GetFloat(Section, Prefix + "Intensity", InOut.Intensity);
	Ini.GetFloat4(Section, Prefix + "LightColor", InOut.LightColor);
	Ini.GetBool(Section, Prefix + "UseTemperature", InOut.UseTemperature);
	Ini.GetFloat(Section, Prefix + "Temperature", InOut.Temperature);
	Ini.GetFloat(Section, Prefix + "SpecularScale", InOut.SpecularScale);
	Ini.GetFloat(Section, Prefix + "DiffuseScale", InOut.DiffuseScale);
	Ini.GetFloat(Section, Prefix + "IndirectLightingIntensity", InOut.IndirectLightingIntensity);
	Ini.GetBool(Section, Prefix + "AffectTranslucentLighting", InOut.AffectTranslucentLighting);
	Ini.GetBool(Section, Prefix + "AffectGlobalIllumination", InOut.AffectGlobalIllumination);
	Ini.GetFloat(Section, Prefix + "MaxDistanceFadeRange", InOut.MaxDistanceFadeRange);

	Ini.GetBool(Section, Prefix + "CastShadows", InOut.CastShadows);
	Ini.GetBool(Section, Prefix + "CastDynamicShadows", InOut.CastDynamicShadows);
	Ini.GetFloat(Section, Prefix + "ShadowBias", InOut.ShadowBias);
	Ini.GetFloat(Section, Prefix + "ShadowSlopeBias", InOut.ShadowSlopeBias);
	Ini.GetBool(Section, Prefix + "UseRayTracedDFShadows", InOut.UseRayTracedDistanceFieldShadows);
	Ini.GetBool(Section, Prefix + "CastVolumetricShadow", InOut.CastVolumetricShadow);
	Ini.GetFloat(Section, Prefix + "ContactShadowLength", InOut.ContactShadowLength);
	Ini.GetBool(Section, Prefix + "ContactShadowLengthInWS", InOut.ContactShadowLengthInWS);
	Ini.GetFloat(Section, Prefix + "ContactShadowCastingIntensity", InOut.ContactShadowCastingIntensity);
	Ini.GetFloat(Section, Prefix + "ContactShadowNonCastingIntensity", InOut.ContactShadowNonCastingIntensity);
	Ini.GetFloat(Section, Prefix + "VolumetricScatteringIntensity", InOut.VolumetricScatteringIntensity);

	Ini.GetFloat(Section, Prefix + "DynamicShadowDistance", InOut.DynamicShadowDistance);
	Ini.GetInt(Section, Prefix + "DynamicShadowCascades", InOut.DynamicShadowCascades);
	Ini.GetFloat(Section, Prefix + "CascadeDistributionExponent", InOut.CascadeDistributionExponent);
	Ini.GetFloat(Section, Prefix + "ShadowDistanceFadeoutFraction", InOut.ShadowDistanceFadeoutFraction);
	Ini.GetFloat(Section, Prefix + "DistanceFieldShadowDistance", InOut.DistanceFieldShadowDistance);
	Ini.GetFloat(Section, Prefix + "DistanceFieldTraceDistance", InOut.DistanceFieldTraceDistance);
	Ini.GetFloat(Section, Prefix + "LightSourceAngle", InOut.LightSourceAngle);
	Ini.GetFloat(Section, Prefix + "LightSourceSoftAngle", InOut.LightSourceSoftAngle);
	Ini.GetInt(Section, Prefix + "ForwardShadingPriority", InOut.ForwardShadingPriority);
	Ini.GetBool(Section, Prefix + "AtmosphereSunLight", InOut.AtmosphereSunLight);
	Ini.GetInt(Section, Prefix + "AtmosphereSunLightIndex", InOut.AtmosphereSunLightIndex);

	Ini.GetFloat(Section, Prefix + "AttenuationRadius", InOut.AttenuationRadius);
	Ini.GetInt(Section, Prefix + "IntensityUnits", InOut.IntensityUnits);

	Ini.GetFloat(Section, Prefix + "SourceRadius", InOut.SourceRadius);
	Ini.GetFloat(Section, Prefix + "SoftSourceRadius", InOut.SoftSourceRadius);
	Ini.GetFloat(Section, Prefix + "SourceLength", InOut.SourceLength);
	Ini.GetFloat(Section, Prefix + "LightFalloffExponent", InOut.LightFalloffExponent);
	Ini.GetBool(Section, Prefix + "UseInverseSquaredFalloff", InOut.UseInverseSquaredFalloff);

	Ini.GetFloat(Section, Prefix + "InnerConeAngle", InOut.InnerConeAngle);
	Ini.GetFloat(Section, Prefix + "OuterConeAngle", InOut.OuterConeAngle);

	Ini.GetFloat(Section, Prefix + "SourceWidth", InOut.SourceWidth);
	Ini.GetFloat(Section, Prefix + "SourceHeight", InOut.SourceHeight);
	Ini.GetFloat(Section, Prefix + "BarnDoorAngle", InOut.BarnDoorAngle);
	Ini.GetFloat(Section, Prefix + "BarnDoorLength", InOut.BarnDoorLength);

	// Heterogeneous Volume ("HV.*"。キーが無ければ現在値 = コード既定値のまま)
	if (InOut.bHeterogeneousVolume)
	{
		const std::string hv = Prefix + "HV.";
		Ini.GetUInt(Section, hv + "VolumeResolutionX", InOut.HVVolumeResolution.x);
		Ini.GetUInt(Section, hv + "VolumeResolutionY", InOut.HVVolumeResolution.y);
		Ini.GetUInt(Section, hv + "VolumeResolutionZ", InOut.HVVolumeResolution.z);
		Ini.GetFloat(Section, hv + "StepFactor", InOut.HVStepFactor);
		Ini.GetFloat(Section, hv + "ShadowStepFactor", InOut.HVShadowStepFactor);
		Ini.GetFloat(Section, hv + "ShadowBiasFactor", InOut.HVShadowBiasFactor);
		Ini.GetFloat(Section, hv + "LightingDownsampleFactor", InOut.HVLightingDownsampleFactor);
		Ini.GetInt(Section, hv + "Source", InOut.HVSource);

		FProceduralFireParams& fire = InOut.HVFire;
		const std::string f = hv + "Fire.";
		Ini.GetUInt(Section, f + "Seed", fire.Seed);
		bool bAnimate = (fire.bAnimate != 0);
		Ini.GetBool(Section, f + "Animate", bAnimate);
		fire.bAnimate = bAnimate ? 1 : 0;
		Ini.GetFloat(Section, f + "BaseRadius", fire.BaseRadius);
		Ini.GetFloat(Section, f + "TipRadiusScale", fire.TipRadiusScale);
		Ini.GetFloat(Section, f + "TaperPower", fire.TaperPower);
		Ini.GetFloat(Section, f + "FlameHeight", fire.FlameHeight);
		Ini.GetFloat(Section, f + "Turbulence", fire.Turbulence);
		Ini.GetFloat(Section, f + "NoiseFrequency", fire.NoiseFrequency);
		Ini.GetInt(Section, f + "NoiseOctaves", fire.NoiseOctaves);
		Ini.GetFloat(Section, f + "NoiseStrength", fire.NoiseStrength);
		Ini.GetFloat(Section, f + "HeightErosion", fire.HeightErosion);
		Ini.GetFloat(Section, f + "RiseSpeed", fire.RiseSpeed);
		Ini.GetFloat(Section, f + "EvolutionSpeed", fire.EvolutionSpeed);
		Ini.GetFloat(Section, f + "HeatGain", fire.HeatGain);
		Ini.GetFloat(Section, f + "FlameOpacity", fire.FlameOpacity);
		Ini.GetFloat(Section, f + "SmokeDensity", fire.SmokeDensity);
		Ini.GetFloat(Section, f + "SmokeStart", fire.SmokeStart);
		fire.Sanitize();

		FProceduralCloudParams& cloud = InOut.HVCloud;
		const std::string c = hv + "Cloud.";
		Ini.GetUInt(Section, c + "Seed", cloud.Seed);
		Ini.GetInt(Section, c + "NumPuffs", cloud.NumPuffs);
		Ini.GetFloat(Section, c + "PuffRadiusMin", cloud.PuffRadiusMin);
		Ini.GetFloat(Section, c + "PuffRadiusMax", cloud.PuffRadiusMax);
		Ini.GetFloat(Section, c + "Spread", cloud.Spread);
		Ini.GetFloat(Section, c + "TowerHeight", cloud.TowerHeight);
		Ini.GetFloat(Section, c + "BottomHeight", cloud.BottomHeight);
		Ini.GetFloat(Section, c + "BottomSoftness", cloud.BottomSoftness);
		Ini.GetFloat(Section, c + "SmoothUnion", cloud.SmoothUnion);
		Ini.GetFloat(Section, c + "EdgeSoftness", cloud.EdgeSoftness);
		Ini.GetFloat(Section, c + "BillowFrequency", cloud.BillowFrequency);
		Ini.GetFloat(Section, c + "BillowStrength", cloud.BillowStrength);
		Ini.GetInt(Section, c + "BillowOctaves", cloud.BillowOctaves);
		Ini.GetFloat(Section, c + "BillowPerlinMix", cloud.BillowPerlinMix);
		Ini.GetFloat(Section, c + "DetailFrequency", cloud.DetailFrequency);
		Ini.GetFloat(Section, c + "DetailStrength", cloud.DetailStrength);
		Ini.GetInt(Section, c + "DetailOctaves", cloud.DetailOctaves);
		Ini.GetFloat(Section, c + "DensityVariation", cloud.DensityVariation);
		Ini.GetFloat(Section, c + "BorderFade", cloud.BorderFade);
		cloud.Sanitize();	// 手編集された INI の範囲外の値を丸める

		FHeterogeneousVolumeMaterial& material = InOut.HVMaterial;
		const std::string m = hv + "Material.";
		Ini.GetFloat3(Section, m + "Albedo", material.Albedo);
		Ini.GetFloat(Section, m + "Extinction", material.Extinction);
		Ini.GetFloat3(Section, m + "Emissive", material.Emissive);
		Ini.GetFloat(Section, m + "PhaseGForward", material.PhaseGForward);
		Ini.GetFloat(Section, m + "PhaseGBackward", material.PhaseGBackward);
		Ini.GetFloat(Section, m + "PhaseForwardWeight", material.PhaseForwardWeight);
		Ini.GetInt(Section, m + "MultiScatteringOctaves", material.MultiScatteringOctaves);
		Ini.GetFloat(Section, m + "MultiScatteringContribution", material.MultiScatteringContribution);
		Ini.GetFloat(Section, m + "MultiScatteringOcclusion", material.MultiScatteringOcclusion);
		Ini.GetFloat(Section, m + "MultiScatteringEccentricity", material.MultiScatteringEccentricity);
		Ini.GetFloat(Section, m + "AmbientIntensity", material.AmbientIntensity);
		Ini.GetFloat(Section, m + "AmbientOcclusionScale", material.AmbientOcclusionScale);
		Ini.GetFloat(Section, m + "GroundBounce", material.GroundBounce);
		Ini.GetFloat(Section, m + "DirectionalLightIntensityScale", material.DirectionalLightIntensityScale);
		Ini.GetFloat(Section, m + "BlackbodyTemperatureMin", material.BlackbodyTemperatureMin);
		Ini.GetFloat(Section, m + "BlackbodyTemperatureMax", material.BlackbodyTemperatureMax);
		Ini.GetFloat(Section, m + "BlackbodyIntensity", material.BlackbodyIntensity);
	}

	// Exponential Height Fog (クラス名一致は呼び出し側で確認済み)
	if (InOut.bExponentialHeightFog)
	{
		Ini.GetFloat(Section, Prefix + "FogDensity", InOut.FogDensity);
		Ini.GetFloat(Section, Prefix + "FogHeightFalloff", InOut.FogHeightFalloff);
		Ini.GetFloat(Section, Prefix + "SecondFogDensity", InOut.SecondFogDensity);
		Ini.GetFloat(Section, Prefix + "SecondFogHeightFalloff", InOut.SecondFogHeightFalloff);
		Ini.GetFloat(Section, Prefix + "SecondFogHeightOffset", InOut.SecondFogHeightOffset);
		Ini.GetFloat3(Section, Prefix + "FogInscatteringLuminance", InOut.FogInscatteringLuminance);

		Ini.GetBool(Section, Prefix + "InscatteringColorCubemap", InOut.InscatteringColorCubemap);
		Ini.GetFloat(Section, Prefix + "InscatteringColorCubemapAngle", InOut.InscatteringColorCubemapAngle);
		Ini.GetFloat3(Section, Prefix + "InscatteringTextureTint", InOut.InscatteringTextureTint);
		Ini.GetFloat(Section, Prefix + "FullyDirectionalInscatteringColorDistance", InOut.FullyDirectionalInscatteringColorDistance);
		Ini.GetFloat(Section, Prefix + "NonDirectionalInscatteringColorDistance", InOut.NonDirectionalInscatteringColorDistance);

		Ini.GetFloat(Section, Prefix + "DirectionalInscatteringExponent", InOut.DirectionalInscatteringExponent);
		Ini.GetFloat(Section, Prefix + "DirectionalInscatteringStartDistance", InOut.DirectionalInscatteringStartDistance);
		Ini.GetFloat3(Section, Prefix + "DirectionalInscatteringLuminance", InOut.DirectionalInscatteringLuminance);

		Ini.GetFloat(Section, Prefix + "FogMaxOpacity", InOut.FogMaxOpacity);
		Ini.GetFloat(Section, Prefix + "StartDistance", InOut.StartDistance);
		Ini.GetFloat(Section, Prefix + "EndDistance", InOut.EndDistance);
		Ini.GetFloat(Section, Prefix + "FogCutoffDistance", InOut.FogCutoffDistance);

		Ini.GetBool(Section, Prefix + "bEnableVolumetricFog", InOut.EnableVolumetricFog);
		Ini.GetFloat(Section, Prefix + "VolumetricFogScatteringDistribution", InOut.VolumetricFogScatteringDistribution);
		Ini.GetFloat3(Section, Prefix + "VolumetricFogAlbedo", InOut.VolumetricFogAlbedo);
		Ini.GetFloat3(Section, Prefix + "VolumetricFogEmissive", InOut.VolumetricFogEmissive);
		Ini.GetFloat(Section, Prefix + "VolumetricFogExtinctionScale", InOut.VolumetricFogExtinctionScale);
		Ini.GetFloat(Section, Prefix + "VolumetricFogDistance", InOut.VolumetricFogDistance);
		Ini.GetFloat(Section, Prefix + "VolumetricFogStartDistance", InOut.VolumetricFogStartDistance);
		Ini.GetFloat(Section, Prefix + "VolumetricFogNearFadeInDistance", InOut.VolumetricFogNearFadeInDistance);
		Ini.GetFloat(Section, Prefix + "VolumetricFogStaticLightingScatteringIntensity", InOut.VolumetricFogStaticLightingScatteringIntensity);
		Ini.GetBool(Section, Prefix + "bOverrideLightColorsWithFogInscatteringColors", InOut.OverrideLightColorsWithFogInscatteringColors);

		// ---- 手編集 / 旧 INI に対するクランプ (ImGui のレンジと同値) ----
		auto clampFloat = [](float& v, float lo, float hi) { v = v < lo ? lo : (v > hi ? hi : v); };
		clampFloat(InOut.FogDensity, 0.0f, 10.0f);
		clampFloat(InOut.FogHeightFalloff, 0.0f, 10.0f);
		clampFloat(InOut.SecondFogDensity, 0.0f, 10.0f);
		clampFloat(InOut.SecondFogHeightFalloff, 0.0f, 10.0f);
		clampFloat(InOut.FogMaxOpacity, 0.0f, 1.0f);
		clampFloat(InOut.StartDistance, 0.0f, 100000.0f);
		clampFloat(InOut.EndDistance, 0.0f, 100000.0f);
		clampFloat(InOut.FogCutoffDistance, 0.0f, 100000.0f);
		clampFloat(InOut.DirectionalInscatteringExponent, 0.0f, 1000.0f);
		clampFloat(InOut.DirectionalInscatteringStartDistance, 0.0f, 100000.0f);
		clampFloat(InOut.VolumetricFogScatteringDistribution, -0.99f, 0.99f);
		clampFloat(InOut.VolumetricFogExtinctionScale, 0.0f, 100.0f);
		clampFloat(InOut.VolumetricFogDistance, 1.0f, 10000.0f);
		clampFloat(InOut.VolumetricFogStartDistance, 0.0f, 10000.0f);
		clampFloat(InOut.VolumetricFogNearFadeInDistance, 0.0f, 10000.0f);
		clampFloat(InOut.VolumetricFogStaticLightingScatteringIntensity, 0.0f, 100.0f);
	}
}

// ------------------------------------------------------------
//  PP_SETTINGS <-> INI ([PostProcess] セクション)
// ------------------------------------------------------------
void SettingsManager::WritePostProcess(ConfigFile& Ini, const PP_SETTINGS& s, float EV)
{
	const char* sec = "PostProcess";

	Ini.SetFloat(sec, "EV", EV);
	Ini.SetUInt(sec, "TonemapperMode", s.TonemapperMode);
	Ini.SetUInt(sec, "Flags", s.Flags);

	Ini.SetFloat(sec, "BloomIntensity", s.BloomIntensity);
	Ini.SetFloat(sec, "BloomThreshold", s.BloomThreshold);

	Ini.SetFloat(sec, "WhiteTemp", s.WhiteTemp);
	Ini.SetFloat(sec, "WhiteTint", s.WhiteTint);
	Ini.SetFloat(sec, "ChromaticAberration", s.ChromaticAberration);
	Ini.SetFloat(sec, "VignetteIntensity", s.VignetteIntensity);

	Ini.SetFloat4(sec, "ColorSaturation", s.ColorSaturation);
	Ini.SetFloat4(sec, "ColorContrast", s.ColorContrast);
	Ini.SetFloat4(sec, "ColorGamma", s.ColorGamma);
	Ini.SetFloat4(sec, "ColorGain", s.ColorGain);
	Ini.SetFloat4(sec, "ColorOffset", s.ColorOffset);

	Ini.SetFloat(sec, "FilmGrainIntensity", s.FilmGrainIntensity);

	Ini.SetFloat(sec, "FocalDistance", s.FocalDistance);
	Ini.SetFloat(sec, "FocalRegion", s.FocalRegion);
	Ini.SetFloat(sec, "NearTransitionRange", s.NearTransitionRange);
	Ini.SetFloat(sec, "FarTransitionRange", s.FarTransitionRange);
	Ini.SetFloat(sec, "MaxBlurSize", s.MaxBlurSize);
	Ini.SetFloat(sec, "NearBlurScale", s.NearBlurScale);
	Ini.SetFloat(sec, "FarBlurScale", s.FarBlurScale);
}

void SettingsManager::ReadPostProcess(const ConfigFile& Ini, PP_SETTINGS& s, float& EV)
{
	const char* sec = "PostProcess";

	Ini.GetFloat(sec, "EV", EV);
	Ini.GetUInt(sec, "TonemapperMode", s.TonemapperMode);
	Ini.GetUInt(sec, "Flags", s.Flags);

	Ini.GetFloat(sec, "BloomIntensity", s.BloomIntensity);
	Ini.GetFloat(sec, "BloomThreshold", s.BloomThreshold);

	Ini.GetFloat(sec, "WhiteTemp", s.WhiteTemp);
	Ini.GetFloat(sec, "WhiteTint", s.WhiteTint);
	Ini.GetFloat(sec, "ChromaticAberration", s.ChromaticAberration);
	Ini.GetFloat(sec, "VignetteIntensity", s.VignetteIntensity);

	Ini.GetFloat4(sec, "ColorSaturation", s.ColorSaturation);
	Ini.GetFloat4(sec, "ColorContrast", s.ColorContrast);
	Ini.GetFloat4(sec, "ColorGamma", s.ColorGamma);
	Ini.GetFloat4(sec, "ColorGain", s.ColorGain);
	Ini.GetFloat4(sec, "ColorOffset", s.ColorOffset);

	Ini.GetFloat(sec, "FilmGrainIntensity", s.FilmGrainIntensity);

	Ini.GetFloat(sec, "FocalDistance", s.FocalDistance);
	Ini.GetFloat(sec, "FocalRegion", s.FocalRegion);
	Ini.GetFloat(sec, "NearTransitionRange", s.NearTransitionRange);
	Ini.GetFloat(sec, "FarTransitionRange", s.FarTransitionRange);
	Ini.GetFloat(sec, "MaxBlurSize", s.MaxBlurSize);
	Ini.GetFloat(sec, "NearBlurScale", s.NearBlurScale);
	Ini.GetFloat(sec, "FarBlurScale", s.FarBlurScale);
}


// ------------------------------------------------------------
//  Lumen Params <-> [Lumen] セクション
//  キー名は FLumenSceneData::Params のフィールド名と一致させる
//  (INI を手編集するときに LumenScene.h を見れば分かるように)。
//  DebugMode はデバッグ表示なので対象外 (毎回 Off で起動)。
// ------------------------------------------------------------
void SettingsManager::WriteLumen(ConfigFile& Ini, const FLumenSceneData::Params& p)
{
	const std::string sec = "Lumen";

	Ini.SetBool(sec, "bEnabled", p.bEnabled);
	Ini.SetInt(sec, "GatherMode", p.GatherMode);
	Ini.SetInt(sec, "NumScreenCones", p.NumScreenCones);
	Ini.SetFloat(sec, "GIIntensity", p.GIIntensity);
	Ini.SetFloat(sec, "EmissiveBoost", p.EmissiveBoost);
	Ini.SetFloat(sec, "MaxTraceDistance", p.MaxTraceDistance);
	Ini.SetFloat(sec, "SurfaceBias", p.SurfaceBias);
	Ini.SetFloat(sec, "SkyOcclusionStrength", p.SkyOcclusionStrength);

	// Surface Cache
	Ini.SetInt(sec, "NumRadiosityRays", p.NumRadiosityRays);
	Ini.SetInt(sec, "RadiosityCardsPerFrame", p.RadiosityCardsPerFrame);
	Ini.SetFloat(sec, "RadiosityTemporalAlpha", p.RadiosityTemporalAlpha);
	Ini.SetInt(sec, "CaptureBudgetPerFrame", p.CaptureBudgetPerFrame);

	// Global Distance Field
	Ini.SetBool(sec, "bGlobalSDF", p.bGlobalSDF);
	Ini.SetFloat(sec, "GlobalSDFExtent0", p.GlobalSDFExtent0);
	Ini.SetFloat(sec, "DetailTraceDistance", p.DetailTraceDistance);

	// Screen Probe Gather
	Ini.SetBool(sec, "bScreenSpaceTrace", p.bScreenSpaceTrace);
	Ini.SetFloat(sec, "ScreenTraceThickness", p.ScreenTraceThickness);
	Ini.SetFloat(sec, "TemporalAlpha", p.TemporalAlpha);
	Ini.SetFloat(sec, "ScreenTemporalAlpha", p.ScreenTemporalAlpha);
	Ini.SetBool(sec, "bProbeJitter", p.bProbeJitter);
	Ini.SetFloat(sec, "SkySampleMip", p.SkySampleMip);

	// Short Range AO
	Ini.SetBool(sec, "bShortRangeAO", p.bShortRangeAO);
	Ini.SetFloat(sec, "ShortRangeAOMaxDistance", p.ShortRangeAOMaxDistance);
	Ini.SetInt(sec, "ShortRangeAORays", p.ShortRangeAORays);
	Ini.SetFloat(sec, "ShortRangeAOIntensity", p.ShortRangeAOIntensity);
	Ini.SetFloat(sec, "ShortRangeAOThickness", p.ShortRangeAOThickness);
	Ini.SetBool(sec, "bShortRangeAOBentNormal", p.bShortRangeAOBentNormal);

	// Reflections
	Ini.SetBool(sec, "bReflections", p.bReflections);
	Ini.SetFloat(sec, "ReflectionMaxRoughness", p.ReflectionMaxRoughness);
	Ini.SetFloat(sec, "ReflectionFadeStart", p.ReflectionFadeStart);
	Ini.SetFloat(sec, "ReflectionIntensity", p.ReflectionIntensity);

	// Radiance Cache / Translucency GI
	Ini.SetBool(sec, "bRadianceCache", p.bRadianceCache);
	Ini.SetBool(sec, "bTranslucencyGI", p.bTranslucencyGI);
	Ini.SetFloat(sec, "TranslucencyGIIntensity", p.TranslucencyGIIntensity);
	Ini.SetFloat(sec, "RadianceCacheSpacing", p.RadianceCacheSpacing);
	Ini.SetInt(sec, "RadianceCacheProbesPerFrame", p.RadianceCacheProbesPerFrame);

	// HWRT (DXR)
	Ini.SetBool(sec, "bUseHardwareRayTracing", p.bUseHardwareRayTracing);
}

void SettingsManager::ReadLumen(const ConfigFile& Ini, FLumenSceneData::Params& p)
{
	const std::string sec = "Lumen";

	Ini.GetBool(sec, "bEnabled", p.bEnabled);
	Ini.GetInt(sec, "GatherMode", p.GatherMode);
	Ini.GetInt(sec, "NumScreenCones", p.NumScreenCones);
	Ini.GetFloat(sec, "GIIntensity", p.GIIntensity);
	Ini.GetFloat(sec, "EmissiveBoost", p.EmissiveBoost);
	Ini.GetFloat(sec, "MaxTraceDistance", p.MaxTraceDistance);
	Ini.GetFloat(sec, "SurfaceBias", p.SurfaceBias);
	Ini.GetFloat(sec, "SkyOcclusionStrength", p.SkyOcclusionStrength);

	// Surface Cache
	Ini.GetInt(sec, "NumRadiosityRays", p.NumRadiosityRays);
	Ini.GetInt(sec, "RadiosityCardsPerFrame", p.RadiosityCardsPerFrame);
	Ini.GetFloat(sec, "RadiosityTemporalAlpha", p.RadiosityTemporalAlpha);
	Ini.GetInt(sec, "CaptureBudgetPerFrame", p.CaptureBudgetPerFrame);

	// Global Distance Field
	Ini.GetBool(sec, "bGlobalSDF", p.bGlobalSDF);
	Ini.GetFloat(sec, "GlobalSDFExtent0", p.GlobalSDFExtent0);
	Ini.GetFloat(sec, "DetailTraceDistance", p.DetailTraceDistance);

	// Screen Probe Gather
	Ini.GetBool(sec, "bScreenSpaceTrace", p.bScreenSpaceTrace);
	Ini.GetFloat(sec, "ScreenTraceThickness", p.ScreenTraceThickness);
	Ini.GetFloat(sec, "TemporalAlpha", p.TemporalAlpha);
	Ini.GetFloat(sec, "ScreenTemporalAlpha", p.ScreenTemporalAlpha);
	Ini.GetBool(sec, "bProbeJitter", p.bProbeJitter);
	Ini.GetFloat(sec, "SkySampleMip", p.SkySampleMip);

	// Short Range AO
	Ini.GetBool(sec, "bShortRangeAO", p.bShortRangeAO);
	Ini.GetFloat(sec, "ShortRangeAOMaxDistance", p.ShortRangeAOMaxDistance);
	Ini.GetInt(sec, "ShortRangeAORays", p.ShortRangeAORays);
	Ini.GetFloat(sec, "ShortRangeAOIntensity", p.ShortRangeAOIntensity);
	Ini.GetFloat(sec, "ShortRangeAOThickness", p.ShortRangeAOThickness);
	Ini.GetBool(sec, "bShortRangeAOBentNormal", p.bShortRangeAOBentNormal);

	// Reflections
	Ini.GetBool(sec, "bReflections", p.bReflections);
	Ini.GetFloat(sec, "ReflectionMaxRoughness", p.ReflectionMaxRoughness);
	Ini.GetFloat(sec, "ReflectionFadeStart", p.ReflectionFadeStart);
	Ini.GetFloat(sec, "ReflectionIntensity", p.ReflectionIntensity);

	// Radiance Cache / Translucency GI
	Ini.GetBool(sec, "bRadianceCache", p.bRadianceCache);
	Ini.GetBool(sec, "bTranslucencyGI", p.bTranslucencyGI);
	Ini.GetFloat(sec, "TranslucencyGIIntensity", p.TranslucencyGIIntensity);
	Ini.GetFloat(sec, "RadianceCacheSpacing", p.RadianceCacheSpacing);
	Ini.GetInt(sec, "RadianceCacheProbesPerFrame", p.RadianceCacheProbesPerFrame);

	// HWRT (DXR)
	Ini.GetBool(sec, "bUseHardwareRayTracing", p.bUseHardwareRayTracing);

	// ---- 手編集 / 旧 INI に対するクランプ (ImGui スライダーのレンジと同値) ----
	// 範囲外の値はシェーダ側で発散や無限ループの原因になり得るので、
	// UI で設定可能な範囲に丸めてから適用する。
	auto clampInt = [](int& v, int lo, int hi) { v = v < lo ? lo : (v > hi ? hi : v); };
	auto clampFloat = [](float& v, float lo, float hi) { v = v < lo ? lo : (v > hi ? hi : v); };

	clampInt(p.GatherMode, 0, 2);
	clampInt(p.NumScreenCones, 1, 8);
	clampFloat(p.GIIntensity, 0.0f, 4.0f);
	clampFloat(p.EmissiveBoost, 0.0f, 8.0f);
	clampFloat(p.MaxTraceDistance, 1.0f, 100.0f);
	clampFloat(p.SurfaceBias, 0.0f, 0.3f);
	clampFloat(p.SkyOcclusionStrength, 0.0f, 1.0f);
	clampInt(p.NumRadiosityRays, 1, 16);
	clampInt(p.RadiosityCardsPerFrame, 1, (int)MAX_LUMEN_CARDS);
	clampFloat(p.RadiosityTemporalAlpha, 0.02f, 1.0f);
	clampInt(p.CaptureBudgetPerFrame, 1, 64);
	clampFloat(p.GlobalSDFExtent0, 4.0f, 50.0f);
	clampFloat(p.DetailTraceDistance, 0.5f, 10.0f);
	clampFloat(p.ScreenTraceThickness, 0.05f, 1.0f);
	clampFloat(p.TemporalAlpha, 0.02f, 1.0f);
	clampFloat(p.ScreenTemporalAlpha, 0.02f, 1.0f);
	clampFloat(p.SkySampleMip, 0.0f, 4.0f);
	clampFloat(p.ShortRangeAOMaxDistance, 0.05f, 2.0f);
	clampInt(p.ShortRangeAORays, 1, 8);
	clampFloat(p.ShortRangeAOIntensity, 0.0f, 1.0f);
	clampFloat(p.ShortRangeAOThickness, 0.02f, 0.5f);
	clampFloat(p.ReflectionMaxRoughness, 0.05f, 1.0f);
	clampFloat(p.ReflectionFadeStart, 0.0f, 1.0f);
	clampFloat(p.ReflectionIntensity, 0.0f, 2.0f);
	clampFloat(p.TranslucencyGIIntensity, 0.0f, 4.0f);
	clampFloat(p.RadianceCacheSpacing, 0.25f, 4.0f);
	clampInt(p.RadianceCacheProbesPerFrame, 16, 1024);
}

// ------------------------------------------------------------
//  Volumetric Fog Params <-> [VolumetricFog] セクション
//  Volumetric Fog のレンダラ設定 (フォグコンポーネントの
//  プロパティは [Actor.N] 側)。キー名はフィールド名と一致させる。
// ------------------------------------------------------------
void SettingsManager::WriteVolumetricFog(ConfigFile& Ini, const FVolumetricFog::Params& p)
{
	const std::string sec = "VolumetricFog";

	Ini.SetBool(sec, "bTemporalReprojection", p.bTemporalReprojection);
	Ini.SetBool(sec, "bJitter", p.bJitter);
	Ini.SetFloat(sec, "HistoryWeight", p.HistoryWeight);
	Ini.SetFloat(sec, "InverseSquaredLightDistanceBiasScale", p.InverseSquaredLightDistanceBiasScale);
}

void SettingsManager::ReadVolumetricFog(const ConfigFile& Ini, FVolumetricFog::Params& p)
{
	const std::string sec = "VolumetricFog";

	Ini.GetBool(sec, "bTemporalReprojection", p.bTemporalReprojection);
	Ini.GetBool(sec, "bJitter", p.bJitter);
	Ini.GetFloat(sec, "HistoryWeight", p.HistoryWeight);
	Ini.GetFloat(sec, "InverseSquaredLightDistanceBiasScale", p.InverseSquaredLightDistanceBiasScale);

	// ---- 手編集 / 旧 INI に対するクランプ (ImGui スライダーのレンジと同値) ----
	auto clampFloat = [](float& v, float lo, float hi) { v = v < lo ? lo : (v > hi ? hi : v); };
	clampFloat(p.HistoryWeight, 0.0f, 0.99f);
	clampFloat(p.InverseSquaredLightDistanceBiasScale, 0.0f, 10.0f);
}

// ------------------------------------------------------------
//  ImGui レイアウト <-> [ImGui] セクション
//  ウィンドウ位置 / サイズは ImGui 本体の imgui.ini が担当するので、
//  ここではメニューバー / 各ウィンドウの表示フラグ / スプリッタ比率のみ。
// ------------------------------------------------------------
void SettingsManager::WriteImGuiLayout(ConfigFile& Ini, const ImGuiManager::FLayoutSettings& l)
{
	const std::string sec = "ImGui";

	Ini.SetBool(sec, "bShowMainMenuBar", l.bShowMainMenuBar);
	Ini.SetBool(sec, "bShowOutliner", l.bShowOutliner);
	Ini.SetBool(sec, "bShowGBuffer", l.bShowGBuffer);
	Ini.SetBool(sec, "bShowLightGrid", l.bShowLightGrid);
	Ini.SetBool(sec, "bShowLumen", l.bShowLumen);
	Ini.SetBool(sec, "bShowAntiAliasing", l.bShowAntiAliasing);
	Ini.SetBool(sec, "bShowCulling", l.bShowCulling);
	Ini.SetBool(sec, "bShowContentDrawer", l.bShowContentDrawer);
	Ini.SetFloat(sec, "OutlinerSplitRatio", l.OutlinerSplitRatio);
}

void SettingsManager::ReadImGuiLayout(const ConfigFile& Ini, ImGuiManager::FLayoutSettings& l)
{
	const std::string sec = "ImGui";

	Ini.GetBool(sec, "bShowMainMenuBar", l.bShowMainMenuBar);
	Ini.GetBool(sec, "bShowOutliner", l.bShowOutliner);
	Ini.GetBool(sec, "bShowGBuffer", l.bShowGBuffer);
	Ini.GetBool(sec, "bShowLightGrid", l.bShowLightGrid);
	Ini.GetBool(sec, "bShowLumen", l.bShowLumen);
	Ini.GetBool(sec, "bShowAntiAliasing", l.bShowAntiAliasing);
	Ini.GetBool(sec, "bShowCulling", l.bShowCulling);
	Ini.GetBool(sec, "bShowContentDrawer", l.bShowContentDrawer);
	Ini.GetFloat(sec, "OutlinerSplitRatio", l.OutlinerSplitRatio);

	// スプリッタ比率は (0, 1) の開区間に収める (0 / 1 だと片側のペインが潰れる)。
	// 範囲外なら OutlinerWindow 側のクランプが効く前提でも、手編集の
	// NaN / 負値を弾くためにここで既定値へ戻す。
	if (!(l.OutlinerSplitRatio > 0.05f && l.OutlinerSplitRatio < 0.95f))
	{
		l.OutlinerSplitRatio = ImGuiManager::FLayoutSettings{}.OutlinerSplitRatio;
	}
}


// ------------------------------------------------------------
//  ビューポート操作設定 <-> [EditorViewport] セクション
// ------------------------------------------------------------
void SettingsManager::WriteEditorViewport(ConfigFile& Ini, const ACameraActor::FLevelEditorViewportSettings& v)
{
	const std::string sec = "EditorViewport";

	Ini.SetInt(sec, "CameraSpeed", v.CameraSpeed);
	Ini.SetFloat(sec, "CameraSpeedScalar", v.CameraSpeedScalar);
	Ini.SetInt(sec, "MouseScrollCameraSpeed", v.MouseScrollCameraSpeed);
	Ini.SetFloat(sec, "MouseSensitivity", v.MouseSensitivity);
	Ini.SetBool(sec, "bInvertMouseLookYAxis", v.bInvertMouseLookYAxis);
	Ini.SetFloat(sec, "PanSensitivity", v.PanSensitivity);
	Ini.SetBool(sec, "bSmoothMouseLook", v.bSmoothMouseLook);
	Ini.SetFloat(sec, "MouseLookSmoothingRate", v.MouseLookSmoothingRate);
	Ini.SetBool(sec, "bSmoothPanAndDolly", v.bSmoothPanAndDolly);
	Ini.SetFloat(sec, "PanDollySmoothingRate", v.PanDollySmoothingRate);
}

void SettingsManager::ReadEditorViewport(const ConfigFile& Ini, ACameraActor::FLevelEditorViewportSettings& v)
{
	const std::string sec = "EditorViewport";

	Ini.GetInt(sec, "CameraSpeed", v.CameraSpeed);
	Ini.GetFloat(sec, "CameraSpeedScalar", v.CameraSpeedScalar);
	Ini.GetInt(sec, "MouseScrollCameraSpeed", v.MouseScrollCameraSpeed);
	Ini.GetFloat(sec, "MouseSensitivity", v.MouseSensitivity);
	Ini.GetBool(sec, "bInvertMouseLookYAxis", v.bInvertMouseLookYAxis);
	Ini.GetFloat(sec, "PanSensitivity", v.PanSensitivity);
	Ini.GetBool(sec, "bSmoothMouseLook", v.bSmoothMouseLook);
	Ini.GetFloat(sec, "MouseLookSmoothingRate", v.MouseLookSmoothingRate);
	Ini.GetBool(sec, "bSmoothPanAndDolly", v.bSmoothPanAndDolly);
	Ini.GetFloat(sec, "PanDollySmoothingRate", v.PanDollySmoothingRate);

	// ---- 手編集 / 旧 INI に対するクランプ (ImGui スライダーのレンジと同値) ----
	// NaN は比較が常に偽で std::clamp を素通りするので既定値へ戻す。
	const ACameraActor::FLevelEditorViewportSettings def{};
	auto clampFloat = [](float& value, float lo, float hi, float fallback)
		{
			value = (value == value) ? std::clamp(value, lo, hi) : fallback;
		};

	v.CameraSpeed = std::clamp(v.CameraSpeed, 1, ACameraActor::MaxCameraSpeeds);
	clampFloat(v.CameraSpeedScalar, 0.1f, 10.0f, def.CameraSpeedScalar);
	v.MouseScrollCameraSpeed = std::clamp(v.MouseScrollCameraSpeed, 1, ACameraActor::MaxMouseScrollCameraSpeed);
	clampFloat(v.MouseSensitivity, 0.02f, 0.5f, def.MouseSensitivity);
	clampFloat(v.PanSensitivity, 0.001f, 0.05f, def.PanSensitivity);
	clampFloat(v.MouseLookSmoothingRate, 5.0f, 60.0f, def.MouseLookSmoothingRate);
	clampFloat(v.PanDollySmoothingRate, 5.0f, 40.0f, def.PanDollySmoothingRate);
}

// ------------------------------------------------------------
//  Anti-Aliasing / Screen Percentage <-> [AntiAliasing] セクション
//  キー名は FAntiAliasingParams のフィールド名と一致させる
//  (INI を手編集するときに AntiAliasingSettings.h を見れば分かるように)。
// ------------------------------------------------------------
void SettingsManager::WriteAntiAliasing(ConfigFile& Ini, const FAntiAliasingParams& p)
{
	const std::string sec = "AntiAliasing";

	Ini.SetInt(sec, "AntiAliasingMethod", p.AntiAliasingMethod);
	Ini.SetFloat(sec, "ScreenPercentage", p.ScreenPercentage);
	Ini.SetBool(sec, "bTemporalAAUpsampling", p.bTemporalAAUpsampling);
	Ini.SetInt(sec, "TemporalAAQuality", p.TemporalAAQuality);
	Ini.SetInt(sec, "TemporalAASamples", p.TemporalAASamples);
	Ini.SetFloat(sec, "TemporalAACurrentFrameWeight", p.TemporalAACurrentFrameWeight);
	Ini.SetFloat(sec, "TemporalAAFilterSize", p.TemporalAAFilterSize);
	Ini.SetBool(sec, "bTemporalAACatmullRom", p.bTemporalAACatmullRom);
	Ini.SetBool(sec, "bTemporalAAUpsampleFiltered", p.bTemporalAAUpsampleFiltered);
	Ini.SetFloat(sec, "TemporalAAHistoryScreenPercentage", p.TemporalAAHistoryScreenPercentage);
	Ini.SetBool(sec, "bTemporalAAR11G11B10History", p.bTemporalAAR11G11B10History);
	Ini.SetBool(sec, "bTemporalAAAllowDownsampling", p.bTemporalAAAllowDownsampling);
	Ini.SetInt(sec, "UpscaleQuality", p.UpscaleQuality);
	Ini.SetFloat(sec, "UpscaleSoftness", p.UpscaleSoftness);
	Ini.SetInt(sec, "TonemapperMergeWithUpscaleMode", p.TonemapperMergeWithUpscaleMode);
	Ini.SetFloat(sec, "TonemapperMergeWithUpscaleThreshold", p.TonemapperMergeWithUpscaleThreshold);
	Ini.SetFloat(sec, "TonemapperSharpen", p.TonemapperSharpen);
	Ini.SetFloat(sec, "ViewTextureMipBiasOffset", p.ViewTextureMipBiasOffset);
	Ini.SetFloat(sec, "ViewTextureMipBiasMin", p.ViewTextureMipBiasMin);
	Ini.SetFloat(sec, "CameraRotationThreshold", p.CameraRotationThreshold);
	Ini.SetFloat(sec, "CameraTranslationThreshold", p.CameraTranslationThreshold);
}

void SettingsManager::ReadAntiAliasing(const ConfigFile& Ini, FAntiAliasingParams& p)
{
	const std::string sec = "AntiAliasing";

	Ini.GetInt(sec, "AntiAliasingMethod", p.AntiAliasingMethod);
	Ini.GetFloat(sec, "ScreenPercentage", p.ScreenPercentage);
	Ini.GetBool(sec, "bTemporalAAUpsampling", p.bTemporalAAUpsampling);
	Ini.GetInt(sec, "TemporalAAQuality", p.TemporalAAQuality);
	Ini.GetInt(sec, "TemporalAASamples", p.TemporalAASamples);
	Ini.GetFloat(sec, "TemporalAACurrentFrameWeight", p.TemporalAACurrentFrameWeight);
	Ini.GetFloat(sec, "TemporalAAFilterSize", p.TemporalAAFilterSize);
	Ini.GetBool(sec, "bTemporalAACatmullRom", p.bTemporalAACatmullRom);
	Ini.GetBool(sec, "bTemporalAAUpsampleFiltered", p.bTemporalAAUpsampleFiltered);
	Ini.GetFloat(sec, "TemporalAAHistoryScreenPercentage", p.TemporalAAHistoryScreenPercentage);
	Ini.GetBool(sec, "bTemporalAAR11G11B10History", p.bTemporalAAR11G11B10History);
	Ini.GetBool(sec, "bTemporalAAAllowDownsampling", p.bTemporalAAAllowDownsampling);
	Ini.GetInt(sec, "UpscaleQuality", p.UpscaleQuality);
	Ini.GetFloat(sec, "UpscaleSoftness", p.UpscaleSoftness);
	Ini.GetInt(sec, "TonemapperMergeWithUpscaleMode", p.TonemapperMergeWithUpscaleMode);
	Ini.GetFloat(sec, "TonemapperMergeWithUpscaleThreshold", p.TonemapperMergeWithUpscaleThreshold);
	Ini.GetFloat(sec, "TonemapperSharpen", p.TonemapperSharpen);
	Ini.GetFloat(sec, "ViewTextureMipBiasOffset", p.ViewTextureMipBiasOffset);
	Ini.GetFloat(sec, "ViewTextureMipBiasMin", p.ViewTextureMipBiasMin);
	Ini.GetFloat(sec, "CameraRotationThreshold", p.CameraRotationThreshold);
	Ini.GetFloat(sec, "CameraTranslationThreshold", p.CameraTranslationThreshold);

	// ---- 手編集 / 旧 INI に対する検証 (§7.1: ImGui スライダーの範囲と同値) ----
	// AntiAliasingMethod: 1 -> 0, 3 -> 0, 4 -> 2, {0, 2} 以外 -> 2。
	// float の NaN (例: ScreenPercentage=nan) は既定値へ戻す
	SanitizeAntiAliasingParams(p);
}
