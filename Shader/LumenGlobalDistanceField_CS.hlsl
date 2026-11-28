#include "LumenSceneLightingCommon.hlsl"

// =============================================================
//  LumenGlobalDistanceField_CS
//  Global Distance Field の構築。シーンの全メッシュ SDF を
//  カメラ追従のクリップマップ (128^3, R16F, ワールド距離 [m]) へ
//  合成する。ボリューム外のボクセルは
//    d ~ |p - clamp(p)| + SDF(clamp(p))
//  で近似する。
//
//  C++ 側 (FLumenSceneData::UpdateGlobalDistanceField) が差分更新する:
//  スナップ済み原点とシーン内容 (オブジェクト列 + SDF アトラス世代) が
//  前回ビルドと同じクリップマップはディスパッチしない。
//
//  グループ (8^3 ボクセル = 1 ブリック) ごとにオブジェクトをカリングする:
//  ブリック AABB をボリューム空間へ写し、その AABB と単位立方体の距離から
//  「ブリック内のどのボクセルから見ても MaxDistance より遠い」オブジェクトを
//  groupshared のリストから外す。格納距離は MaxDistance (= クリップマップ半径)
//  で飽和する。トレース (TraceLumenGlobalSDF) のステップは 4 * voxel1 で
//  クランプされ、コーン可視率 d / (tan * t) も tan * t が半径を超えることは
//  無いので、この飽和はトレース結果に影響しない。
//
//  CardStartIndex = ビルド対象のクリップマップ番号 (0/1)。
//  Dispatch: (128/8, 128/8, 128/8)
// =============================================================

// MAX_LUMEN_OBJECTS (LumenScene.h) と 1:1
#define LUMEN_GSDF_MAX_OBJECTS 32u

groupshared uint GroupObjectCount;
groupshared uint GroupObjectList[LUMEN_GSDF_MAX_OBJECTS];

[numthreads(8, 8, 8)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 Gid : SV_GroupID, uint GIndex : SV_GroupIndex)
{
    const float4 clipmap = (CardStartIndex == 0u) ? PassGlobalSDF0 : PassGlobalSDF1;
    const float halfExtent = clipmap.w;
    const float voxelSize = (2.0f * halfExtent) / LUMEN_GLOBAL_SDF_RESOLUTION;

    // 格納距離の上限 (= 遮蔽なしの既定値)
    const float maxDistance = halfExtent;

    // ---- ブリック (8^3 ボクセル) のワールド AABB ----
    const float3 brickMin = clipmap.xyz - halfExtent + (float3) (Gid * 8u) * voxelSize;
    const float3 brickMax = brickMin + 8.0f * voxelSize;

    // ---- ブリック単位のオブジェクトカリング (groupshared リスト) ----
    if (GIndex == 0u)
    {
        GroupObjectCount = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (GIndex < PassNumLumenObjects && GIndex < LUMEN_GSDF_MAX_OBJECTS)
    {
        FLumenSceneObject obj = LumenSceneObjects[GIndex];
        if (obj.bValid != 0u)
        {
            // ブリックの 8 頂点をボリューム空間 [-1,1] へ写し AABB を取る
            // (アフィン像の凸包は頂点像の AABB に含まれる)
            float3 vMin = float3(1e9f, 1e9f, 1e9f);
            float3 vMax = float3(-1e9f, -1e9f, -1e9f);
            [unroll]
            for (uint c = 0u; c < 8u; ++c)
            {
                float3 corner = float3(
                    (c & 1u) ? brickMax.x : brickMin.x,
                    (c & 2u) ? brickMax.y : brickMin.y,
                    (c & 4u) ? brickMax.z : brickMin.z);
                float3 pV = mul(float4(corner, 1.0f), obj.WorldToVolume).xyz;
                vMin = min(vMin, pV);
                vMax = max(vMax, pV);
            }

            // AABB と単位立方体の距離 (ボリューム空間) -> ワールド距離の下限。
            // SDF 項は正規化距離 [-1,1] * w なので -w を下限として引く (保守側)。
            const float3 gap = max(max(vMin - 1.0f, -1.0f - vMax), 0.0f);
            const float distanceScale = obj.VolumeUVScaleAndDistance.w;
            const float lowerBound = length(gap) * distanceScale - distanceScale;

            if (lowerBound <= maxDistance)
            {
                uint slot;
                InterlockedAdd(GroupObjectCount, 1u, slot);
                GroupObjectList[slot] = GIndex;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // ---- ボクセル中心のワールド座標 ----
    float3 uvw = ((float3) DTid + 0.5f) / LUMEN_GLOBAL_SDF_RESOLUTION;
    float3 worldPos = clipmap.xyz + (uvw - 0.5f) * (2.0f * halfExtent);

    float minDistance = maxDistance;

    const uint numObjects = GroupObjectCount;

    [loop]
    for (uint i = 0u; i < numObjects; ++i)
    {
        FLumenSceneObject obj = LumenSceneObjects[GroupObjectList[i]];

        float d = GetLumenObjectDistanceApprox(obj, worldPos);

        minDistance = min(minDistance, d);
    }

    RWGlobalSDF[DTid] = minDistance;
}
