#include "SurfaceMaterialImporter.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "Materials/Material.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "SurfaceDefinition.h"
#include "SurfaceForgeSubsystem.h"
#include "UObject/Package.h"

namespace
{
	// Tiny deterministic RGB8 PNG controls, no external sample or provider call.
	const uint8 GrayPng[] =
	{
		0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
		0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x08, 0x02, 0x00, 0x00,
		0x00, 0x26, 0x93, 0x09, 0x29, 0x00, 0x00, 0x00, 0x0e, 0x49, 0x44, 0x41, 0x54, 0x78,
		0x9c, 0x63, 0x68, 0x40, 0x02, 0x0c, 0xc4, 0x71, 0x00, 0x70, 0x52, 0x18, 0x01, 0x83,
		0xc6, 0xf0, 0x19, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60,
		0x82,
	};
	const uint8 NormalPng[] =
	{
		0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
		0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x08, 0x02, 0x00, 0x00,
		0x00, 0x26, 0x93, 0x09, 0x29, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78,
		0x9c, 0x63, 0x68, 0x38, 0xf3, 0x0c, 0x8e, 0x18, 0x88, 0xe3, 0x00, 0x00, 0x8b, 0x41,
		0x23, 0x21, 0x82, 0xde, 0x3b, 0xb4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44,
		0xae, 0x42, 0x60, 0x82,
	};
	const uint8 MismatchedPng[] =
	{
		0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
		0x44, 0x52, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x04, 0x08, 0x02, 0x00, 0x00,
		0x00, 0x3c, 0xaf, 0xe9, 0xa7, 0x00, 0x00, 0x00, 0x0f, 0x49, 0x44, 0x41, 0x54, 0x78,
		0x9c, 0x63, 0x68, 0xc0, 0x01, 0x18, 0xa8, 0x27, 0x01, 0x00, 0x60, 0xeb, 0x30, 0x01,
		0x72, 0x25, 0x8c, 0xc8, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42,
		0x60, 0x82,
	};
	void DiscardScratch(UObject* Asset)
	{
		if (!Asset) return;
		UPackage* Package = Asset->GetOutermost();
		FAssetRegistryModule::AssetDeleted(Asset);
		Asset->ClearFlags(RF_Public | RF_Standalone);
		Asset->MarkAsGarbage();
		Package->SetDirtyFlag(false);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSurfaceImporterOfflineTest, "SurfaceForge.Importer.Offline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSurfaceImporterOfflineTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString Tmp = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("SurfaceForgeImporterTest") / Id);
	IFileManager::Get().MakeDirectory(*Tmp, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*Tmp, false, true); // disposable fixture directory only
	};
	auto Write = [&](const TCHAR* Name, TArrayView64<const uint8> Bytes)
	{
		const FString Path = Tmp / Name;
		return FFileHelper::SaveArrayToFile(Bytes, *Path) ? Path : FString();
	};
	const FString Gray = Write(TEXT("gray.png"), TArrayView64<const uint8>(GrayPng, UE_ARRAY_COUNT(GrayPng)));
	const FString Normal = Write(TEXT("normal.png"), TArrayView64<const uint8>(NormalPng, UE_ARRAY_COUNT(NormalPng)));
	const FString Mismatch = Write(TEXT("wrongsize.png"), TArrayView64<const uint8>(MismatchedPng, UE_ARRAY_COUNT(MismatchedPng)));
	const uint8 BrokenBytes[] = {0x00, 0x01, 0x02, 0x03};
	const FString Broken = Write(TEXT("broken.png"), TArrayView64<const uint8>(BrokenBytes, UE_ARRAY_COUNT(BrokenBytes)));
	if (!TestTrue(TEXT("Known PNG fixtures were written"), !Gray.IsEmpty() && !Normal.IsEmpty() && !Mismatch.IsEmpty() && !Broken.IsEmpty())) return false;

	USurfaceDefinition* Def = NewObject<USurfaceDefinition>(GetTransientPackage(), FName(*(TEXT("SD_ImporterTest_") + Id)));
	Def->Finish.bSaveAssets = false;
	Def->Finish.bPackORM = false;

