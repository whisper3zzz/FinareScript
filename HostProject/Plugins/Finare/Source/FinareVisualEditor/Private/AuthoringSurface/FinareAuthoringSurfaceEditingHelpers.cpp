#include "AuthoringSurface/FinareAuthoringSurfaceInternal.h"

namespace UE::Finare::AuthoringSurface::Editing::Private
{
	bool SerializeRoot(
		const TSharedRef<FJsonObject>& Root,
		FString& OutJson,
		FString& OutError,
		const TCHAR* Description)
	{
		OutJson.Reset();
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutJson);
		if (!FJsonSerializer::Serialize(Root, Writer))
		{
			OutError = FString::Printf(TEXT("Unreal could not serialize %s."), Description);
			return false;
		}
		OutJson.AppendChar(TEXT('\n'));
		OutError.Reset();
		return true;
	}
	TSharedRef<FJsonObject> MakePatchRoot(
		const FFinareAuthoringSurfaceDocument& Document,
		const TSharedRef<FJsonObject>& Operation)
	{
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.patch/v0.28"));
		Root->SetStringField(TEXT("sourceCompilationId"), Document.SourceCompilationId);
		Root->SetStringField(TEXT("semanticConfigurationId"), Document.SemanticConfigurationId);
		Root->SetArrayField(TEXT("operations"), {MakeShared<FJsonValueObject>(Operation)});
		return Root;
	}
	TSharedRef<FJsonObject> MakeDeclarationPatchRoot(
		const FFinareAuthoringSurfaceDocument& Document,
		const TSharedRef<FJsonObject>& Operation)
	{
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.declaration-patch/v0.3"));
		Root->SetStringField(TEXT("sourceCompilationId"), Document.SourceCompilationId);
		Root->SetStringField(TEXT("semanticConfigurationId"), Document.SemanticConfigurationId);
		Root->SetArrayField(TEXT("operations"), {MakeShared<FJsonValueObject>(Operation)});
		return Root;
	}
	TSharedRef<FJsonObject> MakeClassBindingDeclarationPatchRoot(
		const FFinareAuthoringSurfaceDocument& Document,
		const TSharedRef<FJsonObject>& Operation)
	{
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.declaration-patch/v0.4"));
		Root->SetStringField(TEXT("sourceCompilationId"), Document.SourceCompilationId);
		Root->SetStringField(TEXT("semanticConfigurationId"), Document.SemanticConfigurationId);
		Root->SetArrayField(TEXT("operations"), {MakeShared<FJsonValueObject>(Operation)});
		return Root;
	}
	bool TryParseJsonValue(
		const FString& ValueText,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutError)
	{
		TSharedPtr<FJsonObject> Wrapper;
		if (!FJsonSerializer::Deserialize(
				TJsonReaderFactory<>::Create(
					FString::Printf(TEXT("{\"value\":%s}"), *ValueText)),
				Wrapper) ||
			!Wrapper.IsValid() || !Wrapper->HasField(TEXT("value")))
		{
			OutError = FString::Printf(
				TEXT("State default '%s' is not a valid JSON value."),
				*ValueText);
			return false;
		}
		OutValue = Wrapper->TryGetField(TEXT("value"));
		if (!OutValue.IsValid())
		{
			OutError = TEXT("A state default must be a valid JSON value.");
			return false;
		}
		return true;
	}
	TSharedRef<FJsonObject> MakeExposure(const FFinareAuthoringExposure& Exposure)
	{
		const TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetBoolField(TEXT("instanceEditable"), Exposure.bInstanceEditable);
		Json->SetBoolField(TEXT("saveGame"), Exposure.bSaveGame);
		Json->SetBoolField(TEXT("replicated"), Exposure.bReplicated);
		if (Exposure.Category.IsEmpty())
		{
			Json->SetField(TEXT("category"), MakeShared<FJsonValueNull>());
		}
		else
		{
			Json->SetStringField(TEXT("category"), Exposure.Category);
		}
		return Json;
	}
	bool MakeStateSpec(
		const FString& Name,
		const FString& TypeName,
		const FString& TypeKind,
		const FString& DefaultValueText,
		const FFinareAuthoringExposure& Exposure,
		TSharedPtr<FJsonObject>& OutSpec,
		FString& OutError)
	{
		TSharedPtr<FJsonValue> DefaultValue;
		if (Name.IsEmpty() || TypeName.IsEmpty() || TypeKind.IsEmpty() ||
			!TryParseJsonValue(DefaultValueText, DefaultValue, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("A state requires a name, C# type, type kind, and JSON default.");
			}
			return false;
		}
		OutSpec = MakeShared<FJsonObject>();
		OutSpec->SetStringField(TEXT("name"), Name);
		OutSpec->SetStringField(TEXT("typeName"), TypeName);
		OutSpec->SetStringField(TEXT("typeKind"), TypeKind);
		OutSpec->SetField(TEXT("defaultValue"), DefaultValue);
		OutSpec->SetObjectField(TEXT("exposure"), MakeExposure(Exposure));
		return true;
	}
	bool MakeStateExpected(
		const FFinareAuthoringState& State,
		TSharedPtr<FJsonObject>& OutExpected,
		FString& OutError)
	{
		TSharedPtr<FJsonValue> DefaultValue;
		if (!TryParseJsonValue(State.DefaultValue, DefaultValue, OutError))
		{
			return false;
		}
		OutExpected = MakeShared<FJsonObject>();
		OutExpected->SetStringField(TEXT("name"), State.Name);
		OutExpected->SetStringField(TEXT("typeMetadataName"), State.TypeMetadataName);
		OutExpected->SetStringField(TEXT("typeKind"), State.TypeKind);
		OutExpected->SetField(TEXT("defaultValue"), DefaultValue);
		OutExpected->SetObjectField(TEXT("exposure"), MakeExposure(State.Exposure));
		return true;
	}
	TSharedRef<FJsonObject> MakeFunctionParameters(
		const TArray<FFinareAuthoringParameter>& Parameters,
		bool bMetadataTypes)
	{
		const TSharedRef<FJsonObject> Container = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FFinareAuthoringParameter& Parameter : Parameters)
		{
			const TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
			Json->SetStringField(TEXT("name"), Parameter.Name);
			Json->SetStringField(
				bMetadataTypes ? TEXT("typeMetadataName") : TEXT("typeName"),
				Parameter.TypeMetadataName);
			Values.Add(MakeShared<FJsonValueObject>(Json));
		}
		Container->SetArrayField(TEXT("parameters"), MoveTemp(Values));
		return Container;
	}
	TSharedRef<FJsonObject> MakeFunctionSpec(
		const FString& Name,
		const FString& ReturnTypeName,
		bool bStatic,
		const TArray<FFinareAuthoringParameter>& Parameters)
	{
		const TSharedRef<FJsonObject> Spec = MakeFunctionParameters(Parameters, false);
		Spec->SetStringField(TEXT("name"), Name);
		Spec->SetStringField(TEXT("returnTypeName"), ReturnTypeName);
		Spec->SetBoolField(TEXT("isStatic"), bStatic);
		return Spec;
	}
	TSharedRef<FJsonObject> MakeFunctionExpected(
		const FFinareAuthoringFunction& Function)
	{
		const TSharedRef<FJsonObject> Expected = MakeFunctionParameters(Function.Parameters, true);
		Expected->SetStringField(TEXT("name"), Function.Name);
		Expected->SetStringField(
			TEXT("returnTypeMetadataName"),
			Function.ReturnTypeMetadataName);
		Expected->SetBoolField(TEXT("isStatic"), Function.bStatic);
		return Expected;
	}
	const FFinareAuthoringRegion* FindOwningBlock(
		const FFinareAuthoringFunction& Function,
		const FString& StatementId)
	{
		for (const FFinareAuthoringRegion& Region : Function.Regions)
		{
			if (Region.DirectStatementIds.Contains(StatementId))
			{
				return &Region;
			}
		}
		return nullptr;
	}
	FString ResolveStatementId(const FFinareAuthoringAction& Action)
	{
		return Action.DebugTargetId.IsEmpty() ? Action.Id : Action.DebugTargetId;
	}
	TArray<FString> GetStructuralStatementIds(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Block)
	{
		struct FStructuralStatement
		{
			FString Id;
			int32 Line = 0;
			int32 Column = 0;
		};
		TArray<FStructuralStatement> Ordered;
		for (const FString& ActionId : Block.DirectStatementIds)
		{
			const FFinareAuthoringAction* Action = Function.FindAction(ActionId);
			if (Action == nullptr)
			{
				continue;
			}
			const FString StatementId = ResolveStatementId(*Action);
			if (!Ordered.ContainsByPredicate([&StatementId](const FStructuralStatement& Entry)
			{
				return Entry.Id == StatementId;
			}))
			{
				Ordered.Add({StatementId, Action->Span.StartLine, Action->Span.StartColumn});
			}
		}
		for (const FString& ChildRegionId : Block.ChildRegionIds)
		{
			const FFinareAuthoringRegion* Child = Function.FindRegion(ChildRegionId);
			if (Child != nullptr && Child->Kind == TEXT("block") &&
				!Child->SourceNodeId.IsEmpty())
			{
				Ordered.Add({Child->SourceNodeId, Child->Span.StartLine, Child->Span.StartColumn});
			}
		}
		Ordered.Sort([](const FStructuralStatement& Left, const FStructuralStatement& Right)
		{
			if (Left.Line != Right.Line)
			{
				return Left.Line < Right.Line;
			}
			if (Left.Column != Right.Column)
			{
				return Left.Column < Right.Column;
			}
			return Left.Id < Right.Id;
		});
		TArray<FString> Result;
		Result.Reserve(Ordered.Num());
		for (const FStructuralStatement& Entry : Ordered)
		{
			Result.Add(Entry.Id);
		}
		return Result;
	}
	void GetStructuralSiblingPreconditions(
		const TArray<FString>& StatementIds,
		const FString& StatementId,
		FString& OutPrevious,
		FString& OutNext)
	{
		OutPrevious.Reset();
		OutNext.Reset();
		const int32 Index = StatementIds.IndexOfByKey(StatementId);
		if (Index > 0)
		{
			OutPrevious = StatementIds[Index - 1];
		}
		if (Index != INDEX_NONE && Index + 1 < StatementIds.Num())
		{
			OutNext = StatementIds[Index + 1];
		}
	}
	const FFinareAuthoringAction* FindContainingStatement(
		const FFinareAuthoringFunction& Function,
		const FString& NodeId)
	{
		TArray<FString> Pending = {NodeId};
		TSet<FString> Visited;
		while (!Pending.IsEmpty())
		{
			const FString Current = Pending.Pop(EAllowShrinking::No);
			if (Visited.Contains(Current))
			{
				continue;
			}
			Visited.Add(Current);
			if (const FFinareAuthoringAction* Action = Function.FindAction(Current))
			{
				if (Action->Ports.ContainsByPredicate([](const FFinareAuthoringPort& Port)
				{
					return Port.IsControl();
				}))
				{
					return Action;
				}
			}
			for (const FFinareAuthoringEdge& Edge : Function.Edges)
			{
				if (Edge.Kind == TEXT("data") && Edge.FromNode == Current)
				{
					Pending.Add(Edge.ToNode);
				}
			}
		}
		return nullptr;
	}
	void GetSiblingPreconditions(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Block,
		const FString& StatementActionId,
		FString& OutPrevious,
		FString& OutNext)
	{
		const FFinareAuthoringAction* Action = Function.FindAction(StatementActionId);
		const FString StatementId = Action != nullptr
			                            ? ResolveStatementId(*Action)
			                            : StatementActionId;
		GetStructuralSiblingPreconditions(
			GetStructuralStatementIds(Function, Block),
			StatementId,
			OutPrevious,
			OutNext);
	}
	void SetOptionalId(
		const TSharedRef<FJsonObject>& Object,
		const TCHAR* Field,
		const FString& Value)
	{
		if (Value.IsEmpty())
		{
			Object->SetField(Field, MakeShared<FJsonValueNull>());
		}
		else
		{
			Object->SetStringField(Field, Value);
		}
	}
	bool GetInsertionGap(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Block,
		FString& OutPrevious,
		FString& OutNext)
	{
		OutPrevious.Reset();
		OutNext.Reset();
		if (Block.SourceNodeId.IsEmpty())
		{
			return false;
		}
		if (Block.DirectStatementIds.IsEmpty())
		{
			return true;
		}

		const FString& LastId = Block.DirectStatementIds.Last();
		const FFinareAuthoringAction* Last = Function.FindAction(LastId);
		const bool bTerminal = Last != nullptr &&
		(Last->GraphKind == TEXT("return") || Last->GraphKind == TEXT("break") ||
			Last->GraphKind == TEXT("continue"));
		if (bTerminal)
		{
			OutNext = LastId;
			if (Block.DirectStatementIds.Num() > 1)
			{
				OutPrevious = Block.DirectStatementIds[Block.DirectStatementIds.Num() - 2];
			}
		}
		else
		{
			OutPrevious = LastId;
		}
		return true;
	}
	const FFinareAuthoringPort* FindTypePort(
		const FFinareAuthoringFunction& Function,
		const FString& DisplayName)
	{
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			for (const FFinareAuthoringPort& Port : Action.Ports)
			{
				if (!Port.IsControl() && Port.TypeDisplayName == DisplayName && !Port.TypeId.IsEmpty())
				{
					return &Port;
				}
			}
		}
		return nullptr;
	}
	FString FindBoundTypeId(
		const FFinareAuthoringFunction& Function,
		const FString& TypeName)
	{
		for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
		{
			if (!Parameter.TypeId.IsEmpty() &&
				(Parameter.TypeDisplayName == TypeName ||
					Parameter.TypeMetadataName == TypeName))
			{
				return Parameter.TypeId;
			}
		}
		const FFinareAuthoringPort* Port = FindTypePort(Function, TypeName);
		return Port != nullptr ? Port->TypeId : FString();
	}
	TSharedRef<FJsonObject> LiteralExpression(
		const FString& ValueText,
		const FString& TypeId)
	{
		const TSharedRef<FJsonObject> Expression = MakeShared<FJsonObject>();
		Expression->SetStringField(TEXT("expression"), TEXT("literal"));
		Expression->SetStringField(TEXT("valueText"), ValueText);
		Expression->SetStringField(TEXT("expectedTypeId"), TypeId);
		return Expression;
	}
	TSharedRef<FJsonObject> LocalReference(
		const FFinareAuthoringParameter& Parameter);
	int32 FindTopLevelToken(const FString& Text, const FString& Token)
	{
		int32 Depth = 0;
		TCHAR Quote = 0;
		bool bEscaped = false;
		for (int32 Index = 0; Index + Token.Len() <= Text.Len(); ++Index)
		{
			const TCHAR Character = Text[Index];
			if (Quote != 0)
			{
				if (bEscaped)
				{
					bEscaped = false;
				}
				else if (Character == TEXT('\\'))
				{
					bEscaped = true;
				}
				else if (Character == Quote)
				{
					Quote = 0;
				}
				continue;
			}
			if (Character == TEXT('"') || Character == TEXT('\''))
			{
				Quote = Character;
				continue;
			}
			if (Character == TEXT('('))
			{
				++Depth;
				continue;
			}
			if (Character == TEXT(')'))
			{
				--Depth;
				continue;
			}
			if (Depth == 0 && Text.Mid(Index, Token.Len()) == Token)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}
	bool HasWholeOuterParentheses(const FString& Text)
	{
		if (Text.Len() < 2 || Text[0] != TEXT('(') || Text[Text.Len() - 1] != TEXT(')'))
		{
			return false;
		}
		int32 Depth = 0;
		TCHAR Quote = 0;
		bool bEscaped = false;
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR Character = Text[Index];
			if (Quote != 0)
			{
				if (bEscaped)
				{
					bEscaped = false;
				}
				else if (Character == TEXT('\\'))
				{
					bEscaped = true;
				}
				else if (Character == Quote)
				{
					Quote = 0;
				}
				continue;
			}
			if (Character == TEXT('"') || Character == TEXT('\''))
			{
				Quote = Character;
			}
			else if (Character == TEXT('('))
			{
				++Depth;
			}
			else if (Character == TEXT(')'))
			{
				--Depth;
				if (Depth == 0 && Index != Text.Len() - 1)
				{
					return false;
				}
				if (Depth < 0)
				{
					return false;
				}
			}
		}
		return Depth == 0 && Quote == 0;
	}
	bool ResolveSwitchSections(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& SwitchStatement,
		const FFinareAuthoringRegion*& OutSwitchRegion,
		TArray<FSwitchSectionContext>& OutSections,
		FString& OutError)
	{
		OutSwitchRegion = Function.FindRegion(SwitchStatement.RegionId);
		if (SwitchStatement.GraphKind != TEXT("switch") ||
			OutSwitchRegion == nullptr || OutSwitchRegion->Kind != TEXT("switch") ||
			OutSwitchRegion->SourceNodeId != SwitchStatement.Id)
		{
			OutError = TEXT("The selected action is not the exact owner of a structured switch region.");
			return false;
		}

		for (const FString& ChildId : OutSwitchRegion->ChildRegionIds)
		{
			const FFinareAuthoringRegion* Child = Function.FindRegion(ChildId);
			FSwitchSectionContext Section;
			Section.Region = Child;
			if (Child == nullptr || Child->Kind != TEXT("switchSection"))
			{
				OutError = TEXT("The switch contains an invalid section region.");
				return false;
			}
			for (const FString& ActionId : Child->DirectActionIds)
			{
				const FFinareAuthoringAction* Action = Function.FindAction(ActionId);
				if (Action != nullptr && Action->GraphKind == TEXT("switchCase"))
				{
					const FString* SectionId = Action->Properties.Find(TEXT("switchSectionId"));
					const FString* BodyId = Action->Properties.Find(TEXT("sectionId"));
					if (SectionId == nullptr || BodyId == nullptr ||
						!UE::Finare::AuthoringSurface::Private::IsSemanticId(*SectionId) ||
						*BodyId != Child->SourceNodeId ||
						(!Section.SectionId.IsEmpty() && Section.SectionId != *SectionId))
					{
						OutError = TEXT("A switch label is missing its exact section/body identity.");
						return false;
					}
					Section.SectionId = *SectionId;
					Section.Labels.Add(Action);
					Section.bHasDefault |=
						Action->Properties.FindRef(TEXT("isDefault")) == TEXT("true");
				}
			}
			if (Section.SectionId.IsEmpty() || Section.Labels.IsEmpty())
			{
				OutError = TEXT("Every switch section requires at least one semantic case label.");
				return false;
			}
			OutSections.Add(MoveTemp(Section));
		}
		return true;
	}
	bool ResolveSwitchSectionForLabel(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& CaseLabel,
		const FFinareAuthoringAction*& OutSwitchStatement,
		TArray<FSwitchSectionContext>& OutSections,
		int32& OutSectionIndex,
		FString& OutError)
	{
		if (CaseLabel.GraphKind != TEXT("switchCase"))
		{
			OutError = TEXT("Select a case/default action before editing a switch section.");
			return false;
		}
		const FFinareAuthoringRegion* SectionRegion = Function.FindRegion(CaseLabel.RegionId);
		const FFinareAuthoringRegion* SwitchRegion = SectionRegion != nullptr
			                                             ? Function.FindRegion(SectionRegion->ParentRegionId)
			                                             : nullptr;
		OutSwitchStatement = SwitchRegion != nullptr
			                     ? Function.FindAction(SwitchRegion->SourceNodeId)
			                     : nullptr;
		const FFinareAuthoringRegion* ResolvedSwitchRegion = nullptr;
		if (SectionRegion == nullptr || SectionRegion->Kind != TEXT("switchSection") ||
			OutSwitchStatement == nullptr ||
			!ResolveSwitchSections(
				Function,
				*OutSwitchStatement,
				ResolvedSwitchRegion,
				OutSections,
				OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("The selected label does not belong to a structured switch section.");
			}
			return false;
		}
		OutSectionIndex = OutSections.IndexOfByPredicate([SectionRegion](
			const FSwitchSectionContext& Section)
			{
				return Section.Region == SectionRegion;
			});
		if (OutSectionIndex == INDEX_NONE)
		{
			OutError = TEXT("The selected switch section is no longer present in sibling order.");
			return false;
		}
		return true;
	}
	TArray<TSharedPtr<FJsonValue>> JsonIds(
		const TArray<const FFinareAuthoringAction*>& Labels)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FFinareAuthoringAction* Label : Labels)
		{
			Values.Add(MakeShared<FJsonValueString>(Label->Id));
		}
		return Values;
	}
	const FFinareAuthoringRegion* FindNearestEnclosingRegion(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Start,
		const TArray<FString>& Kinds)
	{
		const FFinareAuthoringRegion* Current = &Start;
		TSet<FString> Visited;
		while (Current != nullptr && !Visited.Contains(Current->Id))
		{
			Visited.Add(Current->Id);
			if (Kinds.Contains(Current->Kind))
			{
				return Current;
			}
			Current = Current->ParentRegionId.IsEmpty()
				          ? nullptr
				          : Function.FindRegion(Current->ParentRegionId);
		}
		return nullptr;
	}
	TSharedRef<FJsonObject> LocalReference(const FFinareAuthoringParameter& Parameter)
	{
		const TSharedRef<FJsonObject> Expression = MakeShared<FJsonObject>();
		Expression->SetStringField(TEXT("expression"), TEXT("localReference"));
		Expression->SetStringField(TEXT("sourceDefinitionId"), Parameter.Id);
		Expression->SetStringField(TEXT("expectedName"), Parameter.Name);
		Expression->SetStringField(TEXT("expectedTypeId"), Parameter.TypeId);
		return Expression;
	}
	bool IsSimpleCSharpIdentifier(const FString& Value)
	{
		if (Value.IsEmpty() || !(FChar::IsAlpha(Value[0]) || Value[0] == TEXT('_')))
		{
			return false;
		}
		for (int32 Index = 1; Index < Value.Len(); ++Index)
		{
			if (!(FChar::IsAlnum(Value[Index]) || Value[Index] == TEXT('_')))
			{
				return false;
			}
		}
		return true;
	}
	TSharedRef<FJsonObject> AuthoredDataInputExpression(
		const FString& ValueText,
		const FFinareAuthoringPort& Port)
	{
		if (ValueText.Equals(TEXT("default"), ESearchCase::IgnoreCase))
		{
			const TSharedRef<FJsonObject> Expression = MakeShared<FJsonObject>();
			Expression->SetStringField(TEXT("expression"), TEXT("default"));
			Expression->SetStringField(TEXT("typeName"), Port.TypeDisplayName);
			Expression->SetStringField(TEXT("expectedTypeId"), Port.TypeId);
			return Expression;
		}

		if (ValueText.StartsWith(TEXT("-")) && ValueText.Len() > 1)
		{
			const TSharedRef<FJsonObject> Expression = MakeShared<FJsonObject>();
			Expression->SetStringField(TEXT("expression"), TEXT("unary"));
			Expression->SetStringField(TEXT("operator"), TEXT("-"));
			Expression->SetObjectField(
				TEXT("operand"),
				LiteralExpression(ValueText.Mid(1), Port.TypeId));
			Expression->SetStringField(TEXT("expectedTypeId"), Port.TypeId);
			return Expression;
		}

		return LiteralExpression(ValueText, Port.TypeId);
	}
}
