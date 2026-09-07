#include "SurfaceMaterialImporter.h"

#include "SurfaceDefinition.h"
#include "SurfaceForge.h"
#include "SurfaceForgeSettings.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Engine/Texture2D.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Materials/MaterialInstanceConstant.h"
#include "SurfaceForgeSettings.h"
#include "ThumbnailRendering/SceneThumbnailInfoWithPrimitive.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "ObjectTools.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace SurfaceImporterPrivate
{
	struct FDecodedImage
	{
		int32 Width = 0;
		int32 Height = 0;
		TArray64<uint8> BGRA;
	};

	/**
	 * Which master a graduation should instance.
	 *
	 * The definition wins if it names one - that is the reviewed-master promise, and nothing here
	 * overrides a human's choice. Otherwise the shipped defaults, chosen by what actually came back
	 * rather than by which provider was asked: a set carrying `specular` and no `metallic` is a
	 * specular workflow whoever produced it, and feeding that map to a metallic input would be
	 * silently wrong rather than obviously wrong.
	 *
	 * A copy under the project's deploy folder is preferred over the plugin's own, so a project that
	 * has deployed the masters keeps working when this plugin is removed - which is the whole point
	 * of generating into the game's content folder.
	 */
	static UMaterialInterface* ResolveMaster(const USurfaceDefinition* Definition,
		const TMap<ESurfaceMapType, UTexture2D*>& Imported)
	{
		if (UMaterialInterface* Named = Definition->Finish.MasterMaterial.LoadSynchronous())
		{
			return Named;
		}

		const USurfaceForgeSettings* Settings = USurfaceForgeSettings::Get();
		const bool bSpecularWorkflow = Imported.Contains(ESurfaceMapType::Specular)
			&& !Imported.Contains(ESurfaceMapType::Metallic);

		TSoftObjectPtr<UMaterialInterface> Chosen =
			Definition->Finish.MaterialType == ESurfaceMaterialType::Decal ? Settings->DecalMaster
			: bSpecularWorkflow ? Settings->SpecularMaster
			: Settings->MetalnessMaster;

		if (Chosen.IsNull()) { return nullptr; }

		// A deployed copy, if the project has one, before the plugin's original.
		if (!Settings->DeployMastersTo.IsEmpty())
		{
			const FString Name = FPackageName::GetShortName(Chosen.ToSoftObjectPath().GetLongPackageName());
			const FString Deployed = Settings->DeployMastersTo / Name + TEXT(".") + Name;
			if (UMaterialInterface* Local = Cast<UMaterialInterface>(
				FSoftObjectPath(Deployed).TryLoad()))
			{
				return Local;
			}
		}

		return Chosen.LoadSynchronous();
	}

	static bool Decode(const TArray<uint8>& Bytes, FDecodedImage& Out, FString& Error)
	{
		IImageWrapperModule& Module = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const EImageFormat Format = Module.DetectImageFormat(Bytes.GetData(), Bytes.Num());
		if (Format == EImageFormat::Invalid) { Error = TEXT("Unsupported image data."); return false; }
		const TSharedPtr<IImageWrapper> Wrapper = Module.CreateImageWrapper(Format);
		if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num())
			|| !Wrapper->GetRaw(ERGBFormat::BGRA, 8, Out.BGRA))
		{
			Error = TEXT("Could not decode a material map."); return false;
		}
		Out.Width = Wrapper->GetWidth(); Out.Height = Wrapper->GetHeight();
		return Out.Width > 0 && Out.Height > 0;
	}

	static FString Suffix(ESurfaceMapType Type)
	{
		switch (Type)
		{
		case ESurfaceMapType::BaseColor: return TEXT("BC");
		case ESurfaceMapType::Normal: return TEXT("N");
		case ESurfaceMapType::Roughness: return TEXT("R");
		case ESurfaceMapType::Metallic: return TEXT("M");
		case ESurfaceMapType::Height: return TEXT("H");
		case ESurfaceMapType::AmbientOcclusion: return TEXT("AO");
		case ESurfaceMapType::Opacity: return TEXT("O");
		case ESurfaceMapType::Emissive: return TEXT("E");
		case ESurfaceMapType::Specular: return TEXT("S");
		case ESurfaceMapType::ORM: return TEXT("ORM");
		default: return TEXT("Map");
		}
	}

	/**
	 * The asset this import should write, reusing the one it wrote last time.
	 *
	 * Re-importing a definition used to call CreateUniqueAssetName, so a second graduation of the same
	 * surface produced `T_Foo_BC1` beside `T_Foo_BC` and a second material instance pointing at the new
	 * pair - leaving the old ones referenced by whatever already used them, and the Content Browser
	 * showing two of everything with no way to tell which was current.
	 *
	 * A definition owns its outputs, so re-importing overwrites them: same names, one set, and anything
	 * already using the material sees the new maps rather than being orphaned beside them.
	 *
	 * The exception is a name that is taken by something else - a different asset type at the same path.
	 * That is somebody else's asset, so we step around it with a unique name rather than destroy it.
	 */
	template <typename T>
	static T* FindOrCreateAsset(const FString& Folder, const FString& BaseName, UPackage*& OutPackage)
	{
		const FString ObjectPath = Folder / BaseName + TEXT(".") + BaseName;
		if (UObject* Existing = FSoftObjectPath(ObjectPath).TryLoad())
		{
			if (T* Reusable = Cast<T>(Existing))
			{
				OutPackage = Reusable->GetPackage();
				return Reusable;
			}

			// Taken by something that is not ours. Do not touch it.
			FAssetToolsModule& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
			FString UniquePackage, UniqueName;
			Tools.Get().CreateUniqueAssetName(Folder / BaseName, FString(), UniquePackage, UniqueName);
			OutPackage = CreatePackage(*UniquePackage);
			return NewObject<T>(OutPackage, *UniqueName, RF_Public | RF_Standalone | RF_Transactional);
		}

		OutPackage = CreatePackage(*(Folder / BaseName));
		return NewObject<T>(OutPackage, *ObjectTools::SanitizeObjectName(BaseName),
			RF_Public | RF_Standalone | RF_Transactional);
	}

	static UTexture2D* MakeTexture(const FDecodedImage& Image, const FString& Folder,
		const FString& BaseName, ESurfaceMapType Type, bool bFlipGreen, FString& Error)
	{
		UPackage* Package = nullptr;
		UTexture2D* Texture = FindOrCreateAsset<UTexture2D>(Folder, BaseName, Package);
		if (!Texture) { Error = TEXT("Could not create a texture asset."); return nullptr; }

		TArray64<uint8> Pixels = Image.BGRA;
		if (Type == ESurfaceMapType::Normal && bFlipGreen)
		{
			for (int64 Index = 0; Index + 3 < Pixels.Num(); Index += 4) Pixels[Index + 1] = 255 - Pixels[Index + 1];
		}
		Texture->Source.Init(Image.Width, Image.Height, 1, 1, TSF_BGRA8, Pixels.GetData());
		Texture->SRGB = Type == ESurfaceMapType::BaseColor || Type == ESurfaceMapType::Emissive;
		Texture->CompressionSettings = Type == ESurfaceMapType::Normal ? TC_Normalmap
			: (Type == ESurfaceMapType::ORM || Type == ESurfaceMapType::Roughness || Type == ESurfaceMapType::Metallic
				|| Type == ESurfaceMapType::AmbientOcclusion || Type == ESurfaceMapType::Height ? TC_Masks : TC_Default);
		Texture->LODGroup = TEXTUREGROUP_World;
		Texture->UpdateResource(); Texture->PostEditChange(); Texture->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Texture);
		return Texture;
	}

	static void SaveObject(UObject* Object)
	{
		if (!Object) return;
		UPackage* Package = Object->GetOutermost();
		FSavePackageArgs Args; Args.TopLevelFlags = RF_Public | RF_Standalone; Args.SaveFlags = SAVE_NoError;
		UPackage::SavePackage(Package, Object, *FPackageName::LongPackageNameToFilename(
			Package->GetName(), FPackageName::GetAssetPackageExtension()), Args);
	}
}

