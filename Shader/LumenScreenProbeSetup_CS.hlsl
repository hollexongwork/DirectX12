#include "LumenSceneLightingCommon.hlsl"
#include "LumenProbeCommon.hlsl"

// =============================================================
//  LumenScreenProbeSetup_CS
//  ScreenProbeGather のプローブ配置 (均一グリッド版)。
//  16px ごとのアンカーピクセルから G-Buffer を読み、プローブの
//  ジオメトリ (法線 + ビュー距離) を確定する。
//    u4 = ProbeGeo (RGBA16F): xyz = ワールド法線, w = ビュー距離
//         (w <= 0 = 無効プローブ: スカイ / Unlit)
//  Dispatch: (ceil(PW/8), ceil(PH/8), 1)
// =============================================================

RWTexture2D<float4> RWProbeGeo : register(u4);

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const uint2 probeCount = (uint2) PassProbeParams0.xy;
    if (DTid.x >= probeCount.x || DTid.y >= probeCount.y)
    {
        return;
    }

    // アンカーピクセル (セル内をフレームごとにジッタ)
    uint2 anchor = LumenGetProbeAnchor(DTid.xy);

    float deviceDepth = LumenSceneDepth.Load(int3(anchor, 0));
    float4 normalSample = LumenGBufferNormal.Load(int3(anchor, 0));

    // スカイ (深度クリア値 1.0) / Unlit (GBufferA.a = UNLIT) は無効プローブ
    if (deviceDepth >= 0.9999f || !IsGBufferLit(normalSample))
    {
        RWProbeGeo[DTid.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    float3 worldPos = LumenReconstructWorldPosition(anchor, deviceDepth);
    float viewDist = length(worldPos - PassCameraOrigin.xyz);

    RWProbeGeo[DTid.xy] = float4(DecodeGBufferNormal(normalSample), viewDist);
}
