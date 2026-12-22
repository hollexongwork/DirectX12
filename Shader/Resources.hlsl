#ifndef RESOURCES_HLSL
#define RESOURCES_HLSL

#include "Structs.hlsl"
#include "LightData.hlsl"

// =============================================================
//  SRV レジスタレイアウト (C++ TEXTURE_TYPE と 1:1 ミラー必須, t0..t38)
//  ワールド座標 (深度 + InvViewProjection から再構築する)。
// =============================================================

// ---- GBuffer / シーンリソース ----
// t0..t2 はベースパスではマテリアルテクスチャ (BaseColor/Normal/ARM)、
// ライティングパスでは G-Buffer (GBufferC/GBufferA/GBufferB) として読む。
Texture2D<float4> TextureBaseColor : register(t0); // GBufferC (R11G11B10F): BaseColor / Unlit は HDR エミッシブ (Tonemap/Bloom では HDR scene)
Texture2D<float4> TextureNormal : register(t1); // GBufferA (R10G10B10A2): 法線 * 0.5 + 0.5, .a = シェーディングモデル (GBufferCommon.hlsl)
Texture2D<float4> TextureMSRA : register(t2); // GBufferB (RGBA8): R=Metallic G=Specular B=Roughness A=AO
Texture2D<float> TextureDepth : register(t3); // 非線形深度
Texture2D<float2> TextureLinearDepth : register(t4); // R=view距離 G=正規化0..1
Texture2D<float4> TextureEnvironment : register(t5); // 予約・未使用 (equirect 環境マップは IBLBaker のベイク入力のみ。t0..t36 ミラー維持のため宣言は残す)

// ---- IBL ----
TextureCube<float4> IrradianceCube : register(t6); // 拡散 irradiance (畳み込み済)
TextureCube<float4> PrefilterCube : register(t7); // roughness 別 specular (ミップ畳み込み済)
Texture2D<float2> BRDFLut : register(t8); // (scale, bias) 統合 LUT

// ---- PostProcess ----
Texture2D<float4> TextureBloom : register(t9); // ブルーム結果 / 2nd ブルーム入力
Texture3D<float4> ColorGradingLUT : register(t10); // 3D グレーディング LUT

// ---- Auto Exposure (Eye Adaptation) ----
// [0] = 適応済み露出スケール (Tonemap で乗算)
// [1] = 計測した平均輝度 (デバッグ表示用)
Buffer<float> AutoExposureBuffer : register(t11);

// ---- Depth of Field ----
// RGB = プリマルチプライ済みブラー色, A = 正規化 CoC 重み (合成係数)
Texture2D<float4> TextureDOFBlur : register(t12); // ハーフ解像度 DOF ブラー

// ---- Lights ----
// ライトバッファ。[0, NumLocalLights) が視界内のローカルライト
// (Point / Spot / Rect)、続く NumDirectionalLights 個がディレクショナルライト
// (数は b3 ForwardLightData)。毎フレーム FSceneRenderer::ComputeLightGrid が詰め直す。
// 読むときは LightGridCommon.hlsl の GetLocalLightData を使う。
StructuredBuffer<FLocalLightData> ForwardLightBuffer : register(t13);

// ---- Shadow maps ----
// CSM (t14) はディレクショナル、ローカルアトラス (t15) は
// Spot/Rect が 1 スライス、Point がキューブ 6 面で 6 スライスを使う。
// LocalShadowParams (t16) はライトバッファ (t13) と同じインデックスで
// 1:1 対応する (FShadowSceneRenderer が毎フレーム詰め直す)。
Texture2DArray<float> DirectionalShadowCascades : register(t14); // CSM カスケード深度
Texture2DArray<float> LocalLightShadows : register(t15); // ローカルライトシャドウアトラス
StructuredBuffer<FLocalShadowParameters> LocalShadowParams : register(t16); // ローカルシャドウ投影パラメータ

