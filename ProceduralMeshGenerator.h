#pragma once
#include "RenderManager.h"

#include <vector>
#include <functional>

// ============================================================
//  ProceduralMeshGenerator
//  CPU 側でプロシージャルにメッシュ (頂点 / インデックス列) を
//  生成するユーティリティ。UProceduralMeshComponent の
//  FProcMeshSection + KismetProceduralMeshLibrary
//  (CalculateTangentsForMesh 等) に相当する。
//
//  生成結果 (FProceduralMeshData) は FBXModel::BuildFromProceduralMesh
//  で GPU バッファ化され、FBX 由来のメッシュと同じ経路
//  (Mesh Distance Field / DXR BLAS / フラスタム境界) で描画される。
//  FAssetManager::CreateProceduralMesh が名前キーで共有キャッシュする。
//
//  規約:
//    - 座標系は左手 Y-up (FBX ロードと同じ aiProcess_ConvertToLeftHanded 後の空間)
//    - 表面は時計回り (RenderManager の FrontCounterClockwise = FALSE)。
//      幾何法線 = cross(v1 - v0, v2 - v0) が外向きになる巻き順
//    - 接線は +U 方向、従法線はシェーダ側で cross(N, T) として再構成される
//      (BasePassCommon.hlsl BuildTBN) ため、各ジェネレータは
//      dP/dV = cross(N, dP/dU) となる UV パラメータ化を採る (右手系ハンドネス)。
//      ComputeTangents は負ハンドネスの頂点数を返すので検証に使える
//    - 寸法の単位はメートル (シーンの既存アセットと同じ)
// ============================================================

// ------------------------------------------------------------
//  FProceduralMeshSection
//  FProcMeshSection 相当。1 サブセット (= 1 マテリアルスロット) 分の
//  三角形リスト。インデックスは 32bit、頂点は VERTEX_3D と同レイアウト。
// ------------------------------------------------------------
struct FProceduralMeshSection
{
	std::vector<VERTEX_3D>    Vertices;
	std::vector<unsigned int> Indices;
	unsigned int              MaterialIndex = 0;

	// Mesh Distance Field のベイクに三角形を含めるか。葉カードのような
	// 開いた面は (レイ交差の偶奇で符号を決める) SDF の内外判定を乱すので
	// false にする。描画 / シャドウ / BLAS には関係しない
	bool                      bAffectDistanceField = true;

	bool         IsEmpty() const { return Vertices.empty() || Indices.size() < 3; }
	unsigned int GetNumTriangles() const { return static_cast<unsigned int>(Indices.size() / 3); }
};

// ------------------------------------------------------------
//  FProceduralMeshData
//  複数セクションをまとめたメッシュ 1 体分。FBXModel の
//  サブセット列に 1:1 で対応する。
// ------------------------------------------------------------
struct FProceduralMeshData
{
	std::vector<FProceduralMeshSection> Sections;

	bool         IsEmpty() const;
	unsigned int GetNumVertices() const;
	unsigned int GetNumTriangles() const;

	// 単一セクションからの構築ヘルパ
	static FProceduralMeshData FromSection(FProceduralMeshSection Section);

	// 頂点位置 + インデックスの FNV-1a ハッシュ (Distance Field
	// キャッシュのキーなど、ジオメトリ同一性の判定に使う)
	unsigned long long ComputeGeometryHash() const;
};

// ------------------------------------------------------------
//  FProceduralNoise
//  シード付き Perlin ノイズ (改良版 Perlin, 2D / 3D) と fBm。
//  Terrain / Rock ジェネレータの変位ソース。
// ------------------------------------------------------------
class FProceduralNoise
{
private:
	unsigned char m_Perm[512];

	static float Fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
	static float Lerp(float a, float b, float t) { return a + (b - a) * t; }
	static float Grad(int hash, float x, float y, float z);

public:
	explicit FProceduralNoise(unsigned int Seed = 0);

	// [-1, 1] の Perlin ノイズ
	float Noise2D(float x, float y) const;
	float Noise3D(float x, float y, float z) const;

	// fBm (fractal Brownian motion)。各オクターブの振幅合計で正規化し
	// おおむね [-1, 1] に収める
	float FBM2D(float x, float y, unsigned int Octaves, float Lacunarity, float Persistence) const;
	float FBM3D(float x, float y, float z, unsigned int Octaves, float Lacunarity, float Persistence) const;

	// リッジマルチフラクタル (Musgrave)。オクターブごとに n = 1 - |noise| の尖った山を
	// n² x 重み (= saturate(Gain x 前のオクターブの n²)) で重ね、山の上ほど細部を足す。
	// 振幅合計で正規化した [0, 1] (尾根が 1)
	float Ridged2D(float x, float y, unsigned int Octaves, float Lacunarity, float Persistence, float Gain = 2.0f) const;
};

