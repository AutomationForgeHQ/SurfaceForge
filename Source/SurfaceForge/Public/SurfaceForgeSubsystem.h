#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "EditorSubsystem.h"
#include "SurfaceForgeTypes.h"
#include "SurfaceForgeSubsystem.generated.h"

class ISurfaceProvider;
class USurfaceDefinition;

DECLARE_MULTICAST_DELEGATE(FOnSurfaceForgeJobsChanged);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnSurfaceDefinitionEdited, USurfaceDefinition*);

UCLASS()
class SURFACEFORGE_API USurfaceForgeSubsystem : public UEditorSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	static USurfaceForgeSubsystem* Get();

	UFUNCTION(BlueprintPure, Category="SurfaceForge|Providers") TArray<FName> GetProviderIds() const;
	bool DescribeProvider(FName ProviderId, FSurfaceProviderCaps& Caps, bool& bAvailable, FString& Reason) const;
	TSharedPtr<ISurfaceProvider> ResolveProvider(const USurfaceDefinition* Definition) const;

	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Authoring")
	USurfaceDefinition* CreateDefinition(const FString& AssetName, const FSurfaceDefinitionSpec& Spec, FString& OutError);

	/** Generate inexpensive candidates. Maps may be base-color only on providers that support it. */
	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Generation")
	bool GenerateCandidates(USurfaceDefinition* Definition, FString& OutError);

	/** Regenerate one seeded take as a full map set, then download and import it. */
	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Generation")
	bool Graduate(USurfaceDefinition* Definition, FString& OutError);

	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Review")
	bool SelectCandidate(USurfaceDefinition* Definition, const FString& CandidateId, FString& OutError);

	void DownloadAndImport(USurfaceDefinition* Definition, const FString& CandidateId,
		TFunction<void(const FSurfaceImportOutcome&)> OnDone);

	FOnSurfaceForgeJobsChanged OnJobsChanged;
	FOnSurfaceDefinitionEdited OnDefinitionEdited;

private:
	FTSTicker::FDelegateHandle PollHandle;
	TArray<TWeakObjectPtr<USurfaceDefinition>> ActiveDefinitions;
	TSet<FString> PollingJobs;
	TSet<FString> ResolvingManifests;
	TSet<FString> AutoImportCandidates;

	bool StartGeneration(USurfaceDefinition* Definition, bool bFullMaterial, FString& OutError);
	bool Poll(float DeltaSeconds);
	void ResolveManifest(USurfaceDefinition* Definition, const FString& CandidateId, TSharedPtr<ISurfaceProvider> Provider);
	static bool EncodeTexturePng(const UTexture2D* Texture, TArray<uint8>& OutPng, FString& OutError);
};
