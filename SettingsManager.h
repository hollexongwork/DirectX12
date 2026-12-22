#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <DirectXMath.h>
#include "ImGuiManager.h"
#include "PostProcessSettings.h"
#include "AutoExposure.h"
#include "LumenScene.h"
#include "VolumetricFog.h"
#include "Camera.h"
#include "AntiAliasingSettings.h"
#include "ProceduralTree.h"
#include "Sea.h"
#include "HeterogeneousVolumeComponent.h"

using namespace DirectX;

// ============================================================
//  SettingsManager
//  ImGui で編集したパラメータの永続化。
//
//    起動時 (Initialize) :
//      1. CaptureDefaults — コード上の初期値 (コンストラクタ既定値 +
//         GameManager での初期設定) をスナップショット
//      2. Saved/Config/EngineSettings.ini が在れば読み込み、
//         各オブジェクトへ適用 (無ければ初期値のまま = 初回起動)
//    終了時 (SaveCurrent) : 現在値を INI へ書き出し (自動保存)。
//                           SetSaveEnabled(false) 中 (テストドライバ
//                           -taatest) は書き出さない
//    随時 (Reset 系)      : スナップショットへ巻き戻し = Default に戻す
//                           (ResetAll は ResetAntiAliasing も含む。
//                            Edit > Reset to Default > Anti-Aliasing と
//                            Anti-Aliasing ウィンドウの "Reset to Default" は
//                            FAntiAliasingParams のみ)
//
//  対象:
//    - APostProcessVolume   : PP_SETTINGS の永続化対象フィールド + EV
//    - AutoExposure         : Params 一式
//    - ColorGradingLUTBaker : Artist LUT パス + Weight
//    - FSceneRenderer       : トランスルーセンシーソート設定 ([Translucency]) /
//                             FAntiAliasingParams 一式 ([AntiAliasing] セクション。
//                             [Translucency] の後、[Lumen] の前に書く。
//                             キー = フィールド名:
//                               AntiAliasingMethod                 0 None / 2 TemporalAA
//                               ScreenPercentage                   [10, 200]
//                               bTemporalAAUpsampling              既定 1
//                               TemporalAAQuality                  [0, 3]
//                               TemporalAASamples                  [1, 64]
//                               TemporalAACurrentFrameWeight       [0, 1]
//                               TemporalAAFilterSize               [0.1, 2]
//                               bTemporalAACatmullRom
//                               bTemporalAAUpsampleFiltered
//                               TemporalAAHistoryScreenPercentage  [100, 200]
//                               bTemporalAAR11G11B10History
//                               bTemporalAAAllowDownsampling
//                               UpscaleQuality                     [0, 5]
//                               UpscaleSoftness                    [0, 1]
//                               TonemapperMergeWithUpscaleMode     [0, 2]
//                               TonemapperMergeWithUpscaleThreshold [0, 1]
//                               TonemapperSharpen                  [0, 10] (0 = 無効)
//                               ViewTextureMipBiasOffset           [-2, 1]
//                               ViewTextureMipBiasMin              [-4, 0]
//                               CameraRotationThreshold            カメラカット判定の回転 [0, 180] 度
//                               CameraTranslationThreshold         カメラカット判定の移動 [0, 10000] m)。
//                             読み込み時にスライダーと同じ範囲へクランプし、
//                             NaN は既定値、未実装の AA 手法 (1/3/4) は 0/0/2 へ丸める。
//                             FTemporalAADebugSettings (可視化 / ジッタ / ワンショット要求) は
//                             Lumen の DebugMode と同じく保存しない
//    - FLumenSceneData      : Params 一式 ([Lumen] セクション)。
//                             DebugMode (Debug View) はデバッグ表示は
//                             毎回 Off で起動
//    - FVolumetricFog       : Params 一式 ([VolumetricFog] セクション。
//                             Volumetric Fog のレンダラ設定)
//    - ImGuiManager         : FLayoutSettings ([ImGui] セクション):
//                             メニューバー / 各ウィンドウの表示フラグ
//                             (Anti-Aliasing ウィンドウの bShowAntiAliasing を含む) /
//                             Outliner スプリッタ比率。
//                             ウィンドウ位置・サイズは ImGui 本体の
//                             imgui.ini が担当するので対象外
//    - ACameraActor         : FLevelEditorViewportSettings
//                             ([EditorViewport] セクション): フライト速度 /
//                             ホイールドリー / マウス感度 / スムージング。
//                             アクター ([Actor.N]) とは別枠の操作設定
//    - ワールド内の全アクター ([Actor.N] セクション):
//        アクターラベル / APostProcessVolume 固有プロパティ /
//        全所有コンポーネント (C<i>. プレフィックス) の
//          - USceneComponent    : Location / Rotation / Scale
//          - UPrimitiveComponent: Visible / CastShadow / AffectDistanceField /
//                                 Min・MaxDrawDistance / TranslucencySortPriority
//                                 (適用 = テレポート扱い: FScene::MarkPrimitiveTeleported で
//                                  次のトランスフォーム転送の前フレーム変換を今の変換にし、
//                                  ベロシティを出さない。bTeleport 相当)
//          - UCameraComponent   : FOV / NearClip / FarClip
//                                 (適用 = テレポート扱い: NotifyCameraCut でカメラカットを要求)
//          - UPolygon2DComponent: VertexColor
//          - マテリアルスロット  : M<j>. プレフィックス
//            (UStaticMeshComponent 全スロット / UFieldQuadComponent)。
//            EnableResponsiveAA (UMaterial::bEnableResponsiveAA) は b2 の外の CPU 専用フラグで、
//            キーが無い旧 INI では既定 false のまま
//          - ULightComponent 系  : 型別プロパティ一式
//          - UExponentialHeightFogComponent : フォグ / Volumetric Fog プロパティ一式
//
//  同定はスポーン順のインデックス ([Actor.N]) + クラス名一致で行い、
//  クラス名が一致しないセクション / コンポーネントは安全のため
//  読み飛ばす (レベル構成を変えた後に古い INI を読んでも壊れない)。
//
//  レベル (ULevel) との関係:
//    - [Level] StartupLevel : 次回起動時に開くレベル (.level のパス。裸の名前は Saved/Levels/<名前>.level)。
//                             GameManager が SetStartupLevel で渡し、起動時は ReadStartupLevel で読む
//    - [Actor.N] は「開いているレベル」のアクターへ重ねる (未保存の編集が次回起動にも残る)。
//      .level の [Actor.N] も同じキー群 (WriteActorSection / ReadActorSection を ULevel が使う)
//    - Reset to Default の戻り先 (アクター) は「レベルを開いた直後の値」。レベルの入れ替え
//      (OnPreLevelChange / OnLevelChanged) で取り直し、実行時に Add したアクターはスポーン時の
//      値 (UWorld::OnActorSpawned)、Delete したアクターは忘れる (UWorld::OnActorDestroyed)
//  旧フォーマットの [Light.N] セクションは読まなくなった
//  (初回はコード初期値で起動し、次回保存から [Actor.N] に移行する)。
//
//  ライト / プリミティブの適用はすべて公開セッター経由なので、
//  変更は自動で MarkRenderStateDirty -> 次フレームのプロキシ
//  再生成に乗る。マテリアルの直接代入後は明示的に
//  MarkRenderStateDirty を呼ぶ。
// ============================================================

