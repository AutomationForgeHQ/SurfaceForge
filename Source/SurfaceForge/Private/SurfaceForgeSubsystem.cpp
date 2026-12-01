#include "SurfaceForgeSubsystem.h"

#include "ISurfaceProvider.h"
#include "SurfaceDefinition.h"
#include "SurfaceForge.h"
#include "SurfaceForgeSettings.h"
#include "SurfaceMaterialImporter.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Editor.h"
#include "Engine/Texture2D.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ObjectTools.h"
#include "Serialization/Archive.h"
#include "UObject/Package.h"

namespace SurfaceForgeFlow
{
	void AddRequiredChannels(TArray<ESurfaceMapType>& Types, ESurfaceMaterialType Material)
	{
		Types.AddUnique(ESurfaceMapType::BaseColor);
		Types.AddUnique(ESurfaceMapType::Normal);
		Types.AddUnique(ESurfaceMapType::Roughness);
		if (Material == ESurfaceMaterialType::Metal) Types.AddUnique(ESurfaceMapType::Metallic);
		if (Material == ESurfaceMaterialType::Decal) Types.AddUnique(ESurfaceMapType::Opacity);
	}

	FString ManifestError(const TArray<FSurfaceMapArtifact>& Maps, const TArray<ESurfaceMapType>& Required)
	{
		TSet<ESurfaceMapType> Seen;
		for (const FSurfaceMapArtifact& Item : Maps)
		{
			if (SurfaceMapTypeToSlug(Item.Type) == TEXT("unknown")) return TEXT("Map manifest contains an unknown map type.");
			if (Seen.Contains(Item.Type)) return FString::Printf(TEXT("Map manifest contains duplicate %s maps."), *SurfaceMapTypeToSlug(Item.Type));
			Seen.Add(Item.Type);
		}
		TArray<ESurfaceMapType> Expected = Required;
		Expected.AddUnique(ESurfaceMapType::BaseColor);
		TArray<FString> Missing;
		for (ESurfaceMapType Type : Expected)
		{
			if (!Seen.Contains(Type)) Missing.Add(SurfaceMapTypeToSlug(Type));
		}
		return Missing.IsEmpty() ? FString() : FString::Printf(TEXT("Incomplete map set. Missing: %s."), *FString::Join(Missing, TEXT(", ")));
	}

	FString AbsolutePath(const FString& Path)
	{
		if (Path.IsEmpty()) return FString();
		FString Full = FPaths::ConvertRelativePathToFull(Path); FPaths::NormalizeFilename(Full);
		return FPaths::CollapseRelativeDirectories(Full) ? Full : FString();
	}

	// This is a cheap completeness check, not a decoder. Import validates the actual PNG pixels.
	bool HasPngPayload(const FString& Path)
	{
		if (Path.IsEmpty()) return false;
		TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path, FILEREAD_Silent));
		if (!Reader || Reader->TotalSize() < 46) return false;
		static const uint8 PngHeader[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82};
		static const uint8 PngEnd[] = {0,0,0,0,73,69,78,68,174,66,96,130};
		uint8 Header[sizeof(PngHeader)], End[sizeof(PngEnd)];
		Reader->Serialize(Header, sizeof(Header)); Reader->Seek(Reader->TotalSize() - sizeof(End));
		Reader->Serialize(End, sizeof(End));
		return !Reader->IsError() && FMemory::Memcmp(Header, PngHeader, sizeof(Header)) == 0
			&& FMemory::Memcmp(End, PngEnd, sizeof(End)) == 0;
	}
}

USurfaceForgeSubsystem* USurfaceForgeSubsystem::Get()
{
	return GEditor ? GEditor->GetEditorSubsystem<USurfaceForgeSubsystem>() : nullptr;
}

void USurfaceForgeSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	PollHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &USurfaceForgeSubsystem::Poll),
		FMath::Max(0.25f, USurfaceForgeSettings::Get()->PollIntervalSeconds));
}

void USurfaceForgeSubsystem::Deinitialize()
{
	if (PollHandle.IsValid()) FTSTicker::GetCoreTicker().RemoveTicker(PollHandle);
	PollHandle.Reset(); GenerationBatches.Empty(); ImportingDefinitions.Empty(); PollingJobs.Empty(); ResolvingManifests.Empty();
	Super::Deinitialize();
}

TArray<FName> USurfaceForgeSubsystem::GetProviderIds() const
{
	if (const FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded()) return Module->GetProviderIds();
	return {};
}

