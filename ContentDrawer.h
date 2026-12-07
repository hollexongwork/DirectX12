#pragma once
#include <string>
#include <vector>
#include <functional>
#include <DirectXMath.h>

class UWorld;
class AActor;

// ============================================================
//  FContentDrawer
//  UE5 の Content Drawer (SContentBrowser + Content Drawer のトグル) に相当する
//  ImGui ウィンドウ。Ctrl+Space / Window メニューで開閉する。
//
//  表示対象 (全部ディスク上のファイル。アセットレジストリは無い):
//    - Asset/        メッシュ (.fbx / .gltf ...) / テクスチャ (.dds ...)
//    - Saved/Levels  レベル (.level)。Saved/ の他のフォルダ (ProceduralMesh の SDF キャッシュ等) も見える
//    - Shader/       HLSL と cso
//    - [Loaded Assets] 仮想フォルダ: FAssetManager のキャッシュに載っているもの (パス / 登録名)
//    - [Actor Classes] 仮想フォルダ: FActorClassRegistry に登録されたアクタークラス (UE の C++ Classes / Place Actors 相当)
//  種類は拡張子 (+ パスの慣例 / FAssetManager のキャッシュ) で判定し、UE 風に種類別の色帯を付ける。
//
//  操作:
//    - フォルダ   : ダブルクリックで移動。左のツリー / ブレッドクラム / パス入力 / 戻る・進む・上へ
//    - .level     : ダブルクリック or 右クリック > Open Level で GameManager::OpenLevel (次フレーム先頭で入れ替え)
//    - メッシュ   : ダブルクリック or 右クリック > Place in Level で AStaticMeshActor / ASkeletalMeshActor を
//                   スポーンしてメッシュを割り当てる (UE のドラッグ配置に相当)。
//                   右クリック > Assign to Selected Actor で選択アクターのメッシュを差し替える。
//                   Details の Static Mesh / Skeletal Mesh 行へドラッグ & ドロップ (payload = DragDropPayloadType) も可
//    - アクタークラス: ダブルクリック or Place in Level でスポーン (Outliner の Add と同じ)
//    - ビューポートへのドラッグ & ドロップ: アクタークラス / メッシュを ImGui ウィンドウの外 (ビューポート) で放すと、
//                   マウスのレイと地面 (y = 0) の交点にスポーンする (当たらなければカメラから 5 m 先)。HandleViewportDrop
//    - 全ファイル : 右クリック > Show in Explorer / Copy Path / Open (external)
//  検索 (現在フォルダ以下を再帰、部分一致) と種類フィルタ、タイル / リスト表示、タイルサイズ。
//
//  ディスクの再スキャンは開いたとき / Refresh / 2 秒ごと (Save Level As 後の .level も自動で現れる)。
//  ファイルの削除 / 改名 / 移動 / インポートはしない (エクスプローラで行う)。
// ============================================================

enum class EContentAssetType
{
	Folder,
	Level,			// .level
	StaticMesh,		// .fbx / .obj / .gltf / .glb / .dae (スケルタル / アニメーションと判定されなかったもの)
	SkeletalMesh,	// SKM_* / SK_* / FAssetManager のスケルタルキャッシュに載っているメッシュ
	Animation,		// Animation フォルダ / FAssetManager のアニメーションキャッシュに載っているファイル
	Texture,		// .dds / .png / .jpg / .tga / .bmp / .hdr
	Shader,			// .hlsl / .hlsli
	ShaderBinary,	// .cso
	DistanceField,	// .mdf (Saved/ProceduralMesh / Asset/Model の SDF キャッシュ)
	Config,			// .ini
	ActorClass,		// FActorClassRegistry のクラス (仮想フォルダ @Actors。ファイルではない)
	Other,
	Count
};

struct FContentItem
{
	std::string        Path;		// リポジトリ相対 (区切りは '/')。例 "Asset/Model/cube.fbx"。仮想項目は "@..." で始まる
	std::string        Name;		// ファイル名 (拡張子込み) / 登録名
	EContentAssetType  Type = EContentAssetType::Other;
	bool               bDirectory = false;
	unsigned long long Size = 0;	// バイト (ファイルのみ)
	bool               bLoaded = false;	// FAssetManager のキャッシュに載っている
	std::string        LoadedKind;		// 仮想フォルダ用: "StaticMesh" / "Texture" / ... (ディスク項目は空)
	std::string        ClassName;		// ActorClass 項目: FActorClassRegistry のクラス名 ("ACat")
};

class FContentDrawer
{
public:
	// Details 等へのドラッグ & ドロップのペイロード種別 (中身 = NUL 終端のパス文字列)
	static const char* DragDropPayloadType;		// "CONTENT_DRAWER_ASSET"

	// 描画側 (ImGuiManager) が渡すコンテキスト
	struct FContext
	{
		UWorld* World = nullptr;
		AActor* SelectedActor = nullptr;
		std::function<void(AActor*)> SelectActor;	// スポーン / 差し替え後に Details の対象にする
	};

	FContentDrawer();

	// ウィンドウ本体 (pOpen が false になったら閉じる)。毎フレーム呼ぶ
	void Draw(bool* pOpen, const FContext& Ctx);

	// ビューポートへのドロップ (ImGui のルートで、全ウィンドウの後に毎フレーム呼ぶ。ドロワーが閉じていても害は無い)。
	// Content Drawer からドラッグ中のアクタークラス / メッシュを ImGui ウィンドウの外で放したら、マウスのレイと
	// 地面 (y = 0) の交点 (無ければカメラの 5 m 先) にスポーンして選択する。ドラッグ中はカーソル脇にヒントを描く
	void HandleViewportDrop(const FContext& Ctx);