class UWorld;
class FSceneRenderer;
class APostProcessVolume;
class ColorGradingLUTBaker;
class ConfigFile;
class AActor;
class UActorComponent;
class ULightComponent;
class UExponentialHeightFogComponent;
class Material;

class SettingsManager
{
private:
	// ---- マテリアル 1 スロット分のスナップショット ----
	struct MaterialSnapshot
	{
		XMFLOAT4 BaseColor = { 1.0f, 1.0f, 1.0f, 1.0f };
		XMFLOAT4 EmissionColor = { 0.0f, 0.0f, 0.0f, 0.0f };
		float    Metallic = 0.0f;
		float    Specular = 0.5f;
		float    Roughness = 0.5f;
		float    NormalWeight = 1.0f;
		bool     Unlit = false;

		// ---- Blend Mode / Two Sided ----
		int      BlendMode = 0;				// EBlendMode (0=Opaque 1=Masked 2=Translucent 3=Additive)
		bool     TwoSided = false;
		bool     EnableResponsiveAA = false;	// UMaterial::bEnableResponsiveAA (CPU 専用。Translucent / Additive のみ効く)
		float    Opacity = 1.0f;
		float    OpacityMaskClipValue = 0.3333f;

		// ---- Substrate Slab BSDF ----
		// 既定値は Material.cpp のコンストラクタと一致させる。
		bool     bUseSubstrate = false;
		XMFLOAT4 SubstrateDiffuseAlbedo = { 0.18f, 0.18f, 0.18f, 1.0f };
		XMFLOAT4 SubstrateF0 = { 0.04f, 0.04f, 0.04f, 1.0f };
		XMFLOAT4 SubstrateF90 = { 1.0f, 1.0f, 1.0f, 1.0f };
		XMFLOAT4 SubstrateTransmittanceColor = { 0.5f, 0.5f, 0.5f, 1.0f };	// w = 予約 (未使用)
		XMFLOAT4 SubstrateFuzzColor = { 1.0f, 1.0f, 1.0f, 0.0f };			// w = FuzzAmount
		float    SubstrateAnisotropy = 0.0f;
		float    SubstrateSSSPhaseAnisotropy = 0.0f;
		float    SubstrateThickness = 1.0f;		// [cm] (参照厚 1cm と同値 = Transmittance Color そのまま)
		int      SubstrateSSSType = 0;			// ESubstrateSSSType (0=None .. 5=SimpleVolume)
		float    SubstrateSecondRoughness = 0.5f;
		float    SubstrateSecondRoughnessWeight = 0.0f;
		float    SubstrateFuzzRoughness = 0.5f;
		bool     SubstrateIsThin = false;