bool USurfaceForgeSubsystem::DescribeProvider(FName ProviderId, FSurfaceProviderCaps& Caps,
	bool& bAvailable, FString& Reason) const
{
	FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
	TSharedPtr<ISurfaceProvider> Provider = Module ? Module->FindProvider(ProviderId) : nullptr;
	if (!Provider.IsValid()) { Reason = TEXT("That provider is not registered."); bAvailable = false; return false; }
	Caps = Provider->GetCaps(); bAvailable = Provider->IsAvailable(Reason); return true;
}

TSharedPtr<ISurfaceProvider> USurfaceForgeSubsystem::ResolveProvider(const USurfaceDefinition* Definition) const
{
	if (!Definition) return nullptr;
	const FName Id = Definition->ProviderId.IsNone() ? USurfaceForgeSettings::Get()->DefaultProviderId : Definition->ProviderId;
	FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
	return Module ? Module->FindProvider(Id) : nullptr;
}

USurfaceDefinition* USurfaceForgeSubsystem::CreateDefinition(const FString& AssetName,
	const FSurfaceDefinitionSpec& Spec, FString& OutError)
{
	OutError.Reset();
	const FString SafeName = ObjectTools::SanitizeObjectName(AssetName.IsEmpty() ? TEXT("SD_Surface") : AssetName);
	FAssetToolsModule& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
	FString PackageName, UniqueName;
	Tools.Get().CreateUniqueAssetName(USurfaceForgeSettings::Get()->DefinitionsRoot / SafeName,
		FString(), PackageName, UniqueName);
	UPackage* Package = CreatePackage(*PackageName);
	USurfaceDefinition* Definition = NewObject<USurfaceDefinition>(
		Package, *UniqueName, RF_Public | RF_Standalone | RF_Transactional);
	if (!Definition) { OutError = TEXT("Could not create a Surface Definition asset."); return nullptr; }
	Definition->ApplySpec(Spec);
	if (Definition->ProviderId.IsNone()) Definition->ProviderId = USurfaceForgeSettings::Get()->DefaultProviderId;
	// The configured default model belongs to whichever provider it names, so it must not be stamped
	// onto a definition pointed at a different one. Doing that sent "gvecchio/StableMaterials" - a
	// local model - to fal as an endpoint, and the vendor answered `Application "StableMaterials" not
	// found`, which reads as a broken adapter rather than a mismatched setting.
	//
	// Left empty, the right thing already happens: StartGeneration asks the chosen provider for its
	// own default at submit time. So the setting is honoured only where it applies.
	if (Definition->ModelId.IsEmpty())
	{
		const FString& Configured = USurfaceForgeSettings::Get()->DefaultModelId;
		const TSharedPtr<ISurfaceProvider> Provider = ResolveProvider(Definition);
		if (!Configured.IsEmpty() && Provider && Provider->GetCaps().ModelIds.Contains(Configured))
		{
			Definition->ModelId = Configured;
		}
	}
	FAssetRegistryModule::AssetCreated(Definition); Definition->MarkPackageDirty();
	return Definition;
}

bool USurfaceForgeSubsystem::GenerateCandidates(USurfaceDefinition* Definition, FString& OutError)
{
	return StartGeneration(Definition, false, OutError);
}

bool USurfaceForgeSubsystem::Graduate(USurfaceDefinition* Definition, FString& OutError)
{
	return StartGeneration(Definition, true, OutError);
}