// ---- Distance Field Shadows (t17-t18) ----
// アトラスはメッシュ単位の SDF (64^3) を X 方向にスロット配置した
// Texture3D (DistanceFieldAtlas.h)。DFObjects は可視キャスターから
// 毎フレーム詰め直される (FShadowSceneRenderer::UpdateDistanceFieldObjects)。
Texture3D<float> DistanceFieldAtlasTexture : register(t17); // メッシュ SDF アトラス
StructuredBuffer<FDFObjectData> DFObjects : register(t18); // DF オブジェクトデータ

// ---- Light Grid (タイルドライトカリング, t19-t20) ----
// LightGridInjection_CS / LightGridCompact_CS が毎フレーム構築する
// クラスタードライトグリッド。セルレイアウトは b3 (ForwardLightData)
// のグリッドパラメータで決まり、受光側は LightGridCommon.hlsl の
// ヘルパで参照する。格納されるインデックスはライトバッファ (t13) /
// ローカルシャドウパラメータ (t16) と共通。
StructuredBuffer<uint> NumCulledLightsGrid : register(t19); // セルごとの [ライト数, データ開始] (stride 2)
StructuredBuffer<uint> CulledLightDataGrid : register(t20); // カリング済みライトインデックス列

// ---- Refraction (t21) ----
// 屈折用シーンカラーコピー。半透明パス直前に SceneColor から
// CopyResource され、半透明 PS が屈折オフセット付きで読む
// (RefractionCommon.hlsl)。
Texture2D<float4> SceneColorCopyTexture : register(t21);

// ---- Substrate (t22-t23) ----
// Slab BSDF のパックデータ (ベースパス SV_TARGET3/4 の書き先)。
// UINT テクスチャなのでライティングパスは Load でピクセル読みする。
// x = ヘッダ (0 = 非 Substrate ピクセル -> レガシー経路)。
// スロット割りは SubstrateDefinitions.hlsl 参照。
Texture2D<uint4> SubstrateMaterial0 : register(t22);
Texture2D<uint4> SubstrateMaterial1 : register(t23);

// ---- Lumen Surface Cache (t24-t27) ----
// FLumenSceneData (LumenScene.h) が毎フレーム更新する。
// スクリーン GI (DeferredPS) はオブジェクトの SDF (t17 と共用) を
// コーントレースし、ヒット先の FinalLighting アトラス (直接光 +
// Radiosity 間接光 + Emissive 合成済み) を採光する。
// 深度アトラスはカードから見えないテクセルの棄却 (リーク防止) 用。
StructuredBuffer<FLumenSceneObject> LumenSceneObjects : register(t24); // Lumen オブジェクト列
StructuredBuffer<FLumenCardData> LumenCardBuffer : register(t25); // Lumen カード列
Texture2D<float4> LumenFinalLightingAtlas : register(t26); // Surface Cache FinalLighting (a=有効率)
Texture2D<float> LumenDepthAtlas : register(t27); // カードキャプチャ深度 (0..1)

// ---- Lumen Final Gather / Reflections / Radiance Cache (t28-t32) ----
// t28: Screen Probe Gather の積分結果 (rgb=平均入射ラディアンス, a=スカイ可視率)
// t29: 反射ラディアンス (rgb=プレフィルタ差し替え値, a=差し替え率)
// t30-t32: Radiance Cache SH L1 ボリューム (トロイダル。WRAP サンプラで
//          トライリニア採光。b6 の LumenRadianceCacheParams 参照)
Texture2D<float4> LumenDiffuseIndirectTexture : register(t28);
Texture2D<float4> LumenReflectionTexture : register(t29);
Texture3D<float4> LumenRCSH_R : register(t30);
Texture3D<float4> LumenRCSH_G : register(t31);
Texture3D<float4> LumenRCSH_B : register(t32);