		// ---- Refraction ----
		int      RefractionMethod = 0;			// ERefractionMethod (0=None 1=IOR 2=PixelNormalOffset 3=2DOffset)
		bool     RefractionUseF0 = false;		// IOR を Substrate F0 から導出
		float    RefractionDataX = 1.5f;		// IOR / 法線強度 / 2D オフセット X
		float    RefractionDataY = 0.0f;		// 2D オフセット Y
		float    RefractionDepthBias = 0.0f;	// [m]

		// ---- Material Domain / Volume (CPU 専用。既定値は Material.h と一致) ----
		int      MaterialDomain = 0;			// EMaterialDomain (0=Surface 1=Volume)
		XMFLOAT4 VolumeAlbedo = { 1.0f, 1.0f, 1.0f, 1.0f };			// rgb = Albedo, w = AmbientOcclusion
		XMFLOAT4 VolumeEmissive = { 0.0f, 0.0f, 0.0f, 0.0f };			// rgb [/m]
		XMFLOAT4 VolumeExtinctionParams = { 1.0f, 1.5f, 5.0f, 0.0f };	// Extinction / Multiply / Power / EdgeFalloff
		XMFLOAT4 VolumeNoiseScale = { 1.0f, 1.0f, 1.0f, 0.5f };		// Scale xyz [1/m] / Gain
		XMFLOAT4 VolumeNoiseOffsetSpeed = { 0.0f, 0.0f, 0.0f, 0.0f };	// OffsetSpeed xyz [m/s] / EvolutionSpeed
		XMFLOAT4 VolumeNoiseParams = { 3.0f, 2.0f, 4.0f, 1.0f };		// Octaves / Lacunarity / Dimension (2/3/4) / UseNoise
	};

