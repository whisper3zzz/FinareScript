#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

namespace UE::Finare::AuthoringSurface::Slate::Private
{
	TSharedRef<STextBlock> MakeInspectorLabel(const FString& Text)
	{
		return SNew(STextBlock)
			.Text(FText::FromString(Text))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
			.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f));
	}

	TSharedRef<SWidget> MakeInspectorValue(const FString& Label, const FString& Value)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				MakeInspectorLabel(Label)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 2.0f, 0.0f, 10.0f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(Value))
				.AutoWrapText(true)
			];
	}

	bool ShowStateAuthoringDialog(
		const FFinareAuthoringState* Existing,
		FStateAuthoringDialogResult& OutResult)
	{
		TSharedPtr<SEditableTextBox> NameEditor;
		TSharedPtr<SEditableTextBox> TypeEditor;
		TSharedPtr<SEditableTextBox> KindEditor;
		TSharedPtr<SEditableTextBox> DefaultEditor;
		TSharedPtr<SEditableTextBox> CategoryEditor;
		TSharedPtr<SCheckBox> InstanceEditableCheck;
		TSharedPtr<SCheckBox> SaveGameCheck;
		TSharedPtr<SCheckBox> ReplicatedCheck;
		bool bAccepted = false;
		const TSharedRef<SWindow> Window = SNew(SWindow)
			.Title(Existing == nullptr
				       ? LOCTEXT("AddStateDialog", "Add Script State")
				       : LOCTEXT("EditStateDialog", "Edit Script State"))
			.ClientSize(FVector2D(560.0f, 480.0f))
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
					MakeInspectorLabel(TEXT("NAME"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
				[
					SAssignNew(NameEditor, SEditableTextBox)
					.Text(FText::FromString(Existing != nullptr ? Existing->Name : TEXT("NewState")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeInspectorLabel(TEXT("C# TYPE  ·  bool / int / float / string / enum type"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
				[
					SAssignNew(TypeEditor, SEditableTextBox)
					.Text(FText::FromString(
						Existing != nullptr ? Existing->TypeDisplayName : TEXT("int")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeInspectorLabel(TEXT("TYPE KIND  ·  boolean / integer / floatingPoint / string / enum"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
				[
					SAssignNew(KindEditor, SEditableTextBox)
					.Text(FText::FromString(
						Existing != nullptr ? Existing->TypeKind : TEXT("integer")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeInspectorLabel(TEXT(
						"DEFAULT  ·  strict JSON value; quote strings and use numeric strings for typed enums"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
				[
					SAssignNew(DefaultEditor, SEditableTextBox)
					.Text(FText::FromString(
						Existing != nullptr ? Existing->DefaultValue : TEXT("0")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeInspectorLabel(TEXT("CATEGORY"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 10.0f)
				[
					SAssignNew(CategoryEditor, SEditableTextBox)
					.Text(FText::FromString(
						Existing != nullptr ? Existing->Exposure.Category : TEXT("Gameplay")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SAssignNew(InstanceEditableCheck, SCheckBox)
						.IsChecked(Existing != nullptr && Existing->Exposure.bInstanceEditable
							           ? ECheckBoxState::Checked
							           : ECheckBoxState::Unchecked)
						[
							SNew(STextBlock).Text(LOCTEXT("StateInstanceEditable", "Instance Editable"))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(14.0f, 0.0f)
					[
						SAssignNew(SaveGameCheck, SCheckBox)
						.IsChecked(Existing != nullptr && Existing->Exposure.bSaveGame
							           ? ECheckBoxState::Checked
							           : ECheckBoxState::Unchecked)
						[
							SNew(STextBlock).Text(LOCTEXT("StateSaveGame", "Save Game"))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SAssignNew(ReplicatedCheck, SCheckBox)
						.IsChecked(Existing != nullptr && Existing->Exposure.bReplicated
							           ? ECheckBoxState::Checked
							           : ECheckBoxState::Unchecked)
						[
							SNew(STextBlock).Text(LOCTEXT("StateReplicated", "Replicated"))
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(0.0f, 16.0f, 0.0f, 0.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.Text(LOCTEXT("CancelStateDialog", "Cancel"))
						.OnClicked_Lambda([Window]()
						{
							Window->RequestDestroyWindow();
							return FReply::Handled();
						})
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(8.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("PreviewStateDialog", "Preview"))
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
			return false;
		}
		OutResult.Name = NameEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.TypeName = TypeEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.TypeKind = KindEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.DefaultValue = DefaultEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.Exposure.bInstanceEditable = InstanceEditableCheck->IsChecked();
		OutResult.Exposure.bSaveGame = SaveGameCheck->IsChecked();
		OutResult.Exposure.bReplicated = ReplicatedCheck->IsChecked();
		OutResult.Exposure.Category = CategoryEditor->GetText().ToString().TrimStartAndEnd();
		return true;
	}

	bool ShowFunctionAuthoringDialog(
		const FFinareAuthoringFunction* Existing,
		FFunctionAuthoringDialogResult& OutResult)
	{
		TSharedPtr<SEditableTextBox> NameEditor;
		TSharedPtr<SEditableTextBox> ReturnEditor;
		TSharedPtr<SEditableTextBox> ParametersEditor;
		TSharedPtr<SCheckBox> StaticCheck;
		FString ExistingParameters;
		if (Existing != nullptr)
		{
			ExistingParameters = FString::JoinBy(
				Existing->Parameters,
				TEXT(", "),
				[](const FFinareAuthoringParameter& Parameter)
				{
					return Parameter.Name + TEXT(":") + Parameter.TypeMetadataName;
				});
		}
		bool bAccepted = false;
		const TSharedRef<SWindow> Window = SNew(SWindow)
			.Title(Existing == nullptr
				       ? LOCTEXT("AddFunctionDialog", "Add Visual Function")
				       : LOCTEXT("EditFunctionDialog", "Edit Visual Function"))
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
					MakeInspectorLabel(TEXT("NAME"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
				[
					SAssignNew(NameEditor, SEditableTextBox)
					.Text(FText::FromString(Existing != nullptr ? Existing->Name : TEXT("NewFunction")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeInspectorLabel(
						TEXT("RETURN TYPE  ·  void / bool / integer / float / double / decimal / string"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
				[
					SAssignNew(ReturnEditor, SEditableTextBox)
					.Text(FText::FromString(
						Existing != nullptr ? Existing->ReturnTypeMetadataName : TEXT("void")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeInspectorLabel(TEXT("PARAMETERS  ·  name:type, name:type  ·  count stays fixed when editing"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 10.0f)
				[
					SAssignNew(ParametersEditor, SEditableTextBox)
					.Text(FText::FromString(ExistingParameters))
					.HintText(LOCTEXT("FunctionParametersHint", "amount:int, deltaSeconds:float"))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(StaticCheck, SCheckBox)
					.IsChecked(Existing != nullptr && Existing->bStatic
						           ? ECheckBoxState::Checked
						           : ECheckBoxState::Unchecked)
					[
						SNew(STextBlock).Text(LOCTEXT("StaticVisualFunction", "Static function"))
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(0.0f, 16.0f, 0.0f, 0.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.Text(LOCTEXT("CancelFunctionDialog", "Cancel"))
						.OnClicked_Lambda([Window]()
						{
							Window->RequestDestroyWindow();
							return FReply::Handled();
						})
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(8.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("PreviewFunctionDialog", "Preview"))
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
			return false;
		}
		OutResult.Name = NameEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.ReturnType = ReturnEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.Parameters = ParametersEditor->GetText().ToString().TrimStartAndEnd();
		OutResult.bStatic = StaticCheck->IsChecked();
		return true;
	}

	FString SuggestSwitchCaseLabel(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& SwitchStatement)
	{
		TSet<int32> UsedValues;
		const FFinareAuthoringRegion* SwitchRegion =
			Function.FindRegion(SwitchStatement.RegionId);
		if (SwitchRegion != nullptr && SwitchRegion->Kind == TEXT("switch"))
		{
			for (const FString& SectionId : SwitchRegion->ChildRegionIds)
			{
				const FFinareAuthoringRegion* Section = Function.FindRegion(SectionId);
				if (Section == nullptr)
				{
					continue;
				}
				for (const FString& ActionId : Section->DirectActionIds)
				{
					const FFinareAuthoringAction* Label = Function.FindAction(ActionId);
					int32 Value = 0;
					if (Label != nullptr && Label->GraphKind == TEXT("switchCase") &&
						LexTryParseString(
							Value,
							*Label->Properties.FindRef(TEXT("patternText"))))
					{
						UsedValues.Add(Value);
					}
				}
			}
		}
		int32 Candidate = 0;
		while (UsedValues.Contains(Candidate))
		{
			++Candidate;
		}
		return LexToString(Candidate);
	}

	bool IsStatementCopyCandidate(const FFinareAuthoringAction& Action)
	{
		return Action.GraphKind != TEXT("entry") &&
			Action.GraphKind != TEXT("unrealEventEntry") &&
			Action.GraphKind != TEXT("switchCase") &&
			Action.GraphKind != TEXT("return") &&
			Action.GraphKind != TEXT("break") &&
			Action.GraphKind != TEXT("continue");
	}

	FString SuggestCopiedLocalName(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& Source)
	{
		if (Source.GraphKind != TEXT("variable"))
		{
			return FString();
		}

		FString BaseName = Source.Properties.FindRef(TEXT("name"));
		if (BaseName.IsEmpty())
		{
			BaseName = TEXT("value");
		}
		TSet<FString> UsedNames;
		for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
		{
			UsedNames.Add(Parameter.Name);
		}
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			const FString Name = Action.Properties.FindRef(TEXT("name"));
			if (!Name.IsEmpty())
			{
				UsedNames.Add(Name);
			}
		}

		FString Candidate = BaseName + TEXT("Copy");
		int32 Suffix = 2;
		while (UsedNames.Contains(Candidate))
		{
			Candidate = FString::Printf(TEXT("%sCopy%d"), *BaseName, Suffix++);
		}
		return Candidate;
	}

	TMap<FString, FString> SuggestCopiedLocalNames(
		const FFinareAuthoringFunction& Function,
		const TArray<FString>& StatementActionIds)
	{
		TMap<FString, FString> Result;
		for (const FString& ActionId : StatementActionIds)
		{
			const FFinareAuthoringAction* Action = Function.FindAction(ActionId);
			if (Action != nullptr && Action->GraphKind == TEXT("variable"))
			{
				Result.Add(Action->Id, SuggestCopiedLocalName(Function, *Action));
			}
		}
		return Result;
	}

	FString SuggestPromotedLocalName(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringPort& Port)
	{
		FString Role = Port.Name.IsEmpty() ? TEXT("Value") : Port.Name;
		for (int32 Index = Role.Len() - 1; Index >= 0; --Index)
		{
			if (!(FChar::IsAlnum(Role[Index]) || Role[Index] == TEXT('_')))
			{
				Role.RemoveAt(Index);
			}
		}
		if (Role.IsEmpty())
		{
			Role = TEXT("Value");
		}
		Role[0] = FChar::ToUpper(Role[0]);

		TSet<FString> UsedNames;
		for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
		{
			UsedNames.Add(Parameter.Name);
		}
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			const FString Name = Action.Properties.FindRef(TEXT("name"));
			if (!Name.IsEmpty())
			{
				UsedNames.Add(Name);
			}
		}

		const FString BaseName = TEXT("promoted") + Role;
		FString Candidate = BaseName;
		int32 Suffix = 2;
		while (UsedNames.Contains(Candidate))
		{
			Candidate = FString::Printf(TEXT("%s%d"), *BaseName, Suffix++);
		}
		return Candidate;
	}

	FString BuildPreviewSideText(
		const FFinareAuthoringPreviewResult& Preview,
		bool bBefore)
	{
		FString Result;
		for (const FFinareAuthoringPreviewFile& File : Preview.Files)
		{
			if (!Result.IsEmpty())
			{
				Result += TEXT("\n\n");
			}
			Result += FString::Printf(TEXT("===== %s =====\n"), *File.Path);
			Result += bBefore ? File.BeforeText : File.AfterText;
		}
		return Result.IsEmpty() ? TEXT("(No C# source text changed.)") : Result;
	}

	FString BuildPreviewDiagnosticsText(const FFinareAuthoringPreviewResult& Preview)
	{
		FString Result;
		for (const FFinareAuthoringDiagnostic& Diagnostic : Preview.Diagnostics)
		{
			if (!Result.IsEmpty())
			{
				Result += TEXT("\n");
			}
			Result += Diagnostic.ToDisplayString();
		}
		return Result;
	}

	FString BuildSemanticReviewText(const FFinareAuthoringPreviewResult& Preview)
	{
		FString Result;
		for (const FFinareAuthoringSemanticChange& Change : Preview.SemanticChanges)
		{
			if (!Result.IsEmpty())
			{
				Result += TEXT("\n");
			}
			Result += FString::Printf(
				TEXT("[%s] %s · %s/%s\n%s"),
				*Change.Category,
				*Change.FunctionName,
				*Change.EntityKind,
				*Change.Facet,
				*Change.Summary);
		}
		return Result.IsEmpty()
			       ? TEXT("No executable graph semantics changed; review the declaration/source diff below.")
			       : Result;
	}
}

#undef LOCTEXT_NAMESPACE
