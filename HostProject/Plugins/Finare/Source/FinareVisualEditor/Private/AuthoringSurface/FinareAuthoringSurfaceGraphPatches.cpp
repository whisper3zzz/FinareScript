#include "AuthoringSurface/FinareAuthoringSurfaceInternal.h"

bool FFinareAuthoringSurfaceReader::BuildDataEdgeDisconnectionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringEdge& ExpectedEdge,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAction* Source = Function.FindAction(ExpectedEdge.FromNode);
	const FFinareAuthoringAction* Target = Function.FindAction(ExpectedEdge.ToNode);
	const FFinareAuthoringPort* SourcePort = Source != nullptr
		                                         ? Source->FindPort(ExpectedEdge.FromPort, TEXT("output"))
		                                         : nullptr;
	const FFinareAuthoringPort* TargetPort = Target != nullptr
		                                         ? Target->FindPort(ExpectedEdge.ToPort, TEXT("input"))
		                                         : nullptr;
	if (!IsSemanticId(ExpectedEdge.Id) || ExpectedEdge.Kind != TEXT("data") ||
		SourcePort == nullptr || TargetPort == nullptr || SourcePort->IsControl() ||
		TargetPort->IsControl() || TargetPort->TypeId.IsEmpty() ||
		SourcePort->TypeId != TargetPort->TypeId)
	{
		OutError = TEXT("Only an exact compiler-owned typed data edge can be disconnected.");
		return false;
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("disconnectDataEdge"));
	Operation->SetStringField(TEXT("targetNodeId"), ExpectedEdge.ToNode);
	Operation->SetStringField(TEXT("targetPort"), ExpectedEdge.ToPort);
	Operation->SetStringField(TEXT("expectedEdgeId"), ExpectedEdge.Id);
	Operation->SetStringField(TEXT("expectedSourceNodeId"), ExpectedEdge.FromNode);
	Operation->SetStringField(TEXT("expectedSourcePort"), ExpectedEdge.FromPort);
	Operation->SetStringField(TEXT("expectedTypeId"), TargetPort->TypeId);
	return SerializeRoot(MakePatchRoot(Document, Operation), OutPatchJson, OutError,
	                     TEXT("the data-edge disconnection patch"));
}

bool FFinareAuthoringSurfaceReader::BuildDataInputValuePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringEdge& ExpectedEdge,
	const FString& NewValueText,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	FString TrimmedValue = NewValueText;
	TrimmedValue.TrimStartAndEndInline();
	const FFinareAuthoringAction* Source = Function.FindAction(ExpectedEdge.FromNode);
	const FFinareAuthoringAction* Target = Function.FindAction(ExpectedEdge.ToNode);
	const FFinareAuthoringPort* SourcePort = Source != nullptr
		                                         ? Source->FindPort(ExpectedEdge.FromPort, TEXT("output"))
		                                         : nullptr;
	const FFinareAuthoringPort* TargetPort = Target != nullptr
		                                         ? Target->FindPort(ExpectedEdge.ToPort, TEXT("input"))
		                                         : nullptr;
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) ||
		!IsSemanticId(ExpectedEdge.Id) || ExpectedEdge.Kind != TEXT("data") ||
		SourcePort == nullptr || TargetPort == nullptr || SourcePort->IsControl() ||
		TargetPort->IsControl() || TargetPort->TypeId.IsEmpty() ||
		TargetPort->TypeDisplayName.IsEmpty() || SourcePort->TypeId != TargetPort->TypeId ||
		TrimmedValue.IsEmpty())
	{
		OutError = TEXT("A pin value edit requires an exact typed data edge and a C# literal or 'default'.");
		return false;
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("setDataInputValue"));
	Operation->SetStringField(TEXT("targetNodeId"), ExpectedEdge.ToNode);
	Operation->SetStringField(TEXT("targetPort"), ExpectedEdge.ToPort);
	Operation->SetStringField(TEXT("expectedEdgeId"), ExpectedEdge.Id);
	Operation->SetStringField(TEXT("expectedSourceNodeId"), ExpectedEdge.FromNode);
	Operation->SetStringField(TEXT("expectedSourcePort"), ExpectedEdge.FromPort);
	Operation->SetStringField(TEXT("expectedTypeId"), TargetPort->TypeId);
	Operation->SetObjectField(
		TEXT("newValue"),
		AuthoredDataInputExpression(TrimmedValue, *TargetPort));
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the typed data-input value patch"));
}

