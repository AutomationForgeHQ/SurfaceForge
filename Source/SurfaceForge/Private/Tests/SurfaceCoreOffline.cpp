#include "SurfaceForgeSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "ISurfaceProvider.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "SurfaceDefinition.h"
#include "SurfaceForge.h"
#include "UObject/Package.h"

namespace
{
	class FOfflineSurfaceProvider final : public ISurfaceProvider
	{
	public:
		FName Id = FName(TEXT("SurfaceForgeOfflineFixture"));
		int32 Submissions = 0, Downloads = 0;
		FSurfaceSubmitRequest LastRequest;
		virtual FName GetProviderId() const override { return Id; }
		virtual FString GetDisplayName() const override { return TEXT("Offline flow fixture"); }
		virtual FString GetDefaultModelId() const override { return TEXT("metallic"); }
		virtual FString GetCredentialServiceName() const override { return {}; }
		virtual bool HasCredential() const override { return true; }
		virtual bool IsAvailable(FString& OutReason) const override { OutReason.Reset(); return true; }
		virtual FSurfaceProviderCaps GetCaps() const override { return GetCapsForModel(GetDefaultModelId()); }
		virtual FSurfaceProviderCaps GetCapsForModel(const FString& ModelId) const override
		{
			const bool bSpecular = ModelId == TEXT("specular");
			FSurfaceProviderCaps Out;
			Out.ModelIds = { TEXT("metallic"), TEXT("specular") };
			Out.NativeResolution = Out.MaxResolution = bSpecular ? 256 : 512;
			Out.OutputMaps = { ESurfaceMapType::BaseColor, ESurfaceMapType::Normal, ESurfaceMapType::Roughness,
				bSpecular ? ESurfaceMapType::Specular : ESurfaceMapType::Metallic };
			return Out;
		}
		virtual void Submit(const FSurfaceSubmitRequest& Request, FOnSurfaceSubmitted Done) override
		{
			++Submissions; LastRequest = Request;
			FSurfaceSubmitResult Result; Result.Error = TEXT("Intentional offline fixture rejection."); Done(Result);
		}
		virtual void Poll(const FString&, FOnSurfacePolled Done) override { Done(FSurfaceJobResult()); }
		virtual void FetchManifest(const FString&, FOnSurfaceManifest Done) override { Done(FSurfaceManifestResult()); }
		virtual void DownloadMap(const FSurfaceMapArtifact&, const FString&, FOnSurfaceDownloaded Done) override
		{
			++Downloads; Done(true, {}); // A false positive: no file was actually produced.
		}
		virtual void TestConnection(FOnSurfaceTested Done) override { Done(true, {}); }
	};

	void DiscardTestAsset(UObject* Asset)
	{
		if (!Asset) return;
		UPackage* Package = Asset->GetOutermost();
		FAssetRegistryModule::AssetDeleted(Asset);
		Asset->ClearFlags(RF_Public | RF_Standalone);
		Asset->MarkAsGarbage();
		Package->SetDirtyFlag(false);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSurfaceOfflineFlow, "SurfaceForge.Core.OfflineFlow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSurfaceOfflineFlow::RunTest(const FString&)
{
	USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get();
	FSurfaceForgeModule* Module = FSurfaceForgeModule::GetPtrIfLoaded();
	if (!Subsystem || !Module) { AddError(TEXT("SurfaceForge editor subsystem or module is not available.")); return false; }
	const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString Take = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	const FName OfflineId(*(TEXT("OfflineFixture_") + Id));
	USurfaceDefinition* Def = NewObject<USurfaceDefinition>(GetTransientPackage(), FName(*(TEXT("SD_FlowTest_") + Id)));
	Def->Finish.bSaveAssets = false; Def->Finish.bPackORM = false;
	FSurfaceCandidate& Full = Def->Candidates.AddDefaulted_GetRef();
	Full.CandidateId = Take; Full.ProviderId = OfflineId;
	Full.Status = ESurfaceJobStatus::Succeeded; Full.bFullMaterial = true;
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Forge/Library/SurfaceForge") / Def->GetName());
	const FString Vault = Root / Take;
	IFileManager::Get().MakeDirectory(*Vault, true);
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Root, false, true); }; // unique fixture folder only

	// Four-pixel-square RGB fixtures; provide a neutral tangent-space normal for the normal map.
	const TCHAR* Gray64 = TEXT("iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAADklEQVR4nGNoQAIMxHEAcFIYAYPG8BkAAAAASUVORK5CYII=");
	const TCHAR* Normal64 = TEXT("iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAEUlEQVR4nGNoOPMMjhiI4wAAi0EjIYLeO7QAAAAASUVORK5CYII=");
	for (const ESurfaceMapType Kind : { ESurfaceMapType::BaseColor, ESurfaceMapType::Normal, ESurfaceMapType::Roughness })
	{
		TArray<uint8> Bytes;
		if (!FBase64::Decode(Kind == ESurfaceMapType::Normal ? Normal64 : Gray64, Bytes)
			|| !FFileHelper::SaveArrayToFile(Bytes, *(Vault / (SurfaceMapTypeToSlug(Kind) + TEXT(".png")))))
		{
			AddError(TEXT("Could not write the ephemeral vault fixture.")); return false;
		}
		FSurfaceMapArtifact& Map = Full.Maps.AddDefaulted_GetRef();
		Map.Type = Kind; Map.Width = Map.Height = 4;
		Map.SourceUrl = TEXT("https://example.invalid/fixture.png");
		// No stored path at all: prove paths are recovered from the project vault.
	}

