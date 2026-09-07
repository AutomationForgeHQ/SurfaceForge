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
#include "UObject/Package.h"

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
	PollHandle.Reset(); ActiveDefinitions.Empty(); PollingJobs.Empty(); ResolvingManifests.Empty();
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
	if (!Definition || !Definition->FindSelectedCandidatePtr())
	{
		OutError = TEXT("Select a generated candidate before graduation."); return false;
	}
	return StartGeneration(Definition, true, OutError);
}

bool USurfaceForgeSubsystem::StartGeneration(USurfaceDefinition* Definition, bool bFullMaterial, FString& OutError)
{
	OutError.Reset();
	if (!Definition) { OutError = TEXT("A Surface Definition is required."); return false; }
	const FSurfaceCandidate* Selected = Definition->FindSelectedCandidatePtr();
	const bool bHasRequestInput = bFullMaterial && Selected
		? !Selected->PromptSnapshot.TrimStartAndEnd().IsEmpty() || !Selected->ReferenceImageSnapshot.IsNull()
		: Definition->HasInput();
	if (!bHasRequestInput) { OutError = TEXT("A prompt or reference image is required."); return false; }
	if (Definition->IsBusy()) { OutError = TEXT("This definition already has work in flight."); return false; }
	FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
	TSharedPtr<ISurfaceProvider> Provider = bFullMaterial && Selected && Module
		? Module->FindProvider(Selected->ProviderId) : ResolveProvider(Definition);
	if (!Provider.IsValid()) { OutError = TEXT("No matching SurfaceForge provider is enabled."); return false; }
	FString Reason;
	if (!Provider->IsAvailable(Reason)) { OutError = Reason; return false; }

	FSurfaceGenerationControl Control = Definition->Control;
	const FSurfaceProviderCaps Caps = Provider->GetCaps();
	if (Caps.MaxResolution > 0 && Control.Resolution > Caps.MaxResolution)
	{
		OutError = FString::Printf(TEXT("%s supports at most %d px, but this definition requests %d px."),
			*Provider->GetDisplayName(), Caps.MaxResolution, Control.Resolution);
		return false;
	}
	Control.bGenerateOnlyBaseColor = !bFullMaterial;
	Control.Variants = bFullMaterial ? 1 : FMath::Max(1, Control.Variants);
	if (bFullMaterial && Control.RequestedMaps.Num() == 0)
	{
		Control.RequestedMaps = { ESurfaceMapType::BaseColor, ESurfaceMapType::Normal,
			ESurfaceMapType::Roughness, ESurfaceMapType::Metallic, ESurfaceMapType::Height };
	}

	const FString RequestPrompt = bFullMaterial && Selected ? Selected->PromptSnapshot : Definition->Prompt;
	const TSoftObjectPtr<UTexture2D> RequestReference = bFullMaterial && Selected
		? Selected->ReferenceImageSnapshot : Definition->ReferenceImage;
	TArray<uint8> ReferencePng;
	if (!RequestReference.IsNull())
	{
		if (!EncodeTexturePng(RequestReference.LoadSynchronous(), ReferencePng, OutError)) return false;
	}

	const int32 BaseSeed = bFullMaterial && Selected ? Selected->Seed : Control.Seed;
	Definition->Modify(); Definition->Status = ESurfaceDefinitionStatus::Submitting; Definition->LastError.Reset();

	for (int32 Index = 0; Index < Control.Variants; ++Index)
	{
		FSurfaceCandidate Candidate;
		Candidate.CandidateId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
		Candidate.ProviderId = Provider->GetProviderId();
		Candidate.ModelId = bFullMaterial && Selected ? Selected->ModelId
			: (Definition->ModelId.IsEmpty() ? Provider->GetDefaultModelId() : Definition->ModelId);
		Candidate.PromptSnapshot = RequestPrompt;
		Candidate.ReferenceImageSnapshot = RequestReference;
		Candidate.ControlSnapshot = Control;
		Candidate.CreatedUtc = FDateTime::UtcNow();
		Candidate.Seed = Control.bUseSeed || bFullMaterial ? BaseSeed + (bFullMaterial ? 0 : Index) : 0;
		Candidate.bFullMaterial = bFullMaterial;
		Definition->Candidates.Add(Candidate);

		FSurfaceSubmitRequest Request;
		Request.Prompt = RequestPrompt; Request.ReferenceImagePng = ReferencePng;
		Request.ModelId = Candidate.ModelId; Request.VariantIndex = Index; Request.Control = Control;
		Request.Control.bUseSeed = Control.bUseSeed || bFullMaterial; Request.Control.Seed = Candidate.Seed;

		const FString CandidateId = Candidate.CandidateId;
		TWeakObjectPtr<USurfaceDefinition> WeakDefinition = Definition;
		Provider->Submit(Request, [this, WeakDefinition, CandidateId](const FSurfaceSubmitResult& Result)
		{
			USurfaceDefinition* Def = WeakDefinition.Get(); if (!Def) return;
			FSurfaceCandidate* Item = Def->FindCandidateMutable(CandidateId); if (!Item) return;
			Def->Modify();
			if (!Result.bSuccess)
			{
				Item->Status = ESurfaceJobStatus::Failed; Item->Error = Result.Error;
				Def->Status = ESurfaceDefinitionStatus::Failed; Def->LastError = Result.Error;
			}
			else
			{
				Item->JobId = Result.JobId; Item->Seed = Result.Seed;
				Item->ControlSnapshot.Seed = Result.Seed; Item->ControlSnapshot.bUseSeed = true;
				Item->Status = ESurfaceJobStatus::Queued;
				Def->Status = ESurfaceDefinitionStatus::Generating;
				ActiveDefinitions.AddUnique(Def);
				if (Item->bFullMaterial) AutoImportCandidates.Add(Item->CandidateId);
			}
			Def->MarkPackageDirty(); OnJobsChanged.Broadcast(); OnDefinitionEdited.Broadcast(Def);
		});
	}
	Definition->MarkPackageDirty(); OnDefinitionEdited.Broadcast(Definition);
	return true;
}

