#include "Main.h"
#include "GameManager.h"
#include "Input.h"
#include "ActorClassRegistry.h"

GameManager* GameManager::m_Instance = nullptr;

static void LevelLog(const std::string& Text)
{
	OutputDebugStringA(("[Level] " + Text + "\n").c_str());
}

GameManager::GameManager(HWND hWnd, const wchar_t* CmdLine)
	: m_SelfInit(this)
	, m_hWnd(hWnd)
	, m_SceneRenderer(&m_RenderManager)
	, m_InputManager(hWnd)
	, m_TestDriver(CmdLine)
{
	// ---- アクタークラスの登録 (UClass 登録に相当。.level の Class= からスポーンするため) ----
	RegisterEngineActorClasses();

	// レベルは Begin で開く (-level / INI の StartupLevel / 既定の Picnic.level)。
	// それまでワールドは空
	m_CurrentLevel.Name = ULevel::UntitledLevelName;
	m_CurrentLevel.FilePath = ULevel::DefaultPathForName(m_CurrentLevel.Name);
}

GameManager::~GameManager()
{
	// 終了時に ImGui で編集したパラメータを自動保存 (CPU 値のみ)。
	// テストドライバ実行中は SetSaveEnabled(false) で何も書かない。
	m_SettingsManager.SaveCurrent();

	// 記録済み (最後の Present で実行済み) で未書き出しの F9 / ボタンのキャプチャを書き出す
	// (無ければ何もしない。テストドライバは Finish で書き出し済み)
	m_SceneRenderer.FlushScreenshots();

	m_RenderManager.WaitGPU();
}

void GameManager::Begin()
{
	// ---- 起動時に開くレベル: -level= (即時遷移の場合) → INI の [Level] StartupLevel → 既定の Picnic.level ----
	// (BeginPlay 前なので GPU 待ちは不要)
	{
		std::vector<std::string> candidates;
		if (!m_TestDriver.GetLevelOverride().empty() && m_TestDriver.GetLevelSwitchFrame() <= 0)
		{
			candidates.push_back(m_TestDriver.GetLevelOverride());
		}
		else
		{
			const std::string startup = SettingsManager::ReadStartupLevel();
			if (!startup.empty()) candidates.push_back(startup);
		}
		candidates.push_back(ULevel::DefaultLevelName);

		bool opened = false;
		for (const std::string& candidate : candidates)
		{
			ULevel level;
			if (!ResolveLevel(candidate, level))
			{
				LevelLog("startup level '" + candidate + "': no such .level file (" + ULevel::ResolvePath(candidate) + ")");
				continue;
			}
			if (BuildLevel(level))
			{
				m_CurrentLevel = level;
				opened = true;
				break;
			}
			LevelLog("failed to open startup level '" + candidate + "'");
		}

		if (!opened)
		{
			// 開けるレベルが無い (初回起動で Saved/Levels が無い等): 空の Untitled から始める
			LevelLog("no level could be opened; starting with an empty level");
			BuildUntitledLevel();
		}
	}

	m_World.BeginPlay();

	// 設定の永続化: コード初期値をスナップショット (Reset の戻り先) した後、
	// Saved/Config/EngineSettings.ini が存在すれば読み込んで適用する。
	// [Actor.N] は開いたレベルのアクターへ添字 + クラス名一致で重なる。
	m_SettingsManager.Initialize(&m_World, &m_SceneRenderer, &m_ImGuiManager);
	m_SettingsManager.SetStartupLevel(m_CurrentLevel.FilePath);

	// -savelevel=<path>: INI 適用後の状態を書き出す (検証用。ファイルを閉じて終了はしない)
	if (!m_TestDriver.GetSaveLevelPath().empty())
	{
		m_CurrentLevel.SaveToFile(m_World, m_TestDriver.GetSaveLevelPath());
	}

	// テストドライバ (-taatest): INI 適用後に設定を上書きし、INI 保存停止 /
	// 固定 dt / カメラ入力停止 / ログ作成を行う (通常起動では何もしない)
	m_TestDriver.OnBegin(m_World, m_SceneRenderer, m_SettingsManager);

	m_ImGuiManager.Start();

	UpdateWindowTitle();
}

