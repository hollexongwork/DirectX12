#include "Common.hlsl"
#include "Substrate.hlsl"
#include "BasePassCommon.hlsl"
#include "GBufferCommon.hlsl"

// GBufferパス (Opaque / Masked)
// Translucent / Additive はトランスルーセンシーパス (TranslucentPS) が描く。
//
// Substrate (bUseSubstrate) のときは Slab BSDF を構築して
//   RT0 (GBufferC) = DiffuseAlbedo
//   RT2 (GBufferB) = (Metallic=0, Specular=0.5, Roughness, AO)
//   RT3/RT4        = SubstratePackSlabData (F0/F90/SSS/Emissive 等)
// に書く。非 Substrate ピクセルは RT3.x = 0 (レガシー経路マーカー)。
// RT1 (GBufferA) は R10G10B10A2: xyz = 法線 * 0.5 + 0.5, a = シェーディングモデル
// (GBufferCommon.hlsl)。ライティングパスは a で Unlit / レガシー / Substrate を分岐する。
//
// TERRAIN_LAYERS (TerrainPS.hlsl が定義して本ファイルを include する順列):
//   頂点カラー rgb をレイヤー 0 / 1 / 2 の重みとして、t0 / t1 (レイヤー 0) と t43..t46
//   (レイヤー 1 / 2) の BaseColor / 法線をブレンドする (b8 TerrainLayerParameters の
//   UV 倍率 / ラフネス / 鋭さ)。ARM は読まず、ラフネスは重み付き平均、AO = 1、Metallic はマテリアル値。
//   重みは ATerrain が傾斜 / 高さから頂点に焼く (ProceduralMeshGenerator.cpp CreateTerrain)
#ifndef TERRAIN_LAYERS
#define TERRAIN_LAYERS 0
#endif

#if TERRAIN_LAYERS
// ---- トリプラナー投影 (急斜面 = 崖では XZ 投影のテクスチャが縦に伸びるので、法線の向きで X / Y / Z 投影を混ぜる) ----
//   TerrainLayerParams.z = 重みの鋭さ (pow の指数。0 = 無効 = 上面投影 (頂点 UV) のみ)
//   TerrainLayerParams.w = 側面投影の 1 m あたりの繰り返し数 (UVTiling.x / Width。上面と同じ密度。レイヤー倍率はこれに掛ける)
//   上面投影は従来どおり頂点 UV + 頂点の TBN、側面投影はワールド座標 (X 面: (z, -y)、Z 面: (x, -y)) と軸に沿った接線枠
float3 TerrainTriplanarWeights(float3 N)
{
    if (TerrainLayerParams.z <= 0.0f)
        return float3(0.0f, 1.0f, 0.0f);
    float3 w = pow(abs(N), TerrainLayerParams.z);
    return w / max(w.x + w.y + w.z, 1.0e-4f);
}

float3 TerrainLayerColorTri(Texture2D tex, float2 uvTop, float3 wp, float tiling, float3 w)
{
    float3 c = tex.SampleBias(Sampler, uvTop, MaterialTextureMipBias).rgb * w.y;
    if (w.x + w.z > 0.004f)
    {
        const float s = TerrainLayerParams.w * tiling;
        c += tex.SampleBias(Sampler, float2(wp.z, -wp.y) * s, MaterialTextureMipBias).rgb * w.x;
        c += tex.SampleBias(Sampler, float2(wp.x, -wp.y) * s, MaterialTextureMipBias).rgb * w.z;
    }
    return c;
}

// 戻り値はワールド空間の (重み付きで足し込める) 法線。呼び出し側で層を足して正規化する
float3 TerrainLayerNormalTri(Texture2D tex, float2 uvTop, float3 wp, float tiling, float3 w, float3x3 TBN, float3 N)
{
    float3 nt = tex.SampleBias(Sampler, uvTop, MaterialTextureMipBias).xyz * 2.0f - 1.0f;
    nt.xy *= TerrainLayerParams.y;
    float3 n = normalize(mul(nt, TBN)) * w.y;
    if (w.x + w.z > 0.004f)
    {
        const float s = TerrainLayerParams.w * tiling;
        float3 nx = tex.SampleBias(Sampler, float2(wp.z, -wp.y) * s, MaterialTextureMipBias).xyz * 2.0f - 1.0f;
        float3 nz = tex.SampleBias(Sampler, float2(wp.x, -wp.y) * s, MaterialTextureMipBias).xyz * 2.0f - 1.0f;
        nx.xy *= TerrainLayerParams.y;
        nz.xy *= TerrainLayerParams.y;
        // X 面: u = +z, v = -y, 法線 = sign(N.x) X / Z 面: u = +x, v = -y, 法線 = sign(N.z) Z
        n += normalize(float3(nx.z * sign(N.x), -nx.y, nx.x)) * w.x;
        n += normalize(float3(nz.x, -nz.y, nz.z * sign(N.z))) * w.z;
    }
    return n;
}
#endif

