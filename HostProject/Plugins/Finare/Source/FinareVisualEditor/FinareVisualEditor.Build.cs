using UnrealBuildTool;

public class FinareVisualEditor : ModuleRules
{
    public FinareVisualEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "GraphEditor",
            "Slate",
            "SlateCore",
            "FinareRuntime",
            "FinareEditor"
        });
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "ApplicationCore",
            "AssetRegistry",
            "BlueprintGraph",
            "ContentBrowser",
            "DesktopPlatform",
            "EditorFramework",
            "HTTP",
            "InputCore",
            "Json",
            "Projects",
            "ToolMenus",
            "UnrealEd",
            "WorkspaceMenuStructure"
        });
        AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL");
    }
}