bool USurfaceForgeSubsystem::BuildGenerationPlan(const USurfaceDefinition* Definition, bool bFullMaterial,
	FSurfaceSubmitRequest& Request, TSharedPtr<ISurfaceProvider>& Provider, FString& OutError) const
{
	Request = FSurfaceSubmitRequest(); Provider.Reset(); OutError.Reset();
	if (!Definition) { OutError = TEXT("A Surface Definition is required."); return false; }
	const FSurfaceCandidate* Selected = bFullMaterial ? Definition->FindSelectedCandidatePtr() : nullptr;
	if (bFullMaterial && (!Selected || Selected->bFullMaterial || Selected->Status != ESurfaceJobStatus::Succeeded || Selected->Maps.IsEmpty()))
	{
		OutError = TEXT("Select a completed preview before starting a new full-map run."); return false;
	}

	const FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
	Provider = Selected ? (Module ? Module->FindProvider(Selected->ProviderId) : nullptr) : ResolveProvider(Definition);
	if (!Provider) { OutError = TEXT("No matching SurfaceForge provider is enabled."); return false; }
	Request.ModelId = Selected ? Selected->ModelId : Definition->ModelId;
	if (Request.ModelId.IsEmpty()) Request.ModelId = Provider->GetDefaultModelId();
	const FSurfaceProviderCaps Caps = Provider->GetCapsForModel(Request.ModelId);
	if (!Caps.ModelIds.IsEmpty() && !Caps.ModelIds.Contains(Request.ModelId))
	{
		OutError = FString::Printf(TEXT("Unknown model '%s' for %s."), *Request.ModelId, *Provider->GetDisplayName()); return false;
	}

	Request.Prompt = Selected ? Selected->PromptSnapshot : Definition->Prompt;
	const auto Reference = Selected ? Selected->ReferenceImageSnapshot : Definition->ReferenceImage;
	const bool bText = !Request.Prompt.TrimStartAndEnd().IsEmpty();
	const bool bImage = !Reference.IsNull();
	if (!bText && !bImage) { OutError = TEXT("A prompt or reference image is required."); return false; }
	if ((bText && !Caps.bSupportsText) || (bImage && !Caps.bSupportsImage)
		|| (bText && bImage && !Caps.bSupportsTextWithImage))
	{
		OutError = FString::Printf(TEXT("Model '%s' does not support this prompt/reference combination."), *Request.ModelId); return false;
	}

	FSurfaceGenerationControl& Control = Request.Control;
	Control = Selected ? Selected->ControlSnapshot : Definition->Control;
	// Materialize provider options advertised as defaults at preview time. Hidden model/runner
	// defaults and the referenced asset's source bytes are not frozen by this snapshot.
	if (!Selected)
	{
		for (const FSurfaceProviderOption& Option : Provider->GetOptions())
		{
			if (!Option.Key.IsEmpty() && !Control.Extra.Contains(Option.Key)) Control.Extra.Add(Option.Key, Option.DefaultValue);
		}
	}
	if (Caps.NativeResolution > 0 && Control.Resolution != Caps.NativeResolution)
	{
		OutError = FString::Printf(TEXT("Model '%s' requires %d px, not %d px."), *Request.ModelId, Caps.NativeResolution, Control.Resolution); return false;
	}
	if (Control.Resolution < 256 || Control.Resolution > 8192 || (Caps.MaxResolution > 0 && Control.Resolution > Caps.MaxResolution))
	{
		OutError = FString::Printf(TEXT("Requested resolution %d px is not supported by %s."), Control.Resolution, *Request.ModelId); return false;
	}
	if (Selected)
	{
		// Historic adapters did not distinguish a reported seed from a fallback; legacy holds are unknown.
		Control.bUseSeed = Caps.bSupportsSeed && Selected->bHasSeed;
		Control.Seed = Control.bUseSeed ? Selected->Seed : 0;
	}
	else if (Control.bUseSeed && !Caps.bSupportsSeed)
	{
		OutError = FString::Printf(TEXT("Model '%s' does not support a locked seed."), *Request.ModelId); return false;
	}

	Control.bGenerateOnlyBaseColor = !bFullMaterial;
	Control.Variants = bFullMaterial || !Caps.bSupportsVariants ? 1 : FMath::Clamp(Control.Variants, 1, 16);
	if (Control.bUseSeed && Control.Seed > MAX_int32 - (Control.Variants - 1))
	{
		OutError = TEXT("Seed plus variant count exceeds the signed 32-bit range."); return false;
	}
	if (bFullMaterial)
	{
		if (Control.RequestedMaps.IsEmpty()) Control.RequestedMaps = Caps.OutputMaps;
		SurfaceForgeFlow::AddRequiredChannels(Control.RequestedMaps, Definition->Finish.MaterialType);
	}
	// Preview still renders BaseColor only. RequestedMaps retains the author's choices for the later, separate paid run.
	TArray<ESurfaceMapType> DistinctMaps;
	for (const ESurfaceMapType Type : Control.RequestedMaps)
	{
		if (SurfaceMapTypeToSlug(Type) == TEXT("unknown") || (!Caps.OutputMaps.IsEmpty() && !Caps.OutputMaps.Contains(Type)))
		{
			OutError = FString::Printf(TEXT("Model '%s' does not support the requested %s map."), *Request.ModelId, *SurfaceMapTypeToSlug(Type)); return false;
		}
		DistinctMaps.AddUnique(Type);
	}
	Control.RequestedMaps = MoveTemp(DistinctMaps);
	return true;
}

