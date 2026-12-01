// Provider-neutral vocabulary for material generation and Unreal finishing.

#pragma once

#include "CoreMinimal.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "SurfaceForgeTypes.generated.h"

UENUM(BlueprintType)
enum class ESurfaceMapType : uint8
{
	BaseColor,
	Normal,
	Roughness,
	Metallic,
	Height,
	AmbientOcclusion,
	Opacity,
	Emissive,
	Specular,
	ORM,
};

UENUM(BlueprintType)
enum class ESurfaceMaterialType : uint8
{
	Opaque,
	Metal,
	ClearCoat,
	Fabric,
	Foliage,
	Emissive,
	Translucent,
	Decal,
};

UENUM(BlueprintType)
enum class ESurfaceQuality : uint8
{
	Preview,
	Standard,
	High,
	Ultra,
};

UENUM(BlueprintType)
enum class ESurfaceJobStatus : uint8
{
	Queued,
	Running,
	Succeeded,
	Failed,
	Cancelled,
};

UENUM(BlueprintType)
enum class ESurfaceDefinitionStatus : uint8
{
	Draft,
	Submitting,
	Generating,
	Generated,
	Downloading,
	Imported,
	Failed,
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceProviderCaps
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Input") bool bSupportsText = true;
	UPROPERTY(BlueprintReadOnly, Category="Input") bool bSupportsImage = false;
	UPROPERTY(BlueprintReadOnly, Category="Input") bool bSupportsTextWithImage = false;
	UPROPERTY(BlueprintReadOnly, Category="Input") bool bSupportsMask = false;
	UPROPERTY(BlueprintReadOnly, Category="Output") bool bSupportsTileable = true;
	UPROPERTY(BlueprintReadOnly, Category="Output") bool bSupportsSeed = true;
	UPROPERTY(BlueprintReadOnly, Category="Output") bool bSupportsVariants = true;
	UPROPERTY(BlueprintReadOnly, Category="Behaviour") bool bIsLocal = false;
	UPROPERTY(BlueprintReadOnly, Category="Behaviour") bool bIsMetered = true;
	UPROPERTY(BlueprintReadOnly, Category="Output") int32 MaxResolution = 0;
	/** Nonzero for a fixed-size model. */
	UPROPERTY(BlueprintReadOnly, Category="Output") int32 NativeResolution = 0;
	UPROPERTY(BlueprintReadOnly, Category="Output") TArray<ESurfaceMapType> OutputMaps;
	UPROPERTY(BlueprintReadOnly, Category="Models") TArray<FString> ModelIds;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceProviderOption
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Provider") FString Key;
	UPROPERTY(BlueprintReadOnly, Category="Provider") FText Label;
	UPROPERTY(BlueprintReadOnly, Category="Provider") FText Description;
	UPROPERTY(BlueprintReadOnly, Category="Provider") FString DefaultValue;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceGenerationControl
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation") ESurfaceQuality Quality = ESurfaceQuality::Preview;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation") bool bUseSeed = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation", meta=(EditCondition="bUseSeed")) int32 Seed = 42;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation", meta=(ClampMin="1", ClampMax="16")) int32 Variants = 4;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation", meta=(ClampMin="256", ClampMax="8192")) int32 Resolution = 512;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation") bool bTileable = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation", meta=(ClampMin="0.0", ClampMax="1.0")) float ImageStrength = 0.75f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation") bool bGenerateOnlyBaseColor = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation") TArray<ESurfaceMapType> RequestedMaps;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Generation|Advanced") TMap<FString, FString> Extra;
};