bool FFinareAuthoringSurfaceReader::BuildDataInputPromotionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringEdge& ExpectedEdge,
	const FString& LocalName,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	FString TrimmedName = LocalName;
	TrimmedName.TrimStartAndEndInline();
	const FFinareAuthoringAction* Source = Function.FindAction(ExpectedEdge.FromNode);
	const FFinareAuthoringAction* Target = Function.FindAction(ExpectedEdge.ToNode);
	const FFinareAuthoringPort* SourcePort = Source != nullptr
		                                         ? Source->FindPort(ExpectedEdge.FromPort, TEXT("output"))
		                                         : nullptr;
	const FFinareAuthoringPort* TargetPort = Target != nullptr
		                                         ? Target->FindPort(ExpectedEdge.ToPort, TEXT("input"))
		                                         : nullptr;
	const FFinareAuthoringAction* Statement = Source != nullptr
		                                          ? FindContainingStatement(Function, Source->Id)
		                                          : nullptr;
	const FFinareAuthoringRegion* Block = Statement != nullptr
		                                      ? FindOwningBlock(Function, Statement->Id)
		                                      : nullptr;
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) ||
		!IsSemanticId(ExpectedEdge.Id) || ExpectedEdge.Kind != TEXT("data") ||
		Source == nullptr || Target == nullptr || SourcePort == nullptr || TargetPort == nullptr ||
		SourcePort->IsControl() || TargetPort->IsControl() || SourcePort->TypeId.IsEmpty() ||
		SourcePort->TypeDisplayName.IsEmpty() || SourcePort->TypeId != TargetPort->TypeId ||
		Statement == nullptr || Block == nullptr ||
		(Statement->GraphKind != TEXT("variable") && Statement->GraphKind != TEXT("return")) ||
		!IsSimpleCSharpIdentifier(TrimmedName))
	{
		OutError = TEXT(
			"Promote to Local requires a named, typed pure expression inside an explicit local initializer or return statement.");
		return false;
	}

	FString Previous;
	FString Next;
	GetSiblingPreconditions(Function, *Block, Statement->Id, Previous, Next);
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("introduceTemporary"));
	Operation->SetStringField(TEXT("targetNodeId"), Source->Id);
	Operation->SetStringField(TEXT("expectedContainingStatementId"), Statement->Id);
	Operation->SetStringField(TEXT("expectedParentBlockId"), Block->SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	Operation->SetStringField(TEXT("name"), TrimmedName);
	Operation->SetStringField(TEXT("typeName"), SourcePort->TypeDisplayName);
	Operation->SetStringField(TEXT("expectedTypeId"), SourcePort->TypeId);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the data-input promotion patch"));
}

bool FFinareAuthoringSurfaceReader::BuildControlEdgeReconnectionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringEdge& ExpectedEdge,
	const FString& NewSourceNodeId,
	const FString& NewSourcePort,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAction* ExpectedSource =
		Function.FindAction(ExpectedEdge.FromNode);
	const FFinareAuthoringAction* NewSource = Function.FindAction(NewSourceNodeId);
	const FFinareAuthoringAction* Target = Function.FindAction(ExpectedEdge.ToNode);
	const FFinareAuthoringPort* ExpectedSourcePort = ExpectedSource != nullptr
		                                                 ? ExpectedSource->FindPort(
			                                                 ExpectedEdge.FromPort, TEXT("output"))
		                                                 : nullptr;
	const FFinareAuthoringPort* NewSourceOutput = NewSource != nullptr
		                                              ? NewSource->FindPort(NewSourcePort, TEXT("output"))
		                                              : nullptr;
	const FFinareAuthoringPort* TargetInput = Target != nullptr
		                                          ? Target->FindPort(ExpectedEdge.ToPort, TEXT("input"))
		                                          : nullptr;
	const auto CountControlPorts = [](const FFinareAuthoringAction* Action,
	                                  const TCHAR* Direction)
	{
		int32 Count = 0;
		if (Action != nullptr)
		{
			for (const FFinareAuthoringPort& Port : Action->Ports)
			{
				Count += Port.Direction == Direction && Port.IsControl() ? 1 : 0;
			}
		}
		return Count;
	};
	const int32 NewSourceControlOutputCount = CountControlPorts(NewSource, TEXT("output"));
	const int32 TargetControlInputCount = CountControlPorts(Target, TEXT("input"));
	if (!IsSemanticId(ExpectedEdge.Id) || ExpectedEdge.Kind != TEXT("control") ||
		ExpectedSource == nullptr || NewSource == nullptr || Target == nullptr ||
		ExpectedSourcePort == nullptr || NewSourceOutput == nullptr || TargetInput == nullptr ||
		!ExpectedSourcePort->IsControl() || !NewSourceOutput->IsControl() ||
		!TargetInput->IsControl() || NewSourceControlOutputCount != 1 ||
		TargetControlInputCount != 1 || NewSource->GraphKind == TEXT("entry") ||
		NewSource->GraphKind == TEXT("switchCase") ||
		NewSourceNodeId == ExpectedEdge.ToNode ||
		(ExpectedEdge.FromNode == NewSourceNodeId && ExpectedEdge.FromPort == NewSourcePort))
	{
		OutError = TEXT(
			"Control reconnection requires a distinct single-path control output and an occupied single-path control input.");
		return false;
	}

	const FFinareAuthoringRegion* TargetBlock = FindOwningBlock(Function, Target->Id);
	const FFinareAuthoringRegion* SourceBlock = FindOwningBlock(Function, NewSource->Id);
	if (TargetBlock == nullptr || SourceBlock == nullptr)
	{
		OutError = TEXT("Both control endpoints must belong to explicit block or switch-section regions.");
		return false;
	}
	if (TargetBlock->Id != SourceBlock->Id &&
		(Target->GraphKind == TEXT("branch") || Target->GraphKind == TEXT("loop") ||
			Target->GraphKind == TEXT("switch") || Target->GraphKind == TEXT("return") ||
			Target->GraphKind == TEXT("break") || Target->GraphKind == TEXT("continue")))
	{
		OutError = TEXT(
			"Cross-region control reconnection moves only variable or expression statements. Use the node's explicit structured transform instead.");
		return false;
	}

	const FString TargetStatementId = ResolveStatementId(*Target);
	const FString NewSourceStatementId = ResolveStatementId(*NewSource);
	if (TargetStatementId == NewSourceStatementId)
	{
		OutError = TEXT("A control edge cannot reorder a statement relative to itself.");
		return false;
	}

	TArray<FString> SourceStructuralIds = GetStructuralStatementIds(Function, *TargetBlock);
	TArray<FString> DestinationStructuralIds = TargetBlock->Id == SourceBlock->Id
		                                           ? SourceStructuralIds
		                                           : GetStructuralStatementIds(Function, *SourceBlock);
	const int32 TargetIndex = SourceStructuralIds.IndexOfByKey(TargetStatementId);
	if (TargetIndex == INDEX_NONE || !DestinationStructuralIds.Contains(NewSourceStatementId))
	{
		OutError = TEXT(
			"Both control endpoints must resolve to direct statements in their selected structured blocks.");
		return false;
	}
	FString SourcePrevious;
	FString SourceNext;
	GetStructuralSiblingPreconditions(
		SourceStructuralIds,
		TargetStatementId,
		SourcePrevious,
		SourceNext);
	if (TargetBlock->Id == SourceBlock->Id)
	{
		DestinationStructuralIds.RemoveAt(TargetIndex);
	}
	const int32 DestinationPreviousIndex = DestinationStructuralIds.IndexOfByKey(
		NewSourceStatementId);
	if (DestinationPreviousIndex == INDEX_NONE)
	{
		OutError = TEXT("The new control predecessor disappeared from the structural statement order.");
		return false;
	}
	const FString DestinationPrevious = DestinationStructuralIds[DestinationPreviousIndex];
	const FString DestinationNext = DestinationPreviousIndex + 1 < DestinationStructuralIds.Num()
		                                ? DestinationStructuralIds[DestinationPreviousIndex + 1]
		                                : FString();
	if (TargetBlock->Id == SourceBlock->Id &&
		SourcePrevious == DestinationPrevious && SourceNext == DestinationNext)
	{
		OutError = TEXT("This control wire already represents the requested statement order.");
		return false;
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("moveStatement"));
	Operation->SetStringField(TEXT("targetNodeId"), TargetStatementId);
	Operation->SetStringField(TEXT("expectedSourceParentBlockId"), TargetBlock->SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedSourcePreviousSiblingId"), SourcePrevious);
	SetOptionalId(Operation, TEXT("expectedSourceNextSiblingId"), SourceNext);
	Operation->SetStringField(TEXT("destinationParentBlockId"), SourceBlock->SourceNodeId);
	SetOptionalId(
		Operation,
		TEXT("expectedDestinationPreviousSiblingId"),
		DestinationPrevious);
	SetOptionalId(
		Operation,
		TEXT("expectedDestinationNextSiblingId"),
		DestinationNext);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the region-aware control-edge reconnection patch"));
}