// ------------------------------------------------------------
//  ジェネレータのパラメータ
// ------------------------------------------------------------

// 地形 (ハイトフィールド)。XZ 平面のグリッドを fBm で Y 方向に変位する。
// 原点を中心に FlatRadius の円内は高さ 0 に保ち、その外側 FlatFalloff の幅で
// smoothstep により本来の高さへ戻す (既存の地上の小物を平地に残すため)
struct FProceduralTerrainParams
{
	float        Width = 20.0f;			// X 方向の全長 (m)
	float        Depth = 20.0f;			// Z 方向の全長 (m)
	unsigned int SubdivisionsX = 64;	// X 方向の分割数 (クアッド数)
	unsigned int SubdivisionsZ = 64;	// Z 方向の分割数
	float        HeightScale = 2.0f;	// fBm [-1,1] -> 高さ (m)
	float        Frequency = 0.15f;		// ノイズ周波数 (1/m)
	unsigned int Octaves = 5;
	float        Lacunarity = 2.0f;
	float        Persistence = 0.5f;
	unsigned int Seed = 1;
	XMFLOAT2     NoiseOffset = { 0.0f, 0.0f };	// ノイズ空間のオフセット (m)。同じ Seed で地形をずらす
	XMFLOAT2     UVTiling = { 4.0f, 4.0f };		// テクスチャ繰り返し回数 (地形全体に対して)

	// 平坦化マスク (FlatRadius = 0 で無効)
	float        FlatRadius = 0.0f;		// 原点からこの半径内は高さ 0 (m)
	float        FlatFalloff = 0.0f;	// 平坦域の外側で高さを戻す幅 (m)

	// ---- v2: ドメインワーピング ----
	// ノイズ空間の座標を低周波 fBm でずらし、格子状の規則性を消す。
	// WarpStrength はノイズ空間の単位 (1 = 1 / Frequency m)。0 で無効
	float        WarpStrength = 0.0f;
	float        WarpScale = 0.5f;		// ワープ用 fBm の周波数 (基本 Frequency に対する比)

	// ---- v2: 尾根 (リッジマルチフラクタル) ----
	// 丘 (fBm) に尾根の山を RidgeHeight (m) で足す。低周波 fBm のマスク
	// (RidgeMaskThreshold ± RidgeMaskSoftness の smoothstep) で山地と平野を分ける。
	// RidgeHeight = 0 で無効
	float        RidgeHeight = 0.0f;
	float        RidgeFrequency = 0.006f;	// 1/m
	unsigned int RidgeOctaves = 5;
	float        RidgeMaskFrequency = 0.004f;	// 1/m
	float        RidgeMaskThreshold = 0.0f;		// マスク fBm [-1, 1] のしきい値 (小さいほど山地が広い)
	float        RidgeMaskSoftness = 0.4f;		// しきい値の両側の遷移幅

	// ---- v2: テラス (段丘) ----
	// 高さを TerraceHeight (m) ごとの段に丸める。Sharpness 0 = 線形 (無効と同じ)、1 = 垂直の段
	float        TerraceHeight = 0.0f;
	float        TerraceSharpness = 0.7f;

	// ---- v2: 水食 (粒子法、Hans Beyer) ----
	// 格子の高さに対する後処理。雨粒を落として斜面を削り、谷に堆積させる。
	// ErosionDroplets = 0 で無効。Strength は削り / 堆積の速さ、Radius は削る半径 (セル)
	unsigned int ErosionDroplets = 0;
	float        ErosionStrength = 0.5f;
	unsigned int ErosionRadius = 3;

	// ---- v5: 形を自然にする (解析部) ----
	// 尾根: リッジ信号 [0, 1] (平均 ~0.6) から RidgeBaseline を引いて 0 で切り、残りを [0, 1] に伸ばす。
	// 0 だと従来 (山地全体が RidgeHeight の半分ほど持ち上がる)、0.5 前後で尾根の稜線だけが立つ
	float        RidgeBaseline = 0.0f;
	// 谷の平坦化: |h| を (HeightScale + RidgeHeight) で正規化して (1 + ValleyFlattening) 乗する。
	// 低い所ほど縮むので谷底と平野が平らになり、山だけが尖る (0 = 無効)
	float        ValleyFlattening = 0.0f;
	// 平地の不整形化: FlatRadius を方位ごとに fBm で外側へだけ伸ばす (半径 x [1, 1 + FlatIrregularity])。
	// 中の小物は常に平地に残る (0 = 正円)
	float        FlatIrregularity = 0.0f;

