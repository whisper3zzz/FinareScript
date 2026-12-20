#pragma once

#include "Widgets/SFinareAuthoringSurface.h"

#include "AssetRegistry/AssetData.h"
#include "ContentBrowserModule.h"
#include "DesktopPlatformModule.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "Editor.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/GenericCommands.h"
#include "Framework/Commands/UICommandList.h"
#include "Graph/FinareGraphPresentation.h"
#include "Graph/FinareGraphLayoutStore.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "HttpModule.h"
#include "IDesktopPlatform.h"
#include "IContentBrowserSingleton.h"
#include "InputCoreTypes.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Rendering/DrawElements.h"
#include "SourceCodeNavigation.h"
#include "Styling/AppStyle.h"
#include "FinareEditorModule.h"
#include "FinareAsset.h"
#include "FinareAuthoringWorkbench.h"
#include "FinareBlueprint.h"
#include "FinareComponent.h"
#include "FinareEdGraph.h"
#include "FinareEditorDiagnostics.h"
#include "FinareWorldSubsystem.h"
#include "UObject/UObjectIterator.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SWindow.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Views/STreeView.h"
#include "Widgets/Views/SListView.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SFinareDebugPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace UE::Finare::AuthoringSurface::Slate::Private
{
	inline constexpr TCHAR NodePaletteConfigSection[] = TEXT("Finare.AuthoringSurface.NodePalette");
	inline constexpr TCHAR CanvasConfigSection[] = TEXT("Finare.AuthoringSurface.Canvas");
	TSharedRef<STextBlock> MakeInspectorLabel(const FString& Text);
	TSharedRef<SWidget> MakeInspectorValue(const FString& Label, const FString& Value);
	struct FStateAuthoringDialogResult
	{
		FString Name;
		FString TypeName;
		FString TypeKind;
		FString DefaultValue;
		FFinareAuthoringExposure Exposure;
	};

	struct FFunctionAuthoringDialogResult
	{
		FString Name;
		FString ReturnType;
		FString Parameters;
		bool bStatic = false;
	};

	bool ShowStateAuthoringDialog(
		const FFinareAuthoringState* Existing,
		FStateAuthoringDialogResult& OutResult);
	bool ShowFunctionAuthoringDialog(
		const FFinareAuthoringFunction* Existing,
		FFunctionAuthoringDialogResult& OutResult);
	FString SuggestSwitchCaseLabel(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& SwitchStatement);
	bool IsStatementCopyCandidate(const FFinareAuthoringAction& Action);
	FString SuggestCopiedLocalName(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& Source);
	TMap<FString, FString> SuggestCopiedLocalNames(
		const FFinareAuthoringFunction& Function,
		const TArray<FString>& StatementActionIds);
	FString SuggestPromotedLocalName(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringPort& Port);
	FString BuildPreviewSideText(
		const FFinareAuthoringPreviewResult& Preview,
		bool bBefore);
	FString BuildPreviewDiagnosticsText(const FFinareAuthoringPreviewResult& Preview);
	FString BuildSemanticReviewText(const FFinareAuthoringPreviewResult& Preview);
}