PS_OUTPUT_GEOMETRY main(PS_INPUT input, bool bIsFrontFace : SV_IsFrontFace)
{
    PS_OUTPUT_GEOMETRY output;

#if TERRAIN_LAYERS
    // ---- レイヤー重み (頂点カラー rgb = 草 / 岩 / 砂、礫 = 1 - 合計) を pow で締めて正規化。α は濡れ ----
    float4 layerWeight = float4(max(input.Color.rgb, 0.0f), 0.0f);
    layerWeight.w = saturate(1.0f - layerWeight.x - layerWeight.y - layerWeight.z);
    layerWeight = pow(layerWeight, TerrainLayerParams.x);
    layerWeight /= max(layerWeight.x + layerWeight.y + layerWeight.z + layerWeight.w, 1.0e-4f);
    const float wet = saturate(input.Color.a);

    const float2 layerUV0 = input.TexCoord * TerrainLayerTiling.x;
    const float2 layerUV1 = input.TexCoord * TerrainLayerTiling.y;
    const float2 layerUV2 = input.TexCoord * TerrainLayerTiling.z;
    const float2 layerUV3 = input.TexCoord * TerrainLayer3.x;
    // 投影の重みと向きは幾何法線 (ワールド座標の微分) から取る: 崖は 2〜3 セル幅なので頂点法線は面に沿って
    // 上向き ↔ 横向きと変わり、頂点法線で重みを決めると面の中で上面投影が縞になって透ける
    const float3 triWP = input.WorldPosition.xyz;
    float3 triN = cross(ddy(triWP), ddx(triWP));
    triN = (dot(triN, triN) > 1.0e-12f) ? normalize(triN) : normalize(input.Normal.xyz);
    if (dot(triN, input.Normal.xyz) < 0.0f) triN = -triN;
    const float3 triW = TerrainTriplanarWeights(triN);

    // ---- BaseColor: 4 レイヤーのブレンド (頂点カラーは重みなので乗算しない。α は 1 = 不透明)。各レイヤーはトリプラナー ----
    float3 rockColor = TerrainLayerColorTri(TerrainLayer1BaseColor, layerUV1, triWP, TerrainLayerTiling.y, triW);
    // D3: チョークの地層。急斜面 (崖面) の岩を白いチョークに寄せ、ワールド高さの縞でフリント (黒) の層を描く。
    //   縞は低周波の正弦で傾き / うねりを付け、横方向のノイズで途切れさせる
    if (TerrainLayer3.z > 0.0f)
    {
        // 急さは頂点法線 (補間) で取る: 幾何法線だと三角形ごとに白 / 灰が切り替わって多角形が見える
        const float steep = smoothstep(0.3f, 0.65f, 1.0f - saturate(input.Normal.y));
        const float spacing = max(TerrainLayer3.w, 0.2f);
        // 地層の起伏: 低周波の正弦 2 つで ±1.5 m ほど傾け / うねらせる
        const float yy = triWP.y + 1.0f * sin(triWP.x * 0.013f + triWP.z * 0.011f + 1.7f) + 0.5f * sin(triWP.x * 0.041f - triWP.z * 0.037f);
        const float layerId = floor(yy / spacing);
        const float phase = frac(yy / spacing);
        // 層ごとの明るさの違い (白 / 薄灰のチョークが積み重なる)
        const float layerTone = 0.86f + 0.14f * frac(sin(layerId * 12.9898f) * 43758.5453f);
        const float lum = dot(rockColor, float3(0.333f, 0.333f, 0.333f));
        float3 chalk = lerp(rockColor, float3(0.92f, 0.90f, 0.82f) * layerTone * saturate(lum * 1.5f + 0.35f), 0.8f * TerrainLayer3.z);
        // フリント (黒) の帯: 太さは場所で変え (間隔の 3..12 %)、横方向のうねりで途切れさせる。層の境目 (phase 0.5 付近)
        const float thick = 0.03f + 0.09f * (0.5f + 0.5f * sin(triWP.x * 0.09f + triWP.z * 0.07f + layerId * 2.1f));
        float band = 1.0f - smoothstep(thick * 0.5f, thick, abs(phase - 0.5f));
        const float bn = 0.5f + 0.5f * sin(triWP.x * 0.17f + triWP.z * 0.13f + layerId * 3.7f) * sin(triWP.x * 0.05f - triWP.z * 0.06f + layerId);
        band *= smoothstep(0.3f, 0.6f, bn);
        // 細かい斑 (フリントの結核が点在する)
        const float nodules = smoothstep(0.78f, 0.9f, 0.5f + 0.5f * sin(triWP.x * 1.9f + yy * 2.3f) * sin(triWP.z * 2.1f - yy * 1.7f));
        band = max(band, 0.5f * nodules * (1.0f - smoothstep(0.1f, 0.25f, abs(phase - 0.5f))));
        chalk = lerp(chalk, float3(0.10f, 0.10f, 0.09f), band * 0.85f * TerrainLayer3.z);
        rockColor = lerp(rockColor, chalk, steep);
    }
    float4 baseColor;
    baseColor.rgb = TerrainLayerColorTri(TextureBaseColor, layerUV0, triWP, TerrainLayerTiling.x, triW) * layerWeight.x
                  + rockColor * layerWeight.y
                  + TerrainLayerColorTri(TerrainLayer2BaseColor, layerUV2, triWP, TerrainLayerTiling.z, triW) * layerWeight.z
                  + TerrainLayerColorTri(TerrainLayer3BaseColor, layerUV3, triWP, TerrainLayer3.x, triW) * layerWeight.w;
    // D2: 濡れた砂 (頂点 α): 暗く
    baseColor.rgb *= 1.0f - TerrainLayerWet.x * wet;
    baseColor.a = 1.0f;
#else
    // ---- BaseColor ----
    // Automatic View Mip Bias (b0 MaterialTextureMipBias。TemporalUpscale 時のみ非 0、それ以外は 0 で Sample と同値)
    float4 baseColor = TextureBaseColor.SampleBias(Sampler, input.TexCoord, MaterialTextureMipBias) * input.Color;
#endif

    // ---- BLEND_Masked: OpacityMask クリップ ----
    // (GetMaterialCoverageAndClipping 相当。OpacityMask =
    //  BaseColor テクスチャ α x 頂点カラー α。しきい値は
    //  UMaterial::OpacityMaskClipValue)
    if (Material.BlendMode == BLEND_MASKED)
    {
        clip(baseColor.a - Material.OpacityMaskClipValue);
    }

    // ---- Unlit: EmissionColor + BaseColor をColorに書き、ライティングをスキップさせる ----
    // Normal.w == 0.0 をUnlitマーカーとして使用
    if (Material.Unlit)
    {
        // EmissionColor と BaseColor を合成してColorバッファへ
        float3 emissive = Material.EmissionColor.rgb + baseColor.rgb * Material.BaseColor.rgb;
        output.Color = float4(emissive, baseColor.a);

        // シェーディングモデル UNLIT (GBufferA.a = 0) → DeferredPS がライティングをスキップする合図
        output.Normal = EncodeGBufferNormal(float3(0.0f, 0.0f, 1.0f), GBUFFER_SHADING_MODEL_UNLIT);

        // MSRAは書き込まない（ゴミ値でいいがゼロで明示）
        output.MSRA = float4(0.0f, 0.0f, 0.0f, 0.0f);

        // Substrate バッファもゼロ (ヘッダ 0 = 非 Substrate)
        output.SubstrateData0 = uint4(0u, 0u, 0u, 0u);
        output.SubstrateData1 = uint4(0u, 0u, 0u, 0u);

        return output;
    }

    // ---- Normal mapping ----
    float3 vertexNormal = normalize(input.Normal.xyz);

    // ---- Two Sided: 裏面は幾何法線を反転する (TwoSidedSign 相当) ----
    // PSO 側 (BasePassTwoSided) でカリングが無効化されているため、
    // 裏面ピクセルもここに到達する。
    if (Material.TwoSided && !bIsFrontFace)
    {
        vertexNormal = -vertexNormal;
    }

    float3x3 TBN = BuildTBN(vertexNormal, input.Tangent);
#if TERRAIN_LAYERS
    // 4 レイヤーのワールド空間法線 (各レイヤーはトリプラナー) を重みで足して正規化する
    float3 mappedNormal = TerrainLayerNormalTri(TextureNormal, layerUV0, triWP, TerrainLayerTiling.x, triW, TBN, triN) * layerWeight.x
                        + TerrainLayerNormalTri(TerrainLayer1Normal, layerUV1, triWP, TerrainLayerTiling.y, triW, TBN, triN) * layerWeight.y
                        + TerrainLayerNormalTri(TerrainLayer2Normal, layerUV2, triWP, TerrainLayerTiling.z, triW, TBN, triN) * layerWeight.z
                        + TerrainLayerNormalTri(TerrainLayer3Normal, layerUV3, triWP, TerrainLayer3.x, triW, TBN, triN) * layerWeight.w;
    mappedNormal = normalize(mappedNormal);
#else
    float3 normalSample = TextureNormal.SampleBias(Sampler, input.TexCoord, MaterialTextureMipBias).xyz;
    normalSample = normalSample * 2.0f - 1.0f;
    // 接線空間 → ワールド空間（row-vector × TBN）
    float3 mappedNormal = normalize(mul(normalSample, TBN));
#endif
    float3 worldNormal = normalize(lerp(vertexNormal, mappedNormal, Material.NormalWeight));
    // GBufferA (法線 + シェーディングモデル) は下の経路分岐で書く

#if TERRAIN_LAYERS
    // ---- レイヤーごとのラフネス (b8)。ARM テクスチャは使わない ----
    float ambientOcclusion = 1.0f;
    float roughness = dot(TerrainLayerRoughness.xyz, layerWeight.xyz) + TerrainLayer3.y * layerWeight.w;
    roughness = lerp(roughness, TerrainLayerWet.y, wet);	// D2: 濡れは艶が出る
    float metallic = Material.Metallic;
#else
    // ---- MSR from ARM texture (t2 = GBufferB スロットをマテリアル ARM として流用) ----
    // ワールド座標 G-Buffer は廃止: ライティングパスが深度 +
    // InvViewProjection からワールド座標を再構築する。
    float4 ARM = TextureMSRA.SampleBias(Sampler, input.TexCoord, MaterialTextureMipBias);

    float ambientOcclusion = (ARM.r == 0.0f) ? 1.0f : ARM.r;
    float roughness = (ARM.g == 0.0f) ? Material.Roughness : ARM.g;
    float metallic = (ARM.b == 0.0f) ? Material.Metallic : ARM.b;
#endif

    [branch]
    if (Material.bUseSubstrate)
    {
        // Substrate Slab BSDF (呼出規約 / 意図的乖離は BasePassCommon.hlsl 参照)
        FSubstrateBSDF SlabBSDF = GetMaterialSubstrateSlabBSDF(worldNormal, baseColor.rgb, roughness);

        // GBufferC = DiffuseAlbedo (ライティングパスが Slab の
        // アルベドとして読む)。GBufferB は Metallic=0 / Specular=0.5
        // 固定 (Substrate は F0 で界面を定義するため)。
        output.Color = float4(SlabBSDF.DiffuseAlbedo, baseColor.a);
        output.Normal = EncodeGBufferNormal(worldNormal, GBUFFER_SHADING_MODEL_SUBSTRATE);
        output.MSRA = float4(0.0f, 0.5f, SlabBSDF.Roughness, ambientOcclusion);

        SubstratePackSlabData(SlabBSDF, output.SubstrateData0, output.SubstrateData1);
    }
    else
    {
        // ---- レガシー Metallic/Specular ワークフロー ----
        output.Color = baseColor;
        output.Normal = EncodeGBufferNormal(worldNormal, GBUFFER_SHADING_MODEL_LIT);
        output.MSRA = float4(metallic, Material.Specular, roughness, ambientOcclusion);

        // ヘッダ 0 = 非 Substrate ピクセル (レガシー経路マーカー)
        output.SubstrateData0 = uint4(0u, 0u, 0u, 0u);
        output.SubstrateData1 = uint4(0u, 0u, 0u, 0u);
    }

    return output;
}