	// ---- v5: 傾斜依存の細部 (格子の後処理、水食の前) ----
	// DetailFrequency の fBm x DetailHeight を足す。振幅は傾斜で変え、平らな所では (1 - DetailSlopeBias) 倍
	// (平野は静か、斜面はごつごつ)。DetailHeight = 0 で無効
	float        DetailHeight = 0.0f;
	float        DetailFrequency = 0.15f;	// 1/m
	unsigned int DetailOctaves = 3;
	float        DetailSlopeBias = 0.7f;

	// ---- v5: 熱侵食 (Musgrave。水食の後) ----
	// 隣接セルとの高低差が安息角 TalusAngle (度) を超える分の ThermalRate 倍を低い側へ崩す。
	// 急な崖を安息角まで寝かせ、裾に崖錐を積む。ThermalIterations = 0 で無効
	unsigned int ThermalIterations = 0;
	float        TalusAngle = 35.0f;
	float        ThermalRate = 0.5f;

	// ---- v5: 流量 (D8 の流域面積) と河道の掘り込み (熱侵食の後) ----
	// 各セルから最急降下で水を流して通過セル数 A を数え、A >= FlowThreshold のセルを
	// FlowCarveDepth x (log A の正規化)^0.7 だけ掘る (3x3 の平滑 2 回で幅を持たせる)。
	// 正規化した流量 [0, 1] は BuildTerrainHeightmap の OutFlow にも返し、CreateTerrain が
	// 砂の重み (FlowSandAmount 倍) に使う。FlowCarveDepth = 0 かつ FlowSandAmount = 0 で無効
	float        FlowThreshold = 50.0f;		// セル
	float        FlowCarveDepth = 0.0f;		// m
	float        FlowSandAmount = 0.0f;

	// ---- v6: 河川侵食 (stream power。解析部の直後、細部 / 水食より前) ----
	// 隆起 U と河川侵食 E = K A^m S (A = 流域のセル数、S = 流下先への勾配) を Braun & Willett (2013) の
	// 陰的解法で FluvialIterations 回反復し、尾根から海まで分岐してつながる樹枝状の谷を作る。
	// 高さは [0, 1] に正規化して処理し (係数は HeightScale に依らない)、隆起は解析部の高さに比例
	// (FluvialUplift x (0.05 + 0.95 x 正規化高さ)) させるので山地が山地のまま谷が刻まれる。
	// 反復ごとに窪地を埋め (priority flood。湖は堆積で平らになる)、斜面拡散 FluvialDiffusion で尾根を丸める。
	// 格子の外側 FluvialPadding セルを解析部で延長して計算し、その外周を固定 (基準面) にするので
	// 端の影響は見える範囲に入らない。bSeaLevel なら SeaLevel (m) 以下を海面に揃える。FluvialIterations = 0 で無効
	unsigned int FluvialIterations = 0;
	float        FluvialUplift = 0.003f;		// 正規化高さ / 反復 (最高点)
	float        FluvialErosion = 0.05f;			// K (A はセル数、S は正規化高さ / セル)
	float        FluvialExponent = 0.5f;		// m
	float        FluvialDiffusion = 0.03f;		// [0, 0.2]
	bool         bSeaLevel = false;
	float        SeaLevel = -2.0f;				// m