bool FFinareAuthoringSurfaceReader::BuildSharedDataEdgePatchPlan(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringEdge& ExpectedEdge,
	const FString& NewSourceNodeId,
	const FString& NewSourcePort,
	FString& OutPlanJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAction* Source = Function.FindAction(NewSourceNodeId);
	const FFinareAuthoringAction* Target = Function.FindAction(ExpectedEdge.ToNode);
	const FFinareAuthoringPort* SourcePort = Source != nullptr
		                                         ? Source->FindPort(NewSourcePort, TEXT("output"))
		                                         : nullptr;
	const FFinareAuthoringPort* TargetPort = Target != nullptr
		                                         ? Target->FindPort(ExpectedEdge.ToPort, TEXT("input"))
		                                         : nullptr;
	const FFinareAuthoringAction* SourceStatement =
		FindContainingStatement(Function, NewSourceNodeId);
	const FFinareAuthoringAction* TargetStatement =
		FindContainingStatement(Function, ExpectedEdge.FromNode);
	const FFinareAuthoringRegion* SourceBlock = SourceStatement != nullptr
		                                            ? FindOwningBlock(Function, SourceStatement->Id)
		                                            : nullptr;
	const FFinareAuthoringRegion* TargetBlock = TargetStatement != nullptr
		                                            ? FindOwningBlock(Function, TargetStatement->Id)
		                                            : nullptr;
	if (Source == nullptr || Target == nullptr || SourcePort == nullptr || TargetPort == nullptr ||
		SourceStatement == nullptr || TargetStatement == nullptr || SourceBlock == nullptr ||
		TargetBlock == nullptr || SourceStatement == TargetStatement || SourcePort->IsControl() ||
		TargetPort->IsControl() || SourcePort->TypeId.IsEmpty() ||
		SourcePort->TypeId != TargetPort->TypeId || ExpectedEdge.FromNode == NewSourceNodeId)
	{
		OutError = TEXT("This shared-value gesture requires distinct typed expressions in explicit statements.");
		return false;
	}

	FString SourcePrevious;
	FString SourceNext;
	FString TargetPrevious;
	FString TargetNext;
	GetSiblingPreconditions(
		Function, *SourceBlock, SourceStatement->Id, SourcePrevious, SourceNext);
	GetSiblingPreconditions(
		Function, *TargetBlock, TargetStatement->Id, TargetPrevious, TargetNext);
	// The complete semantic-id payload keeps automatic names stable and prevents two
	// distinct expression nodes from sharing the old six-hex-character prefix.
	const FString TemporaryName = TEXT("sharedValue_") + NewSourceNodeId.Mid(3).ToLower();
	const FString IntroduceStepId = TEXT("introduceSharedValue");

	const TSharedRef<FJsonObject> Introduction = MakeShared<FJsonObject>();
	Introduction->SetStringField(TEXT("step"), TEXT("introduceTemporary"));
	Introduction->SetStringField(TEXT("stepId"), IntroduceStepId);
	Introduction->SetStringField(TEXT("targetNodeId"), NewSourceNodeId);
	Introduction->SetStringField(TEXT("expectedContainingStatementId"), SourceStatement->Id);
	Introduction->SetStringField(TEXT("expectedParentBlockId"), SourceBlock->SourceNodeId);
	SetOptionalId(Introduction, TEXT("expectedPreviousSiblingId"), SourcePrevious);
	SetOptionalId(Introduction, TEXT("expectedNextSiblingId"), SourceNext);
	Introduction->SetStringField(TEXT("name"), TemporaryName);
	Introduction->SetStringField(TEXT("typeName"), SourcePort->TypeDisplayName);
	Introduction->SetStringField(TEXT("expectedTypeId"), SourcePort->TypeId);

	const TSharedRef<FJsonObject> Reconnection = MakeShared<FJsonObject>();
	Reconnection->SetStringField(TEXT("step"), TEXT("reconnectValue"));
	Reconnection->SetStringField(TEXT("stepId"), TEXT("connectSharedValue"));
	Reconnection->SetStringField(TEXT("targetNodeId"), ExpectedEdge.FromNode);
	Reconnection->SetStringField(TEXT("sourceStepId"), IntroduceStepId);
	Reconnection->SetStringField(TEXT("expectedContainingStatementId"), TargetStatement->Id);
	Reconnection->SetStringField(TEXT("expectedParentBlockId"), TargetBlock->SourceNodeId);
	SetOptionalId(Reconnection, TEXT("expectedPreviousSiblingId"), TargetPrevious);
	SetOptionalId(Reconnection, TEXT("expectedNextSiblingId"), TargetNext);
	Reconnection->SetStringField(TEXT("expectedTypeId"), TargetPort->TypeId);

	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.patch-plan/v0.21"));
	Root->SetStringField(TEXT("sourceCompilationId"), Document.SourceCompilationId);
	Root->SetStringField(TEXT("semanticConfigurationId"), Document.SemanticConfigurationId);
	Root->SetArrayField(TEXT("steps"),
	                    {MakeShared<FJsonValueObject>(Introduction), MakeShared<FJsonValueObject>(Reconnection)});
	return SerializeRoot(Root, OutPlanJson, OutError, TEXT("the shared-value patch plan"));
}

