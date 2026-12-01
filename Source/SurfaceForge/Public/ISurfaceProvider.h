#pragma once

#include "CoreMinimal.h"
#include "SurfaceForgeTypes.h"

struct FSurfaceSubmitRequest
{
	FString Prompt;
	TArray<uint8> ReferenceImagePng;
	FString ModelId;
	int32 VariantIndex = 0;
	FSurfaceGenerationControl Control;
};

struct FSurfaceSubmitResult
{
	bool bSuccess = false;
	FString JobId;
	int32 Seed = 0;
	bool bHasSeed = false;
	FString Error;
};

struct FSurfaceJobResult
{
	ESurfaceJobStatus Status = ESurfaceJobStatus::Queued;
	float Progress = -1.f;
	double CostUsd = 0.0;
	FString Error;
};

struct FSurfaceManifestResult
{
	bool bSuccess = false;
	TArray<FSurfaceMapArtifact> Maps;
	int32 Seed = 0;
	bool bHasSeed = false;
	FString ResolvedPrompt;
	FString Error;
};

using FOnSurfaceSubmitted = TFunction<void(const FSurfaceSubmitResult&)>;
using FOnSurfacePolled = TFunction<void(const FSurfaceJobResult&)>;
using FOnSurfaceManifest = TFunction<void(const FSurfaceManifestResult&)>;
using FOnSurfaceDownloaded = TFunction<void(bool, const FString&)>;
using FOnSurfaceTested = TFunction<void(bool, const FString&)>;

class SURFACEFORGE_API ISurfaceProvider
{
public:
	virtual ~ISurfaceProvider() = default;
	virtual FName GetProviderId() const = 0;
	virtual FString GetDisplayName() const = 0;
	virtual FSurfaceProviderCaps GetCaps() const = 0;
	virtual FSurfaceProviderCaps GetCapsForModel(const FString&) const { return GetCaps(); }
	virtual bool IsAvailable(FString& OutReason) const = 0;
	virtual void RefreshState(TFunction<void()> OnDone) { OnDone(); }
	virtual void PrepareForWork(TFunction<void(bool, const FString&)> OnReady)
	{
		FString Reason;
		OnReady(IsAvailable(Reason), Reason);
	}
	virtual FString GetDefaultModelId() const = 0;
	virtual FString GetCredentialServiceName() const = 0;
	virtual FString GetCredentialHelpUrl() const { return FString(); }
	virtual FText GetCredentialPurpose() const { return FText(); }
	virtual bool IsCredentialOptional() const { return false; }
	virtual bool HasCredential() const = 0;
	virtual FText GetOwningPluginName() const { return NSLOCTEXT("SurfaceForge", "CoreOwner", "SurfaceForge"); }
	virtual TArray<FSurfaceProviderOption> GetOptions() const { return {}; }
	/**
	 * What a submission will cost, in words, before it is made.
	 *
	 * `bFullMaterial` separates the two prices that are genuinely different: a preview is one map at
	 * the generation resolution, and a graduation is every map, optionally upscaled, which on a metered
	 * provider is an order of magnitude apart. Quoting one figure for both is how somebody presses a
	 * button expecting three cents and spends sixty.
	 */
	virtual FString DescribeCost(const FSurfaceGenerationControl& Control, bool bFullMaterial) const { return FString(); }

	virtual void Submit(const FSurfaceSubmitRequest& Request, FOnSurfaceSubmitted OnComplete) = 0;
	virtual void Poll(const FString& JobId, FOnSurfacePolled OnComplete) = 0;
	virtual void FetchManifest(const FString& JobId, FOnSurfaceManifest OnComplete) = 0;
	virtual void DownloadMap(const FSurfaceMapArtifact& Map, const FString& AbsolutePath, FOnSurfaceDownloaded OnComplete) = 0;
	virtual void ForgetJob(const FString& JobId) {}
	virtual void TestConnection(FOnSurfaceTested OnComplete) = 0;
};