	// ---- v7: 海岸 (解析部 + 後処理) ----
	// 海岸線の符号付き距離 d = dot((x, z), (cos CoastAngle, sin CoastAngle)) - CoastDistance + 湾 / 岬のノイズ
	// (陸が負、海が正)。解析部で陸を海へ向けて CoastDrop だけ下げ (幅 2 CoastRampWidth の smoothstep)、
	// bSeaLevel なら海側は SeaLevel から ShelfWidth で ShelfDepth まで下る棚より高くならないよう抑える。
	// 河川侵食 (bSeaLevel): 海に繋がる海面下のセルは基準面として固定、陸は SeaLevel + CoastPlainSlope x 海からの距離 より下へ削れない
	// (床が無いと海沿いの低地が全て海面の平面になる)。
	// 後処理 (bSeaLevel のとき、bCoast に関係なく): 波食 (汀線から WaveReach 以内で SeaLevel + WaveHeight 以下の
	// 急な所を海面下まで削る = 崖の裾、反復で崖が後退する)、砂浜 (汀線から BeachWidth 以内の緩い所を
	// 勾配 BeachSlope の浜に埋める。海側は 2 倍の勾配で浅く続く)、海底 (海面以下の起伏を 3x3 平滑 2 回を
	// 基準に SeabedRelief 倍へ圧縮し、MaxDepth で止める。v6 の「海面で平らに潰す」の置き換え)。
	// 崖 + 平坦な浜 (bCoast かつ CliffBeachWidth > 0、熱侵食の後): 汀線 (解析の d = 0) から CliffBeachWidth 以内の陸を
	// 「SeaLevel + 0.3 m + BeachSlope x 汀線からの距離」の浜の面より高くしない。台地はその内側の縁で垂直に切れて
	// 崖になり、河川侵食で浜の面より低く削れていた谷は崖の切れ目として残る (ノルマンディー型の海岸)。縁は 3 セル幅
	bool         bCoast = false;
	float        CoastAngle = 45.0f;			// 度 (0 = +X、90 = +Z。海の方向)
	float        CoastDistance = 70.0f;			// m (原点から汀線まで)
	float        CoastRampWidth = 40.0f;		// m
	float        CoastDrop = 8.0f;				// m
	float        CoastNoiseFrequency = 0.01f;	// 1/m
	float        CoastNoiseAmplitude = 20.0f;	// m
	float        CoastPlainSlope = 0.02f;		// 河川侵食で陸が海面まで削れ切らないための床の勾配 (海からの距離 x これ)
	float        ShelfWidth = 40.0f;			// m
	float        ShelfDepth = 6.0f;				// m
	float        MaxDepth = 12.0f;				// m
	float        SeabedRelief = 0.3f;
	unsigned int WaveErosionIterations = 10;
	float        WaveReach = 6.0f;				// m
	float        WaveHeight = 1.0f;				// m
	float        BeachWidth = 30.0f;			// m
	float        BeachSlope = 0.05f;
	float        EstuaryWidth = 10.0f;			// m。河口: 河道の重みを汀線から沖へこの距離で減衰させて伸ばし、海底を FlowCarveDepth で掘る (砂も続く)。0 で無効
	float        CliffBeachWidth = 0.0f;		// m。崖の足元から汀線までの平坦な浜の幅 (崖 + 浜の海岸)。0 で無効
	// 崖 + 浜の細部 (CliffBeachWidth > 0 のとき):
	float        CliffNoiseFrequency = 0.02f;	// 1/m。崖線だけに足す高周波の湾 / 岬 (汀線は湾ノイズのまま)
	float        CliffNoiseAmplitude = 0.0f;	// m。0 で無効
	float        BeachUpperWidth = 0.0f;		// m。崖の足元側の急な浜の幅 (0 で BeachSlope 1 本の面)
	float        BeachUpperSlope = 0.04f;		// その勾配 (汀線側の干潟は BeachSlope)
	float        BeachRelief = 0.0f;			// m。干潟の微地形 (汀線に平行な砂州と水路) の振幅。崖の足元 20 m と汀線 10 m で弱める。0 で無効
	float        CliffSlopeNoise = 0.0f;		// 0..1。崖の切り口の幅 (3 セル) を低周波ノイズで最大 4 倍まで広げ、垂直〜60 度の崖を混ぜる。0 で一定
	float        CliffTopRound = 0.0f;			// m。崖の上端をこの半径で丸める (土の被り)。崖の高さが 4 倍未満の所は弱める。0 で無効
	float        CliffStackDensity = 0.0f;		// 0..1。崖の足元 40 m 以内に切らずに残す岩柱 / 崩落岩塊 (高さは崖の 7 割) の密度。0 で無効
	float        CliffTalusHeight = 0.0f;		// m。崖の足元の崖錐 (35 度の裾) の高さ。ノイズで途切れ、低い崖では小さくなる。0 で無効
	float        ShorePlatformWidth = 0.0f;		// m。崖の足元からこの幅は砂ではなく岩の波食台 (面は浜の縦断面のまま、微地形なし、岩レイヤー)。0 で無効
	float        BeachBermHeight = 0.0f;		// m。波食台の海側に置く礫の堤 (岩 5 割 + 砂) の高さ。谷の出口では波食台と共に消える。0 で無効
	float        BeachBermWidth = 10.0f;		// m。礫の堤の幅
	float        BeachStreamDepth = 0.0f;		// m。崖線で切れた川を浜で掘り直す深さ (河道の重み x 浜の上。蛇行ノイズと幅の揺らぎで網状、汀線に小さな扇状地)。0 で無効
	float        BeachStreamWidth = 6.0f;		// m。その水路の幅
	float        DuneHeight = 0.0f;				// m。崖が低い所 (谷の出口) の浜の奥に汀線と平行な砂丘の列 (間隔 15 m)。川の跡は避ける。0 で無効
	float        DuneWidth = 40.0f;				// m。砂丘帯の幅 (崖の足元から)
	// 7b: 濡れた砂 / 漂着物の帯 (bSeaLevel のとき。頂点カラー α = 濡れ、礫の重みに漂着物)
	float        WetSandHeight = 0.0f;			// m。海面からこの高さまでの砂を濡らす (α に焼く。潮位線 = 海面 + この高さ)。0 で無効
	float        WetSandDistance = 80.0f;		// m。汀線 (海面以下のセル) からこの距離で濡れが消える
	float        StrandlineAmount = 0.0f;		// 0..1。潮位線 (海面 + WetSandHeight) に沿う漂着物 / 礫の帯 (礫レイヤー) の濃さ。0 で無効

