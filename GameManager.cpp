#include "Main.h"
#include "GameManager.h"
#include "Input.h"
#include "Levels.h"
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
	// ---- クラス / レベルの登録 (UClass 登録 + マップ一覧に相当) ----
	RegisterEngineActorClasses();
	RegisterEngineLevels();

	// ---- 既定のコードレベル (登録順の先頭) を組む (フォールバック) ----
	// Begin で -level / INI の StartupLevel が別のレベルを指していれば入れ替える
	// (BeginPlay 前なので GPU 待ちは不要)
	ULevel level;
	if (ResolveLevel(FLevelRegistry::GetDefaultLevelName(), level))
	{
		BuildLevel(level);
		m_CurrentLevel = level;
	}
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
	// ---- 起動時に開くレベル: -level= (即時遷移の場合) → INI の [Level] StartupLevel ----
	{
		std::string startup;
		if (!m_TestDriver.GetLevelOverride().empty() && m_TestDriver.GetLevelSwitchFrame() <= 0)
		{
			startup = m_TestDriver.GetLevelOverride();
		}
		else
		{
			startup = SettingsManager::ReadStartupLevel();
		}

		ULevel level;
		if (!startup.empty() && ResolveLevel(startup, level))
		{
			if (level.Name != m_CurrentLevel.Name || level.FilePath != m_CurrentLevel.FilePath)
			{
				if (BuildLevel(level))
				{
					m_CurrentLevel = level;
				}
				else
				{
					// 読めなければ既定のコードレベルに戻す
					LevelLog("failed to open startup level '" + startup + "', falling back to the default code level");
					ULevel fallback;
					if (ResolveLevel(FLevelRegistry::GetDefaultLevelName(), fallback))
					{
						BuildLevel(fallback);
						m_CurrentLevel = fallback;
					}
				}
			}
		}
		else if (!startup.empty())
		{
			LevelLog("startup level '" + startup + "' is neither a registered code level nor an existing .level file (ignored)");
		}
	}

	m_World.BeginPlay();

	// 設定の永続化: コード初期値をスナップショット (Reset の戻り先) した後、
	// Saved/Config/EngineSettings.ini が存在すれば読み込んで適用する。
	// [Actor.N] は開いたレベルのアクターへ添字 + クラス名一致で重なる。
	m_SettingsManager.Initialize(&m_World, &m_SceneRenderer, &m_ImGuiManager);
	m_SettingsManager.SetStartupLevel(m_CurrentLevel.IsCodeLevel() ? m_CurrentLevel.Name : m_CurrentLevel.FilePath);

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

	ULevel level;

	if (!ULevel::LooksLikePath(NameOrPath) && FLevelRegistry::IsRegistered(NameOrPath))
	{
		// コードレベル名: C++ + (あれば) Saved/Levels/<Name>.level
		level.Name = NameOrPath;
		level.FilePath = ULevel::DefaultPathForName(NameOrPath);
		level.bCodeLevel = true;
	}
	else
	{
		// パス: 拡張子抜きのファイル名が登録済みならコードレベル (値はそのファイルから)、
		// そうでなければファイルだけのレベル (実在が必要)
		std::string path = NameOrPath;
		if (!ULevel::LooksLikePath(path))
		{
			path = ULevel::DefaultPathForName(path);	// 未登録の裸の名前 = Saved/Levels/<Name>.level
		}
		level.Name = ULevel::NameFromPath(path);
		level.FilePath = path;
		level.bCodeLevel = FLevelRegistry::IsRegistered(level.Name);

		if (!level.bCodeLevel && !level.HasFile())
			return false;
	}

	OutLevel = level;
	return true;
}