	// ---- コンポーネント 1 個分のスナップショット ----
	// 全型のプロパティを平坦に保持する (該当しない型のフィールドは
	// 既定値のまま使われない)。ClassName で型を同定する。
	struct ComponentSnapshot
	{
		std::string ClassName;

		// USceneComponent
		bool     bScene = false;
		XMFLOAT3 Location = { 0.0f, 0.0f, 0.0f };
		XMFLOAT3 Rotation = { 0.0f, 0.0f, 0.0f };	// ラジアン
		XMFLOAT3 Scale = { 1.0f, 1.0f, 1.0f };

		// UPrimitiveComponent
		bool bPrimitive = false;
		bool Visible = true;
		bool CastShadow = true;
		bool AffectDistanceField = true;
		float MinDrawDistance = 0.0f;	// 距離カリング (0 = 無制限)
		float MaxDrawDistance = 0.0f;	// 距離カリング (0 = 無制限, LDMaxDrawDistance)
		int   TranslucencySortPriority = 0;	// 低い = 奥, 高い = 手前 (不透明では無視)

		// UCameraComponent
		bool  bCamera = false;
		float FOV = 45.0f;			// 度
		float NearClip = 0.1f;		// m
		float FarClip = 500.0f;		// m

		// UPolygon2DComponent
		bool     bPolygon2D = false;
		XMFLOAT4 VertexColor = { 1.0f, 1.0f, 1.0f, 1.0f };

		// マテリアルスロット (UStaticMeshComponent / USkinnedMeshComponent / UFieldQuadComponent)
		std::vector<MaterialSnapshot> Materials;

		// メッシュアセット (ディスク上のファイルのとき。キー "StaticMesh" / "SkeletalMesh")。
		// クラスのコンストラクタが決めたメッシュと同じなら読み戻しても差し替えは起きない。
		// Content Drawer で差し替えた / 配置したメッシュをレベルに残すためのもの。プロシージャルメッシュは空 (書かない)
		std::string StaticMeshPath;
		std::string SkeletalMeshPath;

		// ---- USkeletalMeshComponent (単一ノード再生の設定。キーは "Anim.*") ----
		bool  bSkeletalMesh = false;
		float AnimPlayRate = 1.0f;
		bool  AnimLooping = true;
		bool  AnimPlaying = true;
		bool  AnimPauseAnims = false;
		float AnimGlobalRateScale = 1.0f;
		float AnimBoundsScale = 1.0f;

		// ---- ULightComponent 系 ----
		bool        bLight = false;
		std::string LightTypeName;				// "Directional" / "Point" / "Spot" / "Rect"

		// ULightComponentBase / ULightComponent
		// (Visible / MaxDrawDistance はプリミティブと同名のフィールドを共用する)
		bool     AffectsWorld = true;
		float    Intensity = 0.0f;
		XMFLOAT4 LightColor = { 1.0f, 1.0f, 1.0f, 1.0f };
		bool     UseTemperature = false;
		float    Temperature = 6500.0f;
		float    SpecularScale = 1.0f;
		float    DiffuseScale = 1.0f;
		float    IndirectLightingIntensity = 1.0f;
		bool     AffectTranslucentLighting = true;
		bool     AffectGlobalIllumination = true;
		float    MaxDistanceFadeRange = 0.0f;			// m

		// シャドウ (ULightComponentBase / ULightComponent)
		bool  CastShadows = true;
		bool  CastDynamicShadows = true;
		float ShadowBias = 0.5f;
		float ShadowSlopeBias = 0.5f;
		bool  UseRayTracedDistanceFieldShadows = false;
		bool  CastVolumetricShadow = false;				// 既定はライト種別で異なる (読み込み時は現在値から)
		float ContactShadowLength = 0.0f;
		bool  ContactShadowLengthInWS = false;
		float ContactShadowCastingIntensity = 1.0f;
		float ContactShadowNonCastingIntensity = 0.0f;