bool FFinareAuthoringSurfaceReader::BuildBasicNodeInsertionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringRegion& BlockRegion,
	const FString& TemplateId,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	FString Previous;
	FString Next;
	if (!GetInsertionGap(Function, BlockRegion, Previous, Next))
	{
		OutError = TEXT("Choose an explicit function, branch, loop, or switch-section block before adding a node.");
		return false;
	}

	const TSharedRef<FJsonObject> Statement = MakeShared<FJsonObject>();
	if (TemplateId == TEXT("local.int"))
	{
		const FFinareAuthoringPort* Type = FindTypePort(Function, TEXT("int"));
		if (Type == nullptr)
		{
			OutError = TEXT("This function has no bound int type for a local node.");
			return false;
		}
		Statement->SetStringField(TEXT("statement"), TEXT("localLiteralDeclaration"));
		Statement->SetStringField(TEXT("name"),
		                          FString::Printf(TEXT("graphValue%d"), BlockRegion.DirectStatementIds.Num() + 1));
		Statement->SetStringField(TEXT("typeName"), TEXT("int"));
		Statement->SetStringField(TEXT("valueText"), TEXT("0"));
		Statement->SetStringField(TEXT("expectedTypeId"), Type->TypeId);
	}
	else if (TemplateId == TEXT("value.add"))
	{
		TArray<const FFinareAuthoringParameter*> Operands;
		for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
		{
			if (Parameter.TypeDisplayName == TEXT("int") &&
				!Parameter.Id.IsEmpty() && !Parameter.TypeId.IsEmpty())
			{
				Operands.Add(&Parameter);
			}
		}
		if (Operands.Num() < 2)
		{
			OutError = TEXT("Add Expression requires two typed int parameters in the active function.");
			return false;
		}
		const TSharedRef<FJsonObject> Expression = MakeShared<FJsonObject>();
		Expression->SetStringField(TEXT("expression"), TEXT("binary"));
		Expression->SetStringField(TEXT("operator"), TEXT("+"));
		Expression->SetObjectField(TEXT("left"), LocalReference(*Operands[0]));
		Expression->SetObjectField(TEXT("right"), LocalReference(*Operands[1]));
		Expression->SetStringField(TEXT("expectedTypeId"), Operands[0]->TypeId);

		Statement->SetStringField(TEXT("statement"), TEXT("localDeclaration"));
		Statement->SetStringField(TEXT("name"),
		                          FString::Printf(TEXT("sum%d"), BlockRegion.DirectStatementIds.Num() + 1));
		Statement->SetStringField(TEXT("typeName"), TEXT("int"));
		Statement->SetObjectField(TEXT("initializer"), Expression);
		Statement->SetStringField(TEXT("expectedTypeId"), Operands[0]->TypeId);
	}
	else if (TemplateId == TEXT("flow.switch"))
	{
		const FFinareAuthoringParameter* GoverningParameter =
			Function.Parameters.FindByPredicate([](
				const FFinareAuthoringParameter& Parameter)
				{
					return Parameter.TypeDisplayName == TEXT("int") &&
						!Parameter.Id.IsEmpty() && !Parameter.TypeId.IsEmpty();
				});
		if (GoverningParameter == nullptr)
		{
			OutError = TEXT("Switch requires a typed int parameter in the active function.");
			return false;
		}

		TSharedPtr<FJsonObject> FirstLabel;
		TSharedPtr<FJsonObject> DefaultLabel;
		FSwitchPatternTextParser Parser(Function, GoverningParameter->TypeId);
		if (!Parser.BuildLabel(TEXT("0"), FirstLabel, OutError) ||
			!Parser.BuildLabel(TEXT("default"), DefaultLabel, OutError))
		{
			return false;
		}
		const auto MakeSection = [](const TSharedPtr<FJsonObject>& Label)
		{
			const TSharedRef<FJsonObject> Section = MakeShared<FJsonObject>();
			Section->SetArrayField(
				TEXT("labels"),
				{MakeShared<FJsonValueObject>(Label)});
			return Section;
		};

		Statement->SetStringField(TEXT("statement"), TEXT("switch"));
		Statement->SetObjectField(
			TEXT("governingExpression"),
			LocalReference(*GoverningParameter));
		Statement->SetStringField(
			TEXT("expectedGoverningTypeId"),
			GoverningParameter->TypeId);
		Statement->SetArrayField(
			TEXT("sections"),
			{
				MakeShared<FJsonValueObject>(MakeSection(FirstLabel)),
				MakeShared<FJsonValueObject>(MakeSection(DefaultLabel)),
			});
	}
	else if (TemplateId == TEXT("flow.branch") || TemplateId == TEXT("flow.while") ||
		TemplateId == TEXT("flow.doWhile"))
	{
		const FFinareAuthoringPort* Type = FindTypePort(Function, TEXT("bool"));
		if (Type == nullptr)
		{
			OutError = TEXT("This function has no bound bool type for structured control flow.");
			return false;
		}
		const FString StatementKind = TemplateId == TEXT("flow.branch")
			                              ? TEXT("if")
			                              : TemplateId == TEXT("flow.doWhile")
			                              ? TEXT("doWhile")
			                              : TEXT("while");
		Statement->SetStringField(TEXT("statement"), StatementKind);
		const TSharedRef<FJsonObject> Condition = MakeShared<FJsonObject>();
		Condition->SetStringField(TEXT("expression"), TEXT("literal"));
		Condition->SetStringField(TEXT("valueText"), TEXT("true"));
		Condition->SetStringField(TEXT("expectedTypeId"), Type->TypeId);
		Statement->SetObjectField(TEXT("condition"), Condition);
	}
	else if (TemplateId == TEXT("flow.break") || TemplateId == TEXT("flow.continue"))
	{
		const bool bContinue = TemplateId == TEXT("flow.continue");
		const TArray<FString> AllowedKinds = bContinue
			                                     ? TArray<FString>{TEXT("loop")}
			                                     : TArray<FString>{TEXT("loop"), TEXT("switch")};
		if (FindNearestEnclosingRegion(Function, BlockRegion, AllowedKinds) == nullptr)
		{
			OutError = bContinue
				           ? TEXT("Continue requires a selected block inside a loop region.")
				           : TEXT("Break requires a selected block inside a loop or switch region.");
			return false;
		}
		Statement->SetStringField(
			TEXT("statement"),
			bContinue ? TEXT("continue") : TEXT("break"));
	}
	else if (TemplateId == TEXT("flow.for"))
	{
		const FFinareAuthoringPort* IntType = FindTypePort(Function, TEXT("int"));
		const FFinareAuthoringPort* BoolType = FindTypePort(Function, TEXT("bool"));
		if (IntType == nullptr || BoolType == nullptr)
		{
			OutError = TEXT("For Loop requires bound int and bool types in the active function.");
			return false;
		}

		const FString VariableName =
			FString::Printf(TEXT("graphIndex%d"), BlockRegion.DirectStatementIds.Num() + 1);
		const auto MakeForLocal = [&VariableName, IntType]()
		{
			const TSharedRef<FJsonObject> Reference = MakeShared<FJsonObject>();
			Reference->SetStringField(TEXT("expression"), TEXT("forLocalReference"));
			Reference->SetNumberField(TEXT("variableIndex"), 0);
			Reference->SetStringField(TEXT("expectedName"), VariableName);
			Reference->SetStringField(TEXT("expectedTypeId"), IntType->TypeId);
			return Reference;
		};
		const auto MakeIntLiteral = [IntType](const FString& Value)
		{
			const TSharedRef<FJsonObject> Literal = MakeShared<FJsonObject>();
			Literal->SetStringField(TEXT("expression"), TEXT("literal"));
			Literal->SetStringField(TEXT("valueText"), Value);
			Literal->SetStringField(TEXT("expectedTypeId"), IntType->TypeId);
			return Literal;
		};

		const TSharedRef<FJsonObject> Variable = MakeShared<FJsonObject>();
		Variable->SetStringField(TEXT("name"), VariableName);
		Variable->SetObjectField(TEXT("initializer"), MakeIntLiteral(TEXT("0")));
		Variable->SetStringField(TEXT("expectedTypeId"), IntType->TypeId);
		const TSharedRef<FJsonObject> Declaration = MakeShared<FJsonObject>();
		Declaration->SetStringField(TEXT("typeName"), TEXT("int"));
		Declaration->SetArrayField(
			TEXT("variables"),
			{MakeShared<FJsonValueObject>(Variable)});

		const TSharedRef<FJsonObject> Condition = MakeShared<FJsonObject>();
		Condition->SetStringField(TEXT("expression"), TEXT("binary"));
		Condition->SetStringField(TEXT("operator"), TEXT("<"));
		Condition->SetObjectField(TEXT("left"), MakeForLocal());
		Condition->SetObjectField(TEXT("right"), MakeIntLiteral(TEXT("1")));
		Condition->SetStringField(TEXT("expectedTypeId"), BoolType->TypeId);

		const TSharedRef<FJsonObject> Incrementor = MakeShared<FJsonObject>();
		Incrementor->SetObjectField(TEXT("operand"), MakeForLocal());
		Incrementor->SetStringField(TEXT("operator"), TEXT("++"));
		Incrementor->SetBoolField(TEXT("isPostfix"), true);
		Incrementor->SetStringField(TEXT("expectedTypeId"), IntType->TypeId);

		Statement->SetStringField(TEXT("statement"), TEXT("for"));
		Statement->SetObjectField(TEXT("declaration"), Declaration);
		Statement->SetArrayField(TEXT("initializers"), {});
		Statement->SetObjectField(TEXT("condition"), Condition);
		Statement->SetArrayField(
			TEXT("incrementors"),
			{MakeShared<FJsonValueObject>(Incrementor)});
	}
	else if (TemplateId == TEXT("flow.return"))
	{
		if (!Next.IsEmpty() && Function.FindAction(Next) != nullptr &&
			Function.FindAction(Next)->GraphKind == TEXT("return"))
		{
			OutError = TEXT("The selected block already ends with a return node.");
			return false;
		}
		const FFinareAuthoringPort* ReturnType = nullptr;
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			if (Action.GraphKind == TEXT("return"))
			{
				ReturnType = Action.FindPort(TEXT("value"), TEXT("input"));
				if (ReturnType != nullptr)
				{
					break;
				}
			}
		}
		if (ReturnType == nullptr || ReturnType->TypeId.IsEmpty())
		{
			OutError = TEXT("A typed return template requires a bound non-void return type.");
			return false;
		}
		Statement->SetStringField(TEXT("statement"), TEXT("return"));
		Statement->SetStringField(TEXT("expectedReturnTypeId"), ReturnType->TypeId);
		const TSharedRef<FJsonObject> Expression = MakeShared<FJsonObject>();
		Expression->SetStringField(TEXT("expression"), TEXT("default"));
		Expression->SetStringField(TEXT("typeName"), ReturnType->TypeDisplayName);
		Expression->SetStringField(TEXT("expectedTypeId"), ReturnType->TypeId);
		Statement->SetObjectField(TEXT("expression"), Expression);
	}
	else
	{
		OutError = FString::Printf(TEXT("Unknown graph node template '%s'."), *TemplateId);
		return false;
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("insertStatement"));
	Operation->SetStringField(TEXT("targetNodeId"), BlockRegion.SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	Operation->SetObjectField(TEXT("newStatement"), Statement);
	return SerializeRoot(MakePatchRoot(Document, Operation), OutPatchJson, OutError, TEXT("the node insertion patch"));
}

