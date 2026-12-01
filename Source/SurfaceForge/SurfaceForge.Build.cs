using System.IO;
using UnrealBuildTool;

public class SurfaceForge : ModuleRules
{
	private bool IsModulePresent(string PluginName, string ModuleName)
	{
		for (DirectoryInfo Dir = new DirectoryInfo(ModuleDirectory); Dir != null; Dir = Dir.Parent)
		{
			string Plugin = Path.Combine(Dir.FullName, PluginName);
			if (File.Exists(Path.Combine(Plugin, PluginName + ".uplugin")))
			{
				return File.Exists(Path.Combine(Plugin, "Source", ModuleName, ModuleName + ".Build.cs"));
			}
		}
		return false;
	}

	public SurfaceForge(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine", "DeveloperSettings", "EditorSubsystem"
		});

		PrivateDependencyModuleNames.AddRange(new string[] {
			"UnrealEd", "AssetTools", "AssetRegistry", "ImageWrapper", "ImageCore",
			"RenderCore", "Json", "JsonUtilities", "Projects", "Slate", "SlateCore",
			"InputCore", "ToolMenus", "WorkspaceMenuStructure", "ContentBrowser", "HTTP", "EditorStyle",
			"DesktopPlatform", "AssetDefinition" // decides colour, category and what double-click opens
		});

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.Add("Advapi32.lib");
		}

		bool bWithForgeKeys = IsModulePresent("AutomationForgeHub", "ForgeKeys");
		if (bWithForgeKeys)
		{
			PrivateIncludePathModuleNames.Add("ForgeKeys");
		}
		PublicDefinitions.Add("WITH_FORGE_KEYS=" + (bWithForgeKeys ? "1" : "0"));
	}
}
