#include "SurfaceForgeSubsystem.h"
#include "SurfaceDefinition.h"
#include "HAL/FileManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "ImageCore.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

namespace SurfaceSwatches
{
	constexpr int64 MaxBytes = 128LL * 1024 * 1024;
	FString Snapshot(const FString& Id)
	{
		FGuid Guid;
		if (!FGuid::ParseExact(Id, EGuidFormats::DigitsWithHyphens, Guid)) return {};
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Forge/Library/SurfaceForge/_ReviewedSwatches") / (Guid.ToString(EGuidFormats::DigitsWithHyphens) + TEXT(".image")));
	}

	FString LegacySnapshot(const FString& VaultFile)
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("SurfaceForge/Swatches") / FPaths::GetCleanFilename(VaultFile));
	}

	bool Store(const FString& Path, TArrayView<const uint8> Bytes)
	{
		if (Bytes.IsEmpty() || Bytes.Num() > MaxBytes) return false;
		IImageWrapperModule& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const EImageFormat Format = Images.DetectImageFormat(Bytes.GetData(), Bytes.Num());
		if (Format == EImageFormat::Invalid) return false;
		auto Wrapper = Images.CreateImageWrapper(Format);
		if (!Wrapper || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num()) || Wrapper->GetWidth() <= 0 || Wrapper->GetHeight() <= 0 ||
			Wrapper->GetWidth() > 8192 || Wrapper->GetHeight() > 8192) return false;
		FImage Decoded;
		if (!Images.DecompressImage(Bytes.GetData(), Bytes.Num(), Decoded) || Decoded.NumSlices != 1) return false;
		IFileManager& Files = IFileManager::Get();
		if (Files.FileExists(*Path)) return true;
		if (!Files.MakeDirectory(*FPaths::GetPath(Path), true)) return false;
		const FString Temp = Path + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".part");
		const bool bWritten = FFileHelper::SaveArrayToFile(Bytes, *Temp) && Files.Move(*Path, *Temp, false);
		Files.Delete(*Temp, false, false, true);
		return bWritten || Files.FileExists(*Path);
	}
}

void USurfaceForgeSubsystem::FreezeSwatch(const USurfaceDefinition* Definition, const FString& CandidateId,
	TFunction<void(const FString&, const FString&)> OnReady)
{
	const FSurfaceCandidate* Candidate = Definition ? Definition->Candidates.FindByPredicate(
		[&](const FSurfaceCandidate& Item) { return Item.CandidateId == CandidateId; }) : nullptr;
	const FString Path = SurfaceSwatches::Snapshot(CandidateId);
	if (!Candidate || Candidate->Status != ESurfaceJobStatus::Succeeded || Candidate->bFullMaterial || Path.IsEmpty())
	{
		OnReady({}, TEXT("Choose a completed preview swatch on the definition.")); return;
	}
	const FSurfaceMapArtifact* Base = Candidate->Maps.FindByPredicate([](const FSurfaceMapArtifact& Map) { return Map.Type == ESurfaceMapType::BaseColor; });
	if (!Base) { OnReady({}, TEXT("The swatch has no base-color map.")); return; }
	if (FPaths::FileExists(Path)) { OnReady(Path, {}); return; }
	auto Finish = [OnReady, Path](const TArray<uint8>& Bytes)
	{
		if (SurfaceSwatches::Store(Path, Bytes)) OnReady(Path, {});
		else OnReady({}, TEXT("Could not freeze the base-color image. Check that the swatch contains a supported image and the project SurfaceForge vault is writable."));
	};
	// An existing reviewed copy takes precedence over a provider's mutable source.
	const FString Legacy = SurfaceSwatches::LegacySnapshot(Path);
	FString LocalPath = FPaths::FileExists(Legacy) ? Legacy : Base->AbsoluteLocalPath;
	FPaths::NormalizeFilename(LocalPath);
	if (LocalPath.StartsWith(TEXT("//")) || LocalPath.Contains(TEXT("://")))
	{
		OnReady({}, TEXT("The cached preview path must name a local file.")); return;
	}
	if (!LocalPath.IsEmpty() && FPaths::FileExists(LocalPath))
	{
		TArray<uint8> Bytes;
		if (IFileManager::Get().FileSize(*LocalPath) <= SurfaceSwatches::MaxBytes && FFileHelper::LoadFileToArray(Bytes, *LocalPath)) Finish(Bytes);
		else OnReady({}, TEXT("Could not read the cached base-color image (128 MiB limit)."));
		return;
	}
	if (!Base->SourceUrl.StartsWith(TEXT("http://"), ESearchCase::IgnoreCase) && !Base->SourceUrl.StartsWith(TEXT("https://"), ESearchCase::IgnoreCase))
	{
		OnReady({}, TEXT("The provider supplied no cached image or preview URL.")); return;
	}
	auto Request = FHttpModule::Get().CreateRequest();
	Request->SetVerb(TEXT("GET"));
	Request->SetURL(Base->SourceUrl);
	Request->SetTimeout(30.f);
	const TSharedRef<TArray<uint8>, ESPMode::ThreadSafe> Download = MakeShared<TArray<uint8>, ESPMode::ThreadSafe>();
	if (!Request->SetResponseBodyReceiveStreamDelegateV2(FHttpRequestStreamDelegateV2::CreateLambda([Download](void* Ptr, int64& Length)
	{
		if (Length < 0 || Length > SurfaceSwatches::MaxBytes - Download->Num()) { Length = 0; return; }
		Download->Append(static_cast<uint8*>(Ptr), static_cast<int32>(Length));
	})))
	{
		OnReady({}, TEXT("Could not open a bounded preview download.")); return;
	}
	const TSharedRef<bool> Completed = MakeShared<bool>(false);
	Request->OnProcessRequestComplete().BindLambda([Finish, OnReady, Download, Completed](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
	{
		if (*Completed) return;
		*Completed = true;
		if (bOk && Response.IsValid() && Response->GetResponseCode() == 200) Finish(*Download);
		else OnReady({}, TEXT("The preview image could not be downloaded. Its provider URL may have expired."));
	});
	if (!Request->ProcessRequest() && !*Completed)
	{
		*Completed = true;
		OnReady({}, TEXT("Could not start downloading this existing swatch."));
	}
}

FSurfaceImportOutcome USurfaceForgeSubsystem::MakeMapsFromSwatch(USurfaceDefinition* Definition, const FString& CandidateId)
{
	const FSurfaceCandidate* Source = Definition ? Definition->FindCandidateMutable(CandidateId) : nullptr;
	FString Path = SurfaceSwatches::Snapshot(CandidateId);
	if (!Path.IsEmpty() && !FPaths::FileExists(Path)) Path = SurfaceSwatches::LegacySnapshot(Path);
	if (!Source || Source->bFullMaterial || Source->Status != ESurfaceJobStatus::Succeeded || Path.IsEmpty() || !FPaths::FileExists(Path))
	{
		FSurfaceImportOutcome Result;
		Result.Error = TEXT("Freeze and inspect a completed swatch before making maps from it.");
		return Result;
	}
	// Source belongs to the Candidates array, which may reallocate during import.
	const FString ParentId = Source->CandidateId;
	return ImportLocalSurfaceImpl(Definition, Path, false, ParentId);
}