bool FFinareAuthoringSurfaceReader::BuildSwitchSectionInsertionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringAction& SwitchStatement,
	const FString& LabelText,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringPort* GoverningType =
		SwitchStatement.FindPort(TEXT("value"), TEXT("input"));
	const FFinareAuthoringRegion* SwitchRegion = nullptr;
	TArray<FSwitchSectionContext> Sections;
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) ||
		!IsSemanticId(SwitchStatement.Id) || GoverningType == nullptr ||
		!IsSemanticId(GoverningType->TypeId) ||
		!ResolveSwitchSections(
			Function,
			SwitchStatement,
			SwitchRegion,
			Sections,
			OutError))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("A switch section insertion requires an exact switch and governing type.");
		}
		return false;
	}

	TSharedPtr<FJsonObject> Label;
	if (!FSwitchPatternTextParser(Function, GoverningType->TypeId)
		.BuildLabel(LabelText, Label, OutError))
	{
		return false;
	}
	FString LabelKind;
	Label->TryGetStringField(TEXT("label"), LabelKind);
	const bool bDefault = LabelKind == TEXT("default");
	if (bDefault && Sections.ContainsByPredicate([](const FSwitchSectionContext& Section)
	{
		return Section.bHasDefault;
	}))
	{
		OutError = TEXT("This switch already owns a default section.");
		return false;
	}

	int32 InsertionIndex = Sections.Num();
	if (!bDefault)
	{
		const int32 DefaultIndex = Sections.IndexOfByPredicate(
			[](const FSwitchSectionContext& Section)
			{
				return Section.bHasDefault;
			});
		if (DefaultIndex != INDEX_NONE)
		{
			InsertionIndex = DefaultIndex;
		}
	}
	const FString Previous = InsertionIndex > 0
		                         ? Sections[InsertionIndex - 1].SectionId
		                         : FString();
	const FString Next = InsertionIndex < Sections.Num()
		                     ? Sections[InsertionIndex].SectionId
		                     : FString();

	const TSharedRef<FJsonObject> NewSection = MakeShared<FJsonObject>();
	NewSection->SetArrayField(
		TEXT("labels"),
		{MakeShared<FJsonValueObject>(Label)});
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("insertSwitchSection"));
	Operation->SetStringField(TEXT("targetNodeId"), SwitchStatement.Id);
	SetOptionalId(Operation, TEXT("expectedPreviousSectionId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSectionId"), Next);
	Operation->SetObjectField(TEXT("newSection"), NewSection);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the switch-section insertion patch"));
}

