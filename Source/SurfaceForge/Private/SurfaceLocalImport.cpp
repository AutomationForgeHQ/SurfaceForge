#include "SurfaceForgeSubsystem.h"

#include "SurfaceDefinition.h"
#include "SurfaceMaterialImporter.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "ObjectTools.h"
#include "Serialization/Archive.h"
#include "Modules/ModuleManager.h"

namespace SurfaceLocal
{
	bool WriteMap(const FString& Root, ESurfaceMapType Type, const FImage& Image, FSurfaceCandidate& Take, FString& Error)
	{
		const FString Path = Root / (SurfaceMapTypeToSlug(Type) + TEXT(".png"));
		TArray64<uint8> Bytes;
		if (!FImageUtils::CompressImage(Bytes, TEXT("png"), Image, 0) || !FFileHelper::SaveArrayToFile(Bytes, *Path))
		{
			Error = FString::Printf(TEXT("Could not write %s to the local take."), *SurfaceMapTypeToSlug(Type));
			return false;
		}
		FSurfaceMapArtifact& Map = Take.Maps.AddDefaulted_GetRef();
		Map.Type = Type;
		Map.AbsoluteLocalPath = Path;
		Map.Width = Image.SizeX;
		Map.Height = Image.SizeY;
		return true;
	}

	bool CopyMap(const FString& Source, const FString& Root, ESurfaceMapType Type, FSurfaceCandidate& Take, FString& Error)
	{
		const FString Path = Root / (SurfaceMapTypeToSlug(Type) + TEXT(".png"));
		IFileManager& Files = IFileManager::Get();
		// Limit the copy before entering the image importer.
		const int64 Size = Files.FileSize(*Source);
		if (Size <= 0 || Size > 256LL * 1024 * 1024 || Files.Copy(*Path, *Source, false) != COPY_OK)
		{
			Error = FString::Printf(TEXT("Could not cache %s. Supply a readable PNG up to 256 MiB."), *Source);
			return false;
		}
		uint8 Signature[8];
		const uint8 Png[] = {137, 80, 78, 71, 13, 10, 26, 10};
		TUniquePtr<FArchive> Reader(Files.CreateFileReader(*Path));
		if (!Reader || Reader->TotalSize() < int64(sizeof(Signature))) { Error = TEXT("Map has no PNG header: ") + Source; return false; }
		Reader->Serialize(Signature, sizeof(Signature));
		if (Reader->IsError() || FMemory::Memcmp(Signature, Png, sizeof(Png)) != 0)
		{
			Error = TEXT("Expected a PNG map: ") + Source;
			return false;
		}
		FSurfaceMapArtifact& Map = Take.Maps.AddDefaulted_GetRef();
		Map.Type = Type;
		Map.AbsoluteLocalPath = Path;
		return true;
	}

	bool CopySet(const FString& Base, const FString& Root, FSurfaceCandidate& Take, FString& Error)
	{
		if (!CopyMap(Base, Root, ESurfaceMapType::BaseColor, Take, Error)) return false;
		for (const ESurfaceMapType Type : {ESurfaceMapType::Normal, ESurfaceMapType::Roughness, ESurfaceMapType::Metallic,
			ESurfaceMapType::Height, ESurfaceMapType::AmbientOcclusion, ESurfaceMapType::Opacity, ESurfaceMapType::Emissive, ESurfaceMapType::Specular})
		{
			const FString Path = FPaths::GetPath(Base) / (SurfaceMapTypeToSlug(Type) + TEXT(".png"));
			if (FPaths::FileExists(Path) && !CopyMap(Path, Root, Type, Take, Error)) return false;
		}
		return true;
	}