bool USurfaceForgeSubsystem::StartGeneration(USurfaceDefinition* Definition, bool bFullMaterial, FString& OutError)
{
	FSurfaceSubmitRequest Request;
	TSharedPtr<ISurfaceProvider> Provider;
	if (!BuildGenerationPlan(Definition, bFullMaterial, Request, Provider, OutError)) return false;
	const TWeakObjectPtr<USurfaceDefinition> DefinitionKey(Definition);
	if (GenerationBatches.Contains(DefinitionKey) || ImportingDefinitions.Contains(DefinitionKey))
	{
		OutError = TEXT("This definition already has work in flight."); return false;
	}
	FString Reason;
	if (!Provider->IsAvailable(Reason))
	{
		OutError = Reason.IsEmpty() ? TEXT("The provider is not available.") : Reason; return false;
	}
	const auto Reference = bFullMaterial ? Definition->FindSelectedCandidatePtr()->ReferenceImageSnapshot : Definition->ReferenceImage;
	if (!Reference.IsNull() && !EncodeTexturePng(Reference.LoadSynchronous(), Request.ReferenceImagePng, OutError)) return false;

	Definition->Modify();
	Definition->Status = ESurfaceDefinitionStatus::Submitting; Definition->LastError.Reset();
	TArray<FString> Batch; Batch.Reserve(Request.Control.Variants);
	const int32 BaseSeed = Request.Control.Seed;
	for (int32 Index = 0; Index < Request.Control.Variants; ++Index)
	{
		FSurfaceCandidate& Candidate = Definition->Candidates.AddDefaulted_GetRef();
		Candidate.CandidateId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
		Candidate.ProviderId = Provider->GetProviderId();
		Candidate.ModelId = Request.ModelId;
		Candidate.PromptSnapshot = Request.Prompt;
		Candidate.ReferenceImageSnapshot = Reference;
		Candidate.ControlSnapshot = Request.Control;
		Candidate.ControlSnapshot.Seed = Request.Control.bUseSeed ? BaseSeed + Index : 0;
		Candidate.CreatedUtc = FDateTime::UtcNow();
		Candidate.Seed = Candidate.ControlSnapshot.Seed;
		Candidate.bFullMaterial = bFullMaterial;
		Batch.Add(Candidate.CandidateId);
	}
	const TWeakObjectPtr<USurfaceDefinition> WeakDefinition = Definition;
	const TWeakObjectPtr<USurfaceForgeSubsystem> WeakSelf(this);
	GenerationBatches.Add(WeakDefinition, Batch);
	for (int32 Index = 0; Index < Batch.Num(); ++Index)
	{
		Request.VariantIndex = Index;
		Request.Control.Seed = Request.Control.bUseSeed ? BaseSeed + Index : 0;
		Provider->Submit(Request, [WeakSelf, WeakDefinition, CandidateId = Batch[Index]](const FSurfaceSubmitResult& Result)
		{
			USurfaceForgeSubsystem* Self = WeakSelf.Get(); USurfaceDefinition* Def = WeakDefinition.Get();
			if (!Self || !Def || !Self->GenerationBatches.Contains(WeakDefinition)) return;
			FSurfaceCandidate* Item = Def->FindCandidateMutable(CandidateId);
			if (!Item || !Item->JobId.IsEmpty() || Item->Status != ESurfaceJobStatus::Queued) return;
			Def->Modify();
			if (!Result.bSuccess || Result.JobId.IsEmpty())
			{
				Item->Status = ESurfaceJobStatus::Failed;
				Item->Error = Result.Error.IsEmpty() ? TEXT("The provider did not return a job ID.") : Result.Error;
			}
			else
			{
				Item->JobId = Result.JobId;
				Item->bHasSeed = Result.bHasSeed || Item->ControlSnapshot.bUseSeed;
				if (Result.bHasSeed) Item->Seed = Result.Seed;
			}
			Self->RefreshGenerationState(Def);
		});
	}
	Definition->MarkPackageDirty();
	OnDefinitionEdited.Broadcast(Definition);
	return true;
}