bool FFinareAuthoringSurfaceReader::BuildSwitchSectionReplacementPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringAction& CaseLabel,
	const FString& LabelText,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAction* SwitchStatement = nullptr;
	TArray<FSwitchSectionContext> Sections;
	int32 SectionIndex = INDEX_NONE;
	if (!ResolveSwitchSectionForLabel(
		Function,
		CaseLabel,
		SwitchStatement,
		Sections,
		SectionIndex,
		OutError))
	{
		return false;
	}
	const FFinareAuthoringPort* GoverningType =
		SwitchStatement->FindPort(TEXT("value"), TEXT("input"));
	if (GoverningType == nullptr || !IsSemanticId(GoverningType->TypeId))
	{
		OutError = TEXT("The switch no longer exposes its exact governing type.");
		return false;
	}

	TSharedPtr<FJsonObject> Label;
	if (!FSwitchPatternTextParser(Function, GoverningType->TypeId)
		.BuildLabel(LabelText, Label, OutError))
	{
		return false;
	}
	FString LabelKind;
	Label->TryGetStringField(TEXT("label"), LabelKind);
	if (LabelKind == TEXT("default") && Sections.ContainsByPredicate(
		[SectionIndex, &Sections](const FSwitchSectionContext& Section)
		{
			return &Section != &Sections[SectionIndex] && Section.bHasDefault;
		}))
	{
		OutError = TEXT("Another section already owns the switch default label.");
		return false;
	}

	const FSwitchSectionContext& Section = Sections[SectionIndex];
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("replaceSwitchSection"));
	Operation->SetStringField(TEXT("targetNodeId"), Section.SectionId);
	Operation->SetStringField(TEXT("expectedSwitchStatementId"), SwitchStatement->Id);
	Operation->SetArrayField(TEXT("expectedLabelIds"), JsonIds(Section.Labels));
	Operation->SetArrayField(
		TEXT("newLabels"),
		{MakeShared<FJsonValueObject>(Label)});
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the switch-section replacement patch"));
}

