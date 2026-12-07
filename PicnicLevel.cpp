#include "Main.h"
#include "Levels.h"
#include "World.h"

#include "PostProcessVolume.h"
#include "SunLight.h"
#include "BulbLight.h"
#include "DownLight.h"
#include "PanelLight.h"
#include "Camera.h"
#include "Sky.h"
#include "Field.h"
#include "Table.h"
#include "Cat.h"
#include "Lion.h"
#include "Horse.h"
#include "VolumetricHeightFog.h"
#include "Tree.h"
#include "ProceduralChain.h"
#include "Manny.h"
#include "FogVolume.h"
#include "Cloud.h"
#include "Campfire.h"
#include "Polygon2D.h"

// ============================================================
//  Picnic : ピクニックテーブルのフルシーン (旧 GameManager のスポーン一覧)
//
//  ここは「何をどの順で置くか」だけ。各アクターの配置 / ライト / マテリアル /
//  生成パラメータは Saved/Levels/Picnic.level (Details で編集して Save) が持ち、
//  開くときに ULevel::ApplyFileToWorld が添字 + クラス名一致で重ねる。
//
//  スポーン順 = FScene への登録順 = ベースパスの描画順 = [Actor.N] の添字。
//  .level / EngineSettings.ini の [Actor.N] は添字で対応付けるので、既存の行の
//  順序は変えず、新しいアクターは末尾に足すこと。
//  -taatest はこの添字を前提にする (カメラ 5 / Table 8 / Cat 9)。
// ============================================================
void SpawnLevel_Picnic(UWorld& World)
{
	World.SpawnActor<APostProcessVolume>();		// [0]  グローバルポスプロ (bUnbound)

	World.SpawnActor<ASunLight>();				// [1]  太陽 (3 lux)
	World.SpawnActor<ABulbLight>();				// [2]  暖色の電球 (800 lm)
	World.SpawnActor<ADownLight>();				// [3]  真上からのダウンライト (2000 lm)
	World.SpawnActor<APanelLight>();			// [4]  寒色のパネルライト (1500 lm)

	World.SpawnActor<ACameraActor>();			// [5]
	World.SpawnActor<ASky>();					// [6]
	World.SpawnActor<AField>();					// [7]

	World.SpawnActor<ATable>();					// [8]  ピクニックテーブル
	World.SpawnActor<ACat>();					// [9]  猫の石像
	World.SpawnActor<ALion>();					// [10] ライオンの頭像
	World.SpawnActor<AHorse>();					// [11] 馬の像

	World.SpawnActor<AVolumetricHeightFog>();	// [12] 高さフォグ + Volumetric Fog
	World.SpawnActor<ATree>();					// [13] プロシージャルツリー
	World.SpawnActor<AProceduralChain>();		// [14] プロシージャルなチェーンのリグ (GPU スキニング)
	World.SpawnActor<AManny>();					// [15] マネキン
	World.SpawnActor<AFogVolume>();				// [16] Volume マテリアルの霧 (Volumetric Fog へボクセル化)
	World.SpawnActor<ACloud>();					// [17] Heterogeneous Volume の積雲
	World.SpawnActor<ACampfire>();				// [18] 焚き火 (Heterogeneous Volume の炎 + ライト)

	//World.SpawnActor<APolygon2D>();			// 2D オーバーレイ (使う場合は必ず最後にスポーン)
}