void GameManager::Update()
{
	++m_FrameCount;

	// -levelframe=N: フレーム N の先頭で -level= のレベルへ入れ替える (実行時遷移の検証)
	if (m_TestDriver.GetLevelSwitchFrame() > 0 && m_FrameCount == m_TestDriver.GetLevelSwitchFrame() &&
		!m_TestDriver.GetLevelOverride().empty())
	{
		OpenLevel(m_TestDriver.GetLevelOverride());
	}

	// -exitframe=N: フレーム N の先頭で終了する (対話起動を自動終了させる検証用)
	if (m_TestDriver.GetExitFrame() > 0 && m_FrameCount == m_TestDriver.GetExitFrame())
	{
		PostQuitMessage(0);
	}

	// -destroyactor=<Label> (-destroyframe=N): フレーム N の先頭でラベル一致のアクターを
	// UWorld::DestroyActor する (Outliner Delete と同じ PendingKill 経路。実行時破棄の検証用)
	if (!m_TestDriver.GetDestroyActorLabel().empty() && m_FrameCount == m_TestDriver.GetDestroyActorFrame())
	{
		bool found = false;
		for (const auto& actor : m_World.GetActors())
		{
			if (actor->GetActorLabel() == m_TestDriver.GetDestroyActorLabel())
			{
				m_World.DestroyActor(actor.get());
				found = true;
				break;
			}
		}
		OutputDebugStringA(found ? "[GameManager] -destroyactor: actor destroyed\n"
			: "[GameManager] -destroyactor: actor label not found\n");
	}

	// 積まれたレベル遷移をフレームの先頭 (描画の外) で実行する
	if (m_PendingLevelOp != EPendingLevelOp::None)
	{
		PerformLevelTransition();
	}

	m_Time.Update();
	m_InputManager.Update();

	// F9: スクリーンショット (UI 無しのバックバッファ -> Saved/Screenshots/*.bmp)。
	// ImGui のテキスト入力 / アクティブ項目 (WantCaptureKeyboard) 中は無視。
	// テストドライバ実行中はキャプチャをドライバが管理するので無効。
	if (!m_TestDriver.IsActive() && !m_InputManager.IsKeyboardCapturedByUI() && Input::GetKeyTrigger(VK_F9))
	{
		m_SceneRenderer.RequestScreenshot("");
	}

	// テストドライバ: シナリオのカメラ / アクタートランスフォームとキャプチャ要求。
	// World.Tick より前に適用する (ASky::Tick がこのフレームのカメラ位置を追従するため)
	m_TestDriver.PreWorldTick(m_SceneRenderer);

	// APostProcessVolume はワールド内アクターになったので、
	// grain / EV 更新は World.Tick 内の Tick() で行われる。
	m_World.Tick(Time::GetDeltaTime());

	// 変更されたレンダーステート / トランスフォームをプロキシへ反映
	// (UWorld::SendAllEndOfFrameUpdates)
	m_World.SendAllEndOfFrameUpdates();

	// マウスの前フレームステート退避(クリックトリガーのエッジ検出用)。
	// 必ず全ゲームコードの入力読み取り後 = フレーム末尾で行うこと。
	m_InputManager.PostUpdate();
}