	// ---- v3: マテリアルレイヤー (傾斜 / 高さで草 / 岩 / 砂の重みを頂点カラーに焼く) ----
	// bLayerBlend = true のとき頂点カラー = (レイヤー 0 = 草, 1 = 岩, 2 = 砂, 濡れ) の重み。
	// レイヤー 3 (礫: 堤 / 漂着物の帯) の重みは 1 - (草 + 岩 + 砂) (線形補間でも保たれる)。
	// ATerrain が UStaticMeshComponent の FTerrainLayerSetup (BasePassTerrain) で 4 組の
	// テクスチャをブレンドする。false のときは従来どおり (白、または bColorByHeight)。
	// 岩は傾斜が RockSlopeStart..End (度) で 0 -> 1、砂は高さが SandHeightStart..End (m) で 1 -> 0
	// (平坦化した中央 FlatRadius は高さに関係なく砂)、残りが草。
	// しきい値は fBm (LayerNoiseFrequency) で LayerNoiseAmount だけ揺らして等高線状の帯を崩す
	bool         bLayerBlend = false;
	float        RockSlopeStart = 14.0f;
	float        RockSlopeEnd = 24.0f;
	float        SandHeightStart = -1.0f;
	float        SandHeightEnd = -0.2f;
	float        LayerNoiseFrequency = 0.05f;	// 1/m
	float        LayerNoiseAmount = 0.35f;		// 傾斜は x 10 度、高さは x (SandHeightEnd - SandHeightStart)

	// 描画のみ (ComputeHash に含めない。変えてもメッシュは作り直さない):
	// レイヤー 0 / 1 / 2 の UV 倍率とラフネス、重みの鋭さ、法線の強さ (StaticMeshComponent.h TERRAIN_LAYER_CONSTANT へ)
	XMFLOAT3     LayerTiling = { 1.0f, 0.5f, 1.0f };
	XMFLOAT3     LayerRoughness = { 0.85f, 0.75f, 0.9f };
	float        LayerBlendSharpness = 4.0f;
	float        LayerNormalStrength = 1.0f;
	float        LayerTriplanarSharpness = 4.0f;	// 急斜面で側面投影を混ぜる重みの鋭さ (0 = 無効)。TerrainPS のトリプラナー
	// D4 礫レイヤー (レイヤー 3) / D3 チョークの地層 / D2 濡れた砂の見た目 (すべて描画のみ)
	float        LayerPebbleTiling = 2.0f;		// 礫の UV 倍率 (LayerTiling と同じ規約)
	float        LayerPebbleRoughness = 0.85f;
	float        ChalkStrata = 0.0f;				// 0..1。急斜面の岩をチョーク (白) に寄せ、ワールド高さでフリント (黒) の縞を描く。0 で無効
	float        ChalkStrataSpacing = 3.0f;		// m。縞の間隔
	float        WetSandDarkening = 0.5f;		// 濡れ (頂点 α) 1 で BaseColor に掛ける暗さ (1 - これ)
	float        WetSandRoughness = 0.35f;		// 濡れ 1 のラフネス

	// 高さに応じて頂点カラーを LowColor -> HighColor で補間する
	// (bColorByHeight = false なら白。bLayerBlend が優先)
	bool         bColorByHeight = false;
	XMFLOAT4     LowColor = { 0.25f, 0.35f, 0.15f, 1.0f };
	XMFLOAT4     HighColor = { 0.8f, 0.8f, 0.8f, 1.0f };