		// Volumetric Fog への散乱寄与 (ULightComponentBase)
		float VolumetricScatteringIntensity = 1.0f;

		// ULocalLightComponent
		float AttenuationRadius = 10.0f;
		int   IntensityUnits = 2;				// ELightUnits::Lumens

		// UPointLightComponent (Spot も含む)
		float SourceRadius = 0.0f;
		float SoftSourceRadius = 0.0f;
		float SourceLength = 0.0f;
		float LightFalloffExponent = 8.0f;
		bool  UseInverseSquaredFalloff = true;

		// USpotLightComponent
		float InnerConeAngle = 0.0f;			// 度
		float OuterConeAngle = 44.0f;			// 度

		// URectLightComponent
		float SourceWidth = 0.64f;				// m
		float SourceHeight = 0.64f;				// m
		float BarnDoorAngle = 88.0f;			// 度
		float BarnDoorLength = 0.2f;			// m

		// UDirectionalLightComponent (CSM / Distance Field Shadows)
		float DynamicShadowDistance = 100.0f;			// m
		int   DynamicShadowCascades = 4;
		float CascadeDistributionExponent = 3.0f;
		float ShadowDistanceFadeoutFraction = 0.1f;
		float DistanceFieldShadowDistance = 300.0f;		// m
		float DistanceFieldTraceDistance = 100.0f;		// m
		float LightSourceAngle = 1.0f;					// 度
		float LightSourceSoftAngle = 0.0f;				// 度
		int   ForwardShadingPriority = 0;
		bool  AtmosphereSunLight = true;
		int   AtmosphereSunLightIndex = 0;

		// ---- UHeterogeneousVolumeComponent (キーは "HV.*") ----
		// 既定値は HeterogeneousVolumeComponent.h と一致させる (構造体の既定値をそのまま使う)
		bool     bHeterogeneousVolume = false;
		XMUINT3  HVVolumeResolution = { 192, 128, 192 };
		float    HVStepFactor = 1.0f;
		float    HVShadowStepFactor = 2.0f;
		float    HVShadowBiasFactor = 0.5f;
		float    HVLightingDownsampleFactor = 2.0f;
		int      HVSource = 0;					// EHeterogeneousVolumeSource (0 = Cloud, 1 = Fire)
		FProceduralCloudParams       HVCloud;
		FProceduralFireParams        HVFire;
		FHeterogeneousVolumeMaterial HVMaterial;

		// ---- UExponentialHeightFogComponent ----
		// 既定値は ExponentialHeightFogComponent.h のコンストラクタと一致させる
		bool     bExponentialHeightFog = false;
		float    FogDensity = 0.02f;
		float    FogHeightFalloff = 0.2f;
		float    SecondFogDensity = 0.0f;
		float    SecondFogHeightFalloff = 0.2f;
		float    SecondFogHeightOffset = 0.0f;			// m
		XMFLOAT3 FogInscatteringLuminance = { 0.447f, 0.638f, 1.0f };
		bool     InscatteringColorCubemap = false;
		float    InscatteringColorCubemapAngle = 0.0f;	// 度
		XMFLOAT3 InscatteringTextureTint = { 1.0f, 1.0f, 1.0f };
		float    FullyDirectionalInscatteringColorDistance = 1000.0f;	// m
		float    NonDirectionalInscatteringColorDistance = 10.0f;		// m
		float    DirectionalInscatteringExponent = 4.0f;
		float    DirectionalInscatteringStartDistance = 100.0f;			// m
		XMFLOAT3 DirectionalInscatteringLuminance = { 0.25f, 0.25f, 0.125f };
		float    FogMaxOpacity = 1.0f;
		float    StartDistance = 0.0f;					// m
		float    EndDistance = 0.0f;					// m (0 = 無効)
		float    FogCutoffDistance = 0.0f;				// m (0 = 無効)
		bool     EnableVolumetricFog = false;
		float    VolumetricFogScatteringDistribution = 0.2f;
		XMFLOAT3 VolumetricFogAlbedo = { 1.0f, 1.0f, 1.0f };
		XMFLOAT3 VolumetricFogEmissive = { 0.0f, 0.0f, 0.0f };
		float    VolumetricFogExtinctionScale = 1.0f;
		float    VolumetricFogDistance = 60.0f;			// m
		float    VolumetricFogStartDistance = 0.0f;		// m
		float    VolumetricFogNearFadeInDistance = 0.0f;	// m
		float    VolumetricFogStaticLightingScatteringIntensity = 1.0f;
		bool     OverrideLightColorsWithFogInscatteringColors = false;
	};

