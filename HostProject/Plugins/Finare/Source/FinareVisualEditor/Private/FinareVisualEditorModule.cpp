#include "CoreMinimal.h"

#include "EdGraphUtilities.h"
#include "FinareAsset.h"
#include "FinareEdGraph.h"
#include "FinareEditorModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Graph/SFinareGraphNode.h"
#include "HAL/IConsoleManager.h"
#include "KismetPins/SGraphPinExec.h"
#include "Modules/ModuleInterface.h"
#include "Modules/ModuleManager.h"
#include "SGraphNodeKnot.h"
#include "Styling/AppStyle.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/SFinareAuthoringSurface.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"

#define LOCTEXT_NAMESPACE "FinareVisualEditorModule"

namespace UE::Finare::VisualEditor::Private
{
	const FName AuthoringSurfaceTabName(TEXT("FinareAuthoringSurface"));

	class FFinareGraphPanelNodeFactory final : public FGraphPanelNodeFactory
	{
	public:
		virtual TSharedPtr<SGraphNode> CreateNode(UEdGraphNode* Node) const override
		{
			if (UFinareEdGraphNode* FinareNode = Cast<UFinareEdGraphNode>(Node))
			{
				return SNew(SFinareGraphNode, FinareNode);
			}
			if (UFinareEdGraphRerouteNode* Reroute =
				Cast<UFinareEdGraphRerouteNode>(Node))
			{
				return SNew(SGraphNodeKnot, Reroute);
			}
			return nullptr;
		}
	};

	class FFinareGraphPanelPinFactory final : public FGraphPanelPinFactory
	{
	public:
		virtual TSharedPtr<SGraphPin> CreatePin(UEdGraphPin* Pin) const override
		{
			if (Pin != nullptr && Cast<UFinareEdGraphNode>(Pin->GetOwningNode()) != nullptr &&
				Pin->PinType.PinCategory == TEXT("exec"))
			{
				return SNew(SGraphPinExec, Pin);
			}
			return nullptr;
		}
	};
}

class FFinareVisualEditorModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		GraphNodeFactory =
			MakeShared<UE::Finare::VisualEditor::Private::FFinareGraphPanelNodeFactory>();
		FEdGraphUtilities::RegisterVisualNodeFactory(GraphNodeFactory);
		GraphPinFactory =
			MakeShared<UE::Finare::VisualEditor::Private::FFinareGraphPanelPinFactory>();
		FEdGraphUtilities::RegisterVisualPinFactory(GraphPinFactory);

		FGlobalTabmanager::Get()->RegisterNomadTabSpawner(
			                        UE::Finare::VisualEditor::Private::AuthoringSurfaceTabName,
			                        FOnSpawnTab::CreateRaw(
				                        this,
				                        &FFinareVisualEditorModule::SpawnAuthoringSurfaceTab))
		                        .SetDisplayName(LOCTEXT("AuthoringSurfaceTab", "Finare Authoring"))
		                        .SetTooltipText(LOCTEXT(
			                        "AuthoringSurfaceTooltip",
			                        "Open the native Finare visual authoring workspace."))
		                        .SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory())
		                        .SetMenuType(ETabSpawnerMenuType::Hidden)
		                        .SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("Icons.Code")));

		OpenAuthoringConsoleCommand = IConsoleManager::Get().RegisterConsoleCommand(
			TEXT("Finare.OpenAuthoring"),
			TEXT("Open the Finare Authoring Surface, optionally for an exact Script Asset object path."),
			FConsoleCommandWithArgsDelegate::CreateRaw(
				this,
				&FFinareVisualEditorModule::OpenAuthoringAssetCommand),
			ECVF_Default);

		IFinareEditorModule::Get().RegisterVisualAuthoringHandlers(
			[this](UFinareAsset* ScriptAsset)
			{
				OpenAuthoringSurface(ScriptAsset);
			},
			[this](const FString& SemanticId)
			{
				return OpenAuthoringMember(SemanticId);
			});
	}

	virtual void ShutdownModule() override
	{
		if (FModuleManager::Get().IsModuleLoaded(TEXT("FinareEditor")))
		{
			IFinareEditorModule::Get().UnregisterVisualAuthoringHandlers();
		}
		if (GraphNodeFactory.IsValid())
		{
			FEdGraphUtilities::UnregisterVisualNodeFactory(GraphNodeFactory);
			GraphNodeFactory.Reset();
		}
		if (GraphPinFactory.IsValid())
		{
			FEdGraphUtilities::UnregisterVisualPinFactory(GraphPinFactory);
			GraphPinFactory.Reset();
		}
		if (OpenAuthoringConsoleCommand != nullptr)
		{
			IConsoleManager::Get().UnregisterConsoleObject(OpenAuthoringConsoleCommand);
			OpenAuthoringConsoleCommand = nullptr;
		}
		if (FSlateApplication::IsInitialized())
		{
			FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(
				UE::Finare::VisualEditor::Private::AuthoringSurfaceTabName);
		}
	}

