#include "Main.h"
#include "TemporalAATestDriver.h"

#include "RenderManager.h"
#include "SceneRenderer.h"
#include "ScreenshotCapture.h"
#include "World.h"
#include "Camera.h"
#include "StaticMeshActor.h"
#include "Tree.h"
#include "SkeletalMeshActor.h"
#include "Manny.h"
#include "SkeletalMeshImporter.h"
#include "ProceduralSkeletalMesh.h"
#include "AssetManager.h"
#include "FBXModel.h"
#include "DistanceFieldAtlas.h"
#include "PostProcessVolume.h"
#include "SettingsManager.h"
#include "AutoExposure.h"
#include "Material.h"
#include "Time.h"
#include "AntiAliasingSettings.h"
#include "ScreenPercentage.h"

#include "ImGUI/imgui.h"

#include <filesystem>
#include <cwchar>
#include <cerrno>
#include <climits>
#include <cmath>

// ============================================================
//  FTemporalAATestDriver : -taatest シナリオドライバ
// ============================================================

namespace
{
	// resize シナリオ (§9.3): { 開始フレーム, ScreenPercentage }。フレーム 1 から順に適用する
	struct FResizeStep { int Frame; float ScreenPercentage; };
	const FResizeStep kResizeSchedule[] =
	{
		{   1, 100.0f },
		{  30,  50.0f },
		{  60,  71.0f },
		{  90, 150.0f },
		{ 120, 200.0f },
		{ 150, 100.0f },
	};

	// ---- FAntiAliasingParams の上書きキー (§9.3) ----
	struct FIntOverrideKey   { const wchar_t* Key; int   FAntiAliasingParams::* Field; };
	struct FFloatOverrideKey { const wchar_t* Key; float FAntiAliasingParams::* Field; };
	struct FBoolOverrideKey  { const wchar_t* Key; bool  FAntiAliasingParams::* Field; };

	const FIntOverrideKey kIntOverrideKeys[] =
	{
		{ L"-aa",       &FAntiAliasingParams::AntiAliasingMethod },
		{ L"-taaq",     &FAntiAliasingParams::TemporalAAQuality },
		{ L"-samples",  &FAntiAliasingParams::TemporalAASamples },				// -forcejitter のジッタ列にも効く
		{ L"-upscaleq", &FAntiAliasingParams::UpscaleQuality },
		{ L"-merge",    &FAntiAliasingParams::TonemapperMergeWithUpscaleMode },
	};
	const FFloatOverrideKey kFloatOverrideKeys[] =
	{
		{ L"-sp",        &FAntiAliasingParams::ScreenPercentage },
		{ L"-cfw",       &FAntiAliasingParams::TemporalAACurrentFrameWeight },
		{ L"-hsp",       &FAntiAliasingParams::TemporalAAHistoryScreenPercentage },
		{ L"-mipoffset", &FAntiAliasingParams::ViewTextureMipBiasOffset },
		{ L"-mipmin",    &FAntiAliasingParams::ViewTextureMipBiasMin },
	};
	const FBoolOverrideKey kBoolOverrideKeys[] =
	{
		{ L"-upsampling", &FAntiAliasingParams::bTemporalAAUpsampling },
		{ L"-catmullrom", &FAntiAliasingParams::bTemporalAACatmullRom },
		{ L"-r11",        &FAntiAliasingParams::bTemporalAAR11G11B10History },
		{ L"-allowdown",  &FAntiAliasingParams::bTemporalAAAllowDownsampling },
	};