	// ---- アクター 1 体分のスナップショット ----
	struct ActorSnapshot
	{
		std::string ClassName;
		std::string Label;

		// APostProcessVolume 固有 (アクター直下のプロパティ)
		bool  bPostProcessVolume = false;
		bool  PPEnabled = true;
		bool  PPUnbound = true;
		float PPBlendWeight = 1.0f;

		// AExponentialHeightFog 固有 (bEnabled)
		bool  bExponentialHeightFogActor = false;
		bool  FogEnabled = true;

		// ACampfire 固有 (ライトのゆらぎ。キーは "Campfire.*")
		bool  bCampfire = false;
		float CampfireFlickerAmount = 0.30f;
		float CampfireFlickerSpeed = 7.0f;

		// ATree 固有 (生成パラメータ。キーは "Tree.*")
		bool                  bTree = false;
		FProceduralTreeParams Tree;
		unsigned int          TreeMaterialPreset = 0;	// 保存時の ATree::MaterialPresetVersion (キー Tree.MaterialPreset。無い = 0 = 旧 INI)

		// ATerrain 固有 (生成パラメータ。キーは "Terrain.*")
		bool                     bTerrain = false;
		FProceduralTerrainParams Terrain;

		// ASea 固有 (水面の形。キーは "Sea.*"。見た目は C0.M0 のマテリアル)
		bool       bSea = false;
		FSeaParams Sea;

		std::vector<ComponentSnapshot> Components;
	};

	ImGuiManager* m_ImGui = nullptr;			// ImGui レイアウト設定の永続化用
	UWorld* m_World = nullptr;
	APostProcessVolume* m_PostProcess = nullptr;
	AutoExposure* m_AutoExposure = nullptr;
	ColorGradingLUTBaker* m_LUTBaker = nullptr;
	FSceneRenderer* m_SceneRenderer = nullptr;	// トランスルーセンシーソート設定の永続化用
	FLumenSceneData* m_Lumen = nullptr;			// Lumen Params の永続化用
	FVolumetricFog* m_VolumetricFog = nullptr;	// Volumetric Fog Params の永続化用
	ACameraActor* m_CameraActor = nullptr;		// ビューポート操作設定の永続化用

	// ---- Default スナップショット (INI 適用「前」のコード初期値) ----
	ImGuiManager::FLayoutSettings m_DefaultLayout{};
	PP_SETTINGS          m_DefaultPP{};
	float                m_DefaultEV = 0.0f;
	AutoExposure::Params m_DefaultAE{};
	std::string          m_DefaultLUTPath;
	float                m_DefaultLUTWeight = 1.0f;
	FLumenSceneData::Params       m_DefaultLumen{};
	FVolumetricFog::Params        m_DefaultVolumetricFog{};
	ACameraActor::FLevelEditorViewportSettings m_DefaultViewport{};
	FAntiAliasingParams           m_DefaultAntiAliasing{};

	// ワールド内全アクターの Default スナップショット (アクターのポインタで同定。
	// 実行時の Add / Delete / レベル入れ替えで添字がずれても壊れない)
	std::unordered_map<const AActor*, ActorSnapshot> m_DefaultActors;