void USurfaceForgeSubsystem::RefreshGenerationState(USurfaceDefinition* Definition)
{
	const TWeakObjectPtr<USurfaceDefinition> Key(Definition);
	const TArray<FString>* Batch = GenerationBatches.Find(Key);
	if (!Batch) return;
	int32 Successes = 0, Failures = 0; bool bSubmitting = false, bRunning = false;
	FString FullCandidate, FirstFailure;
	for (const FString& Id : *Batch)
	{
		const FSurfaceCandidate* Item = Definition->FindCandidateMutable(Id);
		if (Item && Item->Status == ESurfaceJobStatus::Succeeded)
		{
			++Successes;
			if (Item->bFullMaterial) FullCandidate = Id;
			if (Definition->SelectedCandidateId.IsEmpty()) Definition->SelectedCandidateId = Id;
		}
		else if (!Item || Item->Status == ESurfaceJobStatus::Failed || Item->Status == ESurfaceJobStatus::Cancelled)
		{
			++Failures;
			if (FirstFailure.IsEmpty()) FirstFailure = Item && !Item->Error.IsEmpty() ? Item->Error : TEXT("A candidate failed, was cancelled or was removed.");
		}
		else if (Item->JobId.IsEmpty()) bSubmitting = true;
		else bRunning = true;
	}
	if (bSubmitting || bRunning)
	{
		Definition->Status = bRunning ? ESurfaceDefinitionStatus::Generating : ESurfaceDefinitionStatus::Submitting;
	}
	else
	{
		Definition->Status = Successes > 0 ? ESurfaceDefinitionStatus::Generated : ESurfaceDefinitionStatus::Failed;
		Definition->LastError = Failures == 0 ? FString() : FString::Printf(
			TEXT("%d ready, %d failed. %s"), Successes, Failures, *FirstFailure);
		GenerationBatches.Remove(Key);
	}
	Definition->MarkPackageDirty();
	if (!bSubmitting && !bRunning && !FullCandidate.IsEmpty())
	{
		DownloadAndImport(Definition, FullCandidate, [](const FSurfaceImportOutcome&) {});
		return;
	}
	OnJobsChanged.Broadcast(); OnDefinitionEdited.Broadcast(Definition);
}

bool USurfaceForgeSubsystem::Poll(float DeltaSeconds)
{
	TArray<TWeakObjectPtr<USurfaceDefinition>> Definitions;
	GenerationBatches.GenerateKeyArray(Definitions);
	for (const TWeakObjectPtr<USurfaceDefinition>& WeakDefinition : Definitions)
	{
		USurfaceDefinition* Definition = WeakDefinition.Get();
		if (!Definition) { GenerationBatches.Remove(WeakDefinition); continue; }
		const TArray<FString>* Batch = GenerationBatches.Find(WeakDefinition);
		if (!Batch) continue;
		// Providers are allowed to complete synchronously and remove a batch. Don't hold references across calls.
		const TArray<FString> CandidateIds = *Batch;
		for (const FString& CandidateId : CandidateIds)
		{
			FSurfaceCandidate* Item = Definition->FindCandidateMutable(CandidateId);
			if (!Item || Item->JobId.IsEmpty() || (Item->Status != ESurfaceJobStatus::Queued && Item->Status != ESurfaceJobStatus::Running)
				|| PollingJobs.Contains(CandidateId) || ResolvingManifests.Contains(CandidateId)) continue;
			FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
			TSharedPtr<ISurfaceProvider> Provider = Module ? Module->FindProvider(Item->ProviderId) : nullptr;
			if (!Provider)
			{
				Definition->Modify(); Item->Status = ESurfaceJobStatus::Failed; Item->Error = TEXT("The provider was disabled while the job was running.");
				RefreshGenerationState(Definition); continue;
			}
			const FString JobId = Item->JobId;
			const TWeakObjectPtr<USurfaceForgeSubsystem> WeakSelf(this);
			PollingJobs.Add(CandidateId);
			Provider->Poll(JobId, [WeakSelf, WeakDefinition, Provider, JobId, CandidateId](const FSurfaceJobResult& Result)
			{
				USurfaceForgeSubsystem* Self = WeakSelf.Get(); if (!Self) return;
				Self->PollingJobs.Remove(CandidateId);
				USurfaceDefinition* Def = WeakDefinition.Get();
				if (!Def || !Self->GenerationBatches.Contains(WeakDefinition)) return;
				FSurfaceCandidate* Polled = Def->FindCandidateMutable(CandidateId); if (!Polled || Polled->JobId != JobId) return;
				Def->Modify(); Polled->Progress = Result.Progress; Polled->CostUsd = Result.CostUsd;
				if (Result.Status == ESurfaceJobStatus::Succeeded)
				{
					Polled->Status = ESurfaceJobStatus::Running; // Not ready until the entire manifest is validated.
					Self->ResolveManifest(Def, CandidateId, Provider);
					return;
				}
				Polled->Status = Result.Status;
				if (Result.Status == ESurfaceJobStatus::Failed || Result.Status == ESurfaceJobStatus::Cancelled) Polled->Error = Result.Error;
				Self->RefreshGenerationState(Def);
			});
		}
	}
	return true;
}

