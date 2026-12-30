using UnrealBuildTool;

public class FinareTests : ModuleRules
{
    public FinareTests(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "ApplicationCore",
            "AssetDefinition",
            "AssetRegistry",
            "AssetTools",
            "BlueprintGraph",
            "DesktopPlatform",
            "EditorFramework",
            "EngineAssetDefinitions",
            "EnhancedInput",
            "GraphEditor",
            "HTTP",
            "InputCore",
            "Json",
            "Kismet",
            "KismetCompiler",
            "Projects",
            "Slate",
            "SlateCore",
            "ToolMenus",
            "TypedElementFramework",
            "UMG",
            "UnrealEd",
            "FinareRuntime",
            "FinareEditor",
            "FinareVisualEditor"
        });
    }
}