	// [Level] StartupLevel に書く値 (GameManager が開いているレベルを渡す)
	std::string m_StartupLevel;

	// レベル入れ替え時にカメラの操作設定を次のカメラへ引き継ぐ
	ACameraActor::FLevelEditorViewportSettings m_PendingViewport{};
	bool m_bHasPendingViewport = false;

	bool m_Initialized = false;

	// false の間は SaveCurrent が何も書かない (テストドライバ -taatest。
	// 終了時自動保存 / 手動保存ボタンとも INI を書き換えない)
	bool m_bSaveEnabled = true;

	// ---- 内部ヘルパ ----
	void CaptureDefaults();
	void LoadAndApply();

	// アクター / コンポーネントのキャプチャと適用
	static ActorSnapshot     CaptureActor(AActor* Actor);
	static void              ApplyActor(AActor* Actor, const ActorSnapshot& Snap);
	static ComponentSnapshot CaptureComponent(UActorComponent* Component);
	static void              ApplyComponent(UActorComponent* Component, const ComponentSnapshot& Snap);

	static MaterialSnapshot CaptureMaterial(const Material& Mat);
	static void             ApplyMaterial(Material& Mat, const MaterialSnapshot& Snap);

	static const char* LightTypeNameOf(const ULightComponent* Light);
	static void        CaptureLightComponent(const ULightComponent* Light, ComponentSnapshot& InOut);
	static void        ApplyLightComponent(ULightComponent* Light, const ComponentSnapshot& Snap);

	static void        CaptureFogComponent(const UExponentialHeightFogComponent* Fog, ComponentSnapshot& InOut);
	static void        ApplyFogComponent(UExponentialHeightFogComponent* Fog, const ComponentSnapshot& Snap);

	// ActorSnapshot <-> INI セクション ([Actor.N])
	static void WriteActor(ConfigFile& Ini, const std::string& Section, const ActorSnapshot& Snap);
	static void ReadActor(const ConfigFile& Ini, const std::string& Section, ActorSnapshot& InOut);

	// ワールドのアクター全件の Default スナップショットを取り直す (レベルを開いた直後の値)
	void RecaptureActorDefaults();

	// ComponentSnapshot <-> INI キー群 (Prefix = "C<i>.")
	static void WriteComponent(ConfigFile& Ini, const std::string& Section, const std::string& Prefix, const ComponentSnapshot& Snap);
	static void ReadComponent(const ConfigFile& Ini, const std::string& Section, const std::string& Prefix, ComponentSnapshot& InOut);

	// ImGuiManager::FLayoutSettings <-> [ImGui] セクション
	static void WriteImGuiLayout(ConfigFile& Ini, const ImGuiManager::FLayoutSettings& l);
	static void ReadImGuiLayout(const ConfigFile& Ini, ImGuiManager::FLayoutSettings& l);

	// PP_SETTINGS のうち永続化対象フィールドのみ INI と往復する。
	// Exposure (EV から毎 Tick 再計算) / FilmGrainTime / SceneTexelSize /
	// DofPad / パディングはランタイム値なので対象外。
	static void WritePostProcess(ConfigFile& Ini, const PP_SETTINGS& s, float EV);
	static void ReadPostProcess(const ConfigFile& Ini, PP_SETTINGS& s, float& EV);

	// FLumenSceneData::Params <-> [Lumen] セクション (DebugMode は対象外)
	static void WriteLumen(ConfigFile& Ini, const FLumenSceneData::Params& p);
	static void ReadLumen(const ConfigFile& Ini, FLumenSceneData::Params& p);

	// FVolumetricFog::Params <-> [VolumetricFog] セクション
	static void WriteVolumetricFog(ConfigFile& Ini, const FVolumetricFog::Params& p);
	static void ReadVolumetricFog(const ConfigFile& Ini, FVolumetricFog::Params& p);

