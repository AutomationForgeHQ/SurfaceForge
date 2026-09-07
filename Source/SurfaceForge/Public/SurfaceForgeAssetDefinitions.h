#pragma once

#include "CoreMinimal.h"
#include "AssetDefinitionDefault.h"

#include "SurfaceForgeAssetDefinitions.generated.h"

/**
 * Where a Surface Definition lives in the Content Browser, what it looks like, and what opens it.
 *
 * Without this it is a Data Asset: a grey pie-chart icon in Miscellaneous, named after its class, that
 * somebody has to already know exists in order to find. The family's rule is that nothing generated is
 * left as plain data - if a plugin makes a type, that type gets a home in the Automation Forge menu, a
 * colour of its own, and something that opens when it is double-clicked.
 *
 * The last of those matters most here. A surface definition is not a page of fields to read; it is the
 * thing SurfaceForge's panel works on. So opening one opens the panel, pointed at that surface, rather
 * than a details view of the asset's internals.
 */
UCLASS()
class USurfaceDefinitionAssetDefinition : public UAssetDefinitionDefault
{
	GENERATED_BODY()

public:

	virtual FText GetAssetDisplayName() const override;
	virtual FText GetAssetDescription(const FAssetData& AssetData) const override;
	virtual FLinearColor GetAssetColor() const override;
	virtual TSoftClassPtr<UObject> GetAssetClass() const override;
	virtual TConstArrayView<FAssetCategoryPath> GetAssetCategories() const override;
	virtual EAssetCommandResult OpenAssets(const FAssetOpenArgs& OpenArgs) const override;
};