void USurfaceForgeSubsystem::ResolveManifest(USurfaceDefinition* Definition, const FString& CandidateId,
	TSharedPtr<ISurfaceProvider> Provider)
{
	FSurfaceCandidate* Candidate = Definition ? Definition->FindCandidateMutable(CandidateId) : nullptr;
	if (!Candidate || ResolvingManifests.Contains(CandidateId)) return;
	const FString JobId = Candidate->JobId; ResolvingManifests.Add(CandidateId);
	const TWeakObjectPtr<USurfaceDefinition> WeakDefinition(Definition);
	const TWeakObjectPtr<USurfaceForgeSubsystem> WeakSelf(this);
	Provider->FetchManifest(JobId, [WeakSelf, WeakDefinition, CandidateId, JobId](const FSurfaceManifestResult& Result)
	{
		USurfaceForgeSubsystem* Self = WeakSelf.Get(); if (!Self) return;
		Self->ResolvingManifests.Remove(CandidateId);
		USurfaceDefinition* Def = WeakDefinition.Get();
		if (!Def || !Self->GenerationBatches.Contains(WeakDefinition)) return;
		FSurfaceCandidate* Item = Def->FindCandidateMutable(CandidateId); if (!Item || Item->JobId != JobId) return;
		Def->Modify();
		FString Error = Result.bSuccess ? SurfaceForgeFlow::ManifestError(Result.Maps, Item->bFullMaterial ? Item->ControlSnapshot.RequestedMaps : TArray<ESurfaceMapType>()) : Result.Error;
		Item->Maps = Result.Maps;
		if (!Result.bSuccess || !Error.IsEmpty())
		{
			Item->Status = ESurfaceJobStatus::Failed;
			Item->Error = Error.IsEmpty() ? TEXT("The provider did not return a usable map manifest.") : Error;
		}
		else
		{
			Item->Status = ESurfaceJobStatus::Succeeded;
			if (Result.bHasSeed) { Item->Seed = Result.Seed; Item->bHasSeed = true; }
			Item->ResolvedPrompt = Result.ResolvedPrompt;
		}
		Self->RefreshGenerationState(Def);
	});
}

bool USurfaceForgeSubsystem::SelectCandidate(USurfaceDefinition* Definition, const FString& CandidateId, FString& OutError)
{
	if (!Definition || !Definition->FindCandidateMutable(CandidateId)) { OutError = TEXT("Candidate not found."); return false; }
	Definition->Modify(); Definition->SelectedCandidateId = CandidateId; Definition->MarkPackageDirty();
	OnDefinitionEdited.Broadcast(Definition); return true;
}