FSurfaceImportOutcome FSurfaceMaterialImporter::Import(USurfaceDefinition* Definition, const FSurfaceCandidate& Candidate)
{
	FSurfaceImportOutcome Outcome;
	if (!Definition) { Outcome.Error = TEXT("No surface definition."); return Outcome; }

	const FString Folder = USurfaceForgeSettings::Get()->MaterialsRoot / Definition->GetName();
	TMap<ESurfaceMapType, UTexture2D*> Imported;

	for (const FSurfaceMapArtifact& Map : Candidate.Maps)
	{
		if (Map.AbsoluteLocalPath.IsEmpty()) continue;
		TArray<uint8> Bytes; FString Error;
		if (!FFileHelper::LoadFileToArray(Bytes, *Map.AbsoluteLocalPath))
		{
			Outcome.Warnings.Add(FString::Printf(TEXT("Could not read %s."), *Map.AbsoluteLocalPath)); continue;
		}
		SurfaceImporterPrivate::FDecodedImage Image;
		if (!SurfaceImporterPrivate::Decode(Bytes, Image, Error)) { Outcome.Warnings.Add(Error); continue; }
		const FString Name = FString::Printf(TEXT("T_%s_%s"), *Definition->GetName(), *SurfaceImporterPrivate::Suffix(Map.Type));
		if (UTexture2D* Texture = SurfaceImporterPrivate::MakeTexture(Image, Folder, Name, Map.Type,
			Definition->Finish.bFlipNormalGreen, Error))
		{
			Imported.Add(Map.Type, Texture);
			FSurfaceImportedMap Entry; Entry.Type = Map.Type; Entry.Texture = Texture; Outcome.Maps.Add(Entry);
			if (Definition->Finish.bSaveAssets) SurfaceImporterPrivate::SaveObject(Texture);
		}
		else Outcome.Warnings.Add(Error);
	}

	UMaterialInterface* Parent = SurfaceImporterPrivate::ResolveMaster(Definition, Imported);
	if (Definition->Finish.bPackORM && !Imported.Contains(ESurfaceMapType::ORM))
	{
		Outcome.Warnings.Add(TEXT("ORM packing is not implemented in this scaffold; AO, roughness and metallic remain separate textures."));
	}
	if (!Parent)
	{
		Outcome.bSuccess = Imported.Num() > 0;
		Outcome.Warnings.Add(TEXT(
			"Textures were imported, but no master material could be resolved, so there is no material "
			"instance. The definition names none and the shipped defaults were not found - check "
			"SurfaceForge's Masters settings, or point the definition at a master of your own."));
		return Outcome;
	}

	UPackage* Package = nullptr;
	UMaterialInstanceConstant* Instance = SurfaceImporterPrivate::FindOrCreateAsset<UMaterialInstanceConstant>(
		Folder, TEXT("MI_") + Definition->GetName(), Package);
	if (!Instance)
	{
		Outcome.Warnings.Add(TEXT("Could not create the material instance."));
		Outcome.bSuccess = Imported.Num() > 0;
		return Outcome;
	}
	Instance->SetParentEditorOnly(Parent);
	for (const TPair<ESurfaceMapType, UTexture2D*>& Pair : Imported)
	{
		Instance->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(FName(*SurfaceMapTypeToSlug(Pair.Key))), Pair.Value);
	}
	Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("PhysicalWidthCm")), Definition->Finish.PhysicalWidthCm);
	Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("SurfaceMaterialType")),
		static_cast<float>(Definition->Finish.MaterialType));
	// A material instance with no thumbnail info renders as a flat swatch in the Content Browser, which
	// tells you nothing about a surface. A sphere shows tiling, normal and roughness at a glance, and is
	// what anyone reviewing a generated material expects to see.
	if (USceneThumbnailInfoWithPrimitive* Thumb = NewObject<USceneThumbnailInfoWithPrimitive>(Instance))
	{
		Thumb->PrimitiveType = TPT_Sphere;
		Instance->ThumbnailInfo = Thumb;
	}

	Instance->PostEditChange(); Instance->MarkPackageDirty(); FAssetRegistryModule::AssetCreated(Instance);
	if (Definition->Finish.bSaveAssets) SurfaceImporterPrivate::SaveObject(Instance);

	Outcome.Material = Instance;
	Outcome.bSuccess = true;
	return Outcome;
}