	bool BuildPhoto(const FString& Source, const FString& Root, bool bMetal, FSurfaceCandidate& Take, FString& Error)
	{
		const int64 FileSize = IFileManager::Get().FileSize(*Source);
		TArray64<uint8> Bytes;
		if (FileSize <= 0 || FileSize > 128LL*1024*1024 || !FFileHelper::LoadFileToArray(Bytes, *Source))
		{
			Error = TEXT("Choose a readable PNG or JPEG photo up to 128 MiB.");
			return false;
		}
		IImageWrapperModule& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const EImageFormat Format = Images.DetectImageFormat(Bytes.GetData(), Bytes.Num());
		if (Format != EImageFormat::PNG && Format != EImageFormat::JPEG) { Error = TEXT("Choose a PNG or JPEG photo."); return false; }
		const TSharedPtr<IImageWrapper> Wrapper = Images.CreateImageWrapper(Format);
		FImage Color;
		if (!Wrapper || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num()) || Wrapper->GetWidth() <= 0 || Wrapper->GetHeight() <= 0 ||
			Wrapper->GetWidth() > 4096 || Wrapper->GetHeight() > 4096 || !Images.DecompressImage(Bytes.GetData(), Bytes.Num(), Color) || Color.NumSlices != 1)
		{
			Error = TEXT("Could not decode a single photo up to 4096 pixels on each edge.");
			return false;
		}
		Color.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
		// Keep the approved PNG byte-for-byte, including its alpha. JPEG is losslessly frozen after decode.
		if (Format == EImageFormat::PNG)
		{
			const FString Path = Root / TEXT("basecolor.png");
			if (!FFileHelper::SaveArrayToFile(Bytes, *Path)) { Error = TEXT("Could not freeze the approved photo."); return false; }
			FSurfaceMapArtifact& Map = Take.Maps.AddDefaulted_GetRef();
			Map.Type = ESurfaceMapType::BaseColor;
			Map.AbsoluteLocalPath = Path;
			Map.Width = Color.SizeX;
			Map.Height = Color.SizeY;
		}
		else if (!WriteMap(Root, ESurfaceMapType::BaseColor, Color, Take, Error)) return false;

		const int32 Width = Color.SizeX, Height = Color.SizeY;
		const auto Pixels = Color.AsBGRA8();
		TArray<float> Luma;
		Luma.SetNumUninitialized(Width * Height);
		for (int32 I = 0; I < Luma.Num(); ++I)
		{
			Luma[I] = FLinearColor::FromSRGBColor(Pixels[I]).GetLuminance();
		}
		FImage Normal(Width, Height, ERawImageFormat::BGRA8, EGammaSpace::Linear);
		auto Normals = Normal.AsBGRA8();
		auto Byte = [](float V) { return uint8(FMath::Clamp(FMath::RoundToInt((V * .5f + .5f) * 255.f), 0, 255)); };
		for (int32 Y = 0; Y < Height; ++Y)
		{
			const int32 Up = ((Y + Height - 1) % Height) * Width;
			const int32 Down = ((Y + 1) % Height) * Width;
			for (int32 X = 0; X < Width; ++X)
			{
				const int32 Row = Y * Width;
				const float Dx = Luma[Row + (X + 1) % Width] - Luma[Row + (X + Width - 1) % Width];
				const float Dy = Luma[Down + X] - Luma[Up + X];
				const FVector3f N = FVector3f(-Dx, -Dy, 1.f).GetSafeNormal();
				Normals[Row + X] = FColor(Byte(N.X), Byte(N.Y), Byte(N.Z), 255);
			}
		}
		if (!WriteMap(Root, ESurfaceMapType::Normal, Normal, Take, Error)) return false;

		FImage Mask(Width, Height, ERawImageFormat::G8, EGammaSpace::Linear);
		FMemory::Memset(Mask.RawData.GetData(), bMetal ? 100 : 190, Mask.RawData.Num());
		if (!WriteMap(Root, ESurfaceMapType::Roughness, Mask, Take, Error)) return false;
		FMemory::Memset(Mask.RawData.GetData(), bMetal ? 255 : 0, Mask.RawData.Num());
		return WriteMap(Root, ESurfaceMapType::Metallic, Mask, Take, Error);
	}
}

FSurfaceImportOutcome USurfaceForgeSubsystem::ImportLocalSurface(USurfaceDefinition* Definition, const FString& BaseColorFile, bool bUseExistingMaps)
{
	return ImportLocalSurfaceImpl(Definition, BaseColorFile, bUseExistingMaps, FString());
}