bool GameManager::BuildLevel(const ULevel& Level)
{
	m_World.DestroyAllActorsImmediate();

	if (Level.IsCodeLevel())
	{
		if (!FLevelRegistry::Spawn(m_World, Level.Name))
			return false;

		// 同名の .level があれば値を重ねる (エディタで Add した分もスポーンされる)
		if (Level.HasFile())
		{
			ULevel::ApplyFileToWorld(m_World, Level.FilePath);
		}
		LevelLog("opened code level '" + Level.Name + "' (" + Level.GetKindLabel() + ", " +
			std::to_string(m_World.GetNumActors()) + " actors)");
		return true;
	}

	if (!ULevel::LoadIntoWorld(m_World, Level.FilePath))
		return false;

	LevelLog("opened level file '" + Level.FilePath + "' (" + std::to_string(m_World.GetNumActors()) + " actors)");
	return true;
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
	if (op == EPendingLevelOp::Open)
	{
		if (!ResolveLevel(target, level))
		{
			LevelLog("cannot open '" + target + "' (not a registered code level and no such .level file)");
			return;
		}
	}
	else
	{
		// 新規: 雛形 "Basic" の構成、名前 "Untitled" のファイルだけのレベル (Save As で名前を付ける)
		level.Name = "Untitled";
		level.FilePath = ULevel::DefaultPathForName(level.Name);
		level.bCodeLevel = false;
	}

	// ---- 入れ替え (FlushRenderingCommands → CleanupWorld → ロード) ----
	// 記録中のコマンドリストを実行して GPU 完了を待つ (前フレームの描画が参照するプロキシ / バッファを
	// 解放できるように。この時点のリストは Present 後のリセット直後なので通常は空)
	m_RenderManager.FlushAndResetCommandList();
	m_SettingsManager.OnPreLevelChange();			// カメラ操作設定の退避 / 古いポインタを捨てる
	m_ImGuiManager.ClearSelection();

	bool ok;
	if (op == EPendingLevelOp::New)
	{
		m_World.DestroyAllActorsImmediate();
		FLevelRegistry::Spawn(m_World, "Basic");	// 雛形 (未登録なら空のレベル)
		ok = true;
	}
	else
	{
		ok = BuildLevel(level);
		if (!ok)
		{
			// 読めなかった: ワールドは空なので既定のコードレベルへ戻す
			LevelLog("failed to open '" + target + "', reopening the default code level");
			ULevel fallback;
			if (ResolveLevel(FLevelRegistry::GetDefaultLevelName(), fallback))
			{
				BuildLevel(fallback);
				level = fallback;
			}
		}
	}

	m_CurrentLevel = level;
	m_bLevelDirty = false;

	// 入れ替え中に記録されたコマンド (アセットのアップロード / ベイク / 破棄に伴うコピー) を
	// ここで実行・完了させ、コマンドリストを空にしておく。これを省くと、このフレームの
	// BeginFrame 先頭の WaitGPU (スクリーンショットの ResolvePending 等) が遅延削除キューを
	// 全解放したとき、記録済みで未実行のコマンドが参照するリソースまで消えて
	// OBJECT_DELETED_WHILE_STILL_IN_USE → DEVICE_HUNG になる (2026-12-07 に Picnic→Basic で再現)
	m_RenderManager.FlushAndResetCommandList();

	m_World.RequestCameraCut();						// 新しいカメラ = 履歴無し
	m_SettingsManager.OnLevelChanged();				// PostProcessVolume / Camera ポインタ取り直し、Reset の戻り先をレベルの値に
	m_SettingsManager.SetStartupLevel(m_CurrentLevel.IsCodeLevel() ? m_CurrentLevel.Name : m_CurrentLevel.FilePath);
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
	// C++ に同名のレベルがあればコードレベル (次に開くとき C++ + このファイル)、無ければファイルだけのレベル
	level.bCodeLevel = FLevelRegistry::IsRegistered(LevelName);

	if (!level.SaveToFile(m_World, level.FilePath))
		return false;

	m_CurrentLevel = level;
	m_bLevelDirty = false;
	m_SettingsManager.SetStartupLevel(m_CurrentLevel.IsCodeLevel() ? m_CurrentLevel.Name : m_CurrentLevel.FilePath);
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
	title += std::string(" (") + m_CurrentLevel.GetKindLabel() + ")";
	SetWindowTextA(m_hWnd, title.c_str());
}