bool FFinareAuthoringSurfaceReader::BuildSwitchSectionMovePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringAction& CaseLabel,
	int32 Direction,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAction* SwitchStatement = nullptr;
	TArray<FSwitchSectionContext> Sections;
	int32 SectionIndex = INDEX_NONE;
	if ((Direction != -1 && Direction != 1) ||
		!ResolveSwitchSectionForLabel(
			Function,
			CaseLabel,
			SwitchStatement,
			Sections,
			SectionIndex,
			OutError))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("A switch section can move only one slot up or down.");
		}
		return false;
	}
	const int32 DestinationIndex = SectionIndex + Direction;
	if (!Sections.IsValidIndex(DestinationIndex))
	{
		OutError = Direction < 0
			           ? TEXT("This switch section is already first.")
			           : TEXT("This switch section is already last.");
		return false;
	}

	const FSwitchSectionContext& Section = Sections[SectionIndex];
	const FString SourcePrevious = SectionIndex > 0
		                               ? Sections[SectionIndex - 1].SectionId
		                               : FString();
	const FString SourceNext = SectionIndex + 1 < Sections.Num()
		                           ? Sections[SectionIndex + 1].SectionId
		                           : FString();
	TArray<FString> Remaining;
	for (const FSwitchSectionContext& Candidate : Sections)
	{
		if (Candidate.SectionId != Section.SectionId)
		{
			Remaining.Add(Candidate.SectionId);
		}
	}
	const FString DestinationPrevious = DestinationIndex > 0
		                                    ? Remaining[DestinationIndex - 1]
		                                    : FString();
	const FString DestinationNext = DestinationIndex < Remaining.Num()
		                                ? Remaining[DestinationIndex]
		                                : FString();

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("moveSwitchSection"));
	Operation->SetStringField(TEXT("targetNodeId"), Section.SectionId);
	Operation->SetStringField(TEXT("expectedSwitchStatementId"), SwitchStatement->Id);
	SetOptionalId(
		Operation,
		TEXT("expectedSourcePreviousSectionId"),
		SourcePrevious);
	SetOptionalId(Operation, TEXT("expectedSourceNextSectionId"), SourceNext);
	SetOptionalId(
		Operation,
		TEXT("expectedDestinationPreviousSectionId"),
		DestinationPrevious);
	SetOptionalId(
		Operation,
		TEXT("expectedDestinationNextSectionId"),
		DestinationNext);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the switch-section move patch"));
}

