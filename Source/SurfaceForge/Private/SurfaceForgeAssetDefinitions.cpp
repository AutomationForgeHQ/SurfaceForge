#include "SurfaceForgeAssetDefinitions.h"

#include "SSurfaceForgePanel.h"
#include "SurfaceDefinition.h"

#define LOCTEXT_NAMESPACE "SurfaceForge"

namespace
{
	/** One category for the whole family, with a submenu per set, so the types sit together. */
	const TArray<FAssetCategoryPath>& ForgeCategories()
	{
		static const TArray<FAssetCategoryPath> Categories
		{
			FAssetCategoryPath(
				FAssetCategoryPath(LOCTEXT("AutomationForge", "Automation Forge")),
				LOCTEXT("SurfaceForge", "SurfaceForge"))
		};
		return Categories;
	}
}

FText USurfaceDefinitionAssetDefinition::GetAssetDisplayName() const
{
	return LOCTEXT("SurfaceDefinition", "Surface Definition");
}

FText USurfaceDefinitionAssetDefinition::GetAssetDescription(const FAssetData&) const
{
	return LOCTEXT("SurfaceDefinitionDesc",
		"A surface to generate: what it should be, how to make it, every candidate that came back, and "
		"the material the chosen one became.");
}

FLinearColor USurfaceDefinitionAssetDefinition::GetAssetColor() const
{
	// Teal, to sit apart from MeshForge's warm orange and MotionForge's blue in a mixed folder.
	return FLinearColor(0.22f, 0.68f, 0.62f);
}

TSoftClassPtr<UObject> USurfaceDefinitionAssetDefinition::GetAssetClass() const
{
	return USurfaceDefinition::StaticClass();
}

TConstArrayView<FAssetCategoryPath> USurfaceDefinitionAssetDefinition::GetAssetCategories() const
{
	return ForgeCategories();
}

EAssetCommandResult USurfaceDefinitionAssetDefinition::OpenAssets(const FAssetOpenArgs& OpenArgs) const
{
	// The panel, not a details view: this asset is the panel's subject, and everything worth doing to
	// it - generate, compare, choose, graduate - is there rather than in its fields.
	for (USurfaceDefinition* Definition : OpenArgs.LoadObjects<USurfaceDefinition>())
	{
		SSurfaceForgePanel::OpenFor(Definition);
	}

	return EAssetCommandResult::Handled;
}

#undef LOCTEXT_NAMESPACE
