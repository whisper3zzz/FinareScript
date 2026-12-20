#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

FReply SFinareAuthoringSurface::HandleCreateScriptAsset()
{
	const FString TargetSourcePath = !WorkbenchSourcePath.IsEmpty()
		                                 ? WorkbenchSourcePath
		                                 : (!Document.Assets.IsEmpty() ? Document.Assets[0].Span.FilePath : FString());
	if (bPatchRequestPending || TargetSourcePath.IsEmpty())
	{
		return FReply::Handled();
	}
	FString SuggestedNamespace;
	if (!Document.Assets.IsEmpty())
	{
		FString ExistingType;
		Document.Assets[0].QualifiedName.Split(
			TEXT("."),
			&SuggestedNamespace,
			&ExistingType,
			ESearchCase::CaseSensitive,
			ESearchDir::FromEnd);
	}
	TSharedPtr<SEditableTextBox> NamespaceEditor;
	TSharedPtr<SEditableTextBox> TypeEditor;
	TSharedPtr<SEditableTextBox> AssetPathEditor;
	TSharedPtr<SCheckBox> LifecycleCheck;
	bool bAccepted = false;
	const TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(LOCTEXT("CreateScriptAssetTitle", "Create Finare Asset"))
		.ClientSize(FVector2D(560.0f, 330.0f))
		.SupportsMaximize(false)
		.SupportsMinimize(false);
	Window->SetContent(
		SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
		.Padding(14.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(FString::Printf(
					TEXT("C# source: %s"),
					*TargetSourcePath)))
				.AutoWrapText(true)
				.ColorAndOpacity(FLinearColor(0.60f, 0.64f, 0.70f))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 10.0f, 0.0f, 2.0f)
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorLabel(
					TEXT("NAMESPACE"))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SAssignNew(NamespaceEditor, SEditableTextBox)
				.Text(FText::FromString(SuggestedNamespace))
				.HintText(LOCTEXT("ScriptAssetNamespaceHint", "Game.Scripts"))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 2.0f)
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorLabel(
					TEXT("C# TYPE"))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SAssignNew(TypeEditor, SEditableTextBox)
				.Text(LOCTEXT("DefaultScriptAssetType", "NewActorScript"))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 2.0f)
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorLabel(
					TEXT("ASSET PATH"))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SAssignNew(AssetPathEditor, SEditableTextBox)
				.Text(LOCTEXT("DefaultScriptAssetPath", "Gameplay/NewActorScript"))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 10.0f, 0.0f, 0.0f)
			[
				SAssignNew(LifecycleCheck, SCheckBox)
				.IsChecked(ECheckBoxState::Checked)
				[
					SNew(STextBlock)
					.Text(LOCTEXT(
						"CreateActorLifecycle",
						"Actor behavior · create BeginPlay, Tick, and EndPlay graphs"))
				]
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(0.0f, 14.0f, 0.0f, 0.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.Text(LOCTEXT("CancelCreateScriptAsset", "Cancel"))
					.OnClicked_Lambda([Window]()
					{
						Window->RequestDestroyWindow();
						return FReply::Handled();
					})
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(8.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("PreviewCreateScriptAsset", "Preview Create"))
					.OnClicked_Lambda([Window, &bAccepted]()
					{
						bAccepted = true;
						Window->RequestDestroyWindow();
						return FReply::Handled();
					})
				]
			]
		]);
	FSlateApplication::Get().AddModalWindow(Window, FSlateApplication::Get().GetActiveTopLevelWindow());
	if (!bAccepted)
	{
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	const FString TypeName = TypeEditor->GetText().ToString().TrimStartAndEnd();
	if (!FFinareAuthoringSurfaceReader::BuildScriptAssetCreationPatch(
		Document,
		TargetSourcePath,
		NamespaceEditor->GetText().ToString().TrimStartAndEnd(),
		TypeName,
		AssetPathEditor->GetText().ToString().TrimStartAndEnd(),
		LifecycleCheck->IsChecked(),
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Creating Script Asset %s"), *TypeName));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleUpdateScriptAssetPath(
	FString AssetId,
	TSharedPtr<SEditableTextBox> PathEditor)
{
	const FFinareAuthoringAsset* Asset = FindAsset(AssetId);
	if (Asset == nullptr || !PathEditor.IsValid())
	{
		SetStatus(TEXT("The selected Script Asset is no longer available."), true);
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildScriptAssetPathUpdatePatch(
		Document,
		*Asset,
		PathEditor->GetText().ToString().TrimStartAndEnd(),
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Changing Script Asset path %s"), *Asset->AssetPath));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleUpdateScriptClassBase(
	FString AssetId,
	FFinareClassBindingDeclaration ExpectedClassBinding,
	TSharedPtr<SEditableTextBox> BaseClassEditor)
{
	const FFinareAuthoringAsset* Asset = FindAsset(AssetId);
	if (Asset == nullptr || !BaseClassEditor.IsValid())
	{
		SetStatus(TEXT("The selected Script Class is no longer available."), true);
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildScriptClassBasePatch(
		Document,
		*Asset,
		ExpectedClassBinding,
		BaseClassEditor->GetText().ToString().TrimStartAndEnd(),
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Changing native base class for %s"), *Asset->QualifiedName));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRemoveScriptAsset(FString AssetId)
{
	const FFinareAuthoringAsset* Asset = FindAsset(AssetId);
	if (Asset == nullptr)
	{
		SetStatus(TEXT("The selected Script Asset is no longer available."), true);
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildScriptAssetRemovalPatch(
		Document,
		*Asset,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Removing Script Asset %s"), *Asset->AssetPath));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleAddState(FString AssetId)
{
	const FFinareAuthoringAsset* Asset = FindAsset(AssetId);
	UE::Finare::AuthoringSurface::Slate::Private::FStateAuthoringDialogResult Result;
	if (Asset == nullptr ||
		!UE::Finare::AuthoringSurface::Slate::Private::ShowStateAuthoringDialog(
			nullptr,
			Result))
	{
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildStateAdditionPatch(
		Document,
		*Asset,
		Result.Name,
		Result.TypeName,
		Result.TypeKind,
		Result.DefaultValue,
		Result.Exposure,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Adding state %s"), *Result.Name));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleEditState(FString StateId)
{
	const FFinareAuthoringState* State = FindState(StateId);
	UE::Finare::AuthoringSurface::Slate::Private::FStateAuthoringDialogResult Result;
	if (State == nullptr ||
		!UE::Finare::AuthoringSurface::Slate::Private::ShowStateAuthoringDialog(
			State,
			Result))
	{
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildStateUpdatePatch(
		Document,
		*State,
		Result.Name,
		Result.TypeName,
		Result.TypeKind,
		Result.DefaultValue,
		Result.Exposure,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Editing state %s"), *State->Name));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRemoveState(FString StateId)
{
	const FFinareAuthoringState* State = FindState(StateId);
	if (State == nullptr)
	{
		SetStatus(TEXT("The selected state is no longer available."), true);
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildStateRemovalPatch(
		Document,
		*State,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Removing state %s"), *State->Name));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleAddFunction(FString AssetId)
{
	const FFinareAuthoringAsset* Asset = FindAsset(AssetId);
	UE::Finare::AuthoringSurface::Slate::Private::FFunctionAuthoringDialogResult Result;
	if (Asset == nullptr ||
		!UE::Finare::AuthoringSurface::Slate::Private::ShowFunctionAuthoringDialog(
			nullptr,
			Result))
	{
		return FReply::Handled();
	}
	TArray<FFinareAuthoringParameter> Parameters;
	FString Error;
	if (!ParseFunctionParameters(Result.Parameters, Parameters, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	FString Patch;
	if (!FFinareAuthoringSurfaceReader::BuildFunctionAdditionPatch(
		Document,
		*Asset,
		Result.Name,
		Result.ReturnType,
		Result.bStatic,
		Parameters,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Adding function %s"), *Result.Name));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleEditFunction(FString FunctionId)
{
	const FFinareAuthoringFunction* Function = FindFunction(FunctionId);
	UE::Finare::AuthoringSurface::Slate::Private::FFunctionAuthoringDialogResult Result;
	if (Function == nullptr || IsEventFunction(*Function) || IsLifecycleFunction(*Function) ||
		!UE::Finare::AuthoringSurface::Slate::Private::ShowFunctionAuthoringDialog(
			Function,
			Result))
	{
		return FReply::Handled();
	}
	TArray<FFinareAuthoringParameter> Parameters;
	FString Error;
	if (!ParseFunctionParameters(Result.Parameters, Parameters, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	FString Patch;
	if (!FFinareAuthoringSurfaceReader::BuildFunctionUpdatePatch(
		Document,
		*Function,
		Result.Name,
		Result.ReturnType,
		Result.bStatic,
		Parameters,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Editing function %s"), *Function->Name));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRemoveFunction(FString FunctionId)
{
	const FFinareAuthoringFunction* Function = FindFunction(FunctionId);
	if (Function == nullptr)
	{
		SetStatus(TEXT("The selected function is no longer available."), true);
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildFunctionRemovalPatch(
		Document,
		*Function,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(
			TEXT("Removing %s %s"),
			IsEventFunction(*Function) ? TEXT("Event Entry") : TEXT("function"),
			*Function->Name));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleAddLifecycleHook(
	FString AssetId,
	FString Hook)
{
	const FFinareAuthoringAsset* Asset = FindAsset(AssetId);
	if (Asset == nullptr)
	{
		return FReply::Handled();
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildLifecycleHookAdditionPatch(
		Document,
		*Asset,
		Hook,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitDeclarationPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Adding %s lifecycle hook"), *Hook));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleUndoAuthoringTransaction()
{
	SubmitAuthoringTransaction(
		TEXT("{}"),
		FFinareAuthoringWorkbench::BuildUndoUrl(
			ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
		TEXT("Undoing authoring transaction"));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRedoAuthoringTransaction()
{
	SubmitAuthoringTransaction(
		TEXT("{}"),
		FFinareAuthoringWorkbench::BuildRedoUrl(
			ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
		TEXT("Redoing authoring transaction"));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleBeginAuthoringGroup()
{
	const FString Description = AuthoringGroupLabelTextBox.IsValid()
		                            ? AuthoringGroupLabelTextBox->GetText().ToString().TrimStartAndEnd()
		                            : FString();
	if (Description.IsEmpty())
	{
		SetStatus(TEXT("Enter a non-empty grouped transaction label."), true);
		return FReply::Handled();
	}
	const FString GroupId = FString::Printf(
		TEXT("group-%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits));
	SubmitAuthoringTransaction(
		TEXT("{}"),
		FFinareAuthoringWorkbench::BuildGroupBeginUrl(
			ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
		Description,
		GroupId,
		FString(),
		false);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleCommitAuthoringGroup()
{
	if (ActiveAuthoringGroupId.IsEmpty())
	{
		SetStatus(TEXT("There is no active grouped authoring transaction to commit."), true);
		return FReply::Handled();
	}
	SubmitAuthoringTransaction(
		TEXT("{}"),
		FFinareAuthoringWorkbench::BuildGroupCommitUrl(
			ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
		ActiveAuthoringGroupDescription,
		ActiveAuthoringGroupId,
		ActiveAuthoringGroupId,
		true);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleCancelAuthoringGroup()
{
	if (ActiveAuthoringGroupId.IsEmpty())
	{
		SetStatus(TEXT("There is no active grouped authoring transaction to cancel."), true);
		return FReply::Handled();
	}
	SubmitAuthoringTransaction(
		TEXT("{}"),
		FFinareAuthoringWorkbench::BuildGroupCancelUrl(
			ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
		ActiveAuthoringGroupDescription,
		ActiveAuthoringGroupId,
		ActiveAuthoringGroupId,
		false);
	return FReply::Handled();
}


#undef LOCTEXT_NAMESPACE
