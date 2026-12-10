#include "FinareEditorPaths.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"

FString FFinareEditorPaths::ResolveConfiguredPath(const FString& ConfiguredPath)
{
	FString Result = ConfiguredPath;
	FString ProjectDir = FPaths::GetPath(FPaths::GetProjectFilePath());
	if (ProjectDir.IsEmpty())
	{
		ProjectDir = FPaths::ProjectDir();
	}
	ProjectDir = FPaths::ConvertRelativePathToFull(ProjectDir);
	FPaths::NormalizeDirectoryName(ProjectDir);
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("Finare"));
	if (Plugin.IsValid())
	{
		Result.ReplaceInline(TEXT("{PluginDir}"), *Plugin->GetBaseDir(), ESearchCase::IgnoreCase);
	}
	Result.ReplaceInline(TEXT("{ProjectDir}"), *ProjectDir, ESearchCase::IgnoreCase);
	if (FPaths::IsRelative(Result))
	{
		Result = FPaths::Combine(ProjectDir, Result);
	}
	Result = FPaths::ConvertRelativePathToFull(Result);
	FPaths::NormalizeFilename(Result);
	return Result;
}