void USurfaceForgeSubsystem::DownloadAndImport(USurfaceDefinition* Definition, const FString& CandidateId,
	TFunction<void(const FSurfaceImportOutcome&)> OnDone)
{
	auto Fail = [this, Definition, &OnDone](const FString& Error, bool bKeepState = false)
	{
		FSurfaceImportOutcome Failed;
		Failed.Error = Error;
		if (Definition && !bKeepState)
		{
			Definition->Modify();
			Definition->LastImport = Failed;
			Definition->LastError = Error;
			Definition->Status = ESurfaceDefinitionStatus::Failed;
			Definition->MarkPackageDirty(); OnDefinitionEdited.Broadcast(Definition); OnJobsChanged.Broadcast();
		}
		if (OnDone) OnDone(Failed);
	};
	const TWeakObjectPtr<USurfaceDefinition> WeakDefinition(Definition);
	if (GenerationBatches.Contains(WeakDefinition) || ImportingDefinitions.Contains(WeakDefinition))
	{
		Fail(TEXT("This definition already has work in flight."), true); return;
	}

	FSurfaceCandidate* Candidate = Definition ? Definition->FindCandidateMutable(CandidateId) : nullptr;
	FGuid ParsedId;
	if (!Candidate || !FGuid::ParseExact(CandidateId, EGuidFormats::DigitsWithHyphens, ParsedId))
	{
		Fail(TEXT("No valid SurfaceForge candidate ID.")); return;
	}
	if (Candidate->Status != ESurfaceJobStatus::Succeeded || !Candidate->bFullMaterial)
	{
		Fail(TEXT("Only a completed full material can be imported. Start a full-map run from the preview first.")); return;
	}
	TArray<ESurfaceMapType> Required = Candidate->ControlSnapshot.RequestedMaps;
	SurfaceForgeFlow::AddRequiredChannels(Required, Definition->Finish.MaterialType);
	const FString ManifestError = SurfaceForgeFlow::ManifestError(Candidate->Maps, Required);
	if (!ManifestError.IsEmpty()) { Fail(ManifestError); return; }

	const FString Vault = SurfaceForgeFlow::AbsolutePath(FPaths::ProjectDir() / TEXT("Forge/Library/SurfaceForge"));
	const FString SafeName = ObjectTools::SanitizeObjectName(Definition->GetName());
	if (Vault.IsEmpty() || SafeName.IsEmpty()) { Fail(TEXT("Could not resolve the candidate's project vault.")); return; }
	const FString Root = Vault / SafeName / CandidateId;
	struct FDownloadContext
	{
		TArray<FSurfaceMapArtifact> Maps;
		int32 Remaining = 0;
		TSet<int32> Completed;
		TArray<FString> Errors;
		TFunction<void(const FSurfaceImportOutcome&)> Done;
	};
	TSharedRef<FDownloadContext> Context = MakeShared<FDownloadContext>();
	Context->Maps = Candidate->Maps;
	TArray<int32> Missing;
	for (int32 Index = 0; Index < Context->Maps.Num(); ++Index)
	{
		FSurfaceMapArtifact& Map = Context->Maps[Index];
		const FString Filename = SurfaceMapTypeToSlug(Map.Type) + TEXT(".png");
		const FString Canonical = Root / Filename;
		FString Saved = SurfaceForgeFlow::AbsolutePath(Map.AbsoluteLocalPath);
		if (FPaths::IsRelative(Map.AbsoluteLocalPath) && !Map.AbsoluteLocalPath.IsEmpty()
			&& !FPaths::IsUnderDirectory(Saved, Vault))
		{
			Saved = SurfaceForgeFlow::AbsolutePath(FPaths::ProjectDir() / Map.AbsoluteLocalPath);
		}
		// Accept an older canonical location after the definition was renamed, but not a path
		// to another take, a foreign file outside this vault, or an arbitrary stored filename.
		if (!Saved.IsEmpty() && (!FPaths::IsUnderDirectory(Saved, Vault) || FPaths::GetCleanFilename(Saved) != Filename
			|| !FPaths::GetCleanFilename(FPaths::GetPath(Saved)).Equals(CandidateId, ESearchCase::IgnoreCase))) Saved.Reset();
		if (SurfaceForgeFlow::HasPngPayload(Canonical)) Map.AbsoluteLocalPath = Canonical;
		else if (SurfaceForgeFlow::HasPngPayload(Saved)) Map.AbsoluteLocalPath = Saved;
		else
		{
			Map.AbsoluteLocalPath.Reset();
			Missing.Add(Index);
		}
	}

	TSharedPtr<ISurfaceProvider> Provider;
	if (!Missing.IsEmpty())
	{
		TArray<FString> MissingNames; for (int32 Index : Missing) MissingNames.Add(SurfaceMapTypeToSlug(Context->Maps[Index].Type));
		const FString MissingList = FString::Join(MissingNames, TEXT(", "));
		FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
		Provider = Module ? Module->FindProvider(Candidate->ProviderId) : nullptr;
		FString Reason;
		if (!Provider || !Provider->IsAvailable(Reason))
		{
			Fail(FString::Printf(TEXT("Vault incomplete (%s). Restore the cached PNGs or enable the original provider to fetch existing maps. %s"), *MissingList, *Reason));
			return;
		}
		for (int32 Index : Missing)
		{
			const FSurfaceMapArtifact& Map = Context->Maps[Index];
			if (!Map.SourceUrl.StartsWith(TEXT("https://"), ESearchCase::IgnoreCase)
				&& !Map.SourceUrl.StartsWith(TEXT("http://"), ESearchCase::IgnoreCase))
			{
				Fail(FString::Printf(TEXT("No download URL for the missing %s map. Restore it to the vault; no new generation was submitted."), *SurfaceMapTypeToSlug(Map.Type)));
				return;
			}
		}
		if (!IFileManager::Get().DirectoryExists(*Root) && !IFileManager::Get().MakeDirectory(*Root, true))
		{
			Fail(TEXT("Could not create the project vault folder.")); return;
		}
	}

	Context->Remaining = Missing.Num();
	Context->Done = MoveTemp(OnDone);
	ImportingDefinitions.Add(WeakDefinition);
	Definition->Modify(); Definition->Status = ESurfaceDefinitionStatus::Downloading; Definition->LastError.Reset();
	const TWeakObjectPtr<USurfaceForgeSubsystem> WeakSelf(this);
	auto Finish = [WeakSelf, WeakDefinition, Context, CandidateId]()
	{
		FSurfaceImportOutcome Outcome;
		USurfaceForgeSubsystem* Self = WeakSelf.Get();
		USurfaceDefinition* Def = WeakDefinition.Get();
		if (Self) Self->ImportingDefinitions.Remove(WeakDefinition);
		FSurfaceCandidate* Item = Def ? Def->FindCandidateMutable(CandidateId) : nullptr;
		if (!Self || !Item)
		{
			Outcome.Error = TEXT("The candidate or editor subsystem was unloaded while importing.");
			if (Context->Done) Context->Done(Outcome);
			return;
		}
		Def->Modify(); Item->Maps = MoveTemp(Context->Maps);
		if (!Context->Errors.IsEmpty()) Outcome.Error = FString::Join(Context->Errors, TEXT("; "));
		else Outcome = FSurfaceMaterialImporter::Import(Def, *Item);
		Def->LastImport = Outcome;
		Def->Status = Outcome.bSuccess ? ESurfaceDefinitionStatus::Imported : ESurfaceDefinitionStatus::Failed;
		Def->LastError = Outcome.Error; Def->MarkPackageDirty(); Self->OnDefinitionEdited.Broadcast(Def); Self->OnJobsChanged.Broadcast();
		if (Context->Done) Context->Done(Outcome);
	};
	if (Missing.IsEmpty()) { Finish(); return; } // Does not even look up a provider when the local vault is complete.

	for (int32 Index : Missing)
	{
		const FSurfaceMapArtifact Map = Context->Maps[Index];
		const FString Path = Root / (SurfaceMapTypeToSlug(Map.Type) + TEXT(".png"));
		const FString TempPath = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".part");
		Provider->DownloadMap(Map, TempPath, [Context, Index, Path, TempPath, Finish](bool bSuccess, const FString& Error)
		{
			if (Context->Completed.Contains(Index)) return;
			Context->Completed.Add(Index);
			IFileManager& Files = IFileManager::Get();
			const FString MapName = SurfaceMapTypeToSlug(Context->Maps[Index].Type);
			if (bSuccess && SurfaceForgeFlow::HasPngPayload(TempPath) && Files.Move(*Path, *TempPath))
				Context->Maps[Index].AbsoluteLocalPath = Path;
			else
				Context->Errors.Add(FString::Printf(TEXT("%s: %s"), *MapName,
					Error.IsEmpty() ? TEXT("Download did not produce a complete PNG in the vault.") : *Error));
			Files.Delete(*TempPath, false, false, true);
			if (--Context->Remaining == 0) Finish();
		});
	}
}

bool USurfaceForgeSubsystem::EncodeTexturePng(const UTexture2D* Texture, TArray<uint8>& OutPng, FString& OutError)
{
	if (!Texture || !Texture->Source.IsValid()) { OutError = TEXT("The reference texture has no source pixels."); return false; }
	FImage Image;
	if (!const_cast<UTexture2D*>(Texture)->Source.GetMipImage(Image, 0)) { OutError = TEXT("Could not read the reference texture."); return false; }
	Image.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	TArray64<uint8> Encoded;
	if (!FImageUtils::CompressImage(Encoded, TEXT("png"), Image, 0) || !IntFitsIn<int32>(Encoded.Num()))
	{
		OutError = TEXT("Could not encode the reference texture as PNG."); return false;
	}
	OutPng.Append(Encoded.GetData(), static_cast<int32>(Encoded.Num())); return true;
}