UENUM(BlueprintType)
enum class ESurfacePlacement : uint8
{
	Automatic,
	MeshUV,
	World,
	CompactUV UMETA(DisplayName="Packed mesh UV"),
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceFinishSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish") ESurfaceMaterialType MaterialType = ESurfaceMaterialType::Opaque;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish", meta=(ClampMin="0.1")) float PhysicalWidthCm = 100.f;
	/** Automatic keeps the custom or stock master. MeshUV and World use the corresponding project-configured master. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement") ESurfacePlacement Placement = ESurfacePlacement::Automatic;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement", meta=(ClampMin="0.001")) float UVTiling = 1.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement") float UVOffsetU = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement") float UVOffsetV = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement", meta=(Units="cm")) float WorldOffsetX = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement", meta=(Units="cm")) float WorldOffsetY = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish|Placement", meta=(Units="cm")) float WorldOffsetZ = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish") bool bPackORM = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish") bool bFlipNormalGreen = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish") bool bSaveAssets = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Finish") TSoftObjectPtr<UMaterialInterface> MasterMaterial;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceMapArtifact
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Artifact") ESurfaceMapType Type = ESurfaceMapType::BaseColor;
	UPROPERTY(BlueprintReadOnly, Category="Artifact") FString SourceUrl;
	UPROPERTY(BlueprintReadOnly, Category="Artifact") FString AbsoluteLocalPath;
	UPROPERTY(BlueprintReadOnly, Category="Artifact") int32 Width = 0;
	UPROPERTY(BlueprintReadOnly, Category="Artifact") int32 Height = 0;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceCandidate
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Candidate") FString CandidateId;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") FString JobId;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") FName ProviderId;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") FString ModelId;
	/** The exact preview whose frozen base color supplied this take, when applicable. */
	UPROPERTY(BlueprintReadOnly, Category="Provenance") FString ParentCandidateId;
	UPROPERTY(BlueprintReadOnly, Category="Provenance") FString PromptSnapshot;
	UPROPERTY(BlueprintReadOnly, Category="Provenance") TSoftObjectPtr<UTexture2D> ReferenceImageSnapshot;
	UPROPERTY(BlueprintReadOnly, Category="Provenance") FSurfaceGenerationControl ControlSnapshot;
	UPROPERTY(BlueprintReadOnly, Category="Provenance") FString ResolvedPrompt;
	UPROPERTY(BlueprintReadOnly, Category="Provenance") FDateTime CreatedUtc;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") bool bFullMaterial = false;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") ESurfaceJobStatus Status = ESurfaceJobStatus::Queued;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") int32 Seed = 0;
	/** A completion or explicit supported request confirmed the seed, even if it is zero. */
	UPROPERTY(BlueprintReadOnly, Category="Candidate") bool bHasSeed = false;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") float Progress = 0.f;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") double CostUsd = 0.0;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") TArray<FSurfaceMapArtifact> Maps;
	UPROPERTY(BlueprintReadOnly, Category="Candidate") FString Error;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceImportedMap
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Import") ESurfaceMapType Type = ESurfaceMapType::BaseColor;
	UPROPERTY(BlueprintReadOnly, Category="Import") TSoftObjectPtr<UTexture2D> Texture;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceImportOutcome
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Import") bool bSuccess = false;
	UPROPERTY(BlueprintReadOnly, Category="Import") TSoftObjectPtr<UMaterialInterface> Material;
	UPROPERTY(BlueprintReadOnly, Category="Import") TArray<FSurfaceImportedMap> Maps;
	UPROPERTY(BlueprintReadOnly, Category="Import") TArray<FString> Warnings;
	UPROPERTY(BlueprintReadOnly, Category="Import") FString Error;
};

USTRUCT(BlueprintType)
struct SURFACEFORGE_API FSurfaceDefinitionSpec
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Surface") FString Prompt;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Surface") TSoftObjectPtr<UTexture2D> ReferenceImage;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Surface") FName ProviderId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Surface") FString ModelId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Surface") FSurfaceGenerationControl Control;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Surface") FSurfaceFinishSettings Finish;
};

SURFACEFORGE_API FString SurfaceMapTypeToSlug(ESurfaceMapType Type);
SURFACEFORGE_API bool SurfaceMapTypeFromSlug(const FString& Slug, ESurfaceMapType& OutType);
