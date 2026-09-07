#include "SurfaceDefinitionFactory.h"

#include "SurfaceDefinition.h"
#include "SurfaceForgeSettings.h"

USurfaceDefinitionFactory::USurfaceDefinitionFactory()
{
	bCreateNew = true;
	bEditAfterNew = true;
	SupportedClass = USurfaceDefinition::StaticClass();
}

UObject* USurfaceDefinitionFactory::FactoryCreateNew(UClass* Class, UObject* InParent, FName Name,
	EObjectFlags Flags, UObject* Context, FFeedbackContext* Warn)
{
	USurfaceDefinition* Definition = NewObject<USurfaceDefinition>(InParent, Class, Name, Flags);
	const USurfaceForgeSettings* Settings = USurfaceForgeSettings::Get();
	Definition->ProviderId = Settings->DefaultProviderId;

	// Left empty on purpose. The configured default model belongs to whichever provider it names, and
	// stamping it here would hand a local model id to a cloud provider - the same fault the subsystem
	// used to have, which reached fal as an endpoint called "gvecchio/StableMaterials". Empty means the
	// chosen provider names its own default at submit time, which is always right.
	Definition->ModelId.Reset();
	Definition->Control = Settings->DefaultControl;
	Definition->Finish = Settings->DefaultFinish;
	return Definition;
}