	FSurfaceCandidate Good;
	auto Add = [&Good](ESurfaceMapType Type, const FString& Path)
	{
		FSurfaceMapArtifact& Map = Good.Maps.AddDefaulted_GetRef();
		Map.Type = Type;
		Map.AbsoluteLocalPath = Path;
		Map.Width = 4;
		Map.Height = 4;
	};
	Add(ESurfaceMapType::BaseColor, Gray);
	Add(ESurfaceMapType::Normal, Normal);
	Add(ESurfaceMapType::Roughness, Gray);
	Add(ESurfaceMapType::Metallic, Gray);
	TArray<FSurfaceImportOutcome> Attempted;
	ON_SCOPE_EXIT
	{
		for (const FSurfaceImportOutcome& Outcome : Attempted)
		{
			DiscardScratch(Outcome.Material.Get());
			for (const FSurfaceImportedMap& Map : Outcome.Maps) DiscardScratch(Map.Texture.Get());
		}
	};
	auto Import = [&](const FSurfaceCandidate& Candidate)
	{
		const FSurfaceImportOutcome Result = FSurfaceMaterialImporter::Import(Def, Candidate);
		Attempted.Add(Result);
		return Result;
	};
	auto PreflightMustFail = [&](const TCHAR* Label, const FSurfaceCandidate& Candidate, const TCHAR* ErrorText)
	{
		const FSurfaceImportOutcome Result = Import(Candidate);
		TestFalse(Label, Result.bSuccess);
		TestTrue(FString(Label) + TEXT(": reports reason"), Result.Error.Contains(ErrorText));
		TestTrue(FString(Label) + TEXT(": no output written"), Result.Material.IsNull() && Result.Maps.IsEmpty());
	};

	Def->Finish.UVTiling = 0.f;
	PreflightMustFail(TEXT("Zero repeat scale"), Good, TEXT("tiling"));
	Def->Finish.UVTiling = 1.f;
	FSurfaceCandidate Bad = Good;
	Bad.Maps.RemoveAt(1);
	PreflightMustFail(TEXT("Missing normal"), Bad, TEXT("normal"));
	Bad = Good;
	Bad.Maps.Add(Good.Maps[0]);
	PreflightMustFail(TEXT("Duplicate map"), Bad, TEXT("more than once"));
	Bad = Good;
	Bad.Maps[1].AbsoluteLocalPath = Broken;
	PreflightMustFail(TEXT("Corrupt map"), Bad, TEXT("normal"));
	Bad = Good;
	Bad.Maps[1].Width = 8;
	PreflightMustFail(TEXT("Wrong declared dimensions"), Bad, TEXT("manifest"));
	Bad = Good;
	Bad.Maps[1].Width = 0;
	Bad.Maps[1].AbsoluteLocalPath = Mismatch;
	PreflightMustFail(TEXT("Inconsistent map sizes"), Bad, TEXT("consistent size"));
	Def->Finish.MaterialType = ESurfaceMaterialType::Decal;
	PreflightMustFail(TEXT("No invented decal opacity"), Good, TEXT("opacity"));
	Def->Finish.MaterialType = ESurfaceMaterialType::Opaque;
	UMaterial* WrongMaster = NewObject<UMaterial>(GetTransientPackage());
	Def->Finish.MasterMaterial = WrongMaster;
	PreflightMustFail(TEXT("Custom master without inputs"), Good, TEXT("required texture parameters"));
	Def->Finish.MasterMaterial.Reset();

	const FSurfaceImportOutcome First = Import(Good);
	TestTrue(FString::Printf(TEXT("Good input on shipped master: %s"), *First.Error), First.bSuccess);
	TestEqual(TEXT("Full map count"), First.Maps.Num(), 4);
	Def->Finish.bFlipNormalGreen = true;
	const FSurfaceImportOutcome Flipped = Import(Good);
	TestTrue(FString::Printf(TEXT("New import after flip: %s"), *Flipped.Error), Flipped.bSuccess);
	TestTrue(TEXT("Second import does not reuse the material"), !First.Material.IsNull() && First.Material != Flipped.Material);