bool USurfaceForgeSubsystem::Poll(float DeltaSeconds)
{
	for (int32 DefIndex = ActiveDefinitions.Num() - 1; DefIndex >= 0; --DefIndex)
	{
		USurfaceDefinition* Definition = ActiveDefinitions[DefIndex].Get();
		if (!Definition) { ActiveDefinitions.RemoveAtSwap(DefIndex); continue; }
		bool bStillActive = false;
		for (FSurfaceCandidate& Candidate : Definition->Candidates)
		{
			if (Candidate.JobId.IsEmpty() || Candidate.Status == ESurfaceJobStatus::Succeeded
				|| Candidate.Status == ESurfaceJobStatus::Failed || Candidate.Status == ESurfaceJobStatus::Cancelled) continue;
			bStillActive = true;
			if (PollingJobs.Contains(Candidate.JobId)) continue;
			FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
			TSharedPtr<ISurfaceProvider> Provider = Module ? Module->FindProvider(Candidate.ProviderId) : nullptr;
			if (!Provider.IsValid()) continue;
			const FString JobId = Candidate.JobId; const FString CandidateId = Candidate.CandidateId;
			TWeakObjectPtr<USurfaceDefinition> WeakDefinition = Definition;
			PollingJobs.Add(JobId);
			Provider->Poll(JobId, [this, WeakDefinition, Provider, JobId, CandidateId](const FSurfaceJobResult& Result)
			{
				PollingJobs.Remove(JobId);
				USurfaceDefinition* Def = WeakDefinition.Get(); if (!Def) return;
				FSurfaceCandidate* Item = Def->FindCandidateMutable(CandidateId); if (!Item) return;
				Def->Modify(); Item->Status = Result.Status; Item->Progress = Result.Progress; Item->CostUsd = Result.CostUsd;
				if (Result.Status == ESurfaceJobStatus::Failed)
				{
					Item->Error = Result.Error; Def->LastError = Result.Error;
				}
				else if (Result.Status == ESurfaceJobStatus::Succeeded)
				{
					ResolveManifest(Def, CandidateId, Provider);
				}
				Def->MarkPackageDirty(); OnJobsChanged.Broadcast(); OnDefinitionEdited.Broadcast(Def);
			});
		}
		if (!bStillActive) ActiveDefinitions.RemoveAtSwap(DefIndex);
	}
	return true;
}