	// ---- v4: チャンク分割と LOD ----
	// 格子を ChunksX x ChunksZ 個のチャンク (= UStaticMeshComponent 1 つずつ) に分け、
	// チャンクごとに NumLODs 段のメッシュ (LOD k は格子を 2^k 間隔で間引いたもの。端の
	// 列 / 行は必ず含める) を作る。ATerrain がカメラからの距離で段を選ぶ (LOD0Distance 以内が
	// LOD 0、以後 LODDistanceFactor 倍ごとに 1 段)。隣接チャンクの段が違うと境界に T 字の
	// 隙間が出るので、各チャンクの外周に SkirtDepth (m) だけ下へ垂らしたスカートを付けて隠す。
	// ChunksX = ChunksZ = 1、NumLODs = 1、SkirtDepth = 0 ならフェーズ 1 〜 3 と同じ単一メッシュ
	unsigned int ChunksX = 1;
	unsigned int ChunksZ = 1;
	unsigned int NumLODs = 1;
	float        SkirtDepth = 0.0f;

	// 描画のみ (ComputeHash に含めない): LOD の距離と強制段 (-1 = 距離で自動。Details の確認用)
	float        LOD0Distance = 60.0f;
	float        LODDistanceFactor = 2.0f;
	int          ForceLOD = -1;

	// 高さ関数 / 頂点配置の規約の版 (ComputeHash に混ぜる。生成規則を変えたら上げる)。
	//   1 = fBm + 平坦化マスク
	//   2 = + ドメインワープ / 尾根 / テラス / 水食
	//   3 = + 頂点カラーのレイヤー重み
	//   4 = + チャンク分割 / LOD / スカート (格子そのものは 3 と同じ)
	//   5 = + 尾根のベースライン / 谷の平坦化 / 不整形の平地 / 傾斜依存の細部 / 熱侵食 / 流量と河道
	//   6 = + 河川侵食 (stream power) / 海面
	//   7 = + 海岸 (海岸ランプ / 棚 / 波食 / 砂浜 / 海底)
	static constexpr unsigned int GeneratorVersion = 8;
	static constexpr unsigned int MaxErosionDroplets = 1000000;
	static constexpr unsigned int MaxErosionRadius = 8;
	static constexpr unsigned int MaxThermalIterations = 200;
	static constexpr unsigned int MaxFluvialIterations = 500;
	static constexpr unsigned int MaxWaveIterations = 100;
	static constexpr unsigned int FluvialPadding = 12;
	static constexpr unsigned int FluvialMaxCells = 256;		// 河川侵食を計算する格子の最大分割数 (超える分は粗い格子で計算して補間)
	static constexpr unsigned int MaxChunksPerAxis = 32;
	static constexpr unsigned int MaxLODs = 6;

	// 分割数 / オクターブ / 範囲を生成可能な値に丸める (ATerrain が再生成前に呼ぶ)。
	// 分割数の上限は MaxSubdivisions (頂点数 (N+1)^2 が 1M を超えないように)
	static constexpr unsigned int MaxSubdivisions = 1000;
	static constexpr unsigned int MaxOctaves = 12;
	void Sanitize();

	// 生成に影響する全フィールドの FNV-1a 64bit (メッシュキャッシュ名のキー)
	unsigned long long ComputeHash() const;
};

// 岩。イコスフィアを fBm で法線方向に変位する
struct FProceduralRockParams
{
	float        Radius = 1.0f;
	unsigned int Subdivisions = 3;		// イコスフィアの分割回数 (3 = 1280 三角形)
	float        Displacement = 0.35f;	// 変位振幅 (Radius に対する比率)
	float        Frequency = 1.2f;		// ノイズ周波数 (1/m)
	unsigned int Octaves = 4;
	float        Lacunarity = 2.0f;
	float        Persistence = 0.5f;
	unsigned int Seed = 7;
	XMFLOAT3     Stretch = { 1.0f, 0.8f, 1.0f };	// 軸ごとの非等方スケール
	bool         bFlatShading = true;	// 面ごとに頂点を分離してフラット法線にする
};

// ------------------------------------------------------------
//  FProceduralMeshBuilder
//  基本形状ジェネレータ + メッシュ後処理 (法線 / 接線 / 変換 / 結合)
// ------------------------------------------------------------
class FProceduralMeshBuilder
{
public:
	// ---- パラメトリック曲面の汎用グリッド ----
	// Surface(u, v, OutPosition, OutNormal) を (ColumnsU + 1) x (RowsV + 1) の
	// 格子点で評価して三角形化する。u / v はどちらも [0, 1]。
	// UV = (u * UVScale.x, v * UVScale.y)。
	using FSurfaceFunc = std::function<void(float u, float v, XMFLOAT3& OutPosition, XMFLOAT3& OutNormal)>;
	static FProceduralMeshSection CreateParametricSurface(
		const FSurfaceFunc& Surface, unsigned int ColumnsU, unsigned int RowsV,
		const XMFLOAT2& UVScale = { 1.0f, 1.0f });