// ---- Exponential Height Fog / Volumetric Fog (t33-t34, FogRendering.h) ----
// t33: Inscattering Color Cubemap (FogStruct.FogInscatteringColorCubemap)。
//      本エンジンでは IBL の prefilter キューブ (t7 と同一リソース。
//      ミップ = ぼかし段階) を割り当てる。b7 の ExponentialFogParameters3.z
//      が 0 のときは参照されない。
// t34: Volumetric Fog の積分結果 (IntegratedLightScattering)。
//      rgb = カメラからその froxel までの累積インスキャッタ, a = 透過率。
//      VolumetricFogParameters / GridZParams (b7) でボリューム UV を求め、
//      HeightFogCommon.hlsl の CombineVolumetricFog がサンプルする。
TextureCube<float4> FogInscatteringColorCubemap : register(t33);
Texture3D<float4> IntegratedLightScattering : register(t34);

// ---- Temporal AA (t35-t36, TemporalAA.h / VelocityRendering.h) ----
// t35: シーンベロシティ (R16G16_UNORM, VelocityCommon.hlsl のエンコード済み)。
//      0 (クリア値) = 未書き込み -> 深度からカメラモーションへフォールバック。
//      ベロシティパスを描いていないフレームは 1x1 のダミー (RG = 0) が入る。
// t36: TAA の DebugOutput / TAA 出力 (可視化パス VisualizeTemporalAAPS 用)
Texture2D<float2> SceneVelocityTexture : register(t35); // 0 = 未書き込み (カメラ運動へフォールバック)
Texture2D<float4> TemporalAADebugTexture : register(t36);

// ---- LTC (t37-t38, SystemTextures.h / RectLightLTC.hlsl) ----
// レクトライトのスペキュラ (RectGGXApproxLTC) が引く 64x64 のテーブル。
// UV = (Roughness, sqrt(1 - NoV))。s1 (線形クランプ) でサンプルする。
Texture2D<float4> LTCMatTexture : register(t37); // LTC の逆行列の 4 成分
Texture2D<float2> LTCAmpTexture : register(t38); // x = ローブの大きさ, y = フレネル項

// ---- Heterogeneous Volumes (t41-t42, HeterogeneousVolumes.h / HeterogeneousVolumePS.hlsl) ----
// t41: 密度ボリューム (r = 密度 0..1, g = 熱 0..1。プロシージャル雲 / 炎のベイク結果 =
//      Sparse Volume Texture の代わり)。雲は R16F (g は 0 が返る)、炎は RG16F
// t42: ライティングキャッシュ (r = 太陽方向, g = 上空コーン, b = 真下 の光学的長さ ∫density ds [m])
// どちらも s1 (線形クランプ) でトライリニア採光する。
Texture3D<float2> HeterogeneousVolumeDensity : register(t41);
Texture3D<float4> HeterogeneousVolumeLightingCache : register(t42);

// ---- 地形レイヤー (t43-t48, StaticMeshComponent.h FTerrainLayerSetup / TerrainPS.hlsl) ----
// レイヤー 0 はマテリアルスロットの t0 / t1。レイヤー 1 / 2 / 3 の BaseColor (sRGB) と法線 (nor_dx 規約)。
// TerrainPS だけが読む (他のパスは未束縛のまま)
Texture2D<float4> TerrainLayer1BaseColor : register(t43);
Texture2D<float4> TerrainLayer1Normal : register(t44);
Texture2D<float4> TerrainLayer2BaseColor : register(t45);
Texture2D<float4> TerrainLayer2Normal : register(t46);
Texture2D<float4> TerrainLayer3BaseColor : register(t47);
Texture2D<float4> TerrainLayer3Normal : register(t48);

// ---- サンプラー ----
SamplerState Sampler : register(s0); // ANISOTROPIC, WRAP
SamplerState Sampler2 : register(s1); // LINEAR, CLAMP
SamplerComparisonState ShadowSampler : register(s2); // 比較 (LESS_EQUAL), BORDER = 白 (マップ外は影なし)

#endif
