#include "Main.h"
#include "ActorClassRegistry.h"

// ---- 登録対象のアクタークラス ----
#include "PostProcessVolume.h"
#include "Camera.h"
#include "Sky.h"
#include "Field.h"
#include "Terrain.h"
#include "Sea.h"
#include "Polygon2D.h"
#include "DirectionalLight.h"
#include "PointLight.h"
#include "SpotLight.h"
#include "RectLight.h"
#include "SunLight.h"
#include "BulbLight.h"
#include "DownLight.h"
#include "PanelLight.h"
#include "ExponentialHeightFog.h"
#include "VolumetricHeightFog.h"
#include "StaticMeshActor.h"
#include "Table.h"
#include "Cat.h"
#include "Lion.h"
#include "Horse.h"
#include "Tree.h"
#include "SkeletalMeshActor.h"
#include "ProceduralChain.h"
#include "Manny.h"
#include "FogVolume.h"
#include "HeterogeneousVolume.h"
#include "Cloud.h"
#include "Campfire.h"

// ============================================================
//  FActorClassRegistry
// ============================================================

std::vector<FActorClassRegistry::Entry>& FActorClassRegistry::Entries()
{
	static std::vector<Entry> entries;
	return entries;
}

std::vector<std::string>& FActorClassRegistry::Names()
{
	static std::vector<std::string> names;
	return names;
}

void FActorClassRegistry::RegisterClass(const std::string& ClassName, SpawnFunc Func)
{
	for (Entry& e : Entries())
	{
		if (e.Name == ClassName)
		{
			e.Func = Func;
			return;
		}
	}
	Entries().push_back({ ClassName, Func });
	Names().push_back(ClassName);
}

AActor* FActorClassRegistry::Spawn(UWorld& World, const std::string& ClassName)
{
	for (const Entry& e : Entries())
	{
		if (e.Name == ClassName)
		{
			return e.Func ? e.Func(World) : nullptr;
		}
	}
	return nullptr;
}

bool FActorClassRegistry::IsRegistered(const std::string& ClassName)
{
	for (const Entry& e : Entries())
	{
		if (e.Name == ClassName)
			return true;
	}
	return false;
}

const std::vector<std::string>& FActorClassRegistry::GetClassNames()
{
	return Names();
}

// ============================================================
//  エンジンのアクタークラス一覧 (登録順 = Outliner "Add Actor" の並び)
// ============================================================
void RegisterEngineActorClasses()
{
	// ---- ワールド設定 ----
	FActorClassRegistry::RegisterClass<APostProcessVolume>();
	FActorClassRegistry::RegisterClass<ACameraActor>();
	FActorClassRegistry::RegisterClass<ASky>();
	FActorClassRegistry::RegisterClass<AField>();
	FActorClassRegistry::RegisterClass<ATerrain>();
	FActorClassRegistry::RegisterClass<ASea>();
	FActorClassRegistry::RegisterClass<AExponentialHeightFog>();
	FActorClassRegistry::RegisterClass<AVolumetricHeightFog>();

	// ---- ライト ----
	FActorClassRegistry::RegisterClass<ADirectionalLight>();
	FActorClassRegistry::RegisterClass<APointLight>();
	FActorClassRegistry::RegisterClass<ASpotLight>();
	FActorClassRegistry::RegisterClass<ARectLight>();
	FActorClassRegistry::RegisterClass<ASunLight>();
	FActorClassRegistry::RegisterClass<ABulbLight>();
	FActorClassRegistry::RegisterClass<ADownLight>();
	FActorClassRegistry::RegisterClass<APanelLight>();

	// ---- スタティックメッシュ ----
	FActorClassRegistry::RegisterClass<AStaticMeshActor>();
	FActorClassRegistry::RegisterClass<ATable>();
	FActorClassRegistry::RegisterClass<ACat>();
	FActorClassRegistry::RegisterClass<ALion>();
	FActorClassRegistry::RegisterClass<AHorse>();
	FActorClassRegistry::RegisterClass<ATree>();

	// ---- スケルタルメッシュ ----
	FActorClassRegistry::RegisterClass<ASkeletalMeshActor>();
	FActorClassRegistry::RegisterClass<AProceduralChain>();
	FActorClassRegistry::RegisterClass<AManny>();

	// ---- ボリューム ----
	FActorClassRegistry::RegisterClass<AFogVolume>();
	FActorClassRegistry::RegisterClass<AHeterogeneousVolume>();
	FActorClassRegistry::RegisterClass<ACloud>();
	FActorClassRegistry::RegisterClass<ACampfire>();

	// ---- 2D ----
	FActorClassRegistry::RegisterClass<APolygon2D>();
}