	// ---- 基本形状 ----
	// 直方体。HalfExtent は各軸の半幅。面ごとに頂点を分離 (24 頂点)
	static FProceduralMeshSection CreateBox(const XMFLOAT3& HalfExtent,
		const XMFLOAT2& UVScale = { 1.0f, 1.0f });

	// XZ 平面 (法線 +Y)、原点中心。Width = X 方向、Depth = Z 方向の全長
	static FProceduralMeshSection CreatePlane(float Width, float Depth,
		unsigned int SubdivisionsX = 1, unsigned int SubdivisionsZ = 1,
		const XMFLOAT2& UVScale = { 1.0f, 1.0f });

	// UV 球 (経度 Slices x 緯度 Stacks)、原点中心
	static FProceduralMeshSection CreateSphere(float Radius,
		unsigned int Slices = 32, unsigned int Stacks = 16);

	// イコスフィア (正二十面体の再帰分割)。頂点は共有 (スムーズ法線)
	static FProceduralMeshSection CreateIcoSphere(float Radius, unsigned int Subdivisions = 2);

	// Y 軸方向の円柱 / 円錐台。原点中心、高さ Height。
	// TopRadius = 0 で円錐。bCaps = false で側面のみ
	static FProceduralMeshSection CreateCylinder(float BottomRadius, float TopRadius, float Height,
		unsigned int Slices = 32, unsigned int Stacks = 1, bool bCaps = true);

	// 円錐 (CreateCylinder の TopRadius = 0 ラッパ)
	static FProceduralMeshSection CreateCone(float Radius, float Height,
		unsigned int Slices = 32, bool bCap = true);

	// トーラス (XZ 平面のリング)。MajorRadius = リング半径、MinorRadius = 管の半径
	static FProceduralMeshSection CreateTorus(float MajorRadius, float MinorRadius,
		unsigned int MajorSegments = 32, unsigned int MinorSegments = 16);

	// Y 軸方向のカプセル。全高 = 2 * (HalfHeight + Radius)
	static FProceduralMeshSection CreateCapsule(float Radius, float HalfHeight,
		unsigned int Slices = 32, unsigned int HemisphereStacks = 8);

	// ---- ノイズベース ----
	// 地形の高さ関数の解析部 (ワープ -> 丘 fBm + 尾根 x マスク -> テラス -> 平坦化マスク)。
	// X / Z はローカル座標 (m)。水食は格子の後処理なので含まない (BuildTerrainHeightmap)
	static float EvaluateTerrainHeight(const FProceduralNoise& Noise, const FProceduralTerrainParams& Params, float X, float Z);

	// 格子点の高さを (SubdivisionsZ + 1) 行 x (SubdivisionsX + 1) 列の行優先で作る
	// (行 0 = +Z 端、列 0 = -X 端。頂点列と同じ順)。EvaluateTerrainHeight を各格子点で
	// 評価した後、河川侵食 -> 傾斜依存の細部 -> 水食 -> 流量 / 河道 -> 波食 / 砂浜 -> 熱侵食 -> 海底の順に後処理し、平坦化マスクを掛け直す。
	// OutFlow を渡すと正規化した流量 [0, 1] (河道の重み。格子と同じ並び) を返す。
	// OutMasks を渡すと崖 + 浜のパスが塗り分け用のマスク (格子と同じ並び、[0, 1]) を返す: Beach = 浜 (砂)、Rock = 波食台 / 礫の堤 (岩)
	struct FTerrainShoreMasks { std::vector<float> Beach; std::vector<float> Rock; std::vector<float> Pebble; };	// 浜 (砂) / 波食台 (岩) / 礫の堤 (礫)
	static void BuildTerrainHeightmap(const FProceduralTerrainParams& Params, std::vector<float>& OutHeights,
		std::vector<float>* OutFlow = nullptr, FTerrainShoreMasks* OutMasks = nullptr);

	// 格子の高さ (BuildTerrainHeightmap) に粒子法の水食を掛ける (決定的: Seed から乱数列を作る)。
	// Heights は Columns x Rows の行優先。高さの単位は任意 (内部で [0, 1] に正規化して処理する)
	static void ErodeHeightmap(std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
		unsigned int Droplets, float Strength, unsigned int Radius, unsigned int Seed);

	// 熱侵食 (v5): 高低差が CellSize x tan(TalusAngle) を超える隣接セルへ超過分の Rate / 2 を崩す。Iterations 回反復
	static void ThermalErodeHeightmap(std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
		float CellSize, unsigned int Iterations, float TalusAngleDeg, float Rate);

	// D8 流量 (v5): 各セルの流域のセル数 (自分を含む) を OutAccumulation に返す
	static void ComputeFlowAccumulation(const std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
		std::vector<float>& OutAccumulation);

