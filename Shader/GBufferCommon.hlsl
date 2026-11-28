#ifndef GBUFFER_COMMON_HLSL
#define GBUFFER_COMMON_HLSL

// =============================================================
//  GBufferCommon
//  G-Buffer のエンコード / デコード (書き手 GeometryPS と読み手
//  DeferredPS / Lumen スクリーンパスで共有)。レジスタ宣言は持たない。
//
//  レイアウト (SceneTextures.cpp / RenderManager.cpp の gbuffer[] と一致必須):
//    GBufferC (RT0) R11G11B10_FLOAT  : BaseColor (Substrate は DiffuseAlbedo)。
//                                      Unlit は EmissionColor + BaseColor (HDR)
//    GBufferA (RT1) R10G10B10A2_UNORM: xyz = ワールド法線 * 0.5 + 0.5,
//                                      a = シェーディングモデル (2 bit)
//    GBufferB (RT2) R8G8B8A8_UNORM   : Metallic / Specular / Roughness / AO
//    RT3 / RT4      R32G32B32A32_UINT: Substrate Slab パック (Substrate 画素のみ有効)
// =============================================================

// GBufferA.a (2 bit UNORM: 0, 1/3, 2/3, 1)
#define GBUFFER_SHADING_MODEL_UNLIT     0u  // ライティングをスキップ (GBufferC を素通し)
#define GBUFFER_SHADING_MODEL_LIT       1u  // レガシー Metallic / Specular
#define GBUFFER_SHADING_MODEL_SUBSTRATE 2u  // Substrate Slab (RT3 / RT4 を読む)

float4 EncodeGBufferNormal(float3 WorldNormal, uint ShadingModel)
{
    return float4(WorldNormal * 0.5f + 0.5f, (float)ShadingModel / 3.0f);
}

float3 DecodeGBufferNormal(float4 Encoded)
{
    return normalize(Encoded.xyz * 2.0f - 1.0f);
}

uint GetGBufferShadingModel(float4 Encoded)
{
    return (uint)round(Encoded.w * 3.0f);
}

// ライティング対象か (Unlit 以外)。深度クリア値 (空) は書き手が無いので
// GBufferA はクリア値 (0,0,0,1) = a が 1 のまま: 呼び出し側は深度で先に棄却すること。
bool IsGBufferLit(float4 Encoded)
{
    return GetGBufferShadingModel(Encoded) != GBUFFER_SHADING_MODEL_UNLIT;
}

#endif
