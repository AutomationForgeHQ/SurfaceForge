#include "SurfaceForge.h"

#include "ISurfaceProvider.h"
#include "SurfaceCredentialStore.h"
#include "SurfaceForgeSettings.h"
#include "SSurfaceForgePanel.h"

#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "Styling/AppStyle.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"

namespace SurfaceForgeTab
{
	static FName TabName() { return SSurfaceForgePanel::TabName; }
}

#if WITH_FORGE_KEYS
#include "ForgeKeyRegistry.h"
#endif

DEFINE_LOG_CATEGORY(LogSurfaceForge);

FSurfaceForgeModule* FSurfaceForgeModule::GetPtr()
{
	return FModuleManager::Get().LoadModulePtr<FSurfaceForgeModule>(TEXT("SurfaceForge"));
}

FSurfaceForgeModule* FSurfaceForgeModule::GetPtrIfLoaded()
{
	return FModuleManager::GetModulePtr<FSurfaceForgeModule>(TEXT("SurfaceForge"));
}

void FSurfaceForgeModule::RegisterProvider(TSharedRef<ISurfaceProvider> Provider)
{
	const FName Id = Provider->GetProviderId();
	Providers.Add(Id, Provider);
	UE_LOG(LogSurfaceForge, Log, TEXT("Provider '%s' registered."), *Id.ToString());

#if WITH_FORGE_KEYS
	if (IForgeKeysModule* Keys = IForgeKeysModule::GetOrLoad())
	{
		const FString Service = Provider->GetCredentialServiceName();
		if (!Service.IsEmpty())
		{
			FForgeKeyProvider Key;
			Key.Id = FName(*FString::Printf(TEXT("SurfaceForge.%s"), *Id.ToString()));
			Key.DisplayName = FText::FromString(Provider->GetDisplayName());
			Key.Owner = Provider->GetOwningPluginName();
			Key.Purpose = Provider->GetCredentialPurpose();
			Key.bOptional = Provider->IsCredentialOptional();
			Key.HelpUrl = Provider->GetCredentialHelpUrl();
			Key.VaultEntryName = FString::Printf(TEXT("SurfaceForge/%s"), *Service);
			Key.EnvironmentVariableName = FSurfaceCredentialStore::GetEnvironmentVariableName(Service);
			Key.IsSet = [Service]() { return FSurfaceCredentialStore::Has(Service); };
			Key.Describe = [Service]() { return FSurfaceCredentialStore::DescribeSource(Service); };
			Key.Store = [Service](const FString& Secret) { return FSurfaceCredentialStore::Set(Service, Secret); };
			Key.Clear = [Service]() { return FSurfaceCredentialStore::Remove(Service); };
			TWeakPtr<ISurfaceProvider> Weak = Provider.ToSharedPtr();
			Key.Test = [Weak](FForgeKeyTestResult Done)
			{
				if (TSharedPtr<ISurfaceProvider> Pinned = Weak.Pin())
				{
					Pinned->TestConnection([Done](bool bOk, const FString& Message) { Done(bOk, FText::FromString(Message)); });
				}
				else Done(false, NSLOCTEXT("SurfaceForge", "ProviderGone", "That provider is no longer loaded."));
			};
			Keys->Registry().Register(MoveTemp(Key));
		}
	}
#endif

	OnProvidersChanged.Broadcast();
}

void FSurfaceForgeModule::UnregisterProvider(FName ProviderId)
{
	if (Providers.Remove(ProviderId) > 0)
	{
#if WITH_FORGE_KEYS
		if (IForgeKeysModule* Keys = IForgeKeysModule::GetIfLoaded())
		{
			Keys->Registry().Unregister(FName(*FString::Printf(TEXT("SurfaceForge.%s"), *ProviderId.ToString())));
		}
#endif
		OnProvidersChanged.Broadcast();
	}
}

TSharedPtr<ISurfaceProvider> FSurfaceForgeModule::FindProvider(FName ProviderId) const
{
	const TSharedPtr<ISurfaceProvider>* Found = Providers.Find(ProviderId);
	return Found ? *Found : nullptr;
}

TArray<FName> FSurfaceForgeModule::GetProviderIds() const
{
	TArray<FName> Result;
	Providers.GetKeys(Result);
	Result.Sort(FNameLexicalLess());
	return Result;
}

void FSurfaceForgeModule::StartupModule()
{
	FGlobalTabmanager::Get()
		->RegisterNomadTabSpawner(SurfaceForgeTab::TabName(),
			FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&)
			{
				return SNew(SDockTab).TabRole(ETabRole::NomadTab)[ SNew(SSurfaceForgePanel) ];
			}))
		.SetDisplayName(NSLOCTEXT("SurfaceForge", "TabTitle", "SurfaceForge"))
		.SetTooltipText(NSLOCTEXT("SurfaceForge", "TabTip",
			"Describe a surface or point at a photo, generate a few, keep the one you like - and get a "
			"material rather than a folder of textures."))
		.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.MaterialInstanceConstant"))
		// Hidden from the auto-populated Tools list: the family's own "Automation Forge" section below
		// is the one entry, not a second one alphabetised among the engine's tools.
		.SetMenuType(ETabSpawnerMenuType::Hidden)
		.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory());

	ToolMenusHandle = UToolMenus::RegisterStartupCallback(
		FSimpleMulticastDelegate::FDelegate::CreateLambda([]()
		{
			UToolMenu* Tools = UToolMenus::Get()->ExtendMenu("LevelEditor.MainMenu.Tools");
			FToolMenuSection& Section = Tools->FindOrAddSection("AutomationForge",
				NSLOCTEXT("SurfaceForge", "ToolsSection", "Automation Forge"));

			Section.AddMenuEntry(
				"SurfaceForge",
				NSLOCTEXT("SurfaceForge", "MenuLabel", "SurfaceForge"),
				NSLOCTEXT("SurfaceForge", "MenuTip",
					"Generate tiling PBR materials from a description or a photograph."),
				FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.MaterialInstanceConstant"),
				FUIAction(FExecuteAction::CreateLambda([]()
				{
					FGlobalTabmanager::Get()->TryInvokeTab(SurfaceForgeTab::TabName());
				})));
		}));
}

void FSurfaceForgeModule::ShutdownModule()
{
	if (UToolMenus::TryGet()) { UToolMenus::UnRegisterStartupCallback(ToolMenusHandle); }
	if (FSlateApplication::IsInitialized())
	{
		FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(SurfaceForgeTab::TabName());
	}
	Providers.Empty();
}

IMPLEMENT_MODULE(FSurfaceForgeModule, SurfaceForge)