	// 河川侵食 (v6): Heights (Columns x Rows、BuildTerrainHeightmap の格子) に stream power 侵食を掛ける。
	// 格子の外側 FluvialPadding セルは EvaluateTerrainHeight で延長する (CellX / CellZ = 格子間隔 m)
	static void FluvialErodeHeightmap(const FProceduralTerrainParams& Params, const FProceduralNoise& Noise,
		std::vector<float>& Heights, unsigned int Columns, unsigned int Rows, float CellX, float CellZ);

	// OutHeightmap を渡すと BuildTerrainHeightmap の結果 (= 頂点の高さ) を、OutFlow を渡すと流量 [0, 1] を、
	// OutShoreDistance を渡すと汀線 (海面以下のセル) からの距離 [m] (海は 0。bSeaLevel でなければ空) を返す
	static FProceduralMeshSection CreateTerrain(const FProceduralTerrainParams& Params,
		std::vector<float>* OutHeightmap = nullptr, std::vector<float>* OutFlow = nullptr,
		std::vector<float>* OutShoreDistance = nullptr);
	// 汀線からの距離 (チャンファー距離変換。海 = Heights < SeaLevel のセルが 0、陸は最寄りの海セルまでの距離 [m])
	static void ComputeShoreDistance(const std::vector<float>& Heights, unsigned int Columns, unsigned int Rows,
		float CellX, float CellZ, float SeaLevel, std::vector<float>& OutDistance);

	// 格子メッシュ (CreateTerrain の結果。頂点は行優先 Columns x Rows) から列 [Col0, Col1] x
	// 行 [Row0, Row1] の部分を Stride 間隔で間引いたチャンクを作る (v4 の LOD)。
	// 端の列 / 行は Stride に関係なく必ず含めるので、チャンク境界の頂点は段に関係なく同じ位置に
	// 並ぶ (位置 / 法線 / 接線 / UV / 頂点カラーは格子からそのままコピー = 段間で陰影が揃う)。
	// SkirtDepth > 0 なら外周の各辺に、辺の頂点を Y 方向へ SkirtDepth 下げた写しとの間の帯
	// (外向き) を付ける。スカートの頂点の法線 / UV / カラーは辺の頂点と同じ
	static FProceduralMeshSection CreateTerrainChunk(const FProceduralMeshSection& Grid,
		unsigned int Columns, unsigned int Rows,
		unsigned int Col0, unsigned int Col1, unsigned int Row0, unsigned int Row1,
		unsigned int Stride, float SkirtDepth);
	static FProceduralMeshSection CreateRock(const FProceduralRockParams& Params);

	// ---- 後処理 ----
	// 面法線の面積加重平均でスムーズ法線を再計算する
	static void ComputeSmoothNormals(FProceduralMeshSection& Section);

	// 三角形ごとに頂点を複製してフラット法線にする (頂点数 = 三角形数 x 3)
	static void ComputeFlatNormals(FProceduralMeshSection& Section);

	// UV 微分から接線を計算する (Lengyel 法 + Gram-Schmidt 直交化)。
	// 戻り値は負ハンドネス (cross(N, T) が dP/dV と逆向き) の頂点数。
	// 0 でなければそのメッシュの法線マップは一部で鏡像になる
	static unsigned int ComputeTangents(FProceduralMeshSection& Section);

	// 位置 / 法線 / 接線を行列で変換する (法線は逆転置ではなく
	// 3x3 回転部をそのまま適用した後に正規化。非等方スケール時は
	// ComputeSmoothNormals を再実行すること)
	static void Transform(FProceduralMeshSection& Section, const XMMATRIX& Matrix);

	// 全三角形の巻き順を反転する (法線は反転しない)
	static void FlipWinding(FProceduralMeshSection& Section);

	// 全頂点カラーを設定する
	static void SetVertexColor(FProceduralMeshSection& Section, const XMFLOAT4& Color);

	// Source を Destination の末尾へ結合する (インデックスはオフセットされる)
	static void Append(FProceduralMeshSection& Destination, const FProceduralMeshSection& Source);

	// ---- 検証 ----
	// 各三角形の幾何法線が頂点法線と同じ向き (= 表面が時計回り) になって
	// いるかを確認する。戻り値は逆向きの三角形数。縮退三角形は数えない
	static unsigned int CountInvertedTriangles(const FProceduralMeshSection& Section);

private:
	// 頂点法線を基準に巻き順を正して三角形を追加する
	static void AddTriangleOriented(FProceduralMeshSection& Section,
		unsigned int I0, unsigned int I1, unsigned int I2);
};