void GameManager::Draw()
{
	// ---- FSceneView 構築 (ゲーム側フェーズ) ----
	// アクティブカメラ + APostProcessVolume をフレームに 1 回だけ
	// 値スナップショットへ解決し、レンダラのパス列へ渡す。
	// 以後レンダラはゲームオブジェクトに一切触れない。
	const float aspectRatio =
		(float)m_RenderManager.GetBackBufferWidth() / m_RenderManager.GetBackBufferHeight();
	const FSceneView sceneView = m_World.CalcSceneView(aspectRatio);

	// FDeferredShadingSceneRenderer::Render に相当するパス列。
	m_SceneRenderer.BeginFrame();                                     // RHI 準備 + G-Buffer オープン + ImGui NewFrame
	m_SceneRenderer.RenderBasePass(m_World.GetScene(), sceneView);    // ビュー/環境定数 + プリミティブ -> G-Buffer
	m_SceneRenderer.RenderVelocities(m_World.GetScene());             // 動いたプリミティブのベロシティ -> Velocity (TAA / 可視化で必要な時のみ)
	m_SceneRenderer.RenderShadowDepths(m_World.GetScene(), sceneView);// CSM + ローカルシャドウ深度 -> シャドウマップ
	m_SceneRenderer.RenderLumenScene(m_World.GetScene());             // Lumen: カードキャプチャ + Surface Cache ライティング (Emissive 光源化)
	m_SceneRenderer.RenderLighting();                                 // LinearDepth + デファード -> SceneColor
	m_SceneRenderer.RenderTranslucency(m_World.GetScene());           // Translucent/Additive -> SceneColor (後→前フォワード合成)
	m_SceneRenderer.RenderPostProcessing();                           // SceneColor 履歴 (Lumen) -> DOF -> Temporal AA -> AutoExposure -> Bloom -> LUT -> Tonemap (+ スクリーンショットのコピー)
	if (!m_TestDriver.IsActive())
	{
		m_ImGuiManager.Draw();                                        // UI 構築 (描画は EndFrame 内)。テストドライバ実行中は構築しない
	}
	m_SceneRenderer.EndFrame();                                       // ImGui 描画 + Present

	// テストドライバ: ログ 1 行 / 最終フレームならキャプチャを書き出して終了要求
	m_TestDriver.PostFrame(m_SceneRenderer, m_RenderManager);
}

// ============================================================
//  レベル
// ============================================================

bool GameManager::ResolveLevel(const std::string& NameOrPath, ULevel& OutLevel) const
{
	if (NameOrPath.empty())
		return false;

	// 裸の名前 = Saved/Levels/<Name>.level、それ以外はパスそのまま。実在が必要
	ULevel level;
	level.FilePath = ULevel::ResolvePath(NameOrPath);
	level.Name = ULevel::NameFromPath(level.FilePath);
	if (!level.HasFile())
		return false;

	OutLevel = level;
	return true;
}

bool GameManager::BuildLevel(const ULevel& Level)
{
	// LoadIntoWorld は解析に成功してから全アクターを入れ替える (失敗時はワールド不変)
	if (!ULevel::LoadIntoWorld(m_World, Level.FilePath))
		return false;

	LevelLog("opened '" + Level.FilePath + "' (" + std::to_string(m_World.GetNumActors()) + " actors)");
	return true;
}

void GameManager::BuildUntitledLevel()
{
	m_World.DestroyAllActorsImmediate();

	// 雛形 (Saved/Levels/Basic.level) があればその内容から始める
	const std::string templatePath = ULevel::DefaultPathForName(ULevel::TemplateLevelName);
	if (ULevel::LoadIntoWorld(m_World, templatePath))
	{
		LevelLog("new level from template '" + templatePath + "' (" + std::to_string(m_World.GetNumActors()) + " actors)");
	}
	else
	{
		LevelLog("new empty level (no template " + templatePath + ")");
	}

	m_CurrentLevel.Name = ULevel::UntitledLevelName;
	m_CurrentLevel.FilePath = ULevel::DefaultPathForName(m_CurrentLevel.Name);
}

void GameManager::OpenLevel(const std::string& NameOrPath)
{
	if (NameOrPath.empty())
		return;
	m_PendingLevelOp = EPendingLevelOp::Open;
	m_PendingLevelTarget = NameOrPath;
}

void GameManager::NewLevel()
{
	m_PendingLevelOp = EPendingLevelOp::New;
	m_PendingLevelTarget.clear();
}

