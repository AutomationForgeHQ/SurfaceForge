#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "SurfaceForgeTypes.h"
#include "SurfaceForgeSettings.generated.h"

UCLASS(config=EditorPerProjectUserSettings, defaultconfig, meta=(DisplayName="SurfaceForge"))
class SURFACEFORGE_API USurfaceForgeSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	UPROPERTY(config, EditAnywhere, Category="Generation") FName DefaultProviderId = TEXT("SurfaceLocal");
	UPROPERTY(config, EditAnywhere, Category="Generation") FString DefaultModelId = TEXT("gvecchio/StableMaterials");
	UPROPERTY(config, EditAnywhere, Category="Generation") FSurfaceGenerationControl DefaultControl;
	UPROPERTY(config, EditAnywhere, Category="Graduation") FSurfaceFinishSettings DefaultFinish;

	/**
	 * The masters a graduation instances when the definition names none.
	 *
	 * Three, because the providers disagree about what a surface is. StableMaterials and PATINA return
	 * a metalness set; MatFuse returns a specular one, and there is no sensible way to feed a specular
	 * map into a metallic input. A decal is a different domain again rather than a different map list.
	 *
	 * They ship inside this plugin, which is convenient and not durable: an instance parented here
	 * breaks if the plugin is removed. `DeployMastersTo` is the project folder they are copied to, and
	 * a copy that exists there is preferred over the plugin's own - so deploying once makes every later
	 * graduation independent of this plugin.
	 */
	UPROPERTY(config, EditAnywhere, Category="Graduation|Masters") TSoftObjectPtr<UMaterialInterface> MetalnessMaster =
		TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/SurfaceForge/Masters/M_SurfaceForge_Metalness.M_SurfaceForge_Metalness")));
	UPROPERTY(config, EditAnywhere, Category="Graduation|Masters") TSoftObjectPtr<UMaterialInterface> SpecularMaster =
		TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/SurfaceForge/Masters/M_SurfaceForge_Specular.M_SurfaceForge_Specular")));
	UPROPERTY(config, EditAnywhere, Category="Graduation|Masters") TSoftObjectPtr<UMaterialInterface> DecalMaster =
		TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/SurfaceForge/Masters/M_SurfaceForge_Decal.M_SurfaceForge_Decal")));

	/** Optional project-authored masters implementing the placement contract. */
	UPROPERTY(config, EditAnywhere, Category="Graduation|Masters") TSoftObjectPtr<UMaterialInterface> MeshUVMaster;
	UPROPERTY(config, EditAnywhere, Category="Graduation|Masters") TSoftObjectPtr<UMaterialInterface> WorldMaster;

	/** Where Deploy Masters copies them, so generated materials survive this plugin being removed. */
	UPROPERTY(config, EditAnywhere, Category="Graduation|Masters") FString DeployMastersTo = TEXT("/Game/_Generated/SurfaceForge/Masters");
	UPROPERTY(config, EditAnywhere, Category="Paths") FString DefinitionsRoot = TEXT("/Game/_Generated/SurfaceForge/Definitions");
	UPROPERTY(config, EditAnywhere, Category="Paths") FString MaterialsRoot = TEXT("/Game/_Generated/SurfaceForge/Materials");
	UPROPERTY(config, EditAnywhere, Category="Behaviour") float PollIntervalSeconds = 1.5f;

	static const USurfaceForgeSettings* Get() { return GetDefault<USurfaceForgeSettings>(); }
};
