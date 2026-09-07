#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class ISurfaceProvider;

SURFACEFORGE_API DECLARE_LOG_CATEGORY_EXTERN(LogSurfaceForge, Log, All);

class SURFACEFORGE_API FSurfaceForgeModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	static FSurfaceForgeModule* GetPtr();
	static FSurfaceForgeModule* GetPtrIfLoaded();
	void RegisterProvider(TSharedRef<ISurfaceProvider> Provider);
	void UnregisterProvider(FName ProviderId);
	TSharedPtr<ISurfaceProvider> FindProvider(FName ProviderId) const;
	TArray<FName> GetProviderIds() const;

	DECLARE_MULTICAST_DELEGATE(FOnProvidersChanged);
	FOnProvidersChanged OnProvidersChanged;

private:
	TMap<FName, TSharedPtr<ISurfaceProvider>> Providers;
	FDelegateHandle ToolMenusHandle;
};
