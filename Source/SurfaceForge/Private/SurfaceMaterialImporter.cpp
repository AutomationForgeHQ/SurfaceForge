#include "SurfaceMaterialImporter.h"

#include "SurfaceDefinition.h"
#include "SurfaceForgeSettings.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "ImageCore.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ObjectTools.h"
#include "ThumbnailRendering/SceneThumbnailInfoWithPrimitive.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace SurfaceImporterPrivate
{
	constexpr int32 MaxDimension = 8192;
	constexpr int64 MaxEncodedBytes = 320LL * 1024 * 1024;

	struct FDecodedImage
	{
		int32 Width = 0;
		int32 Height = 0;
		TArray64<uint8> BGRA;
	};

	/** The common opaque contract. A metal needs its mask and a decal needs explicit opacity. */
	TArray<ESurfaceMapType> RequiredMaps(ESurfaceMaterialType Kind, bool bHasMetallic, bool bHasSpecular)
	{
		TArray<ESurfaceMapType> Out = { ESurfaceMapType::BaseColor, ESurfaceMapType::Normal, ESurfaceMapType::Roughness };
		if (Kind == ESurfaceMaterialType::Decal)
		{
			Out.Add(ESurfaceMapType::Opacity);
		}
		else if (Kind == ESurfaceMaterialType::Metal || bHasMetallic)
		{
			Out.Add(ESurfaceMapType::Metallic);
		}
		else if (bHasSpecular)
		{
			Out.Add(ESurfaceMapType::Specular);
		}
		if (Kind == ESurfaceMaterialType::Emissive) Out.Add(ESurfaceMapType::Emissive);
		return Out;
	}

	bool IsColour(ESurfaceMapType Type)
	{
		return Type == ESurfaceMapType::BaseColor || Type == ESurfaceMapType::Emissive;
	}

	bool IsSupportedMap(ESurfaceMapType Type)
	{
		switch (Type)
		{
		case ESurfaceMapType::BaseColor:
		case ESurfaceMapType::Normal:
		case ESurfaceMapType::Roughness:
		case ESurfaceMapType::Metallic:
		case ESurfaceMapType::Height:
		case ESurfaceMapType::AmbientOcclusion:
		case ESurfaceMapType::Opacity:
		case ESurfaceMapType::Emissive:
		case ESurfaceMapType::Specular:
			return true;
		default:
			return false;
		}
	}

	bool HasSupportedDimensions(int64 Width, int64 Height)
	{
		return Width > 0 && Height > 0 && Width <= MaxDimension && Height <= MaxDimension;
	}

	bool Decode(const TArray<uint8>& Bytes, ESurfaceMapType Type, FDecodedImage& Out, FString& Error)
	{
		IImageWrapperModule& Module = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const EImageFormat Format = Module.DetectImageFormat(Bytes.GetData(), Bytes.Num());
		if (Format == EImageFormat::Invalid) { Error = TEXT("Unsupported image data."); return false; }
		const TSharedPtr<IImageWrapper> Wrapper = Module.CreateImageWrapper(Format);
		if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num()))
		{
			Error = TEXT("Invalid or truncated image header.");
			return false;
		}
		const int64 Width = Wrapper->GetWidth(), Height = Wrapper->GetHeight();
		if (!HasSupportedDimensions(Width, Height))
		{
			Error = FString::Printf(TEXT("Expected positive dimensions no larger than %d pixels."), MaxDimension);
			return false;
		}
		FImage Image;
		if (!Module.DecompressImage(Bytes.GetData(), Bytes.Num(), Image) || Image.SizeX != Width || Image.SizeY != Height || Image.NumSlices != 1)
		{
			Error = TEXT("Could not decode a complete single-layer image.");
			return false;
		}
		// The ImageWrapper labels 8-bit images sRGB by default, including PNG data masks. Retag masks
		// as linear before conversion so their stored numerical values are not gamma-corrected.
		if (!IsColour(Type)) Image.GammaSpace = EGammaSpace::Linear;
		Image.ChangeFormat(ERawImageFormat::BGRA8, IsColour(Type) ? EGammaSpace::sRGB : EGammaSpace::Linear);
		if (Image.RawData.Num() != Width * Height * 4)
		{
			Error = TEXT("Decoded pixel data size does not match the image dimensions.");
			return false;
		}
		Out.Width = static_cast<int32>(Width);
		Out.Height = static_cast<int32>(Height);
		Out.BGRA = MoveTemp(Image.RawData);
		return true;
	}

	FString Suffix(ESurfaceMapType Type)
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

	UMaterialInterface* ResolveMaster(const USurfaceDefinition* Definition, bool bSpecular, FString& Error)
	{
		const FSurfaceFinishSettings& Finish = Definition->Finish;
		if (Finish.Placement == ESurfacePlacement::CompactUV)
		{
			if (bSpecular || (Finish.MaterialType != ESurfaceMaterialType::Opaque && Finish.MaterialType != ESurfaceMaterialType::Metal))
			{
				Error = TEXT("Packed UV requires an opaque metalness-workflow surface. Choose Automatic for this material.");
				return nullptr;
			}
			UMaterialInterface* Master = LoadObject<UMaterialInterface>(nullptr, TEXT("/SurfaceForge/Masters/M_SurfaceForge_PackedUV.M_SurfaceForge_PackedUV"));
			if (!Master) Error = TEXT("The SurfaceForge packed UV master is missing.");
			return Master;
		}
		if (Finish.Placement != ESurfacePlacement::Automatic)
		{
			const bool bWorld = Finish.Placement == ESurfacePlacement::World;
			const USurfaceForgeSettings* Settings = USurfaceForgeSettings::Get();
			const TSoftObjectPtr<UMaterialInterface>& Configured = bWorld ? Settings->WorldMaster : Settings->MeshUVMaster;
			if (!Configured.IsNull())
			{
				if (UMaterialInterface* Master = Configured.LoadSynchronous()) return Master;
				Error = FString::Printf(TEXT("Could not load the configured placement master %s."), *Configured.ToString());
				return nullptr;
			}
			const FString Name = bWorld ? TEXT("M_SurfaceForge_World") : TEXT("M_SurfaceForge_MeshUV");
			const FString Path = Settings->DeployMastersTo / Name + TEXT(".") + Name;
			if (UMaterialInterface* Master = Cast<UMaterialInterface>(FSoftObjectPath(Path).TryLoad())) return Master;
			Error = FString::Printf(TEXT("Choose a %s master in Project Settings > SurfaceForge, or install %s."), bWorld ? TEXT("world") : TEXT("mesh UV"), *Path);
			return nullptr;
		}
		if (!Finish.MasterMaterial.IsNull())
		{
			if (UMaterialInterface* Named = Finish.MasterMaterial.LoadSynchronous()) return Named;
			Error = FString::Printf(TEXT("Could not load the chosen master %s."), *Finish.MasterMaterial.ToString());
			return nullptr;
		}
		if (Finish.MaterialType != ESurfaceMaterialType::Opaque && Finish.MaterialType != ESurfaceMaterialType::Metal
			&& Finish.MaterialType != ESurfaceMaterialType::Decal)
		{
			Error = TEXT("This material kind has no shipped master. Assign a reviewed master for it, or choose Opaque, Metal, or Decal.");
			return nullptr;
		}

		const USurfaceForgeSettings* Settings = USurfaceForgeSettings::Get();
		const TSoftObjectPtr<UMaterialInterface> Chosen =
			Finish.MaterialType == ESurfaceMaterialType::Decal ? Settings->DecalMaster
			: bSpecular ? Settings->SpecularMaster : Settings->MetalnessMaster;
		if (!Chosen.IsNull() && !Settings->DeployMastersTo.IsEmpty())
		{
			const FString Name = FPackageName::GetShortName(Chosen.ToSoftObjectPath().GetLongPackageName());
			const FString Deployed = Settings->DeployMastersTo / Name + TEXT(".") + Name;
			const FSoftObjectPath DeployedPath(Deployed);
			if (FPackageName::DoesPackageExist(DeployedPath.GetLongPackageName()))
			{
				if (UMaterialInterface* Local = Cast<UMaterialInterface>(DeployedPath.TryLoad())) return Local;
			}
		}
		if (UMaterialInterface* Default = Chosen.LoadSynchronous()) return Default;
		Error = FString::Printf(TEXT("Could not load SurfaceForge's master %s. Check the plugin content or assign a reviewed master."),
			Chosen.IsNull() ? TEXT("(not set)") : *Chosen.ToString());
		return nullptr;
	}

	TSet<FName> GlobalNames(const TArray<FMaterialParameterInfo>& Info)
	{
		TSet<FName> Names;
		for (const FMaterialParameterInfo& Param : Info)
		{
			if (Param.Association == EMaterialParameterAssociation::GlobalParameter) Names.Add(Param.Name);
		}
		return Names;
	}

	// An automatic finish with default placement inherits its master's settings, as did older assets.
	TMap<FName, float> PlacementScalars(const FSurfaceFinishSettings& Finish)
	{
		TMap<FName, float> Params;
		const bool bWorld = Finish.Placement == ESurfacePlacement::World;
		const bool bMeshUV = Finish.Placement == ESurfacePlacement::MeshUV || Finish.Placement == ESurfacePlacement::CompactUV;
		if (bWorld || bMeshUV || Finish.UVTiling != 1.f) Params.Add(TEXT("UVTiling"), Finish.UVTiling);
		if (bWorld) Params.Add(TEXT("PhysicalWidthCm"), Finish.PhysicalWidthCm);
		if (!bWorld)
		{
			if (bMeshUV || Finish.UVOffsetU != 0.f) Params.Add(TEXT("UVOffsetU"), Finish.UVOffsetU);
			if (bMeshUV || Finish.UVOffsetV != 0.f) Params.Add(TEXT("UVOffsetV"), Finish.UVOffsetV);
		}
		if (!bMeshUV)
		{
			if (bWorld || Finish.WorldOffsetX != 0.f) Params.Add(TEXT("WorldOffsetX"), Finish.WorldOffsetX);
			if (bWorld || Finish.WorldOffsetY != 0.f) Params.Add(TEXT("WorldOffsetY"), Finish.WorldOffsetY);
			if (bWorld || Finish.WorldOffsetZ != 0.f) Params.Add(TEXT("WorldOffsetZ"), Finish.WorldOffsetZ);
		}
		return Params;
	}

	bool InspectMaster(UMaterialInterface* Parent, const FSurfaceFinishSettings& Finish,
		const TArray<ESurfaceMapType>& Required, TSet<FName>& OutTextures, TSet<FName>& OutScalars, FString& Error)
	{
		const UMaterial* Material = Parent->GetMaterial();
		const EMaterialDomain Expected = Finish.MaterialType == ESurfaceMaterialType::Decal ? MD_DeferredDecal : MD_Surface;
		if (!Material || Material->MaterialDomain != Expected)
		{
			Error = FString::Printf(TEXT("Master %s needs the %s domain for this output."), *Parent->GetPathName(),
				Expected == MD_DeferredDecal ? TEXT("Deferred Decal") : TEXT("Surface"));
			return false;
		}
		TArray<FMaterialParameterInfo> Info;
		TArray<FGuid> Ids;
		Parent->GetAllTextureParameterInfo(Info, Ids);
		OutTextures = GlobalNames(Info);
		Info.Reset();
		Ids.Reset();
		Parent->GetAllScalarParameterInfo(Info, Ids);
		OutScalars = GlobalNames(Info);

		TArray<FString> Missing;
		for (ESurfaceMapType Type : Required)
		{
			const FString Name = SurfaceMapTypeToSlug(Type);
			if (!OutTextures.Contains(FName(*Name))) Missing.Add(Name);
		}
		if (Missing.IsEmpty())
		{
			for (const auto& Param : PlacementScalars(Finish))
			{
				if (!OutScalars.Contains(Param.Key))
				{
					Error = FString::Printf(TEXT("The chosen master does not expose the placement scalar %s."), *Param.Key.ToString());
					return false;
				}
			}
			return true;
		}
		Error = FString::Printf(TEXT("Master %s cannot receive the required texture parameters: %s. Use a compatible master."),
			*Parent->GetPathName(), *FString::Join(Missing, TEXT(", ")));
		return false;
	}

	template <typename T>
	T* NewOutput(const FString& Folder, const FString& Name)
	{
		const FString Path = Folder / Name;
		if (!FPackageName::IsValidLongPackageName(Path) || FindPackage(nullptr, *Path) || FPackageName::DoesPackageExist(Path))
		{
			return nullptr; // Never reopen and replace an asset, even after an improbable name clash.
		}
		UPackage* Package = CreatePackage(*Path);
		return Package ? NewObject<T>(Package, *Name, RF_Public | RF_Standalone | RF_Transactional) : nullptr;
	}

	UTexture2D* MakeTexture(FDecodedImage& Image, const FString& Folder, const FString& BaseName,
		ESurfaceMapType Type, bool bFlipGreen)
	{
		UTexture2D* Texture = NewOutput<UTexture2D>(Folder, BaseName);
		if (!Texture) return nullptr;
		if (Type == ESurfaceMapType::Normal && bFlipGreen)
		{
			for (int64 Index = 0; Index < Image.BGRA.Num(); Index += 4) Image.BGRA[Index + 1] = 255 - Image.BGRA[Index + 1];
		}
		Texture->Source.Init(Image.Width, Image.Height, 1, 1, TSF_BGRA8, Image.BGRA.GetData());
		Image.BGRA.Reset(); // source now owns the pixels
		Texture->SRGB = IsColour(Type);
		// Keep the shipped masters' established sampler contract: specular and opacity
		// remain linear TC_Default. Changing them to TC_Masks also needs shader validation.
		Texture->CompressionSettings = Type == ESurfaceMapType::Normal ? TC_Normalmap
			: (Type == ESurfaceMapType::Roughness || Type == ESurfaceMapType::Metallic
				|| Type == ESurfaceMapType::AmbientOcclusion || Type == ESurfaceMapType::Height || Type == ESurfaceMapType::ORM) ? TC_Masks : TC_Default;
		Texture->LODGroup = Type == ESurfaceMapType::Normal ? TEXTUREGROUP_WorldNormalMap : TEXTUREGROUP_World;
		Texture->PostEditChange();
		Texture->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Texture);
		return Texture;
	}

	bool SaveObject(UObject* Object)
	{
		UPackage* Package = Object->GetOutermost();
		const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		if (!IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true)) return false;
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Args.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Package, Object, *Filename, Args);
	}
}