bool FFinareAuthoringSurfaceReader::BuildSwitchSectionDeletionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringAction& CaseLabel,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAction* SwitchStatement = nullptr;
	TArray<FSwitchSectionContext> Sections;
	int32 SectionIndex = INDEX_NONE;
	if (!ResolveSwitchSectionForLabel(
		Function,
		CaseLabel,
		SwitchStatement,
		Sections,
		SectionIndex,
		OutError))
	{
		return false;
	}
	if (Sections.Num() <= 1)
	{
		OutError = TEXT("A switch must retain at least one section.");
		return false;
	}

	const FSwitchSectionContext& Section = Sections[SectionIndex];
	const FString Previous = SectionIndex > 0
		                         ? Sections[SectionIndex - 1].SectionId
		                         : FString();
	const FString Next = SectionIndex + 1 < Sections.Num()
		                     ? Sections[SectionIndex + 1].SectionId
		                     : FString();
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("deleteSwitchSection"));
	Operation->SetStringField(TEXT("targetNodeId"), Section.SectionId);
	Operation->SetStringField(TEXT("expectedSwitchStatementId"), SwitchStatement->Id);
	SetOptionalId(Operation, TEXT("expectedPreviousSectionId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSectionId"), Next);
	Operation->SetArrayField(TEXT("expectedLabelIds"), JsonIds(Section.Labels));
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the switch-section deletion patch"));
}

bool FFinareAuthoringSurfaceReader::BuildMemberInvocationInsertionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringRegion& BlockRegion,
	const FFinareAuthoringParameter& Receiver,
	const FString& MemberName,
	const FString& ResultTypeName,
	const FString& ResultTypeId,
	const TArray<FFinareAuthoringParameter>& Arguments,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	FString Previous;
	FString Next;
	if (!GetInsertionGap(Function, BlockRegion, Previous, Next) ||
		!IsSemanticId(Receiver.Id) || !IsSemanticId(Receiver.TypeId) ||
		!IsSemanticId(ResultTypeId) || MemberName.IsEmpty() || ResultTypeName.IsEmpty() ||
		Arguments.ContainsByPredicate([](const FFinareAuthoringParameter& Argument)
		{
			return Argument.Id.IsEmpty() || Argument.TypeId.IsEmpty();
		}))
	{
		OutError = TEXT("The reflected call requires a block, typed receiver/result, and typed arguments.");
		return false;
	}

	const TSharedRef<FJsonObject> Invocation = MakeShared<FJsonObject>();
	Invocation->SetStringField(TEXT("expression"), TEXT("memberInvocation"));
	Invocation->SetObjectField(TEXT("receiver"), LocalReference(Receiver));
	Invocation->SetStringField(TEXT("memberName"), MemberName);
	TArray<TSharedPtr<FJsonValue>> JsonArguments;
	for (const FFinareAuthoringParameter& Argument : Arguments)
	{
		JsonArguments.Add(MakeShared<FJsonValueObject>(LocalReference(Argument)));
	}
	Invocation->SetArrayField(TEXT("arguments"), MoveTemp(JsonArguments));
	Invocation->SetStringField(TEXT("expectedTypeId"), ResultTypeId);

	const TSharedRef<FJsonObject> Statement = MakeShared<FJsonObject>();
	Statement->SetStringField(TEXT("statement"), TEXT("localDeclaration"));
	Statement->SetStringField(TEXT("name"),
	                          FString::Printf(TEXT("apiResult%d"), BlockRegion.DirectStatementIds.Num() + 1));
	Statement->SetStringField(TEXT("typeName"), ResultTypeName);
	Statement->SetObjectField(TEXT("initializer"), Invocation);
	Statement->SetStringField(TEXT("expectedTypeId"), ResultTypeId);

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("insertStatement"));
	Operation->SetStringField(TEXT("targetNodeId"), BlockRegion.SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	Operation->SetObjectField(TEXT("newStatement"), Statement);
	return SerializeRoot(MakePatchRoot(Document, Operation), OutPatchJson, OutError,
	                     TEXT("the reflected call insertion patch"));
}

bool FFinareAuthoringSurfaceReader::BuildMemberAccessInsertionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringRegion& BlockRegion,
	const FFinareAuthoringParameter& Receiver,
	const FString& MemberName,
	const FString& ResultTypeName,
	const FString& ResultTypeId,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	FString Previous;
	FString Next;
	if (!GetInsertionGap(Function, BlockRegion, Previous, Next) ||
		!IsSemanticId(Receiver.Id) || !IsSemanticId(Receiver.TypeId) ||
		!IsSemanticId(ResultTypeId) || MemberName.IsEmpty() || ResultTypeName.IsEmpty())
	{
		OutError = TEXT("The reflected property requires a block and typed receiver/result.");
		return false;
	}

	const TSharedRef<FJsonObject> Access = MakeShared<FJsonObject>();
	Access->SetStringField(TEXT("expression"), TEXT("memberAccess"));
	Access->SetObjectField(TEXT("receiver"), LocalReference(Receiver));
	Access->SetStringField(TEXT("memberName"), MemberName);
	Access->SetStringField(TEXT("expectedTypeId"), ResultTypeId);

	const TSharedRef<FJsonObject> Statement = MakeShared<FJsonObject>();
	Statement->SetStringField(TEXT("statement"), TEXT("localDeclaration"));
	Statement->SetStringField(TEXT("name"),
	                          FString::Printf(TEXT("propertyValue%d"), BlockRegion.DirectStatementIds.Num() + 1));
	Statement->SetStringField(TEXT("typeName"), ResultTypeName);
	Statement->SetObjectField(TEXT("initializer"), Access);
	Statement->SetStringField(TEXT("expectedTypeId"), ResultTypeId);

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("insertStatement"));
	Operation->SetStringField(TEXT("targetNodeId"), BlockRegion.SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	Operation->SetObjectField(TEXT("newStatement"), Statement);
	return SerializeRoot(MakePatchRoot(Document, Operation), OutPatchJson, OutError,
	                     TEXT("the reflected property insertion patch"));
}