private:
	void OpenAuthoringSurface(UFinareAsset* ScriptAsset)
	{
		PendingAuthoringScriptAsset = ScriptAsset;
		FGlobalTabmanager::Get()->TryInvokeTab(
			UE::Finare::VisualEditor::Private::AuthoringSurfaceTabName);
		if (AuthoringSurfaceWidget.IsValid() && IsValid(ScriptAsset))
		{
			AuthoringSurfaceWidget.Pin()->LoadScriptAsset(ScriptAsset);
			PendingAuthoringScriptAsset.Reset();
		}
	}

	bool OpenAuthoringMember(const FString& SemanticId)
	{
		PendingAuthoringSemanticId = SemanticId;
		FGlobalTabmanager::Get()->TryInvokeTab(
			UE::Finare::VisualEditor::Private::AuthoringSurfaceTabName);
		if (AuthoringSurfaceWidget.IsValid())
		{
			const bool bNavigated =
				AuthoringSurfaceWidget.Pin()->NavigateToSemanticId(SemanticId);
			if (bNavigated)
			{
				PendingAuthoringSemanticId.Reset();
			}
			return bNavigated;
		}
		return false;
	}

	TSharedRef<SDockTab> SpawnAuthoringSurfaceTab(const FSpawnTabArgs& Args)
	{
		TSharedRef<SFinareAuthoringSurface> Surface =
			SNew(SFinareAuthoringSurface);
		AuthoringSurfaceWidget = Surface;
		if (PendingAuthoringScriptAsset.IsValid())
		{
			Surface->LoadScriptAsset(PendingAuthoringScriptAsset.Get());
			PendingAuthoringScriptAsset.Reset();
		}
		if (!PendingAuthoringSemanticId.IsEmpty() &&
			Surface->NavigateToSemanticId(PendingAuthoringSemanticId))
		{
			PendingAuthoringSemanticId.Reset();
		}
		return SNew(SDockTab)
			.TabRole(ETabRole::NomadTab)
			[
				Surface
			];
	}

	void OpenAuthoringAssetCommand(const TArray<FString>& Args)
	{
		if (Args.IsEmpty())
		{
			OpenAuthoringSurface(nullptr);
			return;
		}
		UFinareAsset* Asset = Args.Num() == 1
			                      ? LoadObject<UFinareAsset>(nullptr, *Args[0])
			                      : nullptr;
		if (!Asset)
		{
			UE_LOG(LogTemp, Warning, TEXT("Finare.OpenAuthoring expects one valid Script Asset object path."));
			return;
		}
		OpenAuthoringSurface(Asset);
	}

	TSharedPtr<FGraphPanelNodeFactory> GraphNodeFactory;
	TSharedPtr<FGraphPanelPinFactory> GraphPinFactory;
	IConsoleObject* OpenAuthoringConsoleCommand = nullptr;
	TWeakPtr<SFinareAuthoringSurface> AuthoringSurfaceWidget;
	TWeakObjectPtr<UFinareAsset> PendingAuthoringScriptAsset;
	FString PendingAuthoringSemanticId;
};

IMPLEMENT_MODULE(FFinareVisualEditorModule, FinareVisualEditor)

#undef LOCTEXT_NAMESPACE
