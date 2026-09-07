#include "SurfaceForgeTypes.h"

FString SurfaceMapTypeToSlug(ESurfaceMapType Type)
{
	switch (Type)
	{
	case ESurfaceMapType::BaseColor: return TEXT("basecolor");
	case ESurfaceMapType::Normal: return TEXT("normal");
	case ESurfaceMapType::Roughness: return TEXT("roughness");
	case ESurfaceMapType::Metallic: return TEXT("metallic");
	case ESurfaceMapType::Height: return TEXT("height");
	case ESurfaceMapType::AmbientOcclusion: return TEXT("ao");
	case ESurfaceMapType::Opacity: return TEXT("opacity");
	case ESurfaceMapType::Emissive: return TEXT("emissive");
	case ESurfaceMapType::Specular: return TEXT("specular");
	case ESurfaceMapType::ORM: return TEXT("orm");
	default: return TEXT("unknown");
	}
}

bool SurfaceMapTypeFromSlug(const FString& Slug, ESurfaceMapType& OutType)
{
	const FString Value = Slug.ToLower();
	if (Value == TEXT("basecolor") || Value == TEXT("albedo") || Value == TEXT("diffuse")) OutType = ESurfaceMapType::BaseColor;
	else if (Value == TEXT("normal")) OutType = ESurfaceMapType::Normal;
	else if (Value == TEXT("roughness")) OutType = ESurfaceMapType::Roughness;
	else if (Value == TEXT("metallic") || Value == TEXT("metalness")) OutType = ESurfaceMapType::Metallic;
	else if (Value == TEXT("height") || Value == TEXT("displacement")) OutType = ESurfaceMapType::Height;
	else if (Value == TEXT("ao") || Value == TEXT("ambientocclusion")) OutType = ESurfaceMapType::AmbientOcclusion;
	else if (Value == TEXT("opacity") || Value == TEXT("alpha")) OutType = ESurfaceMapType::Opacity;
	else if (Value == TEXT("emissive")) OutType = ESurfaceMapType::Emissive;
	else if (Value == TEXT("specular")) OutType = ESurfaceMapType::Specular;
	else if (Value == TEXT("orm")) OutType = ESurfaceMapType::ORM;
	else return false;
	return true;
}