	FSurfaceImportOutcome Outcome;
	bool bCalled = false;
	TestFalse(TEXT("Origin provider is not registered"), Module->FindProvider(OfflineId).IsValid());
	auto Capture = [&Outcome, &bCalled](const FSurfaceImportOutcome& Result) { Outcome = Result; bCalled = true; };
	Subsystem->DownloadAndImport(Def, Take, Capture);
	TestTrue(TEXT("Complete vault bypasses provider and completes synchronously"), bCalled);
	TestTrue(FString(TEXT("Offline import of complete maps: ")) + Outcome.Error, Outcome.bSuccess);
	DiscardTestAsset(Outcome.Material.Get());
	for (const FSurfaceImportedMap& Map : Outcome.Maps) DiscardTestAsset(Map.Texture.Get());
	TestFalse(TEXT("Recovered cache paths are absolute"), FPaths::IsRelative(Def->Candidates[0].Maps[0].AbsoluteLocalPath));

	const FString Missing = Vault / TEXT("roughness.png");
	IFileManager::Get().Delete(*Missing);
	bCalled = false;
	Subsystem->DownloadAndImport(Def, Take, Capture);
	TestTrue(TEXT("Missing cache fails explicitly and synchronously"), bCalled && !Outcome.bSuccess
		&& Outcome.Error.Contains(TEXT("Vault incomplete")) && Outcome.Error.Contains(TEXT("roughness")));

	const TSharedRef<FOfflineSurfaceProvider> Fake = MakeShared<FOfflineSurfaceProvider>();
	Fake->Id = OfflineId;
	Module->RegisterProvider(Fake);
	ON_SCOPE_EXIT { Module->UnregisterProvider(OfflineId); };
	bCalled = false;
	Subsystem->DownloadAndImport(Def, Take, Capture);
	TestTrue(TEXT("2xx without bytes cannot be considered a map"), bCalled && !Outcome.bSuccess && Outcome.Error.Contains(TEXT("complete PNG")));
	TestEqual(TEXT("Only the missing map was requested"), Fake->Downloads, 1);
	TestEqual(TEXT("Reimport and recovery never submit any new job"), Fake->Submissions, 0);
	TestTrue(TEXT("Partial recovery retains existing maps"), !Def->Candidates[0].Maps[0].AbsoluteLocalPath.IsEmpty()
		&& Def->Candidates[0].Maps[2].AbsoluteLocalPath.IsEmpty());

	FSurfaceCandidate& Preview = Def->Candidates.AddDefaulted_GetRef();
	Preview.CandidateId = TEXT("preview"); Preview.ProviderId = OfflineId; Preview.ModelId = TEXT("specular");
	Preview.Status = ESurfaceJobStatus::Succeeded; Preview.Maps.AddDefaulted();
	Preview.PromptSnapshot = TEXT("saved prompt"); Preview.ControlSnapshot.Resolution = 256;
	Preview.ControlSnapshot.Extra.Add(TEXT("guidance"), TEXT("5.0"));
	Preview.bHasSeed = true; Preview.Seed = 0;
	Def->SelectedCandidateId = Preview.CandidateId;
	Def->Prompt = TEXT("edited prompt"); Def->ProviderId = NAME_None; Def->ModelId = TEXT("metallic");
	Def->Control.Resolution = 512; Def->Control.Extra.Add(TEXT("guidance"), TEXT("8.0"));
	FSurfaceSubmitRequest Plan; TSharedPtr<ISurfaceProvider> Resolved; FString Error;
	TestTrue(TEXT("Selected preview plans without submission"), Subsystem->BuildGenerationPlan(Def, true, Plan, Resolved, Error));
	TestEqual(TEXT("Preflight is zero-cost"), Fake->Submissions, 0);
	TestTrue(TEXT("Selected model, prompt, resolution, options and actual seed retained"), Plan.ModelId == TEXT("specular")
		&& Plan.Prompt == TEXT("saved prompt") && Plan.Control.Resolution == 256 && Plan.Control.bUseSeed && Plan.Control.Seed == 0
		&& Plan.Control.Extra.FindRef(TEXT("guidance")) == TEXT("5.0") && Plan.Control.Variants == 1);
	TestTrue(TEXT("Specular default follows selected model and excludes metallic"), Plan.Control.RequestedMaps.Contains(ESurfaceMapType::Specular)
		&& !Plan.Control.RequestedMaps.Contains(ESurfaceMapType::Metallic));
	TestTrue(TEXT("Graduation reaches provider with frozen plan"), Subsystem->Graduate(Def, Error));
	TestEqual(TEXT("Exactly one new full-map request"), Fake->Submissions, 1);
	TestTrue(TEXT("Full request sent with specular and seed 0"), !Fake->LastRequest.Control.bGenerateOnlyBaseColor
		&& Fake->LastRequest.Control.RequestedMaps.Contains(ESurfaceMapType::Specular)
		&& Fake->LastRequest.Control.bUseSeed && Fake->LastRequest.Control.Seed == 0);
	TestTrue(TEXT("Submission failure releases editor busy state and reports failure"), !Def->IsBusy()
		&& Def->LastError.Contains(TEXT("0 ready, 1 failed")));
	return true;
}
#endif