FSurfaceImportOutcome FSurfaceMaterialImporter::Import(USurfaceDefinition* Definition, const FSurfaceCandidate& Candidate)
{
	using namespace SurfaceImporterPrivate;
	FSurfaceImportOutcome Outcome;
	if (!Definition) { Outcome.Error = TEXT("No surface definition."); return Outcome; }
	const FSurfaceFinishSettings Finish = Definition->Finish;
	if (!FMath::IsFinite(Finish.PhysicalWidthCm) || Finish.PhysicalWidthCm <= 0.f)
	{
		Outcome.Error = TEXT("Material tile width must be a positive finite number of centimetres.");
		return Outcome;
	}
	if (!FMath::IsFinite(Finish.UVTiling) || Finish.UVTiling <= 0.f || !FMath::IsFinite(Finish.UVOffsetU) ||
		!FMath::IsFinite(Finish.UVOffsetV) || !FMath::IsFinite(Finish.WorldOffsetX) || !FMath::IsFinite(Finish.WorldOffsetY) || !FMath::IsFinite(Finish.WorldOffsetZ))
	{
		Outcome.Error = TEXT("UV tiling must be positive and all placement values must be finite.");
		return Outcome;
	}
	const FString Root = USurfaceForgeSettings::Get()->MaterialsRoot;
	if (!FPackageName::IsValidLongPackageName(Root / TEXT("Check")))
	{
		Outcome.Error = TEXT("SurfaceForge's materials root is not a valid Unreal content path.");
		return Outcome;
	}
	TSet<ESurfaceMapType> Types;
	for (const FSurfaceMapArtifact& Map : Candidate.Maps)
	{
		if (!IsSupportedMap(Map.Type))
		{
			Outcome.Error = Map.Type == ESurfaceMapType::ORM
				? TEXT("Packed ORM is not supported by this importer. Supply separate roughness, metallic and optional AO maps.")
				: TEXT("The candidate declares an unknown material map type.");
			return Outcome;
		}
		if (Types.Contains(Map.Type))
		{
			Outcome.Error = FString::Printf(TEXT("The candidate declares %s more than once."), *SurfaceMapTypeToSlug(Map.Type));
			return Outcome;
		}
		Types.Add(Map.Type);
	}
	const auto Required = RequiredMaps(Finish.MaterialType, Types.Contains(ESurfaceMapType::Metallic), Types.Contains(ESurfaceMapType::Specular));
	TArray<FString> Missing;
	for (ESurfaceMapType Type : Required)
	{
		if (!Types.Contains(Type)) Missing.Add(SurfaceMapTypeToSlug(Type));
	}
	if (!Missing.IsEmpty())
	{
		Outcome.Error = FString::Printf(TEXT("The material is missing required maps: %s. Import a complete set, not a base-color preview."),
			*FString::Join(Missing, TEXT(", ")));
		if (Finish.MaterialType == ESurfaceMaterialType::Decal && !Types.Contains(ESurfaceMapType::Opacity))
		{
			Outcome.Error += TEXT(" A decal needs an explicit opacity map; an opaque fallback was not created.");
		}
		return Outcome;
	}

	TMap<ESurfaceMapType, FDecodedImage> Images;
	FIntPoint Size(0, 0);
	for (const FSurfaceMapArtifact& Map : Candidate.Maps)
	{
		const FString Name = SurfaceMapTypeToSlug(Map.Type);
		// Older vault records could store a project-relative path despite the field name.
		const FString Path = Map.AbsoluteLocalPath.IsEmpty() ? FString() : FPaths::ConvertRelativePathToFull(Map.AbsoluteLocalPath);
		const int64 FileSize = IFileManager::Get().FileSize(*Path);
		TArray<uint8> Bytes;
		if (Path.IsEmpty() || FileSize <= 0 || FileSize > MaxEncodedBytes
			|| !FFileHelper::LoadFileToArray(Bytes, *Path) || Bytes.Num() != FileSize)
		{
			Outcome.Error = FString::Printf(TEXT("Map %s is missing, unreadable, or exceeds the supported file size: %s."),
				*Name, *Map.AbsoluteLocalPath);
			return Outcome;
		}
		FString Error;
		FDecodedImage Image;
		if (!Decode(Bytes, Map.Type, Image, Error))
		{
			Outcome.Error = FString::Printf(TEXT("Invalid %s map: %s"), *Name, *Error);
			return Outcome;
		}
		if (Map.Width < 0 || Map.Height < 0 || (Map.Width && Map.Width != Image.Width) || (Map.Height && Map.Height != Image.Height))
		{
			Outcome.Error = FString::Printf(TEXT("The decoded size of %s is %d x %d, which does not match its manifest."),
				*Name, Image.Width, Image.Height);
			return Outcome;
		}
		if (Size.X != 0 && (Image.Width != Size.X || Image.Height != Size.Y))
		{
			Outcome.Error = FString::Printf(TEXT("Map %s is %d x %d; this import requires one consistent size (%d x %d)."),
				*Name, Image.Width, Image.Height, Size.X, Size.Y);
			return Outcome;
		}
		Size = FIntPoint(Image.Width, Image.Height);
		Images.Add(Map.Type, MoveTemp(Image));
	}

	UMaterialInterface* Parent = ResolveMaster(Definition,
		Types.Contains(ESurfaceMapType::Specular) && !Types.Contains(ESurfaceMapType::Metallic), Outcome.Error);
	TSet<FName> TextureParams;
	TSet<FName> ScalarParams;
	const bool bCompact = Finish.Placement == ESurfacePlacement::CompactUV;
	const TArray<ESurfaceMapType> PackedInputs = { ESurfaceMapType::BaseColor, ESurfaceMapType::Normal, ESurfaceMapType::ORM };
	if (!Parent || !InspectMaster(Parent, Finish, bCompact ? PackedInputs : Required, TextureParams, ScalarParams, Outcome.Error)) return Outcome;
	if (bCompact)
	{
		if (Types.Contains(ESurfaceMapType::Specular) || Types.Contains(ESurfaceMapType::Opacity) || Types.Contains(ESurfaceMapType::Emissive))
		{
			Outcome.Error = TEXT("Packed UV supports base color, normal, roughness, metallic, AO and an optional source height map. Choose Automatic for additional shading inputs.");
			return Outcome;
		}
		FDecodedImage Packed = MoveTemp(Images.FindChecked(ESurfaceMapType::Roughness));
		const FDecodedImage* Metal = Images.Find(ESurfaceMapType::Metallic);
		const FDecodedImage* AO = Images.Find(ESurfaceMapType::AmbientOcclusion);
		for (int64 I = 0; I < Packed.BGRA.Num(); I += 4)
		{
			// Unreal source bytes are BGRA; each supplied scalar is sampled from red.
			Packed.BGRA[I] = Metal ? Metal->BGRA[I + 2] : 0;
			Packed.BGRA[I + 1] = Packed.BGRA[I + 2];
			Packed.BGRA[I + 2] = AO ? AO->BGRA[I + 2] : 255;
			Packed.BGRA[I + 3] = 255;
		}
		Images.Remove(ESurfaceMapType::Roughness);
		Images.Remove(ESurfaceMapType::Metallic);
		Images.Remove(ESurfaceMapType::AmbientOcclusion);
		Images.Remove(ESurfaceMapType::Height);
		Images.Add(ESurfaceMapType::ORM, MoveTemp(Packed));
	}

	// Everything above is preflight. A fresh folder per import keeps existing generated and user
	// materials immutable, and guarantees this instance has no texture overrides from an old take.
	const FString DefName = ObjectTools::SanitizeObjectName(Definition->GetName());
	const FString Folder = Root / DefName / (TEXT("Import_") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
	UMaterialInstanceConstant* Instance = NewOutput<UMaterialInstanceConstant>(Folder, TEXT("MI_") + DefName);
	if (!Instance) { Outcome.Error = TEXT("Could not create a new material; existing assets were not changed."); return Outcome; }
	Instance->SetParentEditorOnly(Parent);
	TArray<UObject*> Created;
	for (TPair<ESurfaceMapType, FDecodedImage>& Pair : Images)
	{
		const FString Name = SurfaceMapTypeToSlug(Pair.Key);
		const FMaterialParameterInfo Info{ FName(*Name) };
		UTexture2D* Texture = MakeTexture(Pair.Value, Folder, TEXT("T_") + DefName + TEXT("_") + Suffix(Pair.Key), Pair.Key,
			Finish.bFlipNormalGreen);
		if (!Texture)
		{
			Outcome.Error = FString::Printf(TEXT("Could not create the %s texture; this import was not saved. Existing assets were not changed."), *Name);
			Instance->ClearFlags(RF_Public | RF_Standalone);
			Instance->MarkAsGarbage();
			return Outcome;
		}
		Created.Add(Texture);
		FSurfaceImportedMap Entry;
		Entry.Type = Pair.Key; Entry.Texture = Texture; Outcome.Maps.Add(Entry);
		if (TextureParams.Contains(Info.Name)) Instance->SetTextureParameterValueEditorOnly(Info, Texture);
		else Outcome.Warnings.Add(FString::Printf(TEXT("Imported optional %s texture, but the chosen master does not sample it."), *Name));
	}
	const FName Width(TEXT("PhysicalWidthCm"));
	if (ScalarParams.Contains(Width))
	{
		Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(Width), Finish.PhysicalWidthCm);
	}
	else if (!bCompact) Outcome.Warnings.Add(TEXT("The chosen master has no PhysicalWidthCm scalar. The requested tile width was not applied."));
	for (const auto& Param : PlacementScalars(Finish))
	{
		Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(Param.Key), Param.Value);
	}
	const FName Kind(TEXT("SurfaceMaterialType"));
	if (ScalarParams.Contains(Kind))
	{
		Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(Kind), static_cast<float>(Finish.MaterialType));
	}
	if (Finish.bPackORM && !bCompact)
	{
		Outcome.Warnings.Add(TEXT("This master uses separate maps. Choose Packed UV to pack occlusion, roughness and metallic."));
	}
	if (USceneThumbnailInfoWithPrimitive* Thumb = NewObject<USceneThumbnailInfoWithPrimitive>(Instance))
	{
		Thumb->PrimitiveType = TPT_Sphere;
		Instance->ThumbnailInfo = Thumb;
	}
	Instance->PostEditChange();
	Instance->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Instance);
	Outcome.Material = Instance;

	if (Finish.bSaveAssets)
	{
		TArray<FString> Failed;
		for (UObject* Texture : Created)
		{
			if (!SaveObject(Texture)) Failed.Add(Texture->GetPathName());
		}
		if (!Failed.IsEmpty())
		{
			Outcome.Error = FString::Printf(TEXT("Some textures could not be saved (%s). The material was not saved. New assets remain available in this editor; existing assets were not changed."),
				*FString::Join(Failed, TEXT(", ")));
			return Outcome;
		}
		if (!SaveObject(Instance))
		{
			Outcome.Error = FString::Printf(TEXT("Textures were saved but the material could not be saved: %s."), *Instance->GetPathName());
			return Outcome;
		}
	}
	Outcome.bSuccess = true;
	return Outcome;
}