	// 空白区切り。ダブルクォートで囲んだ部分は空白を含められる (クォート自体は除去)
	std::vector<std::wstring> TokenizeCommandLine(const wchar_t* CmdLine)
	{
		std::vector<std::wstring> tokens;
		if (CmdLine == nullptr)
			return tokens;

		std::wstring current;
		bool bInQuote = false;
		bool bHasToken = false;
		for (const wchar_t* p = CmdLine; *p; ++p)
		{
			const wchar_t c = *p;
			if (c == L'"')
			{
				bInQuote = !bInQuote;
				bHasToken = true;
				continue;
			}
			if (!bInQuote && (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'))
			{
				if (bHasToken)
				{
					tokens.push_back(current);
					current.clear();
					bHasToken = false;
				}
				continue;
			}
			current += c;
			bHasToken = true;
		}
		if (bHasToken)
			tokens.push_back(current);
		return tokens;
	}

	// パス / メッセージ用 (std::filesystem の狭い文字列と同じ ANSI コードページ)
	std::string ToNarrow(const std::wstring& Wide)
	{
		if (Wide.empty())
			return std::string();
		const int size = WideCharToMultiByte(CP_ACP, 0, Wide.c_str(), (int)Wide.size(), nullptr, 0, nullptr, nullptr);
		std::string out((size_t)(size > 0 ? size : 0), '\0');
		if (size > 0)
			WideCharToMultiByte(CP_ACP, 0, Wide.c_str(), (int)Wide.size(), out.data(), size, nullptr, nullptr);
		return out;
	}

	bool ParseInt(const std::wstring& Text, int& Out)
	{
		if (Text.empty())
			return false;
		wchar_t* end = nullptr;
		errno = 0;
		const long v = wcstol(Text.c_str(), &end, 10);
		if (end == Text.c_str() || *end != L'\0' || errno != 0 || v < INT_MIN || v > INT_MAX)
			return false;
		Out = (int)v;
		return true;
	}

	bool ParseFloat(const std::wstring& Text, float& Out)
	{
		if (Text.empty())
			return false;
		wchar_t* end = nullptr;
		errno = 0;
		const float v = wcstof(Text.c_str(), &end);
		if (end == Text.c_str() || *end != L'\0' || errno != 0 || !std::isfinite(v))
			return false;
		Out = v;
		return true;
	}

	bool ParseBool01(const std::wstring& Text, bool& Out)
	{
		if (Text == L"0") { Out = false; return true; }
		if (Text == L"1") { Out = true;  return true; }
		return false;
	}

	template <class T>
	T* FindActorByIndex(UWorld& World, int Index)
	{
		const auto& actors = World.GetActors();
		if (Index < 0 || Index >= (int)actors.size())
			return nullptr;
		return dynamic_cast<T*>(actors[(size_t)Index].get());
	}
}


bool FTemporalAATestDriver::IsTestCommandLine(const wchar_t* CmdLine)
{
	for (const std::wstring& token : TokenizeCommandLine(CmdLine))
	{
		if (token.substr(0, token.find(L'=')) == L"-taatest")
			return true;
	}
	return false;
}


FTemporalAATestDriver::FTemporalAATestDriver(const wchar_t* CmdLine)
{
	ParseCommandLine(CmdLine);
}

FTemporalAATestDriver::~FTemporalAATestDriver()
{
	if (m_Log)
	{
		fclose(m_Log);
		m_Log = nullptr;
	}
}


int FTemporalAATestDriver::GetExitCode() const
{
	// 最終フレーム前に閉じられた (WM_QUIT) テストはキャプチャ未完了として失敗扱い
	if (m_bActive && !m_bFinished && m_ExitCode == ExitSuccess)
		return ExitCaptureWriteFailed;
	return m_ExitCode;
}


void FTemporalAATestDriver::Message(const std::string& Text)
{
	const std::string line = "[TAA Test] " + Text + "\n";
	OutputDebugStringA(line.c_str());

	if (m_Log)
	{
		fprintf(m_Log, "# %s\n", Text.c_str());
		fflush(m_Log);
	}
	else
	{
		m_PendingMessages.push_back(Text);
	}
}

void FTemporalAATestDriver::CommandLineError(const std::string& Text)
{
	m_bCommandLineError = true;
	Message("command line error: " + Text);
}

void FTemporalAATestDriver::SetFailure(int ExitCode)
{
	// 最初に確定した失敗コードを優先する
	if (m_ExitCode == ExitSuccess)
		m_ExitCode = ExitCode;
}

void FTemporalAATestDriver::RequestExit(int ExitCode)
{
	SetFailure(ExitCode);
	m_bExitRequested = true;
}


// ------------------------------------------------------------
//  FAntiAliasingParams の上書きキー (-aa / -sp / ...)
//  値を検証して m_AAOverrides に積む (適用は OnBegin: INI 適用の後)。
//  範囲外の値は OnBegin で SanitizeAntiAliasingParams が §7.1 の範囲へ丸める
// ------------------------------------------------------------
bool FTemporalAATestDriver::ParseAntiAliasingOverride(const std::wstring& Key, const std::wstring& Value)
{
	const std::string keyA = ToNarrow(Key);
	const std::string text = keyA + "=" + ToNarrow(Value);

	for (const FIntOverrideKey& k : kIntOverrideKeys)
	{
		if (Key != k.Key)
			continue;
		int v = 0;
		if (!ParseInt(Value, v))
		{
			CommandLineError(keyA + " needs an integer");
			return true;
		}
		int FAntiAliasingParams::* field = k.Field;
		m_AAOverrides.push_back([field, v](FAntiAliasingParams& p) { p.*field = v; });
		Message(text + " (not saved)");
		return true;
	}
	for (const FFloatOverrideKey& k : kFloatOverrideKeys)
	{
		if (Key != k.Key)
			continue;
		float v = 0.0f;
		if (!ParseFloat(Value, v))
		{
			CommandLineError(keyA + " needs a finite number");
			return true;
		}
		float FAntiAliasingParams::* field = k.Field;
		m_AAOverrides.push_back([field, v](FAntiAliasingParams& p) { p.*field = v; });
		Message(text + " (not saved)");
		return true;
	}
	for (const FBoolOverrideKey& k : kBoolOverrideKeys)
	{
		if (Key != k.Key)
			continue;
		bool v = false;
		if (!ParseBool01(Value, v))
		{
			CommandLineError(keyA + " needs 0 or 1");
			return true;
		}
		bool FAntiAliasingParams::* field = k.Field;
		m_AAOverrides.push_back([field, v](FAntiAliasingParams& p) { p.*field = v; });
		Message(text + " (not saved)");
		return true;
	}
	return false;
}


// ------------------------------------------------------------
//  FTemporalAADebugSettings の上書きキー (-forcejitter / -nojitter / -overrideindex / -debugvis /
//  -visscale / -ftwmode)。値を検証して m_DebugOverrides に積む (適用は OnBegin)。非永続の設定なので保存とは無関係
// ------------------------------------------------------------
bool FTemporalAATestDriver::ParseDebugOverride(const std::wstring& Key, const std::wstring& Value)
{
	const std::string keyA = ToNarrow(Key);
	const std::string text = keyA + "=" + ToNarrow(Value);

	if (Key == L"-forcejitter" || Key == L"-nojitter")
	{
		bool v = false;
		if (!ParseBool01(Value, v))
		{
			CommandLineError(keyA + " needs 0 or 1");
			return true;
		}
		if (Key == L"-forcejitter")
			m_DebugOverrides.push_back([v](FTemporalAADebugSettings& d) { d.bForceJitterWithoutTAA = v; });	// TAA 無効でもジッタ (比較用)
		else
			m_DebugOverrides.push_back([v](FTemporalAADebugSettings& d) { d.bDisableJitter = v; });		// ジッタ 0 (比較用)
		Message(text + " (debug, not saved)");
		return true;
	}
	if (Key == L"-overrideindex")
	{
		// OverrideTemporalIndex: -1 = 無効, >= 0 でジッタ添字を固定 (N で剰余)
		int v = 0;
		if (!ParseInt(Value, v) || v < -1)
		{
			CommandLineError(keyA + " needs an integer >= -1");
			return true;
		}
		m_DebugOverrides.push_back([v](FTemporalAADebugSettings& d) { d.OverrideTemporalIndex = v; });
		Message(text + " (debug, not saved)");
		return true;
	}
	if (Key == L"-debugvis")
	{
		// ETemporalAADebugView (0 = Off .. 13)
		int v = 0;
		if (!ParseInt(Value, v) || v < 0 || v >= (int)ETemporalAADebugView::Count)
		{
			CommandLineError(keyA + " needs an integer in [0, " + std::to_string((int)ETemporalAADebugView::Count - 1) + "]");
			return true;
		}
		const ETemporalAADebugView view = (ETemporalAADebugView)v;
		m_DebugOverrides.push_back([view](FTemporalAADebugSettings& d) { d.DebugView = view; });
		Message(text + " (debug, not saved)");
		return true;
	}
	if (Key == L"-visscale")
	{
		// VisualizeScale: ImGui スライダーと同じ [0.1, 64] へ丸める
		float v = 0.0f;
		if (!ParseFloat(Value, v))
		{
			CommandLineError(keyA + " needs a finite number");
			return true;
		}
		v = std::clamp(v, AntiAliasingRanges::kVisualizeScaleMin, AntiAliasingRanges::kVisualizeScaleMax);
		m_DebugOverrides.push_back([v](FTemporalAADebugSettings& d) { d.VisualizeScale = v; });
		Message(text + " (debug, not saved)");
		return true;
	}
	if (Key == L"-ftwmode")
	{
		// FilteredTemporalWeight の定義 (MainUpsampling / MainSuperSampling のみ効く。ImGui "Sum / Nearest / One")
		int v = 0;
		if (!ParseInt(Value, v) || v < AntiAliasingRanges::kFilteredTemporalWeightModeMin || v > AntiAliasingRanges::kFilteredTemporalWeightModeMax)
		{
			CommandLineError(keyA + " needs 0, 1 or 2");
			return true;
		}
		m_DebugOverrides.push_back([v](FTemporalAADebugSettings& d) { d.FilteredTemporalWeightMode = v; });
		Message(text + " (debug, not saved)");
		return true;
	}
	return false;
}


// ------------------------------------------------------------
//  コマンドライン解析 (GameManager のコンストラクタ)
// ------------------------------------------------------------
void FTemporalAATestDriver::ParseCommandLine(const wchar_t* CmdLine)
{
	bool bCaptureGiven = false;
	bool bReallocPeriodGiven = false;
	bool bResponsiveGiven = false;
	std::vector<std::string> testOnlyKeys;	// -taatest 無しでは無視するキー

	for (const std::wstring& token : TokenizeCommandLine(CmdLine))
	{
		const size_t eq = token.find(L'=');
		const std::wstring key = token.substr(0, eq);
		const std::wstring value = (eq == std::wstring::npos) ? std::wstring() : token.substr(eq + 1);
		const bool bHasValue = (eq != std::wstring::npos);
		const std::string keyA = ToNarrow(key);

		if (key == L"-taatest")
		{
			// シナリオ名が不正でもテストモードには入る (ログにエラーを書いて終了コード 2 で終わる。
			// 対話モードで起動したまま終わらない事態を避ける)
			m_bActive = true;
			m_ScenarioName = ToNarrow(value);
			if (m_ScenarioName == "static")         m_Scenario = EScenario::Static;
			else if (m_ScenarioName == "pan")       m_Scenario = EScenario::Pan;
			else if (m_ScenarioName == "rotate")    m_Scenario = EScenario::Rotate;
			else if (m_ScenarioName == "cut")       m_Scenario = EScenario::Cut;
			else if (m_ScenarioName == "largemove") m_Scenario = EScenario::LargeMove;
			else if (m_ScenarioName == "realloc")   m_Scenario = EScenario::Realloc;
			else if (m_ScenarioName == "resize")    m_Scenario = EScenario::Resize;
			else if (m_ScenarioName == "moveobj")   m_Scenario = EScenario::MoveObj;
			else if (m_ScenarioName == "sky")       m_Scenario = EScenario::Sky;
			else if (m_ScenarioName == "aatoggle")  m_Scenario = EScenario::AAToggle;
			else if (m_ScenarioName == "translucent") m_Scenario = EScenario::Translucent;
			else if (m_ScenarioName == "qswitch")   m_Scenario = EScenario::QSwitch;
			else if (m_ScenarioName == "tree")      m_Scenario = EScenario::Tree;
			else if (m_ScenarioName == "skeletal")  m_Scenario = EScenario::Skeletal;
			else if (m_ScenarioName == "manny")     m_Scenario = EScenario::Manny;
			else
			{
				CommandLineError("unknown scenario '" + m_ScenarioName + "'");
				continue;
			}
		}
		else if (key == L"-taaframes")
		{
			int n = 0;
			if (!ParseInt(value, n) || n < 1)
				CommandLineError("-taaframes needs an integer >= 1");
			else
				m_NumFrames = n;
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-taacapture")
		{
			bCaptureGiven = true;
			size_t begin = 0;
			while (begin <= value.size())
			{
				const size_t comma = value.find(L',', begin);
				const std::wstring item = value.substr(begin, (comma == std::wstring::npos) ? std::wstring::npos : comma - begin);
				int f = 0;
				if (!ParseInt(item, f) || f < 1)
				{
					CommandLineError("-taacapture needs a comma separated list of frames >= 1");
					break;
				}
				m_CaptureFrames.push_back(f);
				if (comma == std::wstring::npos)
					break;
				begin = comma + 1;
			}
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-taaout")
		{
			if (value.empty())
				CommandLineError("-taaout needs a folder");
			else
				m_OutDir = value;
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-reallocperiod")
		{
			// realloc シナリオ: 強制再確保 (bRequestReallocate) の間隔 [フレーム]
			int n = 0;
			if (!ParseInt(value, n) || n < 1)
				CommandLineError("-reallocperiod needs an integer >= 1");
			else
			{
				m_ReallocPeriod = n;
				bReallocPeriodGiven = true;
			}
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-responsive")
		{
			// translucent シナリオ: 猫のスロット 0 の bEnableResponsiveAA (UMaterial::bEnableResponsiveAA)
			if (!ParseBool01(value, m_bResponsive))
				CommandLineError("-responsive needs 0 or 1");
			else
				bResponsiveGiven = true;
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-fixeddt")
		{
			float dt = 0.0f;
			if (!ParseFloat(value, dt) || dt <= 0.0f || dt > 1.0f)
				CommandLineError("-fixeddt needs seconds in (0, 1]");
			else
				m_FixedDeltaTime = dt;
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-grain")
		{
			if (!ParseBool01(value, m_bGrain))
				CommandLineError("-grain needs 0 or 1");
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-dof")
		{
			bool b = false;
			if (!ParseBool01(value, b))
				CommandLineError("-dof needs 0 or 1");
			else
				m_DOFOverride = b ? 1 : 0;
			testOnlyKeys.push_back(keyA);
		}
		else if (key == L"-taaselftest")
		{
			// 値は取らない。対話起動 (-taatest 無し) でも有効 (結果はデバッグ出力のみ)
			if (bHasValue)
				CommandLineError("-taaselftest takes no value");
			else
				m_bSelfTest = true;
		}
		else if (key == L"-level")
		{
			// 起動時 (または -levelframe のフレーム) に開くレベル。対話起動でも有効 (GameManager が読む)
			if (value.empty())
				CommandLineError("-level needs a level name or a .level path");
			else
				m_LevelOverride = ToNarrow(value);
		}
		else if (key == L"-savelevel")
		{
			// INI 適用後の状態を .level に書き出す (検証用)。対話起動でも有効
			if (value.empty())
				CommandLineError("-savelevel needs a path");
			else
				m_SaveLevelPath = ToNarrow(value);
		}
		else if (key == L"-levelframe")
		{
			int v = 0;
			if (!ParseInt(value, v) || v < 1)
				CommandLineError("-levelframe needs an integer >= 1");
			else
				m_LevelSwitchFrame = v;
		}
		else if (key == L"-destroyactor")
		{
			// フレーム -destroyframe の先頭でラベル一致のアクターを破棄する (検証用)。対話起動でも有効
			if (value.empty())
				CommandLineError("-destroyactor needs an actor label");
			else
				m_DestroyActorLabel = ToNarrow(value);
		}
		else if (key == L"-destroyframe")
		{
			int v = 0;
			if (!ParseInt(value, v) || v < 1)
				CommandLineError("-destroyframe needs an integer >= 1");
			else
				m_DestroyActorFrame = v;
		}
		else if (key == L"-exitframe")
		{
			int v = 0;
			if (!ParseInt(value, v) || v < 1)
				CommandLineError("-exitframe needs an integer >= 1");
			else
				m_ExitFrame = v;
		}
		else if (ParseAntiAliasingOverride(key, value))
		{
			// FAntiAliasingParams の上書き (保存しないため -taatest 時のみ有効)
			testOnlyKeys.push_back(keyA);
		}
		else if (ParseDebugOverride(key, value))
		{
			// FTemporalAADebugSettings の上書き (-taatest 時のみ有効)
			testOnlyKeys.push_back(keyA);
		}
		else
		{
			CommandLineError("unknown key '" + ToNarrow(token) + "'");
		}
	}

	// キャプチャフレーム: 昇順・重複なし。範囲外はコマンドライン不正
	std::sort(m_CaptureFrames.begin(), m_CaptureFrames.end());
	m_CaptureFrames.erase(std::unique(m_CaptureFrames.begin(), m_CaptureFrames.end()), m_CaptureFrames.end());
	if (!bCaptureGiven)
	{
		m_CaptureFrames.push_back(m_NumFrames);	// 既定 = 最終フレーム
	}
	else if (!m_CaptureFrames.empty() && m_CaptureFrames.back() > m_NumFrames)
	{
		CommandLineError("-taacapture frame " + std::to_string(m_CaptureFrames.back()) +
			" is beyond -taaframes=" + std::to_string(m_NumFrames));
	}

	// -reallocperiod は realloc シナリオ専用 (他のシナリオでは効かない旨を注記するだけ)
	if (m_bActive && bReallocPeriodGiven && m_Scenario != EScenario::Realloc)
	{
		Message("-reallocperiod: only used by the realloc scenario (ignored)");
	}
	// -responsive は translucent シナリオ専用
	if (m_bActive && bResponsiveGiven && m_Scenario != EScenario::Translucent)
	{
		Message("-responsive: only used by the translucent scenario (ignored)");
	}

	if (!m_bActive)
	{
		for (const std::string& k : testOnlyKeys)
			Message(k + ": ignored without -taatest");
		if (m_bCommandLineError)
			m_ExitCode = ExitBadCommandLine;	// 対話モードは起動を続け、終了コードだけ 2 にする
	}
}


// ------------------------------------------------------------
//  OnBegin: SettingsManager::Initialize (INI 適用) の後
// ------------------------------------------------------------
void FTemporalAATestDriver::OnBegin(UWorld& World, FSceneRenderer& Renderer, SettingsManager& Settings)
{
	// -taaselftest: フレーム 1 の BeginFrame 先頭で自己テスト (対話起動でも有効。結果はデバッグ出力)
	if (m_bSelfTest)
	{
		Renderer.GetTemporalAADebugSettings().bRequestSelfTest = true;
	}

	if (!m_bActive)
		return;

	// ---- INI を書き換えない ----
	Settings.SetSaveEnabled(false);				// EngineSettings.ini (終了時自動保存 / 保存ボタン)
	ImGui::GetIO().IniFilename = nullptr;		// imgui.ini (読み込みも保存もしない)

	// ---- 固定デルタタイム ----
	Time::SetFixedDeltaTime(m_FixedDeltaTime);

	// ---- 出力フォルダ + ログ ----
	{
		std::error_code ec;
		std::filesystem::create_directories(std::filesystem::path(m_OutDir), ec);

		const std::filesystem::path logPath = std::filesystem::path(m_OutDir) / L"taatest_log.txt";
		if (_wfopen_s(&m_Log, logPath.c_str(), L"w") != 0)
			m_Log = nullptr;

		if (m_Log == nullptr)
		{
			Message("cannot create " + ToNarrow(logPath.wstring()));
			RequestExit(ExitCaptureWriteFailed);
			return;
		}

		// コンストラクタで出たメッセージを先頭に書く
		for (const std::string& text : m_PendingMessages)
			fprintf(m_Log, "# %s\n", text.c_str());
		m_PendingMessages.clear();
		fflush(m_Log);
	}

	if (m_bCommandLineError)
	{
		RequestExit(ExitBadCommandLine);
		return;
	}

	// ---- カメラ (スポーン順 5 = ACameraActor。別のレベルなら最初の ACameraActor) ----
	m_Camera = FindActorByIndex<ACameraActor>(World, kCameraActorIndex);
	if (m_Camera == nullptr)
	{
		m_Camera = World.GetActorOfClass<ACameraActor>();
		if (m_Camera != nullptr)
			Message("actor #" + std::to_string(kCameraActorIndex) + " is not ACameraActor; using the first ACameraActor '" + m_Camera->GetActorLabel() + "'");
	}
	if (m_Camera == nullptr)
	{
		Message("no ACameraActor in the world");
		RequestExit(ExitBadCommandLine);
		return;
	}
	m_Camera->SetInputEnabled(false);			// マウス / ホイール / キーボードを無視
	m_Camera->ResetVelocity();					// INI 適用前後の慣性 / 未放出量を捨てる
	m_C0Location = m_Camera->GetActorLocation();	// C0 = INI 適用後の姿勢
	m_C0Rotation = m_Camera->GetActorRotation();

	// ---- AManny: キーボード入力を止める (テスト中に押されたキーで結果が変わらないように) ----
	{
		std::vector<AManny*> mannys;
		World.GetActorsOfClass<AManny>(mannys);
		for (AManny* manny : mannys)
		{
			manny->SetInputEnabled(false);
		}
	}

	// ---- manny: 最初に見つかった AManny の正面にカメラを置き、移動入力を注入する ----
	if (m_Scenario == EScenario::Manny)
	{
		std::vector<AManny*> mannys;
		World.GetActorsOfClass<AManny>(mannys);
		m_Manny = mannys.empty() ? nullptr : mannys[0];
		if (m_Manny == nullptr || m_Manny->GetMannyAnimInstance() == nullptr)
		{
			Message("manny scenario: no AManny with a UMannyAnimInstance in the world");
			RequestExit(ExitBadCommandLine);
			return;
		}

		USkeletalMeshComponent* component = m_Manny->GetSkeletalMeshComponent();
		const USkeleton* skeleton = component->GetSkeletalMesh()->GetSkeleton().get();

		// アニメーション FBX の内容レポート (スケルトンとの一致 / ルートボーンの移動)
		{
			std::vector<std::string> lines;
			FSkeletalMeshImporter::DescribeFile(AManny::MeshPath, skeleton, lines);
			FSkeletalMeshImporter::DescribeFile(AManny::IdleAnimationPath, skeleton, lines);
			FSkeletalMeshImporter::DescribeFile(AManny::RunAnimationPath, skeleton, lines);
			for (const std::string& line : lines) Message(line);
		}

		m_MannyBegin = m_Manny->GetActorLocation();
		const float scale = m_Manny->GetActorScale3D().x;
		const float height = 180.0f * scale;												// マネキンの身長 (cm x スケール)
		const float speed = m_Manny->GetRunRootMotionSpeed() * scale;						// [m/s]
		const float runSeconds = static_cast<float>(kMannyRunEndFrame - kMannyRunStartFrame + 1) * m_FixedDeltaTime;
		m_MannyExpectedTravel = speed * runSeconds;

		// 走る区間 (+X へ ExpectedTravel) の中央を、全身 + 区間が画角に入る距離から見る
		const float distance = (std::max)(height * 3.0f, m_MannyExpectedTravel * 1.1f);
		m_C0Location = { m_MannyBegin.x + m_MannyExpectedTravel * 0.5f, m_MannyBegin.y + height * 0.55f, m_MannyBegin.z - distance };
		m_C0Rotation = { 0.0f, 0.0f, 0.0f };
		m_Camera->SetActorLocation(m_C0Location);
		m_Camera->SetActorRotation(m_C0Rotation);
		m_Camera->ResetVelocity();
		m_Camera->GetCameraComponent()->NotifyCameraCut();

		m_Manny->SetMovementInputOverride(true, { 0.0f, 0.0f });

		const std::shared_ptr<UAnimSequenceBase>& idle = m_Manny->GetMannyAnimInstance()->GetIdleSequence();
		const std::shared_ptr<UAnimSequenceBase>& run = m_Manny->GetMannyAnimInstance()->GetRunSequence();
		char msg[512];
		sprintf_s(msg, "manny: actor '%s' at (%.2f, %.2f, %.2f) scale %.4f, %d bones, idle '%s' %.3f s, run '%s' %.3f s root motion %.1f cm/s = %.2f m/s, expected travel %.2f m in %.2f s, camera C0=(%.2f, %.2f, %.2f)",
			m_Manny->GetActorLabel().c_str(), m_MannyBegin.x, m_MannyBegin.y, m_MannyBegin.z, scale, component->GetNumBones(),
			idle ? idle->GetName().c_str() : "none", idle ? idle->GetPlayLength() : 0.0f,
			run ? run->GetName().c_str() : "none", run ? run->GetPlayLength() : 0.0f,
			m_Manny->GetRunRootMotionSpeed(), speed, m_MannyExpectedTravel, runSeconds,
			m_C0Location.x, m_C0Location.y, m_C0Location.z);
		Message(msg);

		if (m_NumFrames < kMannyRunEndFrame + kMannySettleFrames + 1)
		{
			Message("manny scenario needs -taaframes >= " + std::to_string(kMannyRunEndFrame + kMannySettleFrames + 1));
			RequestExit(ExitBadCommandLine);
			return;
		}
	}

	// ---- moveobj: 動かすアクター (スポーン順 8 = Table) と円運動の基準位置 (INI 適用後) ----
	if (m_Scenario == EScenario::MoveObj)
	{
		m_MovingActor = FindActorByIndex<AStaticMeshActor>(World, kTableActorIndex);
		assert(m_MovingActor != nullptr && "actor #8 must be AStaticMeshActor (Table)");
		if (m_MovingActor == nullptr)
		{
			Message("actor #" + std::to_string(kTableActorIndex) + " is not AStaticMeshActor");
			RequestExit(ExitBadCommandLine);
			return;
		}
		m_MovingActorBase = m_MovingActor->GetActorLocation();
	}

	// ---- skeletal: 最初に見つかった ASkeletalMeshActor の正面にカメラを置く (保存はされない) ----
	if (m_Scenario == EScenario::Skeletal)
	{
		std::vector<ASkeletalMeshActor*> actors;
		World.GetActorsOfClass<ASkeletalMeshActor>(actors);
		m_SkeletalActor = actors.empty() ? nullptr : actors[0];
		if (m_SkeletalActor == nullptr || m_SkeletalActor->GetSkeletalMeshComponent() == nullptr ||
			m_SkeletalActor->GetSkeletalMeshComponent()->GetNumBones() == 0)
		{
			Message("skeletal scenario: no ASkeletalMeshActor with a skeletal mesh in the world");
			RequestExit(ExitBadCommandLine);
			return;
		}

		const XMFLOAT3 target = m_SkeletalActor->GetActorLocation();
		m_C0Location = { target.x, target.y + kSkeletalCameraOffsetY, target.z + kSkeletalCameraOffsetZ };
		m_C0Rotation = { 0.0f, 0.0f, 0.0f };
		m_Camera->SetActorLocation(m_C0Location);
		m_Camera->SetActorRotation(m_C0Rotation);
		m_Camera->ResetVelocity();
		m_Camera->GetCameraComponent()->NotifyCameraCut();

		char msg[160];
		sprintf_s(msg, "skeletal: actor '%s' at (%.2f, %.2f, %.2f), %d bones, camera C0=(%.2f, %.2f, %.2f)",
			m_SkeletalActor->GetActorLabel().c_str(), target.x, target.y, target.z,
			m_SkeletalActor->GetSkeletalMeshComponent()->GetNumBones(),
			m_C0Location.x, m_C0Location.y, m_C0Location.z);
		Message(msg);

		// ワールド内の全スケルタルメッシュアクターの概要 (FBX 読み込みの確認用)
		for (ASkeletalMeshActor* actor : actors)
		{
			USkeletalMeshComponent* component = actor->GetSkeletalMeshComponent();
			const std::shared_ptr<USkeletalMesh>& mesh = component->GetSkeletalMesh();
			const std::shared_ptr<UAnimSequenceBase> anim = component->GetCurrentAnimation();
			const FBoxSphereBounds& bounds = component->GetBounds();
			char info[512];
			sprintf_s(info, "skeletal: actor '%s' mesh '%s' loaded=%d bones=%d sections=%u materials=%u anim='%s' length=%.3f bounds origin (%.2f, %.2f, %.2f) extent (%.2f, %.2f, %.2f)",
				actor->GetActorLabel().c_str(), mesh ? mesh->GetName().c_str() : "", (mesh && mesh->IsLoaded()) ? 1 : 0,
				component->GetNumBones(), mesh ? mesh->GetNumSections() : 0u, component->GetNumMaterialSlots(),
				anim ? anim->GetName().c_str() : "none", anim ? anim->GetPlayLength() : 0.0f,
				bounds.Origin.x, bounds.Origin.y, bounds.Origin.z, bounds.BoxExtent.x, bounds.BoxExtent.y, bounds.BoxExtent.z);
			Message(info);
		}

		// 書き出し -> 再インポート (FSkeletalMeshImporter の検査)
		m_bSkeletalRoundTripOK = RunSkeletalRoundTrip(World);
	}

	// ---- tree: 最初に見つかった ATree (GameManager はフォグの後に 1 体スポーンする) ----
	if (m_Scenario == EScenario::Tree)
	{
		std::vector<ATree*> trees;
		World.GetActorsOfClass<ATree>(trees);
		m_Tree = trees.empty() ? nullptr : trees[0];
		if (m_Tree == nullptr)
		{
			Message("tree scenario: no ATree in the world");
			RequestExit(ExitBadCommandLine);
			return;
		}
	}

	// ---- translucent: 猫 (スポーン順 9) のスロット 0 を半透明 (Opacity 0.5) + -responsive にし、
	//      円運動の基準位置 (INI 適用後) を覚える。保存はされない (SetSaveEnabled(false) 済み) ----
	if (m_Scenario == EScenario::Translucent)
	{
		m_MovingActor = FindActorByIndex<AStaticMeshActor>(World, kCatActorIndex);
		assert(m_MovingActor != nullptr && "actor #9 must be AStaticMeshActor (Cat)");
		if (m_MovingActor == nullptr || m_MovingActor->GetStaticMeshComponent() == nullptr ||
			m_MovingActor->GetStaticMeshComponent()->GetNumMaterialSlots() == 0)
		{
			Message("actor #" + std::to_string(kCatActorIndex) + " is not AStaticMeshActor with a material slot");
			RequestExit(ExitBadCommandLine);
			return;
		}
		m_MovingActorBase = m_MovingActor->GetActorLocation();

		UStaticMeshComponent* mesh = m_MovingActor->GetStaticMeshComponent();
		Material& material = mesh->GetMaterial(0);
		material.SetBlendMode(EBlendMode::BLEND_Translucent);
		material.Params.Opacity = kTranslucentOpacity;
		material.SetEnableResponsiveAA(m_bResponsive);
		mesh->MarkRenderStateDirty();		// GetMaterial() 直接書き換えの反映 (次の SendAllEndOfFrameUpdates でプロキシ再生成)

		char msg[160];
		sprintf_s(msg, "translucent: Cat slot 0 BLEND_Translucent Opacity=%g bEnableResponsiveAA=%d",
			kTranslucentOpacity, m_bResponsive ? 1 : 0);
		Message(msg);
	}

	// ---- ポストプロセスボリューム: グレイン (既定 Off) / DOF (指定時のみ)。保存はされない ----
	{
		std::vector<APostProcessVolume*> volumes;
		World.GetActorsOfClass<APostProcessVolume>(volumes);
		for (APostProcessVolume* volume : volumes)
		{
			volume->SetFlag(PP_FLAG_GRAIN, m_bGrain);
			if (m_DOFOverride >= 0)
				volume->SetFlag(PP_FLAG_DOF, m_DOFOverride != 0);
		}
	}

	// ---- FAntiAliasingParams の上書き (INI 適用後。SetSaveEnabled(false) 済みなので保存されない) ----
	{
		FAntiAliasingParams& aa = Renderer.GetAntiAliasingParams();
		for (const auto& apply : m_AAOverrides)
			apply(aa);
		SanitizeAntiAliasingParams(aa);		// INI 読み込みと同じ範囲 / 丸め (§7.1)

		char msg[640];
		sprintf_s(msg, "params: AntiAliasingMethod=%d ScreenPercentage=%g bTemporalAAUpsampling=%d TemporalAAQuality=%d "
			"TemporalAASamples=%d TemporalAACurrentFrameWeight=%g TemporalAAFilterSize=%g bTemporalAACatmullRom=%d "
			"bTemporalAAUpsampleFiltered=%d TemporalAAHistoryScreenPercentage=%g bTemporalAAR11G11B10History=%d "
			"bTemporalAAAllowDownsampling=%d UpscaleQuality=%d UpscaleSoftness=%g TonemapperMergeWithUpscaleMode=%d "
			"TonemapperMergeWithUpscaleThreshold=%g ViewTextureMipBiasOffset=%g ViewTextureMipBiasMin=%g "
			"CameraRotationThreshold=%g CameraTranslationThreshold=%g",
			aa.AntiAliasingMethod, aa.ScreenPercentage, aa.bTemporalAAUpsampling ? 1 : 0, aa.TemporalAAQuality,
			aa.TemporalAASamples, aa.TemporalAACurrentFrameWeight, aa.TemporalAAFilterSize, aa.bTemporalAACatmullRom ? 1 : 0,
			aa.bTemporalAAUpsampleFiltered ? 1 : 0, aa.TemporalAAHistoryScreenPercentage, aa.bTemporalAAR11G11B10History ? 1 : 0,
			aa.bTemporalAAAllowDownsampling ? 1 : 0, aa.UpscaleQuality, aa.UpscaleSoftness, aa.TonemapperMergeWithUpscaleMode,
			aa.TonemapperMergeWithUpscaleThreshold, aa.ViewTextureMipBiasOffset, aa.ViewTextureMipBiasMin,
			aa.CameraRotationThreshold, aa.CameraTranslationThreshold);
		// 上書きがある時だけログへ "# " 行で残す (通常の実行のログはフレーム行のみ = N 行のまま)。
		// デバッグ出力には常に出す
		if (!m_AAOverrides.empty())
			Message(msg);
		else
			OutputDebugStringA((std::string("[TAA Test] ") + msg + "\n").c_str());
	}

	// ---- FTemporalAADebugSettings の上書き (-forcejitter / -nojitter / -overrideindex / -debugvis / -visscale / -ftwmode) ----
	if (!m_DebugOverrides.empty())
	{
		FTemporalAADebugSettings& debug = Renderer.GetTemporalAADebugSettings();
		for (const auto& apply : m_DebugOverrides)
			apply(debug);

		char msg[256];
		sprintf_s(msg, "debug: bForceJitterWithoutTAA=%d bDisableJitter=%d OverrideTemporalIndex=%d DebugView=%d VisualizeScale=%g "
			"FilteredTemporalWeightMode=%d",
			debug.bForceJitterWithoutTAA ? 1 : 0, debug.bDisableJitter ? 1 : 0, debug.OverrideTemporalIndex,
			(int)debug.DebugView, debug.VisualizeScale, debug.FilteredTemporalWeightMode);
		Message(msg);
	}

	char msg[512];
	sprintf_s(msg, "start scenario=%s frames=%d captures=%d dt=%.6f out=%s",
		m_ScenarioName.c_str(), m_NumFrames, (int)m_CaptureFrames.size(), m_FixedDeltaTime, ToNarrow(m_OutDir).c_str());
	OutputDebugStringA((std::string("[TAA Test] ") + msg + "\n").c_str());
}


// ------------------------------------------------------------
//  OnLevelChanged: レベルの入れ替え後 (全アクターが新しいもの)
// ------------------------------------------------------------
void FTemporalAATestDriver::OnLevelChanged(UWorld& World)
{
	if (!m_bActive)
		return;

	// 入れ替えで破棄されたアクターへのポインタを捨てる
	m_MovingActor = nullptr;
	m_SkeletalActor = nullptr;
	m_Manny = nullptr;
	m_Tree = nullptr;

	m_Camera = FindActorByIndex<ACameraActor>(World, kCameraActorIndex);
	if (m_Camera == nullptr)
		m_Camera = World.GetActorOfClass<ACameraActor>();

	if (m_Camera != nullptr)
	{
		m_Camera->SetInputEnabled(false);
		m_Camera->ResetVelocity();
		m_C0Location = m_Camera->GetActorLocation();	// 以降のシナリオは新しいカメラの姿勢を C0 とする
		m_C0Rotation = m_Camera->GetActorRotation();
		m_Camera->GetCameraComponent()->NotifyCameraCut();
	}

	std::vector<AManny*> mannys;
	World.GetActorsOfClass<AManny>(mannys);
	for (AManny* manny : mannys)
		manny->SetInputEnabled(false);

	char msg[160];
	sprintf_s(msg, "frame %d: level changed, %d actors, camera %s", m_Frame + 1, World.GetNumActors(),
		m_Camera ? m_Camera->GetActorLabel().c_str() : "none");
	Message(msg);
}

// ------------------------------------------------------------
//  PreWorldTick: World.Tick の前 (ASky がこのフレームのカメラ位置を追従できるように)
// ------------------------------------------------------------
void FTemporalAATestDriver::PreWorldTick(FSceneRenderer& Renderer)
{
	if (!m_bActive || m_bExitRequested)
		return;

	++m_Frame;
	const float t = (float)(m_Frame - 1) * m_FixedDeltaTime;

	// ---- シナリオのトランスフォーム ----
	// レベルの入れ替え (-levelframe) でカメラ / 対象アクターが消えていれば動かさない (キャプチャだけ続ける)
	const bool bHaveActors = (m_Camera != nullptr) &&
		(m_Scenario != EScenario::MoveObj && m_Scenario != EScenario::Translucent || m_MovingActor != nullptr) &&
		(m_Scenario != EScenario::Tree || m_Tree != nullptr) &&
		(m_Scenario != EScenario::Manny || m_Manny != nullptr);
	switch (bHaveActors ? m_Scenario : EScenario::Static)
	{
	case EScenario::Pan:
		// カメラ位置 = C0 + (2t, 0, 0) m
		m_Camera->SetActorLocation({ m_C0Location.x + 2.0f * t, m_C0Location.y, m_C0Location.z });
		break;

	case EScenario::Rotate:
	{
		// カメラヨー = C0.yaw + 45 deg * t
		XMFLOAT3 rotation = m_C0Rotation;
		rotation.y = m_C0Rotation.y + XMConvertToRadians(45.0f) * t;
		m_Camera->SetActorRotation(rotation);
		break;
	}

	case EScenario::Cut:
		// 静止。フレーム 60 でカメラを C0 + (3, 0, 3) m / ヨー +90 度へ移し、カメラカットを通知する
		// (ラッチ: ACameraActor::Tick が慣性を捨て、CalcSceneView が消費して bCameraCut = 1)。
		// 以降は入力停止 + 速度 0 なのでその姿勢のまま
		if (m_Frame == kEventFrame)
		{
			m_Camera->SetActorLocation({ m_C0Location.x + 3.0f, m_C0Location.y, m_C0Location.z + 3.0f });
			XMFLOAT3 rotation = m_C0Rotation;
			rotation.y = m_C0Rotation.y + XMConvertToRadians(90.0f);
			m_Camera->SetActorRotation(rotation);
			m_Camera->GetCameraComponent()->NotifyCameraCut();
		}
		break;

	case EScenario::LargeMove:
		// 静止。フレーム 60 でカメラを C0 + (150, 0, 0) m へ移す。カット要求は出さない
		// (レンダラの大移動判定 (100 m 超) で bPrevTransformsReset = 1 になる)
		if (m_Frame == kEventFrame)
		{
			m_Camera->SetActorLocation({ m_C0Location.x + 150.0f, m_C0Location.y, m_C0Location.z });
		}
		break;

	case EScenario::Realloc:
		// 静止。-reallocperiod (既定 90) の倍数フレームで、同一サイズのままレンダー / ポスト解像度の
		// ターゲットを強制的に作り直す (このフレームの BeginFrame 先頭の ResizeRenderTargets で処理される)。
		// Lumen / Fog の履歴はそのフレームだけ無効になる
		if (m_Frame % m_ReallocPeriod == 0)
		{
			Renderer.GetTemporalAADebugSettings().bRequestReallocate = true;
		}
		break;

	case EScenario::Resize:
		// 静止。ScreenPercentage を 100 -> 50 -> 71 -> 150 -> 200 -> 100 (フレーム 1/30/60/90/120/150) と変える。
		// このフレームの BeginFrame 先頭 (PrepareViewRectsForRendering) が R の変化を検出して
		// ResizeRenderTargets で作り直す (保存はしない: SetSaveEnabled(false) 済み)
		for (const FResizeStep& step : kResizeSchedule)
		{
			if (m_Frame == step.Frame)
			{
				Renderer.GetAntiAliasingParams().ScreenPercentage = step.ScreenPercentage;
				char msg[96];
				sprintf_s(msg, "frame %d: ScreenPercentage=%g", m_Frame, step.ScreenPercentage);
				OutputDebugStringA((std::string("[TAA Test] ") + msg + "\n").c_str());
			}
		}
		break;

	case EScenario::MoveObj:
		// カメラ静止。Table を半径 1 m / 周期 2 s の円運動 (XZ 平面, t = 0 で基準位置)。
		// フレーム 91 以降は動かさない (フレーム 90 の位置で停止): 止まった次のフレームに
		// ベロシティが残らないこと (FSceneVelocityData::StartFrame) の検査用
		if (m_Frame <= kMoveObjLastMovingFrame)
		{
			const float phase = XM_2PI * t / 2.0f;
			m_MovingActor->SetActorLocation({ m_MovingActorBase.x + std::cos(phase) - 1.0f, m_MovingActorBase.y,
				m_MovingActorBase.z + std::sin(phase) });
		}
		break;

	case EScenario::Sky:
	{
		// カメラ位置 C0、ピッチ -15 度 (見上げ = スカイドーム)、ヨー = C0.yaw + 90 deg * t
		XMFLOAT3 rotation = m_C0Rotation;
		rotation.x = XMConvertToRadians(-15.0f);
		rotation.y = m_C0Rotation.y + XMConvertToRadians(90.0f) * t;
		m_Camera->SetActorRotation(rotation);
		break;
	}

	case EScenario::AAToggle:
	{
		// 静止。AntiAliasingMethod をフレーム 1-59 は 0 (None)、60 以降は 2 (TemporalAA)。
		// AA 手法の変化はレンダラ側でカメラカット扱い (履歴無し = BlendFinal 1) になる (-aa の指定は上書きされる)
		const int method = (m_Frame < kEventFrame) ? 0 : 2;
		int& current = Renderer.GetAntiAliasingParams().AntiAliasingMethod;
		if (current != method)
		{
			current = method;
			char msg[96];
			sprintf_s(msg, "frame %d: AntiAliasingMethod=%d", m_Frame, method);
			OutputDebugStringA((std::string("[TAA Test] ") + msg + "\n").c_str());
		}
		break;
	}

	case EScenario::Translucent:
	{
		// カメラ静止。半透明の猫を moveobj と同じ円運動 (半径 1 m, 周期 2 s, t = 0 で基準位置) で動かし続ける。
		// 半透明は深度もベロシティも書かないので、TAA は背景 (不透明の LinearDepth) で再投影する
		const float phase = XM_2PI * t / 2.0f;
		m_MovingActor->SetActorLocation({ m_MovingActorBase.x + std::cos(phase) - 1.0f, m_MovingActorBase.y,
			m_MovingActorBase.z + std::sin(phase) });
		break;
	}

	case EScenario::QSwitch:
	{
		// 静止。TemporalAAQuality = 1 + bTemporalAAR11G11B10History = 1 (フレーム 1-59: R11G11B10 履歴) ->
		// Quality 2 (フレーム 60 以降: RGBA16F 履歴 + アンチゴースト)。フレーム 60 は R11G11B10 の入力履歴
		// (SRV の a = 1) を High が読むので、HISTORY_HAS_ALPHA が立たず AntiGhostReject が出ないこと (§3.4)
		FAntiAliasingParams& aa = Renderer.GetAntiAliasingParams();
		const int quality = (m_Frame < kEventFrame) ? 1 : 2;
		if (m_Frame == 1)
		{
			aa.bTemporalAAR11G11B10History = true;
		}
		if (aa.TemporalAAQuality != quality)
		{
			aa.TemporalAAQuality = quality;
			char msg[96];
			sprintf_s(msg, "frame %d: TemporalAAQuality=%d", m_Frame, quality);
			OutputDebugStringA((std::string("[TAA Test] ") + msg + "\n").c_str());
		}
		break;
	}

	case EScenario::Tree:
	{
		// カメラ静止。kTreeRebuildPeriod フレームごとに Seed を 1..kTreeSeedCycle で巡回させて再生成を予約する
		// (この後の World.Tick で ATree::Tick が RebuildTree する)。同じシードは kTreeSeedCycle 回ごとに戻るので
		// SDF のディスクキャッシュ (Saved/ProceduralMesh) の読み込みも通る
		if (m_Frame % kTreeRebuildPeriod == 0)
		{
			const int step = m_Frame / kTreeRebuildPeriod;
			m_Tree->GetTreeParams().Seed = static_cast<unsigned int>(1 + (step % kTreeSeedCycle));
			m_Tree->RequestRebuild();
			++m_TreeRebuilds;
		}
		break;
	}

	case EScenario::Manny:
	{
		// カメラ静止。kMannyRunStartFrame..kMannyRunEndFrame の間だけ「右」(D キー相当) を入れる
		// (この後の World.Tick で AManny::Tick が読み、Run へブレンドしてルートモーションで +X へ進む)
		const bool bRun = (m_Frame >= kMannyRunStartFrame && m_Frame <= kMannyRunEndFrame);
		m_Manny->SetMovementInputOverride(true, bRun ? XMFLOAT2{ 1.0f, 0.0f } : XMFLOAT2{ 0.0f, 0.0f });
		break;
	}

	case EScenario::Static:
	default:
		break;
	}

	// ---- キャプチャ要求 (このフレームの RenderPostProcessing で記録される) ----
	m_bCaptureThisFrame = IsCaptureFrame(m_Frame);
	if (m_bCaptureThisFrame)
	{
		Renderer.RequestScreenshot(MakeCapturePath(m_Frame));
	}
}


// ------------------------------------------------------------
//  PostFrame: EndFrame (Present) の後
// ------------------------------------------------------------
void FTemporalAATestDriver::PostFrame(FSceneRenderer& Renderer, RenderManager& RHI)
{
	// 自己テストの出力 (このフレームの BeginFrame 先頭で実行された場合) をログへ移す。
	// テストモード外 (対話起動の "Run Self Test" / -taaselftest) は捨てるだけ (デバッグ出力には出ている)
	DrainSelfTestLog(Renderer);

	if (!m_bActive || m_bExitRequested || m_Frame == 0)
		return;

	const int ow = RHI.GetBackBufferWidth();
	const int oh = RHI.GetBackBufferHeight();

	// 出力解像度 O はテストモードのポップアップウィンドウで 1920x1080 固定のはず (Main.cpp)
	if (m_Frame == 1 && (ow != kOutputWidth || oh != kOutputHeight))
	{
		Message("warning: output extent is " + std::to_string(ow) + "x" + std::to_string(oh) +
			", expected " + std::to_string(kOutputWidth) + "x" + std::to_string(kOutputHeight));
	}

	// ---- ログ 1 行 (CSV。列はヘッダのコメント参照) ----
	if (m_Log)
	{
		const FViewFamilyInfo& F = Renderer.GetViewFamily();
		const FViewInfo& V = Renderer.GetViewInfo();
		const FTemporalAAStats& s = Renderer.GetTemporalAAStats();
		const XMFLOAT3 loc = m_Camera ? m_Camera->GetActorLocation() : XMFLOAT3{ 0.0f, 0.0f, 0.0f };
		const XMFLOAT3 rot = m_Camera ? m_Camera->GetActorRotation() : XMFLOAT3{ 0.0f, 0.0f, 0.0f };

		// TAA を実行しない構成はパス / 品質 / 履歴フォーマットを "-"
		char pass[32] = "-", quality[8] = "-", format[16] = "-";
		if (s.bTAARanThisFrame)
		{
			sprintf_s(pass, "%s", GetTAAPassConfigName(F.TAAPass));
			sprintf_s(quality, "%d", (int)F.TAAQuality);
			sprintf_s(format, "%s", (s.HistoryFormat == DXGI_FORMAT_R11G11B10_FLOAT) ? "R11G11B10" : "RGBA16F");
		}

		const double vramMB = (double)RHI.QueryLocalVideoMemoryUsage() / (1024.0 * 1024.0);
		// デスクリプタ / 遅延解放キューは WaitGPU (下) の全解放より前の値 (Present 直後の定常状態) を記録する
		const size_t freeSRV = RHI.GetNumFreeSRVDescriptors();
		const size_t freeRTV = RHI.GetNumFreeRTVDescriptors();
		const size_t deferredQueue = RHI.GetDeferredReleaseQueueLength();

		// AutoExposure の読み戻し露出 (ImGui と同じ READBACK)。TAA ハーフ解像度出力 (AutoExposure の入力) の検証用。
		// READBACK バッファは 1 つだけで、このフレームの CopyBufferRegion が GPU でまだ実行中かもしれない
		// (Present は 1 フレーム前のフェンスしか待たない)。WaitGPU で完了を待ってから読む = 常にこのフレームの結果
		float aeExposure = 0.0f, aeAvgLuminance = 0.0f;
		if (AutoExposure* ae = Renderer.GetAutoExposure())
		{
			RHI.WaitGPU();
			ae->UpdateReadback();
			aeExposure = ae->GetCurrentExposure();
			aeAvgLuminance = ae->GetCurrentAvgLuminance();
		}

		fprintf(m_Log,
			"%d,%.6f,%ux%u,%ux%u,%ux%u,%ux%u,%s,%s,%s,%s,"		// frame,t,R,S,H,P,method,pass,quality,format
			"%d,%d,%.5f,%.5f,%.4f,"							// jitter_index,jitter_n,jitter_x,jitter_y,mip_bias
			"%d,%d,%d,%d,%d,"								// bCameraCut,bPrevTransformsReset,bLumenHistoryValid,bFogHistoryValid,bHistoryValidThisFrame
			"%d,%d,%d,%zu,%zu,%zu,%.1f,%d,%d,"				// velocity_draws,taa_ran,merge,free_srv,free_rtv,deferred_queue,vram_mb,resizes,selftest_failures
			"%.5f,%.5f,%.5f,%.4f,%.4f,%.4f,%d,%.6f,%.6f,"	// cam_x..cam_roll,capture,ae_exposure,ae_avg_luminance
			"%d,%.3f\n",									// num_visible,frame_ms
			m_Frame, (double)((float)(m_Frame - 1) * m_FixedDeltaTime),
			F.RenderExtent.x, F.RenderExtent.y, F.SecondaryExtent.x, F.SecondaryExtent.y,
			F.HistoryExtent.x, F.HistoryExtent.y, s.PostExtent.x, s.PostExtent.y,
			GetAntiAliasingMethodName(F.AntiAliasingMethod), pass, quality, format,
			V.TemporalJitterIndex, V.TemporalJitterSequenceLength, V.TemporalJitterPixels.x, V.TemporalJitterPixels.y, V.MaterialTextureMipBias,
			V.bCameraCut ? 1 : 0, V.bPrevTransformsReset ? 1 : 0, s.bLumenHistoryValid ? 1 : 0, s.bFogHistoryValid ? 1 : 0, s.bHistoryValidThisFrame ? 1 : 0,
			s.NumVelocityDraws, s.bTAARanThisFrame ? 1 : 0, s.bUpscaleMerged ? 1 : 0,
			freeSRV, freeRTV, deferredQueue,
			vramMB, s.NumResizes, s.LastSelfTestFailures,
			loc.x, loc.y, loc.z,
			XMConvertToDegrees(rot.x), XMConvertToDegrees(rot.y), XMConvertToDegrees(rot.z),
			m_bCaptureThisFrame ? 1 : 0, aeExposure, aeAvgLuminance,
			Renderer.GetCullingStats().NumVisible, (double)Time::GetMeasuredDeltaTime() * 1000.0);
		fflush(m_Log);
	}

	// ---- manny: 位置 / Run ウェイト / ヨーの記録 ----
	if (m_Scenario == EScenario::Manny && m_Manny != nullptr)
	{
		const XMFLOAT3 location = m_Manny->GetActorLocation();
		const float runWeight = m_Manny->GetMannyAnimInstance() ? m_Manny->GetMannyAnimInstance()->GetRunWeight() : 0.0f;
		const float yaw = m_Manny->GetActorRotation().y;

		if (m_Frame == kMannyRunStartFrame - 1) m_MannyRunStart = location;
		if (m_Frame == kMannyRunEndFrame)
		{
			m_MannyRunEnd = location;
			m_MannyRunEndWeight = runWeight;
			m_MannyRunEndYaw = yaw;
		}
		if (m_Frame == kMannyRunEndFrame + kMannySettleFrames) m_MannySettled = location;
		m_MannyFinal = location;
		m_MannyFinalWeight = runWeight;

		if (m_Frame % 10 == 0 || m_Frame == kMannyRunStartFrame || m_Frame == kMannyRunEndFrame + 1)
		{
			const XMFLOAT3& delta = m_Manny->GetSkeletalMeshComponent()->GetLastRootMotionWorldDelta();
			char msg[256];
			sprintf_s(msg, "manny f=%d loc (%.3f, %.3f, %.3f) yaw %.1f deg run_weight %.2f moving %d root_motion_step (%.4f, %.4f, %.4f)",
				m_Frame, location.x, location.y, location.z, XMConvertToDegrees(yaw), runWeight, m_Manny->IsMoving() ? 1 : 0,
				delta.x, delta.y, delta.z);
			Message(msg);
		}
	}

	// ---- skeletal: 末端ボーンの前進 / ベロシティ描画数 ----
	if (m_Scenario == EScenario::Skeletal && m_SkeletalActor != nullptr)
	{
		USkeletalMeshComponent* component = m_SkeletalActor->GetSkeletalMeshComponent();
		const XMFLOAT3 tip = component->GetBoneLocation(component->GetNumBones() - 1);
		if (m_bSkeletalHasLastTip)
		{
			const float dx = tip.x - m_SkeletalLastTip.x;
			const float dy = tip.y - m_SkeletalLastTip.y;
			const float dz = tip.z - m_SkeletalLastTip.z;
			if (dx * dx + dy * dy + dz * dz > 1.0e-8f)
			{
				++m_SkeletalMovedFrames;
			}
		}
		m_SkeletalLastTip = tip;
		m_bSkeletalHasLastTip = true;

		if (Renderer.GetTemporalAAStats().NumVelocityDraws >= 1)
		{
			++m_SkeletalVelocityFrames;
		}
	}

	// ---- tree: 再生成後のメッシュが SDF スロットを得ているか (スロットの返却 / 再利用の検査) ----
	if (m_Scenario == EScenario::Tree && m_Tree != nullptr)
	{
		const std::shared_ptr<FBXModel>& mesh = m_Tree->GetStaticMeshComponent()->GetStaticMesh();
		if (!mesh || !mesh->IsLoaded() || !mesh->GetDistanceField().bValid)
		{
			++m_TreeInvalidDF;
		}
		const unsigned int slots = FDistanceFieldAtlas::Get().GetNumAllocatedSlots();
		if (slots > m_TreeMaxAtlasSlots)
		{
			m_TreeMaxAtlasSlots = slots;
		}
		// 再生成の所要時間 (RebuildTree が m_Stats に書く。キャッシュヒットは 0)。最大を Finish で検査する
		const float rebuildMs = m_Tree->GetTreeStats().RebuildMs;
		if (rebuildMs > m_TreeMaxRebuildMs)
		{
			m_TreeMaxRebuildMs = rebuildMs;
		}
	}

	if (m_Frame >= m_NumFrames)
	{
		Finish(Renderer);
	}
}


// ------------------------------------------------------------
//  skeletal: 書き出し -> 再インポートのラウンドトリップ
// ------------------------------------------------------------
bool FTemporalAATestDriver::RunSkeletalRoundTrip(UWorld& World)
{
	// 元データ (GameManager と同じパラメータで生成し直す)
	FProceduralSkeletalChainParams chain;
	FSkeletalMeshImportData source;
	FProceduralSkeletalMeshBuilder::BuildChain(chain, source);

	std::shared_ptr<USkeletalMesh> sourceMesh = FAssetManager::GetInstance()->FindSkeletalMesh("ProceduralChain");
	std::shared_ptr<UAnimSequence> sourceWave = FAssetManager::GetInstance()->FindAnimSequence("ProceduralChain#Wave");
	std::shared_ptr<UAnimSequence> sourceIdle = FAssetManager::GetInstance()->FindAnimSequence("ProceduralChain#Idle");
	if (!sourceMesh || !sourceWave || !sourceIdle)
	{
		Message("skeletal roundtrip: source assets (ProceduralChain) not registered");
		return false;
	}

	const std::string path = ToNarrow(m_OutDir) + "/ProceduralChain.gltf";
	std::vector<std::shared_ptr<UAnimSequence>> sequences = { sourceWave, sourceIdle };
	if (!FSkeletalMeshImporter::ExportSkeletalMesh(path.c_str(), "gltf2", source, sequences))
	{
		Message("skeletal roundtrip: export failed: " + path);
		return false;
	}

	std::shared_ptr<USkeletalMesh> imported = FAssetManager::GetInstance()->LoadSkeletalMesh(path);
	if (!imported || !imported->IsLoaded())
	{
		Message("skeletal roundtrip: import failed: " + path);
		return false;
	}

	// ---- ボーン名 / 親子関係 (再インポートはシーンルート "RootNode" が 1 本増える) ----
	const FReferenceSkeleton& srcSkel = source.RefSkeleton;
	const FReferenceSkeleton& dstSkel = imported->GetRefSkeleton();
	bool bOK = true;
	for (int i = 0; i < srcSkel.GetNum(); ++i)
	{
		const int dst = dstSkel.FindBoneIndex(srcSkel.GetBoneName(i));
		if (dst == INDEX_NONE)
		{
			Message("skeletal roundtrip: bone missing after import: " + srcSkel.GetBoneName(i));
			bOK = false;
			continue;
		}
		const int srcParent = srcSkel.GetParentIndex(i);
		const int dstParent = dstSkel.GetParentIndex(dst);
		if (srcParent != INDEX_NONE && (dstParent == INDEX_NONE || dstSkel.GetBoneName(dstParent) != srcSkel.GetBoneName(srcParent)))
		{
			Message("skeletal roundtrip: parent mismatch for bone " + srcSkel.GetBoneName(i));
			bOK = false;
		}
	}

	// ---- アニメーション ----
	const std::vector<std::shared_ptr<UAnimSequence>>& importedAnims =
		FAssetManager::GetInstance()->LoadAnimSequences(path, imported->GetSkeleton());
	if (importedAnims.size() != sequences.size())
	{
		Message("skeletal roundtrip: animation count mismatch: " + std::to_string(importedAnims.size()) +
			" (expected " + std::to_string(sequences.size()) + ")");
		bOK = false;
	}

	// ---- 0.7 s のポーズ: 末端ボーン (Bone<N-1>) のコンポーネント空間位置を比較 ----
	float maxError = 0.0f;
	if (bOK)
	{
		const std::string tipName = srcSkel.GetBoneName(srcSkel.GetNum() - 1);
		for (size_t a = 0; a < sequences.size(); ++a)
		{
			const std::shared_ptr<UAnimSequence>& srcSeq = sequences[a];
			std::shared_ptr<UAnimSequence> dstSeq;
			for (const std::shared_ptr<UAnimSequence>& candidate : importedAnims)
			{
				if (candidate->GetName() == srcSeq->GetName()) dstSeq = candidate;
			}
			if (!dstSeq)
			{
				Message("skeletal roundtrip: animation missing after import: " + srcSeq->GetName());
				bOK = false;
				continue;
			}

			auto EvaluateTip = [](const FReferenceSkeleton& Skel, const UAnimSequence& Seq, const std::string& TipName, float Time) -> XMFLOAT3
				{
					FBoneContainer bones;
					bones.InitializeTo(Skel);
					FCompactPose pose;
					pose.SetBoneContainer(&bones);
					FBlendedCurve curve;
					Seq.GetBonePose(pose, curve, FAnimExtractContext(Time, true));
					std::vector<FTransform> cs;
					FAnimationRuntime::FillUpComponentSpaceTransforms(Skel, pose.Bones, cs);
					const int tip = Skel.FindBoneIndex(TipName);
					return (tip != INDEX_NONE) ? cs[tip].Translation : XMFLOAT3{ 0.0f, 0.0f, 0.0f };
				};

			const XMFLOAT3 s = EvaluateTip(srcSkel, *srcSeq, tipName, 0.7f);
			const XMFLOAT3 d = EvaluateTip(dstSkel, *dstSeq, tipName, 0.7f);
			const float err = sqrtf((s.x - d.x) * (s.x - d.x) + (s.y - d.y) * (s.y - d.y) + (s.z - d.z) * (s.z - d.z));
			maxError = (std::max)(maxError, err);

			char msg[256];
			sprintf_s(msg, "skeletal roundtrip: '%s' tip at 0.7 s: source (%.4f, %.4f, %.4f) imported (%.4f, %.4f, %.4f) err=%.2e (length %.3f / %.3f s)",
				srcSeq->GetName().c_str(), s.x, s.y, s.z, d.x, d.y, d.z, err, srcSeq->GetPlayLength(), dstSeq->GetPlayLength());
			Message(msg);
		}
	}
	if (maxError > 1.0e-3f)
	{
		Message("skeletal roundtrip: pose mismatch (max error > 1e-3 m)");
		bOK = false;
	}

	// ---- 再インポートしたメッシュのアクターを元の隣にスポーン (目視用) ----
	if (bOK && m_SkeletalActor != nullptr)
	{
		ASkeletalMeshActor* actor = World.SpawnActor<ASkeletalMeshActor>();
		actor->SetActorLabel("SkeletalImported");
		const XMFLOAT3 base = m_SkeletalActor->GetActorLocation();
		actor->SetActorLocation({ base.x + 2.5f, base.y, base.z });

		USkeletalMeshComponent* component = actor->GetSkeletalMeshComponent();
		component->SetSkeletalMesh(imported);
		component->SetBaseColorTexture(0, "Asset/Texture/lion_head_diff_4k.dds");
		component->SetNormalTexture(0, "Asset/Texture/lion_head_nor_dx_4k.dds");
		component->SetARMTexture(0, "Asset/Texture/lion_head_arm_4k.dds");
		Material& material = component->GetMaterial(0);
		material.Params.BaseColor = { 0.35f, 0.6f, 0.85f, 1.0f };
		material.Params.Roughness = 0.7f;
		material.Params.Specular = 0.5f;
		component->MarkRenderStateDirty();
		component->PlayAnimation(importedAnims[0], true);
	}

	Message(std::string("skeletal roundtrip: ") + (bOK ? "OK" : "FAILED") +
		" (source bones " + std::to_string(srcSkel.GetNum()) + ", imported bones " + std::to_string(dstSkel.GetNum()) + ")");
	return bOK;
}

void FTemporalAATestDriver::Finish(FSceneRenderer& Renderer)
{
	// 最終フレームで記録したコピーを WaitGPU して書き出す
	Renderer.FlushScreenshots();

	const FScreenshotCapture* capture = Renderer.GetScreenshotCapture();
	const int expected = (int)m_CaptureFrames.size();
	const int written = capture ? capture->GetNumWritten() : 0;
	const int failed = capture ? capture->GetNumFailed() : 1;

	int exitCode = ExitSuccess;
	if (failed > 0 || written != expected)
	{
		Message("capture write failed: written=" + std::to_string(written) +
			" expected=" + std::to_string(expected) + " failed=" + std::to_string(failed));
		exitCode = ExitCaptureWriteFailed;
	}
	if (m_bSelfTest && Renderer.GetTemporalAAStats().LastSelfTestFailures < 0)
	{
		// -taaselftest を指定したのに一度も走らなかった
		Message("self test was requested but did not run");
		SetFailure(ExitSelfTestFailed);
	}
	if (m_Scenario == EScenario::Manny)
	{
		auto DistanceXZ = [](const XMFLOAT3& A, const XMFLOAT3& B)
			{
				return sqrtf((A.x - B.x) * (A.x - B.x) + (A.z - B.z) * (A.z - B.z));
			};
		auto Distance = [](const XMFLOAT3& A, const XMFLOAT3& B)
			{
				return sqrtf((A.x - B.x) * (A.x - B.x) + (A.y - B.y) * (A.y - B.y) + (A.z - B.z) * (A.z - B.z));
			};

		const float idleDrift = Distance(m_MannyRunStart, m_MannyBegin);
		const float runDistance = DistanceXZ(m_MannyRunEnd, m_MannyRunStart);
		const float runDx = m_MannyRunEnd.x - m_MannyRunStart.x;
		const float settledDrift = Distance(m_MannyFinal, m_MannySettled);
		// +X へ走る: 正面 = -(sin(yaw), 0, cos(yaw)) なので yaw = -90 度
		float yawError = m_MannyRunEndYaw + XM_PIDIV2;
		while (yawError > XM_PI) yawError -= XM_2PI;
		while (yawError < -XM_PI) yawError += XM_2PI;

		const bool bIdleOK = idleDrift < 1.0e-4f;
		const bool bDistanceOK = m_MannyExpectedTravel > 0.0f &&
			runDistance > m_MannyExpectedTravel * 0.75f && runDistance < m_MannyExpectedTravel * 1.05f;
		const bool bDirectionOK = runDistance > 0.0f && (runDx / runDistance) > 0.8f;
		const bool bYawOK = fabsf(yawError) < XMConvertToRadians(3.0f);
		const bool bWeightOK = m_MannyRunEndWeight > 0.99f && m_MannyFinalWeight < 0.01f;
		const bool bSettledOK = settledDrift < 1.0e-4f;

		char msg[512];
		sprintf_s(msg, "manny scenario: idle_drift %.5f m (%s) run_distance %.3f m of expected %.3f m (%s) dx/dist %.3f (%s) yaw_at_end %.1f deg (%s) run_weight end %.2f final %.2f (%s) settled_drift %.5f m (%s)",
			idleDrift, bIdleOK ? "ok" : "FAIL", runDistance, m_MannyExpectedTravel, bDistanceOK ? "ok" : "FAIL",
			(runDistance > 0.0f) ? runDx / runDistance : 0.0f, bDirectionOK ? "ok" : "FAIL",
			XMConvertToDegrees(m_MannyRunEndYaw), bYawOK ? "ok" : "FAIL",
			m_MannyRunEndWeight, m_MannyFinalWeight, bWeightOK ? "ok" : "FAIL", settledDrift, bSettledOK ? "ok" : "FAIL");
		Message(msg);

		if (m_Manny == nullptr || !(bIdleOK && bDistanceOK && bDirectionOK && bYawOK && bWeightOK && bSettledOK))
		{
			SetFailure(ExitScenarioCheckFailed);
		}
	}

	if (m_Scenario == EScenario::Skeletal)
	{
		const int required = (m_NumFrames - 1) / 2;
		Message("skeletal scenario: moved_frames=" + std::to_string(m_SkeletalMovedFrames) +
			"/" + std::to_string((std::max)(0, m_NumFrames - 1)) +
			" velocity_frames=" + std::to_string(m_SkeletalVelocityFrames) +
			" (required moved >= " + std::to_string(required) + ")");
		if (m_SkeletalActor == nullptr || m_SkeletalMovedFrames < required || !m_bSkeletalRoundTripOK)
		{
			SetFailure(ExitScenarioCheckFailed);
		}
	}

	if (m_Scenario == EScenario::Tree)
	{
		const FProceduralTreeStats& stats = (m_Tree != nullptr) ? m_Tree->GetTreeStats() : FProceduralTreeStats{};
		char rebuildMsText[64];
		sprintf_s(rebuildMsText, "%.1f", m_TreeMaxRebuildMs);
		Message("tree scenario: rebuilds=" + std::to_string(m_TreeRebuilds) +
			" invalid_df_frames=" + std::to_string(m_TreeInvalidDF) +
			" max_atlas_slots=" + std::to_string(m_TreeMaxAtlasSlots) + "/" + std::to_string(MAX_DF_MESHES) +
			" max_rebuild_ms=" + rebuildMsText + " (ceiling " + std::to_string(static_cast<int>(kTreeRebuildMsCeiling)) +
#if defined(NDEBUG)
			", checked)" +
#else
			", not checked in Debug)" +
#endif
			" last: stems=" + std::to_string(stats.NumStems) + " twigs=" + std::to_string(stats.NumTwigStems) +
			" leaves=" + std::to_string(stats.NumLeaves) + " clusters=" + std::to_string(stats.NumClusters) +
			" tris=" + std::to_string(stats.NumTriangles) + " df_tris=" + std::to_string(stats.NumDistanceFieldTriangles));
		if (m_TreeRebuilds == 0 || m_TreeInvalidDF > 0)
		{
			SetFailure(ExitScenarioCheckFailed);
		}
#if defined(NDEBUG)
		// Release のみ: 1 回の再生成 (生成 + GPU バッファ + SDF ベイク + BLAS) が上限を越えたら失敗
		if (m_TreeMaxRebuildMs > kTreeRebuildMsCeiling)
		{
			Message("tree scenario: rebuild too slow (max " + std::string(rebuildMsText) + " ms > " +
				std::to_string(static_cast<int>(kTreeRebuildMsCeiling)) + " ms)");
			SetFailure(ExitRebuildTooSlow);
		}
#endif
	}

	m_bFinished = true;
	RequestExit(exitCode);

	char msg[256];
	sprintf_s(msg, "[TAA Test] finished: frames=%d captures=%d/%d exit=%d\n", m_Frame, written, expected, m_ExitCode);
	OutputDebugStringA(msg);

	if (m_Log)
	{
		fclose(m_Log);
		m_Log = nullptr;
	}
}


void FTemporalAATestDriver::DrainSelfTestLog(FSceneRenderer& Renderer)
{
	const std::vector<std::string> lines = Renderer.TakeSelfTestLog();
	if (lines.empty() || !m_bActive)
		return;

	// このフレームの BeginFrame 先頭で自己テストが走った。行をログへ ("# " コメント)
	if (m_Log)
	{
		for (const std::string& line : lines)
			fprintf(m_Log, "# %s\n", line.c_str());
		fflush(m_Log);
	}

	// -taatest 中の失敗は終了コード 1 (テストは最後まで走らせる)
	if (Renderer.GetTemporalAAStats().LastSelfTestFailures > 0)
	{
		SetFailure(ExitSelfTestFailed);
	}
}


bool FTemporalAATestDriver::IsCaptureFrame(int Frame) const
{
	return std::binary_search(m_CaptureFrames.begin(), m_CaptureFrames.end(), Frame);
}

std::string FTemporalAATestDriver::MakeCapturePath(int Frame) const
{
	// <out>/<scenario>_f<frame>.bmp
	const std::filesystem::path path = std::filesystem::path(m_OutDir) /
		(m_ScenarioName + "_f" + std::to_string(Frame) + ".bmp");
	return path.u8string();		// UTF-8 (FScreenshotCapture::Request の Path 規約。ANSI への縮退で別フォルダへ書かれないように)
}