FSurfaceImportOutcome USurfaceForgeSubsystem::ImportLocalSurfaceImpl(USurfaceDefinition* Definition, const FString& BaseColorFile,
	bool bUseExistingMaps, const FString& ParentCandidateId)
{
	FSurfaceImportOutcome Out;
	if (!Definition || Definition->IsBusy()) { Out.Error = TEXT("Choose an idle Surface Definition."); return Out; }
	auto Fail = [&]()
	{
		Definition->Modify();
		Definition->LastImport = Out;
		Definition->LastError = Out.Error;
		Definition->Status = ESurfaceDefinitionStatus::Failed;
		Definition->MarkPackageDirty();
		OnDefinitionEdited.Broadcast(Definition);
		OnJobsChanged.Broadcast();
		return Out;
	};
	FString LocalPath = BaseColorFile;
	FPaths::NormalizeFilename(LocalPath);
	if (LocalPath.IsEmpty() || LocalPath.StartsWith(TEXT("//")) || LocalPath.Contains(TEXT("://")) || !FPaths::FileExists(LocalPath))
	{
		Out.Error = TEXT("Choose an existing local base-color image.");
		return Fail();
	}
	const ESurfaceMaterialType Kind = Definition->Finish.MaterialType;
	if (!bUseExistingMaps && Kind != ESurfaceMaterialType::Opaque && Kind != ESurfaceMaterialType::Metal)
	{
		Out.Error = TEXT("Photo relief supports Opaque and Metal. Import a map set for other material kinds.");
		return Fail();
	}
	FSurfaceCandidate Take;
	Take.CandidateId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens);
	Take.CreatedUtc = FDateTime::UtcNow();
	Take.ProviderId = TEXT("LocalFiles");
	Take.ModelId = bUseExistingMaps ? TEXT("source-maps") : TEXT("photo-relief-v1");
	Take.ResolvedPrompt = FPaths::GetCleanFilename(BaseColorFile);
	Take.ParentCandidateId = ParentCandidateId;
	Take.PromptSnapshot = Definition->Prompt;
	Take.bFullMaterial = true;
	Take.Progress = 1.f;
	Take.Status = ESurfaceJobStatus::Succeeded;
	Take.ControlSnapshot.bGenerateOnlyBaseColor = false;
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Forge/Library/SurfaceForge") /
		ObjectTools::SanitizeObjectName(Definition->GetName()) / Take.CandidateId);
	IFileManager& Files = IFileManager::Get();
	if (Files.DirectoryExists(*Root) || !Files.MakeDirectory(*Root, true)) { Out.Error = TEXT("Could not create a new local take in the project vault."); return Fail(); }
	// The UUID folder was created by this invocation. Never touch prior takes on failure.
	bool bKeepVault = false;
	ON_SCOPE_EXIT { if (!bKeepVault) Files.DeleteDirectory(*Root, false, true); };
	const FString Source = FPaths::ConvertRelativePathToFull(BaseColorFile);
	const bool bReady = bUseExistingMaps ? SurfaceLocal::CopySet(Source, Root, Take, Out.Error)
		: SurfaceLocal::BuildPhoto(Source, Root, Kind == ESurfaceMaterialType::Metal, Take, Out.Error);
	if (!bReady) return Fail();
	for (const FSurfaceMapArtifact& Map : Take.Maps) Take.ControlSnapshot.RequestedMaps.Add(Map.Type);
	Out = FSurfaceMaterialImporter::Import(Definition, Take);
	if (!Out.bSuccess && Out.Maps.IsEmpty() && Out.Material.IsNull()) return Fail();
	// A save can fail after new assets exist. Keep their source take available for repair and reimport.
	bKeepVault = true;
	// Record dimensions that the Unreal importer actually decoded. A local image has no generation resolution, seed or tiling guarantee.
	if (!Out.Maps.IsEmpty())
	{
		if (const UTexture2D* Texture = Out.Maps[0].Texture.Get())
		{
			for (FSurfaceMapArtifact& Map : Take.Maps)
			{
				Map.Width = Texture->Source.GetSizeX();
				Map.Height = Texture->Source.GetSizeY();
			}
		}
	}
	Take.ControlSnapshot.Resolution = 0;
	Take.ControlSnapshot.Variants = 1;
	Take.ControlSnapshot.bTileable = false;
	if (!bUseExistingMaps) Out.Warnings.Add(TEXT("Photo relief uses luminance gradients for normals and uniform roughness and metalness. The source image controls its seams."));
	Definition->Modify();
	Definition->SelectedCandidateId = Take.CandidateId;
	Definition->Candidates.Add(MoveTemp(Take));
	Definition->LastImport = Out;
	Definition->Status = Out.bSuccess ? ESurfaceDefinitionStatus::Imported : ESurfaceDefinitionStatus::Failed;
	Definition->LastError = Out.Error;
	Definition->MarkPackageDirty();
	OnDefinitionEdited.Broadcast(Definition);
	OnJobsChanged.Broadcast();
	return Out;
}