	auto CheckPixel = [&](const FSurfaceImportOutcome& Outcome, ESurfaceMapType Type, bool bSRGB, uint8 ExpectedGreen)
	{
		const FSurfaceImportedMap* Map = Outcome.Maps.FindByPredicate([Type](const FSurfaceImportedMap& M) { return M.Type == Type; });
		UTexture2D* Texture = Map ? Map->Texture.Get() : nullptr;
		if (!TestNotNull(TEXT("Expected texture exists"), Texture)) return;
		TestEqual(TEXT("Expected sRGB flag"), bool(Texture->SRGB), bSRGB);
		FImage Image;
		const bool bRead = Texture->Source.GetMipImage(Image, 0);
		if (TestTrue(TEXT("Read imported source bytes"), bRead && Image.RawData.Num() >= 4))
		{
			TestEqual(TEXT("Green data channel retained or flipped exactly once"), Image.RawData[1], ExpectedGreen);
		}
	};
	CheckPixel(First, ESurfaceMapType::BaseColor, true, 128);
	CheckPixel(First, ESurfaceMapType::Roughness, false, 128);
	CheckPixel(First, ESurfaceMapType::Normal, false, 204);
	CheckPixel(Flipped, ESurfaceMapType::Normal, false, 51);

	// A dielectric without AO gives three distinguishable packed channels: 255, 128, 0.
	Def->Finish.Placement = ESurfacePlacement::CompactUV;
	FSurfaceCandidate Dielectric = Good;
	Dielectric.Maps.RemoveAll([](const FSurfaceMapArtifact& Map) { return Map.Type == ESurfaceMapType::Metallic; });
	const FSurfaceImportOutcome Packed = Import(Dielectric);
	if (TestTrue(FString::Printf(TEXT("Packed UV import: %s"), *Packed.Error), Packed.bSuccess))
	{
		TestEqual(TEXT("Compact material uses three textures"), Packed.Maps.Num(), 3);
		const FSurfaceImportedMap* Entry = Packed.Maps.FindByPredicate([](const FSurfaceImportedMap& Map) { return Map.Type == ESurfaceMapType::ORM; });
		UTexture2D* Texture = Entry ? Entry->Texture.Get() : nullptr;
		if (TestNotNull(TEXT("Packed ORM texture exists"), Texture))
		{
			TestFalse(TEXT("Packed channels are linear"), bool(Texture->SRGB));
			TestTrue(TEXT("Packed texture uses mask compression"), Texture->CompressionSettings == TC_Masks);
			FImage Image;
			if (TestTrue(TEXT("Packed source is BGRA8"), Texture->Source.GetMipImage(Image, 0) && Image.Format == ERawImageFormat::BGRA8 && Image.RawData.Num() >= 4))
			{
				TestEqual(TEXT("Red holds neutral occlusion"), int32(Image.RawData[2]), 255);
				TestEqual(TEXT("Green holds supplied roughness"), int32(Image.RawData[1]), 128);
				TestEqual(TEXT("Blue holds dielectric metallic"), int32(Image.RawData[0]), 0);
			}
		}
	}
	Def->Finish.Placement = ESurfacePlacement::Automatic;

	USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get();
	if (!TestNotNull(TEXT("Local source import subsystem"), Subsystem)) return false;
	Def->Finish.bFlipNormalGreen = false;
	const int32 BeforeLocal = Def->Candidates.Num();
	const FSurfaceImportOutcome Incomplete = Subsystem->ImportLocalSurface(Def, Gray, true);
	TestFalse(TEXT("A measured map set with no roughness is rejected"), Incomplete.bSuccess);
	TestTrue(TEXT("Local failure is visible on definition"), !Def->LastImport.bSuccess && Def->LastImport.Error == Incomplete.Error);
	TestTrue(TEXT("Missing map is named"), Incomplete.Error.Contains(TEXT("roughness")));
	TestEqual(TEXT("Failed local source imports add no candidate"), Def->Candidates.Num(), BeforeLocal);
	const FSurfaceImportOutcome Photo = Subsystem->ImportLocalSurface(Def, Gray, false);
	Attempted.Add(Photo);
	if (TestTrue(FString::Printf(TEXT("Local photo relief: %s"), *Photo.Error), Photo.bSuccess))
	{
		const FSurfaceCandidate* Frozen = Def->FindSelectedCandidatePtr();
		if (!TestNotNull(TEXT("Local take is selected"), Frozen)) return false;
		TestTrue(TEXT("Local take records its method"), Frozen->ModelId == TEXT("photo-relief-v1"));
		TestTrue(TEXT("Local take has no external job"), Frozen->JobId.IsEmpty());
		TestEqual(TEXT("Photo relief writes four maps"), Frozen->Maps.Num(), 4);
		const FSurfaceMapArtifact* Base = Frozen->Maps.FindByPredicate([](const FSurfaceMapArtifact& Map) { return Map.Type == ESurfaceMapType::BaseColor; });
		if (!TestNotNull(TEXT("Local take has a base color"), Base)) return false;
		TArray<uint8> Original, Cached;
		TestTrue(TEXT("Read approved PNG and frozen copy"), FFileHelper::LoadFileToArray(Original, *Gray) && FFileHelper::LoadFileToArray(Cached, *Base->AbsoluteLocalPath));
		TestTrue(TEXT("Photo pattern preserved byte-for-byte"), Original == Cached);
		CheckPixel(Photo, ESurfaceMapType::Normal, false, 128);
		CheckPixel(Photo, ESurfaceMapType::Roughness, false, 190);
		CheckPixel(Photo, ESurfaceMapType::Metallic, false, 0);
		// The take and definition belong exclusively to this test.
		const FString TakeRoot = FPaths::GetPath(Base->AbsoluteLocalPath);
		IFileManager::Get().DeleteDirectory(*TakeRoot, false, true);
		IFileManager::Get().DeleteDirectory(*FPaths::GetPath(TakeRoot), false, false);
	}
	// The existing provider image can change or expire after review. Only the frozen copy may supply the new take.
	FSurfaceCandidate Preview;
	Preview.CandidateId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens);
	Preview.Status = ESurfaceJobStatus::Succeeded;
	const FString SwatchId = Preview.CandidateId;
	const FString SourceTile = Tmp / TEXT("approved.png");
	IFileManager::Get().Copy(*SourceTile, *Gray);
	FSurfaceMapArtifact& Swatch = Preview.Maps.AddDefaulted_GetRef();
	Swatch.Type = ESurfaceMapType::BaseColor;
	Swatch.AbsoluteLocalPath = SourceTile;
	Def->Candidates.Add(MoveTemp(Preview));
	FString FrozenPath, FreezeError;
	Subsystem->FreezeSwatch(Def, SwatchId, [&](const FString& Path, const FString& Error) { FrozenPath = Path; FreezeError = Error; });
	if (!TestTrue(FString::Printf(TEXT("Cached preview freezes synchronously: %s"), *FreezeError), !FrozenPath.IsEmpty())) return false;
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*FrozenPath); };
	IFileManager::Get().Copy(*SourceTile, *Normal);
	const FSurfaceImportOutcome FromSwatch = Subsystem->MakeMapsFromSwatch(Def, SwatchId);
	Attempted.Add(FromSwatch);
	if (TestTrue(FString::Printf(TEXT("Build from frozen swatch: %s"), *FromSwatch.Error), FromSwatch.bSuccess))
	{
		const FSurfaceCandidate* Child = Def->FindSelectedCandidatePtr();
		if (!TestNotNull(TEXT("New swatch child"), Child)) return false;
		TestEqual(TEXT("Records chosen preview ID"), Child->ParentCandidateId, SwatchId);
		CheckPixel(FromSwatch, ESurfaceMapType::BaseColor, true, 128);
		const FString ChildRoot = FPaths::GetPath(Child->Maps[0].AbsoluteLocalPath);
		IFileManager::Get().DeleteDirectory(*ChildRoot, false, true);
		IFileManager::Get().DeleteDirectory(*FPaths::GetPath(ChildRoot), false, false);
	}
	return true;
}
#endif
