#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "EditorSubsystem.h"
#include "SurfaceForgeTypes.h"
#include "SurfaceForgeSubsystem.generated.h"

class ISurfaceProvider;
class USurfaceDefinition;
struct FSurfaceSubmitRequest;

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
	/** Resolves settings, policy and provider for display or submit; reads no image bytes, spends nothing. */
	bool BuildGenerationPlan(const USurfaceDefinition* Definition, bool bFullMaterial, FSurfaceSubmitRequest& Request,
		TSharedPtr<ISurfaceProvider>& Provider, FString& OutError) const;

	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Authoring")
	USurfaceDefinition* CreateDefinition(const FString& AssetName, const FSurfaceDefinitionSpec& Spec, FString& OutError);

	/** Generate inexpensive candidates. Maps may be base-color only on providers that support it. */
	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Generation")
	bool GenerateCandidates(USurfaceDefinition* Definition, FString& OutError);

	/** Run a new full-map request using the selected take’s saved inputs and its seed when known. This is not an exact replay. */
	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Generation")
	bool Graduate(USurfaceDefinition* Definition, FString& OutError);

	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Review")
	bool SelectCandidate(USurfaceDefinition* Definition, const FString& CandidateId, FString& OutError);

	/** Freeze a local source and create a new material. With existing maps, read canonical PNG siblings. */
	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Import")
	FSurfaceImportOutcome ImportLocalSurface(USurfaceDefinition* Definition, const FString& BaseColorFile, bool bUseExistingMaps);

	/** Freeze the exact local or previously generated base color once. Does not submit generation. */
	void FreezeSwatch(const USurfaceDefinition* Definition, const FString& CandidateId,
		TFunction<void(const FString&, const FString&)> OnReady);

	/** Builds a local photo-relief material from the previously frozen swatch bytes. */
	UFUNCTION(BlueprintCallable, Category="SurfaceForge|Import")
	FSurfaceImportOutcome MakeMapsFromSwatch(USurfaceDefinition* Definition, const FString& CandidateId);

	void DownloadAndImport(USurfaceDefinition* Definition, const FString& CandidateId,
		TFunction<void(const FSurfaceImportOutcome&)> OnDone);

	FOnSurfaceForgeJobsChanged OnJobsChanged;
	FOnSurfaceDefinitionEdited OnDefinitionEdited;

private:
	FTSTicker::FDelegateHandle PollHandle;
	TMap<TWeakObjectPtr<USurfaceDefinition>, TArray<FString>> GenerationBatches;
	TSet<TWeakObjectPtr<USurfaceDefinition>> ImportingDefinitions;
	TSet<FString> PollingJobs;
	TSet<FString> ResolvingManifests;

	FSurfaceImportOutcome ImportLocalSurfaceImpl(USurfaceDefinition* Definition, const FString& BaseColorFile, bool bUseExistingMaps, const FString& ParentCandidateId);
	bool StartGeneration(USurfaceDefinition* Definition, bool bFullMaterial, FString& OutError);
	bool Poll(float DeltaSeconds);
	void RefreshGenerationState(USurfaceDefinition* Definition);
	void ResolveManifest(USurfaceDefinition* Definition, const FString& CandidateId, TSharedPtr<ISurfaceProvider> Provider);
	static bool EncodeTexturePng(const UTexture2D* Texture, TArray<uint8>& OutPng, FString& OutError);
};
