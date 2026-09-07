#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "SurfaceForgeTypes.h"
#include "SurfaceDefinition.generated.h"

UCLASS(BlueprintType)
class SURFACEFORGE_API USurfaceDefinition : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="1 Intent", meta=(MultiLine=true)) FString Prompt;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="1 Intent") TSoftObjectPtr<UTexture2D> ReferenceImage;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="2 Generation") FName ProviderId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="2 Generation") FString ModelId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="2 Generation") FSurfaceGenerationControl Control;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="3 Graduation") FSurfaceFinishSettings Finish;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="4 State") ESurfaceDefinitionStatus Status = ESurfaceDefinitionStatus::Draft;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="4 State") TArray<FSurfaceCandidate> Candidates;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="4 State") FString SelectedCandidateId;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="4 State") FString LastError;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="5 Result") FSurfaceImportOutcome LastImport;

	UFUNCTION(BlueprintPure, Category="SurfaceForge") bool HasInput() const;
	UFUNCTION(BlueprintPure, Category="SurfaceForge") bool IsBusy() const;
	UFUNCTION(BlueprintPure, Category="SurfaceForge") FSurfaceCandidate GetSelectedCandidate() const;
	UFUNCTION(BlueprintCallable, Category="SurfaceForge") void ApplySpec(const FSurfaceDefinitionSpec& Spec);

	/** Human-facing buttons in the Details panel. They call the same subsystem exposed to agents. */
	UFUNCTION(CallInEditor, Category="SurfaceForge|Actions") void GenerateCandidatesNow();
	UFUNCTION(CallInEditor, Category="SurfaceForge|Actions") void GraduateSelectedCandidateNow();
	UFUNCTION(CallInEditor, Category="SurfaceForge|Actions") void ImportSelectedCandidateNow();

	FSurfaceCandidate* FindCandidateMutable(const FString& CandidateId);
	FSurfaceCandidate* FindCandidateByJobMutable(const FString& JobId);
	const FSurfaceCandidate* FindSelectedCandidatePtr() const;
};
