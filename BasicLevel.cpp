#include "Main.h"
#include "Levels.h"
#include "World.h"

#include "PostProcessVolume.h"
#include "SunLight.h"
#include "Camera.h"
#include "Sky.h"
#include "Field.h"
#include "VolumetricHeightFog.h"

// ============================================================
//  Basic : 空 / 地面 / 太陽 / 高さフォグだけの最小シーン (新しいレベルの雛形)。
//  File > New Level もこの構成から始める (名前 "Untitled" のファイルだけのレベル)。
//
//  その場の配置調整も可:
//    ACat* cat = World.SpawnActor<ACat>();
//    cat->SetActorLocation({ 0.0f, 0.0f, -8.0f });
// ============================================================
void SpawnLevel_Basic(UWorld& World)
{
	World.SpawnActor<APostProcessVolume>();		// [0]
	World.SpawnActor<ASunLight>();				// [1]
	World.SpawnActor<ACameraActor>();			// [2]
	World.SpawnActor<ASky>();					// [3]
	World.SpawnActor<AField>();					// [4]
	World.SpawnActor<AVolumetricHeightFog>();	// [5]
}