	// ACameraActor::FLevelEditorViewportSettings <-> [EditorViewport] セクション
	static void WriteEditorViewport(ConfigFile& Ini, const ACameraActor::FLevelEditorViewportSettings& v);
	static void ReadEditorViewport(const ConfigFile& Ini, ACameraActor::FLevelEditorViewportSettings& v);

	// FAntiAliasingParams <-> [AntiAliasing] セクション (キー = フィールド名)。
	// 読み込み後に SanitizeAntiAliasingParams で §7.1 の範囲へ収める
	static void WriteAntiAliasing(ConfigFile& Ini, const FAntiAliasingParams& p);
	static void ReadAntiAliasing(const ConfigFile& Ini, FAntiAliasingParams& p);

public:
	// World.BeginPlay 後・ImGuiManager.Start 前に 1 回だけ呼ぶ。
	// ImGui は Start 前でもレイアウト設定 (コード初期値) を保持しているので、
	// ここで Default スナップショットと INI 適用を済ませておける。
	void Initialize(UWorld* World, FSceneRenderer* Renderer, ImGuiManager* InImGui);

	// 現在値を INI へ保存。GameManager のデストラクタから自動で
	// 呼ばれる (= 終了時自動保存)。ImGui の手動保存ボタンからも可。
	// SetSaveEnabled(false) 中は何もせず false を返す。
	bool SaveCurrent() const;

	// INI 保存の有効 / 無効 (テストドライバが上書きした設定を永続化しないため)
	void SetSaveEnabled(bool b) { m_bSaveEnabled = b; }

	// ---- レベル (ULevel) 連携 ----
	// [Level] StartupLevel の読み書き。Read は INI が無い / キーが無ければ空文字
	static std::string ReadStartupLevel();
	void SetStartupLevel(const std::string& NameOrPath) { m_StartupLevel = NameOrPath; }
	const std::string& GetStartupLevel() const { return m_StartupLevel; }

	// レベル入れ替えの前後 (GameManager::PerformLevelTransition)。
	// Pre : カメラの操作設定 ([EditorViewport]) を退避
	// Post: APostProcessVolume / ACameraActor のポインタを取り直し、退避した操作設定を新しいカメラへ、
	//       アクターの Default スナップショットを「開いた直後の値」で取り直す
	void OnPreLevelChange();
	void OnLevelChanged();

	// アクター 1 体 <-> INI セクション ([Actor.N] と同じキー群。ULevel の .level が使う)。
	// Read はセクションの Class= がアクターと互換でなければ何もせず false
	static void WriteActorSection(ConfigFile& Ini, const std::string& Section, AActor* Actor);
	static bool ReadActorSection(const ConfigFile& Ini, const std::string& Section, AActor* Actor);

	// ---- Default (コード初期値) へ巻き戻す ----
	void ResetImGuiLayout();		// ImGui レイアウト (ウィンドウ表示フラグ / スプリッタ比率)
	void ResetPostProcess();		// PP_SETTINGS + EV + Artist LUT
	void ResetAutoExposure();		// AutoExposure Params
	void ResetActor(AActor* Actor);	// アクター 1 体 (ラベル + 全コンポーネント)
	void ResetAllActors();
	void ResetLight(int Index);		// ライト 1 灯 (ライトのスポーン順インデックス)
	void ResetAllLights();
	void ResetLumen();				// Lumen Params (DebugMode は現在値を維持)
	void ResetVolumetricFog();		// Volumetric Fog Params
	void ResetEditorViewport();		// ビューポート操作設定 (カメラ速度 / 感度 / スムージング)
	void ResetAntiAliasing();		// FAntiAliasingParams (デバッグ設定 FTemporalAADebugSettings は別構造体なので不変)
	void ResetAll();

	int GetDefaultLightCount() const;

	static const char* GetConfigPath();
};
