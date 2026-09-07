#pragma once

#include "CoreMinimal.h"
#include "Factories/Factory.h"
#include "SurfaceDefinitionFactory.generated.h"

/** Adds Surface Definition to the Content Browser's Create menu. */
UCLASS()
class SURFACEFORGE_API USurfaceDefinitionFactory : public UFactory
{
	GENERATED_BODY()

public:
	USurfaceDefinitionFactory();
	virtual UObject* FactoryCreateNew(UClass* Class, UObject* InParent, FName Name, EObjectFlags Flags,
		UObject* Context, FFeedbackContext* Warn) override;
	virtual bool ShouldShowInNewMenu() const override { return true; }
};