void GameManager::PerformLevelTransition()
{
	const EPendingLevelOp op = m_PendingLevelOp;
	const std::string target = m_PendingLevelTarget;
	m_PendingLevelOp = EPendingLevelOp::None;
	m_PendingLevelTarget.clear();

	// ---- 開くレベルを決める ----
	ULevel level;
	if (op == EPendingLevelOp::Open && !ResolveLevel(target, level))
	{
		LevelLog("cannot open '" + target + "' (no such .level file: " + ULevel::ResolvePath(target) + ")");
		return;
	}

	// ---- 入れ替え (FlushRenderingCommands → CleanupWorld → ロード) ----
	// 記録中のコマンドリストを実行して GPU 完了を待つ (前フレームの描画が参照するプロキシ / バッファを
	// 解放できるように。この時点のリストは Present 後のリセット直後なので通常は空)
	m_RenderManager.FlushAndResetCommandList();
	m_SettingsManager.OnPreLevelChange();			// カメラ操作設定の退避 / 古いポインタを捨てる
	m_ImGuiManager.ClearSelection();

	if (op == EPendingLevelOp::New)
	{
		BuildUntitledLevel();						// 雛形 Basic.level の内容 (無ければ空)、名前 Untitled
	}
	else if (BuildLevel(level))
	{
		m_CurrentLevel = level;
	}
	else
	{
		// 解析に失敗 (ワールドは入れ替わっていない): 今のレベルのまま続ける
		LevelLog("failed to open '" + target + "', keeping the current level");
	}
	m_bLevelDirty = false;

	// 入れ替え中に記録されたコマンド (アセットのアップロード / ベイク / 破棄に伴うコピー) を
	// ここで実行・完了させ、コマンドリストを空にしておく。これを省くと、このフレームの
	// BeginFrame 先頭の WaitGPU (スクリーンショットの ResolvePending 等) が遅延削除キューを
	// 全解放したとき、記録済みで未実行のコマンドが参照するリソースまで消えて
	// OBJECT_DELETED_WHILE_STILL_IN_USE → DEVICE_HUNG になる (2026-12-07 に Picnic→Basic で再現)
	m_RenderManager.FlushAndResetCommandList();

	m_World.RequestCameraCut();						// 新しいカメラ = 履歴無し
	m_SettingsManager.OnLevelChanged();				// PostProcessVolume / Camera ポインタ取り直し、Reset の戻り先をレベルの値に
	m_SettingsManager.SetStartupLevel(m_CurrentLevel.FilePath);
	m_TestDriver.OnLevelChanged(m_World);
	UpdateWindowTitle();
}

bool GameManager::SaveLevel()
{
	if (m_CurrentLevel.FilePath.empty())
		return false;

	const bool ok = m_CurrentLevel.SaveToFile(m_World, m_CurrentLevel.FilePath);
	if (ok)
	{
		m_bLevelDirty = false;
		UpdateWindowTitle();
	}
	return ok;
}

bool GameManager::SaveLevelAs(const std::string& LevelName)
{
	if (LevelName.empty())
		return false;

	ULevel level;
	level.Name = LevelName;
	level.FilePath = ULevel::DefaultPathForName(LevelName);

	if (!level.SaveToFile(m_World, level.FilePath))
		return false;

	m_CurrentLevel = level;
	m_bLevelDirty = false;
	m_SettingsManager.SetStartupLevel(m_CurrentLevel.FilePath);
	UpdateWindowTitle();
	return true;
}

void GameManager::MarkLevelDirty()
{
	if (!m_bLevelDirty)
	{
		m_bLevelDirty = true;
		UpdateWindowTitle();
	}
}

void GameManager::UpdateWindowTitle()
{
	if (m_hWnd == nullptr || m_TestDriver.IsActive())
		return;

	std::string title = "DX12 - " + m_CurrentLevel.Name;
	if (m_bLevelDirty) title += "*";
	if (!m_CurrentLevel.HasFile()) title += " (unsaved)";
	SetWindowTextA(m_hWnd, title.c_str());
}