void USurfaceForgeSubsystem::ResolveManifest(USurfaceDefinition* Definition, const FString& CandidateId,
	TSharedPtr<ISurfaceProvider> Provider)
{
	FSurfaceCandidate* Candidate = Definition ? Definition->FindCandidateMutable(CandidateId) : nullptr;
	if (!Candidate || ResolvingManifests.Contains(Candidate->JobId)) return;
	const FString JobId = Candidate->JobId; ResolvingManifests.Add(JobId);
	TWeakObjectPtr<USurfaceDefinition> WeakDefinition = Definition;
	Provider->FetchManifest(JobId, [this, WeakDefinition, CandidateId, JobId](const FSurfaceManifestResult& Result)
	{
		ResolvingManifests.Remove(JobId);
		USurfaceDefinition* Def = WeakDefinition.Get(); if (!Def) return;
		FSurfaceCandidate* Item = Def->FindCandidateMutable(CandidateId); if (!Item) return;
		Def->Modify();
		if (!Result.bSuccess)
		{
			Item->Status = ESurfaceJobStatus::Failed; Item->Error = Result.Error;
			Def->Status = ESurfaceDefinitionStatus::Failed; Def->LastError = Result.Error;
		}
		else
		{
			Item->Maps = Result.Maps; Item->Seed = Result.Seed; Item->ResolvedPrompt = Result.ResolvedPrompt;
			if (Def->SelectedCandidateId.IsEmpty()) Def->SelectedCandidateId = CandidateId;
			Def->Status = ESurfaceDefinitionStatus::Generated; Def->LastError.Reset();
			if (AutoImportCandidates.Remove(CandidateId) > 0)
			{
				DownloadAndImport(Def, CandidateId, [](const FSurfaceImportOutcome&) {});
			}
		}
		Def->MarkPackageDirty(); OnJobsChanged.Broadcast(); OnDefinitionEdited.Broadcast(Def);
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
	FSurfaceCandidate* Candidate = Definition ? Definition->FindCandidateMutable(CandidateId) : nullptr;
	FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
	TSharedPtr<ISurfaceProvider> Provider = Candidate && Module ? Module->FindProvider(Candidate->ProviderId) : nullptr;
	if (!Candidate || !Provider.IsValid() || Candidate->Maps.Num() == 0)
	{
		FSurfaceImportOutcome Failed; Failed.Error = TEXT("The candidate has no downloadable map manifest."); OnDone(Failed); return;
	}

	struct FDownloadContext
	{
		TWeakObjectPtr<USurfaceDefinition> Definition;
		FString CandidateId;
		TArray<FSurfaceMapArtifact> Maps;
		int32 Remaining = 0;
		TArray<FString> Errors;
		TFunction<void(const FSurfaceImportOutcome&)> Done;
	};

	TSharedRef<FDownloadContext> Context = MakeShared<FDownloadContext>();
	Context->Definition = Definition; Context->CandidateId = CandidateId; Context->Maps = Candidate->Maps;
	Context->Remaining = Context->Maps.Num(); Context->Done = MoveTemp(OnDone);
	Definition->Modify(); Definition->Status = ESurfaceDefinitionStatus::Downloading;

	const FString Root = FPaths::ProjectDir() / TEXT("Forge/Library/SurfaceForge")
		/ Definition->GetName() / CandidateId;
	IFileManager::Get().MakeDirectory(*Root, true);

	for (int32 Index = 0; Index < Context->Maps.Num(); ++Index)
	{
		FSurfaceMapArtifact Map = Context->Maps[Index];
		const FString Path = Root / (SurfaceMapTypeToSlug(Map.Type) + TEXT(".png"));
		Provider->DownloadMap(Map, Path, [this, Context, Index, Path](bool bSuccess, const FString& Error)
		{
			if (bSuccess) Context->Maps[Index].AbsoluteLocalPath = Path;
			else Context->Errors.Add(Error);
			if (--Context->Remaining > 0) return;

			USurfaceDefinition* Def = Context->Definition.Get();
			FSurfaceImportOutcome Outcome;
			if (!Def) { Outcome.Error = TEXT("The definition was unloaded while maps downloaded."); Context->Done(Outcome); return; }
			FSurfaceCandidate* Item = Def->FindCandidateMutable(Context->CandidateId);
			if (!Item) { Outcome.Error = TEXT("The candidate was removed while maps downloaded."); Context->Done(Outcome); return; }
			Item->Maps = Context->Maps;
			if (Context->Errors.Num() > 0)
			{
				Outcome.Error = FString::Join(Context->Errors, TEXT("; ")); Def->Status = ESurfaceDefinitionStatus::Failed;
			}
			else
			{
				Outcome = FSurfaceMaterialImporter::Import(Def, *Item); Def->LastImport = Outcome;
				Def->Status = Outcome.bSuccess ? ESurfaceDefinitionStatus::Imported : ESurfaceDefinitionStatus::Failed;
			}
			Def->LastError = Outcome.Error; Def->MarkPackageDirty(); OnDefinitionEdited.Broadcast(Def); OnJobsChanged.Broadcast();
			Context->Done(Outcome);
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