	// 次の Draw で必ず再スキャンする (開いた直後 / レベル保存後など)
	void InvalidateScan() { m_bScanDirty = true; }
	// 次の Draw でウィンドウにフォーカスを移す (Ctrl+Space で開いたとき)
	void RequestFocus() { m_bRequestFocus = true; }

	// スキャン結果から種類で抽出 (Details の Browse 用。必要なら再スキャンする)
	void GetFilesOfType(EContentAssetType Type, std::vector<std::string>& OutPaths);

	// ---- 分類 / 表示 ----
	static EContentAssetType ClassifyPath(const std::string& Path);
	static const char*       GetTypeName(EContentAssetType Type);		// "Static Mesh" 等
	static const char*       GetTypeAbbreviation(EContentAssetType Type);	// タイルの中央に出す短縮名 "SM" 等
	static unsigned int      GetTypeColor(EContentAssetType Type);		// ImU32 (ABGR)
	static bool              IsMeshType(EContentAssetType Type) { return Type == EContentAssetType::StaticMesh || Type == EContentAssetType::SkeletalMesh; }

	// ---- アクション (ImGuiManager の Details からも使う) ----
	// メッシュをレベルに置く: AStaticMeshActor / ASkeletalMeshActor をスポーンして割り当てる。失敗なら nullptr。
	// Location が null ならカメラの前 3 m、指定があればそこ
	static AActor* PlaceMeshInLevel(const std::string& Path, EContentAssetType Type, const FContext& Ctx, const DirectX::XMFLOAT3* Location = nullptr);
	// アクタークラスをレベルに置く (UWorld::SpawnActorByClassName。Outliner の Add と同じ)。未登録なら nullptr
	static AActor* PlaceActorClassInLevel(const std::string& ClassName, const FContext& Ctx, const DirectX::XMFLOAT3* Location = nullptr);
	// スポーン後の共通処理: 位置 (Location 指定 or カメラ前)、選択、レベルをダーティに
	static void    FinishPlacement(AActor* Actor, const FContext& Ctx, const DirectX::XMFLOAT3* Location);
	// マウス位置 (ピクセル) からのレイを地面 (y = 0) と交差させる。当たらなければカメラの FallbackDistance 先。カメラが無ければ false
	static bool    ComputeViewportDropLocation(UWorld* World, float MouseX, float MouseY, float DisplayW, float DisplayH,
		DirectX::XMFLOAT3& OutLocation, float FallbackDistance = 5.0f);
	// 選択アクターのメッシュを差し替える (UStaticMeshComponent / USkeletalMeshComponent を持つとき)。差し替えたら true
	static bool    AssignMeshToActor(const std::string& Path, EContentAssetType Type, AActor* Actor);
	static bool    CanAssignMeshToActor(EContentAssetType Type, const AActor* Actor);
	// 新しいアクターをカメラの前 3 m に置く (Outliner の Add と同じ規則)
	static void    PlaceInFrontOfCamera(UWorld* World, AActor* Actor);

	static void ShowInExplorer(const std::string& Path);
	static void OpenExternal(const std::string& Path);
	static std::string ToAbsolutePath(const std::string& RelativePath);

private:
	struct FFolderNode
	{
		std::string Path;	// "" = ルート
		std::string Name;
		std::vector<FFolderNode> Children;
	};

	// ---- スキャン結果 ----
	FFolderNode               m_Root;
	std::vector<FContentItem> m_Files;		// 全ファイル (フォルダは含まない)
	double                    m_LastScanTime = -1.0;
	bool                      m_bScanDirty = true;

	// ---- ナビゲーション ----
	std::string              m_CurrentPath;			// "" = ルート、"@Loaded" / "@Actors" = 仮想フォルダ
	std::vector<std::string> m_History;
	int                      m_HistoryIndex = -1;
	char                     m_PathEditBuffer[512] = {};
	bool                     m_bPathEditFocus = false;

	// ---- フィルタ / 表示 ----
	char  m_SearchBuffer[128] = {};
	bool  m_TypeFilter[(int)EContentAssetType::Count];
	bool  m_bTileView = true;
	float m_TileSize = 96.0f;
	float m_TreeWidth = 220.0f;
	bool  m_bAutoHide = false;			// UE の Content Drawer と同じくフォーカスを失ったら閉じる
	bool  m_bWasFocused = false;
	bool  m_bRequestFocus = false;
	std::string m_SelectedPath;
	std::string m_StatusText;				// 下部に出す直前のアクション結果

	// ---- 内部 ----
	void ScanIfNeeded();
	void Scan();
	static void ScanDirectory(const std::string& RelativeDir, FFolderNode& Node, std::vector<FContentItem>& OutFiles);
	void RefreshLoadedFlags();

	void NavigateTo(const std::string& Path, bool bPushHistory = true);
	bool FolderExists(const std::string& Path) const;
	const FFolderNode* FindFolder(const std::string& Path) const;

	void DrawToolbar(const FContext& Ctx);
	void DrawBreadcrumbs();
	void DrawFolderTree(const FFolderNode& Node, int Depth);
	void DrawAssetView(const FContext& Ctx);
	void CollectVisibleItems(std::vector<const FContentItem*>& OutItems, std::vector<FContentItem>& Storage);
	void DrawTile(const FContentItem& Item, const FContext& Ctx, float Size);
	void DrawListRow(const FContentItem& Item, const FContext& Ctx);
	void HandleItemInteraction(const FContentItem& Item, const FContext& Ctx, bool bActivated);	// ダブルクリック / コンテキストメニュー / ドラッグ
	void DrawItemContextMenu(const FContentItem& Item, const FContext& Ctx);
	void ActivateItem(const FContentItem& Item, const FContext& Ctx);		// ダブルクリック (既定の操作)
	bool PassesFilter(const FContentItem& Item, bool bRecursive) const;
};
