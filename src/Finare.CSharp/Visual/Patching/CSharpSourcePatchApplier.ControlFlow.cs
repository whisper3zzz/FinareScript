using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;
using Finare.Core;
using Finare.Core.Hir;
using Finare.Graph;
using Finare.Semantics;

namespace Finare.CSharp;

public sealed partial class CSharpSourcePatchApplier
{
    private static OperationPlan PlanCallableExtraction(
        ExtractCallablePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }
        if (target is not HirStatement firstStatement ||
            !patchIndex.TryGetStatement(
                firstStatement.Id,
                out HirPatchIndex.StatementLocation? firstLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "the first statement of an extracted range");
        }

        HirMethodDeclaration containingMethod = firstLocation!.Method;
        HirBlockStatement parentBlock = firstLocation.ParentBlock;
        int firstIndex = firstLocation.Index;
        int rangeCount = operation.ExpectedStatementIds.Count;
        if (containingMethod.Id != operation.ExpectedContainingMethodId ||
            parentBlock.Id != operation.ExpectedParentBlockId ||
            firstIndex + rangeCount > parentBlock.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The callable extraction range no longer belongs to its expected method and block.",
                firstStatement);
        }
        HirStatement[] selectedStatements = parentBlock.Statements
            .Skip(firstIndex)
            .Take(rangeCount)
            .ToArray();
        SemanticId? actualPrevious = firstIndex == 0
            ? null
            : parentBlock.Statements[firstIndex - 1].Id;
        int nextIndex = firstIndex + rangeCount;
        SemanticId? actualNext = nextIndex == parentBlock.Statements.Count
            ? null
            : parentBlock.Statements[nextIndex].Id;
        if (!selectedStatements.Select(static statement => statement.Id)
                .SequenceEqual(operation.ExpectedStatementIds) ||
            actualPrevious != operation.ExpectedPreviousSiblingId ||
            actualNext != operation.ExpectedNextSiblingId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The callable extraction range or its outer sibling gaps changed. Refresh before extracting.",
                firstStatement);
        }
        if (containingMethod.IsAsync || selectedStatements
                .SelectMany(static statement => statement.DescendantsAndSelf())
                .Any(static node => node is HirAwaitExpression))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "Callable extraction does not move async/await state-machine boundaries in this protocol version.",
                firstStatement);
        }
        if (!SyntaxFacts.IsValidIdentifier(operation.MethodName) ||
            SyntaxFacts.GetKeywordKind(operation.MethodName) != SyntaxKind.None)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.NameConflict,
                $"Extracted method name '{operation.MethodName}' is not a valid non-keyword C# identifier.",
                firstStatement);
        }

        if (!TryFindEditableStatementContainer(
                documents,
                parentBlock,
                out ParsedDocument? sourceDocument,
                out EditableStatementContainer? sourceContainer) ||
            sourceContainer!.Statements.Count != parentBlock.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "Callable extraction requires an explicit block or switch-section statement container.",
                firstStatement);
        }
        if (sourceDocument!.Source.IdentitySidecar is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                "Callable extraction requires a .usids sidecar so moved nodes and caller definitions keep identity.",
                firstStatement);
        }

        StatementSyntax[] sourceSyntax = sourceContainer.Statements
            .Skip(firstIndex)
            .Take(rangeCount)
            .ToArray();
        if (sourceSyntax.Length != selectedStatements.Length ||
            sourceSyntax.Any(static statement => statement.ContainsDirectives) ||
            HasEscapingCallableControlTransfer(sourceSyntax))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "The selected range contains directives or a return/break/continue that would escape the extracted callable.",
                firstStatement);
        }

        HashSet<SemanticId> selectedNodeIds = selectedStatements
            .SelectMany(static statement => statement.DescendantsAndSelf())
            .Select(static node => node.Id)
            .ToHashSet();
        HashSet<SemanticId> selectedDefinitionIds = selectedStatements
            .SelectMany(static statement => statement.DescendantsAndSelf())
            .Where(static node => node is HirVariableDeclarationStatement or
                HirForVariableDeclarator or HirForEachVariable or HirPatternVariable)
            .Select(static node => node.Id)
            .ToHashSet();

        var externalDefinitions = new Dictionary<SemanticId, HirNode>();
        foreach (HirExpression expression in selectedStatements
                     .SelectMany(static statement => statement.DescendantsAndSelf())
                     .OfType<HirExpression>())
        {
            if (useDefinitionIndex.TryGetReferencedDefinition(expression, out HirNode? definition) &&
                definition is not null && !selectedDefinitionIds.Contains(definition.Id))
            {
                externalDefinitions.TryAdd(definition.Id, definition);
            }
        }
        if (externalDefinitions.Count > 16)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "An extracted callable is bounded to at most 16 inferred input parameters.",
                firstStatement);
        }

        var mutatedExternalDefinitions = new HashSet<SemanticId>();
        foreach (HirAssignmentExpression assignment in selectedStatements
                     .SelectMany(static statement => statement.DescendantsAndSelf())
                     .OfType<HirAssignmentExpression>())
        {
            if (assignment.Target is HirIdentifierExpression identifier &&
                useDefinitionIndex.TryGetReferencedDefinition(identifier, out HirNode? definition) &&
                definition is not null && !selectedDefinitionIds.Contains(definition.Id))
            {
                mutatedExternalDefinitions.Add(definition.Id);
            }
        }
        foreach (HirUnaryExpression mutation in selectedStatements
                     .SelectMany(static statement => statement.DescendantsAndSelf())
                     .OfType<HirUnaryExpression>()
                     .Where(static unary => unary.Operator is "++" or "--"))
        {
            if (mutation.Operand is HirIdentifierExpression identifier &&
                useDefinitionIndex.TryGetReferencedDefinition(identifier, out HirNode? definition) &&
                definition is not null && !selectedDefinitionIds.Contains(definition.Id))
            {
                mutatedExternalDefinitions.Add(definition.Id);
            }
        }

        HirVariableDeclarationStatement[] liveSelectedLocals = selectedStatements
            .OfType<HirVariableDeclarationStatement>()
            .Where(local => useDefinitionIndex.GetUses(local.Id)
                .Any(use => !selectedNodeIds.Contains(use.Id)))
            .ToArray();
        HirNode[] liveMutatedExternals = mutatedExternalDefinitions
            .Where(id => useDefinitionIndex.GetUses(id)
                .Any(use => !selectedNodeIds.Contains(use.Id)))
            .Select(id => externalDefinitions[id])
            .ToArray();
        HirNode[] outputCandidates = liveSelectedLocals.Cast<HirNode>()
            .Concat(liveMutatedExternals)
            .DistinctBy(static node => node.Id)
            .ToArray();
        if (outputCandidates.Length > 1)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "The selected range has multiple live outputs. Narrow the selection or introduce one aggregate result before extracting.",
                firstStatement);
        }

        var inputs = new List<CallableValue>(externalDefinitions.Count);
        foreach (HirNode definition in externalDefinitions.Values
                     .OrderBy(static definition => definition.Span.Start.Line)
                     .ThenBy(static definition => definition.Span.Start.Column)
                     .ThenBy(static definition => definition.Id.Value, StringComparer.Ordinal))
        {
            if (!TryDescribeCallableValue(definition, boundNodes, types, out CallableValue? value))
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                    $"External value '{definition.Id}' cannot become a graph-safe callable parameter.",
                    definition);
            }
            inputs.Add(value!);
        }

        CallableValue? output = null;
        if (outputCandidates.Length == 1 &&
            !TryDescribeCallableValue(outputCandidates[0], boundNodes, types, out output))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                $"Live output '{outputCandidates[0].Id}' cannot become a graph-safe callable result.",
                outputCandidates[0]);
        }

        if (!TryPrepareTypeMutation(
                documents,
                containingMethod,
                out ParsedDocument? document,
                out TypeDeclarationSyntax? originalType,
                out TypeDeclarationSyntax? annotatedType,
                out MethodDeclarationSyntax? annotatedMethod,
                out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? identityAnnotations,
                out List<PendingPin>? typePins,
                out string? identityFailure))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure ?? "Callable extraction could not pin the containing type.",
                firstStatement);
        }
        if (originalType!.Members.OfType<MethodDeclarationSyntax>()
            .Any(method => string.Equals(
                method.Identifier.ValueText,
                operation.MethodName,
                StringComparison.Ordinal)))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.NameConflict,
                $"Containing type already declares a method named '{operation.MethodName}'.",
                firstStatement);
        }
        if (!identityAnnotations!.TryGetValue(
                parentBlock.Id,
                out SyntaxAnnotation? parentAnnotation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                "Callable extraction could not pin the source statement container.",
                firstStatement);
        }

        ParsedDocument mutationDocument = document!;
        TypeDeclarationSyntax mutationType = annotatedType!;
        MethodDeclarationSyntax mutationMethod = annotatedMethod!;

        SyntaxNode annotatedContainerSyntax = mutationType
            .GetAnnotatedNodes(parentAnnotation)
            .Single();
        if (!TryCreateEditableStatementContainer(
                annotatedContainerSyntax,
                out EditableStatementContainer? annotatedContainer))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "The extraction source is no longer an explicit editable statement container.",
                firstStatement);
        }

        List<StatementSyntax> movedStatements = annotatedContainer!.Statements
            .Skip(firstIndex)
            .Take(rangeCount)
            .ToList();
        bool outputIsSelectedLocal = output is not null && selectedDefinitionIds.Contains(output.Id);
        SyntaxAnnotation? retainedOutputAnnotation = null;
        if (outputIsSelectedLocal)
        {
            if (!identityAnnotations.TryGetValue(output!.Id, out retainedOutputAnnotation))
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                    "The caller-visible extracted local could not retain its semantic identity.",
                    outputCandidates[0]);
            }
            int localIndex = Array.FindIndex(
                selectedStatements,
                statement => statement.Id == output.Id);
            if (localIndex < 0 || sourceSyntax[localIndex] is not LocalDeclarationStatementSyntax
                {
                    Modifiers.Count: 0,
                    Declaration.Variables.Count: 1,
                })
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                    "A caller-visible extracted local must be one ordinary single-variable declaration.",
                    outputCandidates[0]);
            }
            movedStatements[localIndex] = movedStatements[localIndex]
                .WithoutAnnotations(retainedOutputAnnotation);
        }

        ExpressionSyntax[] callArguments = inputs
            .Select(input => ParseCallableIdentifier(input.Name))
            .ToArray();
        InvocationExpressionSyntax invocation = SyntaxFactory.InvocationExpression(
            SyntaxFactory.IdentifierName(operation.MethodName),
            SyntaxFactory.ArgumentList(SyntaxFactory.SeparatedList(
                callArguments.Select(SyntaxFactory.Argument))));
        StatementSyntax callSite;
        if (output is null)
        {
            callSite = SyntaxFactory.ExpressionStatement(invocation);
        }
        else if (outputIsSelectedLocal)
        {
            int localIndex = Array.FindIndex(
                selectedStatements,
                statement => statement.Id == output.Id);
            LocalDeclarationStatementSyntax originalLocal =
                (LocalDeclarationStatementSyntax)sourceSyntax[localIndex];
            VariableDeclaratorSyntax variable = SyntaxFactory.VariableDeclarator(
                    ParseCallableIdentifierToken(output.Name))
                .WithInitializer(SyntaxFactory.EqualsValueClause(invocation));
            callSite = SyntaxFactory.LocalDeclarationStatement(
                    SyntaxFactory.VariableDeclaration(
                        originalLocal.Declaration.Type.WithoutTrivia(),
                        SyntaxFactory.SingletonSeparatedList(variable)))
                .WithAdditionalAnnotations(retainedOutputAnnotation!);
        }
        else
        {
            callSite = SyntaxFactory.ExpressionStatement(SyntaxFactory.AssignmentExpression(
                SyntaxKind.SimpleAssignmentExpression,
                ParseCallableIdentifier(output.Name),
                invocation));
        }
        callSite = callSite.NormalizeWhitespace(
                indentation: "    ",
                eol: GetEndOfLine(document!))
            .WithoutLeadingTrivia()
            .WithoutTrailingTrivia();
        InsertionFormatting callerFormatting = GetInsertionFormatting(
            document!,
            sourceContainer,
            firstIndex);
        callSite = FormatInsertedStatement(callSite, callerFormatting);

        var callerStatements = annotatedContainer.Statements.ToList();
        callerStatements.RemoveRange(firstIndex, rangeCount);
        callerStatements.Insert(firstIndex, callSite);
        SyntaxNode replacementContainer = annotatedContainer.WithStatements(
            SyntaxFactory.List(callerStatements));
        MethodDeclarationSyntax replacementMethod = mutationMethod.ReplaceNode(
            annotatedContainer.Syntax,
            replacementContainer);

        string memberIndentation = GetLineIndentation(mutationDocument, originalType.Members
            .OfType<MethodDeclarationSyntax>()
            .Single(method => RoslynSourceSpan.FromNode(
                method,
                mutationDocument.Source.LogicalPath) == containingMethod.Span));
        string bodyIndentation = memberIndentation + "    ";
        string endOfLine = GetEndOfLine(mutationDocument);
        for (int index = 0; index < movedStatements.Count; index++)
        {
            string sourceIndentation = GetLineIndentation(mutationDocument, sourceSyntax[index]);
            movedStatements[index] = ShiftStatementIndentation(
                movedStatements[index],
                sourceIndentation,
                bodyIndentation);
        }
        if (output is not null)
        {
            StatementSyntax returnStatement = FormatInsertedStatement(
                SyntaxFactory.ReturnStatement(ParseCallableIdentifier(output.Name))
                    .NormalizeWhitespace(
                        indentation: "    ",
                        eol: endOfLine)
                    .WithoutLeadingTrivia()
                    .WithoutTrailingTrivia(),
                new InsertionFormatting(bodyIndentation, endOfLine));
            movedStatements.Add(returnStatement);
        }

        string parameterText = string.Join(", ", inputs.Select(input =>
            $"{input.TypeName} {EscapeCallableIdentifier(input.Name)}"));
        string returnType = output?.TypeName ?? "void";
        string staticModifier = containingMethod.IsStatic ? "static " : string.Empty;
        string helperText = endOfLine + memberIndentation + "[Visual]" + endOfLine +
            memberIndentation + $"private {staticModifier}{returnType} {operation.MethodName}" +
            $"({parameterText})" + endOfLine + memberIndentation + "{" + endOfLine +
            memberIndentation + "}" + endOfLine;
        MemberDeclarationSyntax? parsedMember = SyntaxFactory.ParseMemberDeclaration(
            helperText,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (parsedMember is not MethodDeclarationSyntax { Body: not null } helperMethod ||
            helperMethod.ContainsDiagnostics)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "The inferred callable signature could not be represented as valid C# source.",
                firstStatement);
        }
        helperMethod = helperMethod.WithBody(helperMethod.Body.WithStatements(
            SyntaxFactory.List(movedStatements)));

        TypeDeclarationSyntax callerType = mutationType.ReplaceNode(
            mutationMethod,
            replacementMethod);
        int callerMemberIndex = callerType.Members
            .Select((member, index) => (member, index))
            .Where(item => item.member.GetAnnotations(PatchLocatorAnnotationKind)
                .Any(annotation => string.Equals(
                    annotation.Data,
                    containingMethod.Id.Value,
                    StringComparison.Ordinal)))
            .Select(static item => item.index)
            .DefaultIfEmpty(-1)
            .Single();
        if (callerMemberIndex == -1)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                "The containing method could not be replaced inside its declaring type.",
                firstStatement);
        }
        TypeDeclarationSyntax replacementType = callerType.WithMembers(
            callerType.Members.Insert(callerMemberIndex + 1, helperMethod));
        return SuccessPlan(mutationDocument, new PendingReplacement(
            mutationDocument.Source.LogicalPath,
            originalType,
            replacementType,
            FilterPinsForSyntax(replacementType, typePins!)));
    }

    private static OperationPlan PlanStatementCollapse(
        CollapseStatementRangePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }
        if (target is not HirStatement firstStatement ||
            !patchIndex.TryGetStatement(
                firstStatement.Id,
                out HirPatchIndex.StatementLocation? firstLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "the first statement of a collapsible range");
        }

        HirBlockStatement parentBlock = firstLocation!.ParentBlock;
        int firstIndex = firstLocation.Index;
        int rangeCount = operation.ExpectedStatementIds.Count;
        SemanticId? actualPrevious = firstIndex == 0
            ? null
            : parentBlock.Statements[firstIndex - 1].Id;
        int nextIndex = firstIndex + rangeCount;
        SemanticId? actualNext = nextIndex < parentBlock.Statements.Count
            ? parentBlock.Statements[nextIndex].Id
            : null;
        if (parentBlock.Id != operation.ExpectedParentBlockId ||
            nextIndex > parentBlock.Statements.Count ||
            !parentBlock.Statements
                .Skip(firstIndex)
                .Take(rangeCount)
                .Select(static statement => statement.Id)
                .SequenceEqual(operation.ExpectedStatementIds) ||
            actualPrevious != operation.ExpectedPreviousSiblingId ||
            actualNext != operation.ExpectedNextSiblingId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The statement range or its outer sibling gap changed after the Surface was " +
                "generated. Refresh the graph before collapsing the selection.",
                firstStatement);
        }

        if (rangeCount < 2)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidRegionCollapse,
                "Collapse requires at least two consecutive statements; use ordinary statement " +
                "editing for a one-node selection.",
                firstStatement);
        }

        if (!TryFindEditableStatementContainer(
                documents,
                parentBlock,
                out ParsedDocument? sourceDocument,
                out EditableStatementContainer? sourceContainer) ||
            sourceContainer!.Statements.Count != parentBlock.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidRegionCollapse,
                "Statement collapse requires an explicit C# block or switch-section body whose " +
                "statement order still matches the analyzed HIR.",
                firstStatement);
        }

        if (!TryPrepareMethodMutation(
                documents,
                firstLocation.Method,
                out ParsedDocument? document,
                out MethodDeclarationSyntax? originalMethod,
                out MethodDeclarationSyntax? annotatedMethod,
                out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? identityAnnotations,
                out List<PendingPin>? methodPins,
                out string? identityFailure) ||
            !identityAnnotations!.TryGetValue(
                parentBlock.Id,
                out SyntaxAnnotation? parentAnnotation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure ??
                    "Statement collapse could not pin the parent block and selected statement " +
                    "subtrees in the persistent identity sidecar.",
                firstStatement);
        }

        ParsedDocument resolvedDocument = document!;
        SyntaxNode annotatedParentSyntax = annotatedMethod!
            .GetAnnotatedNodes(parentAnnotation)
            .Single();
        if (!TryCreateEditableStatementContainer(
                annotatedParentSyntax,
                out EditableStatementContainer? annotatedParent))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidRegionCollapse,
                "The collapse target is no longer an explicit statement container.",
                firstStatement);
        }

        InsertionFormatting formatting = GetInsertionFormatting(
            resolvedDocument,
            sourceContainer,
            firstIndex);
        string nestedIndentation = formatting.Indentation + "    ";
        List<StatementSyntax> selected = annotatedParent!.Statements
            .Skip(firstIndex)
            .Take(rangeCount)
            .Select(statement => ShiftStatementIndentation(
                statement,
                formatting.Indentation,
                nestedIndentation))
            .ToList();
        BlockSyntax collapsedBlock = SyntaxFactory.Block(
            SyntaxFactory.Token(SyntaxKind.OpenBraceToken)
                .WithLeadingTrivia(SyntaxFactory.Whitespace(formatting.Indentation))
                .WithTrailingTrivia(SyntaxFactory.EndOfLine(formatting.EndOfLine)),
            SyntaxFactory.List(selected),
            SyntaxFactory.Token(SyntaxKind.CloseBraceToken)
                .WithLeadingTrivia(SyntaxFactory.Whitespace(formatting.Indentation))
                .WithTrailingTrivia(SyntaxFactory.EndOfLine(formatting.EndOfLine)));
        var parentStatements = annotatedParent.Statements.ToList();
        parentStatements.RemoveRange(firstIndex, rangeCount);
        parentStatements.Insert(firstIndex, collapsedBlock);
        SyntaxNode replacementParent = annotatedParent.WithStatements(
            SyntaxFactory.List(parentStatements));
        SyntaxNode replacementMethod = annotatedMethod.ReplaceNode(
            annotatedParent.Syntax,
            replacementParent);
        return SuccessPlan(resolvedDocument, new PendingReplacement(
            resolvedDocument.Source.LogicalPath,
            originalMethod!,
            replacementMethod,
            FilterPinsForSyntax(replacementMethod, methodPins!)));
    }

    private static OperationPlan PlanBlockExpansion(
        ExpandBlockPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }
        if (target is not HirBlockStatement block ||
            !patchIndex.TryGetStatement(block.Id, out HirPatchIndex.StatementLocation? location))
        {
            return KindMismatch(target, operation.TargetNodeId, "an expandable nested lexical block");
        }
        if (location!.ParentBlock.Id != operation.ExpectedParentBlockId ||
            !StatementSiblingsMatch(
                location,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId) ||
            !block.Statements.Select(static statement => statement.Id)
                .SequenceEqual(operation.ExpectedChildStatementIds))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The lexical block, its children, or its sibling position changed after the " +
                "Surface was generated. Refresh the graph before expanding it.",
                block);
        }

        if (!TryFindEditableStatementContainer(
                documents,
                location.ParentBlock,
                out ParsedDocument? sourceDocument,
                out EditableStatementContainer? sourceContainer) ||
            sourceContainer!.Statements.Count != location.ParentBlock.Statements.Count ||
            !TryFindIdentitySyntax(sourceDocument!, block, out SyntaxNode? blockSyntaxNode) ||
            blockSyntaxNode is not BlockSyntax blockSyntax)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidRegionExpansion,
                "Only an explicit nested C# lexical block can be expanded into its parent.",
                block);
        }
        if (blockSyntax.ContainsDirectives || HasSignificantBraceTrivia(blockSyntax))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidRegionExpansion,
                "A lexical block with preprocessor directives or comments attached to its braces " +
                "cannot be expanded without losing source ownership.",
                block);
        }

        if (!TryPrepareMethodMutation(
                documents,
                location.Method,
                out ParsedDocument? document,
                out MethodDeclarationSyntax? originalMethod,
                out MethodDeclarationSyntax? annotatedMethod,
                out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? identityAnnotations,
                out List<PendingPin>? methodPins,
                out string? identityFailure) ||
            !identityAnnotations!.TryGetValue(
                location.ParentBlock.Id,
                out SyntaxAnnotation? parentAnnotation) ||
            !identityAnnotations.TryGetValue(block.Id, out SyntaxAnnotation? blockAnnotation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure ??
                    "Block expansion could not pin the parent and child statement subtrees in " +
                    "the persistent identity sidecar.",
                block);
        }

        ParsedDocument resolvedDocument = document!;
        SyntaxNode annotatedParentSyntax = annotatedMethod!
            .GetAnnotatedNodes(parentAnnotation)
            .Single();
        BlockSyntax annotatedBlock = annotatedMethod
            .GetAnnotatedNodes(blockAnnotation)
            .OfType<BlockSyntax>()
            .Single();
        if (!TryCreateEditableStatementContainer(
                annotatedParentSyntax,
                out EditableStatementContainer? annotatedParent))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidRegionExpansion,
                "The expanded block parent is no longer an explicit statement container.",
                block);
        }

        InsertionFormatting parentFormatting = GetInsertionFormatting(
            resolvedDocument,
            sourceContainer,
            location.Index);
        string childIndentation = blockSyntax.Statements.Count > 0
            ? GetLineIndentation(sourceDocument!, blockSyntax.Statements[0])
            : parentFormatting.Indentation + "    ";
        List<StatementSyntax> expandedStatements = annotatedBlock.Statements
            .Select(statement => ShiftStatementIndentation(
                statement,
                childIndentation,
                parentFormatting.Indentation))
            .ToList();
        var parentStatements = annotatedParent!.Statements.ToList();
        parentStatements.RemoveAt(location.Index);
        parentStatements.InsertRange(location.Index, expandedStatements);
        SyntaxNode replacementParent = annotatedParent.WithStatements(
            SyntaxFactory.List(parentStatements));
        SyntaxNode replacementMethod = annotatedMethod.ReplaceNode(
            annotatedParent.Syntax,
            replacementParent);
        return SuccessPlan(resolvedDocument, new PendingReplacement(
            resolvedDocument.Source.LogicalPath,
            originalMethod!,
            replacementMethod,
            FilterPinsForSyntax(replacementMethod, methodPins!)));
    }

    private static OperationPlan PlanSwitchSectionInsertion(
        InsertSwitchSectionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirSwitchStatement switchStatement ||
            !patchIndex.TryGetStatement(
                switchStatement.Id,
                out HirPatchIndex.StatementLocation? location) ||
            !patchIndex.TryGetBlock(
                location!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "a switch statement");
        }

        if (!TryGetSwitchSectionInsertionIndex(
                switchStatement.Sections,
                operation.ExpectedPreviousSectionId,
                operation.ExpectedNextSectionId,
                out int sectionIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The switch-section insertion gap changed. Refresh the Surface before editing.",
                switchStatement);
        }

        if (!TryGetSwitchGoverningType(
                switchStatement,
                boundNodes,
                types,
                out TypeDescriptor? governingType))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                "The switch governing expression no longer has one graph-safe semantic type.",
                switchStatement);
        }

        SwitchSectionBuildResult built = BuildSwitchSection(
            operation.NewSection,
            governingType!,
            blockLocation!,
            location.Index,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (built.Syntax is null)
        {
            return DiagnosticPlan(
                built.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                built.DiagnosticMessage ?? "The new switch section is invalid.",
                switchStatement);
        }

        if (operation.NewSection.Labels.Any(static label => label is DefaultSwitchLabelPatch) &&
            switchStatement.Sections.SelectMany(static section => section.Labels)
                .Any(static label => label is HirDefaultSwitchLabel))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                "A switch cannot contain more than one default section.",
                switchStatement);
        }

        if (!TryPrepareSwitchMutation(
                documents,
                switchStatement,
                hirNodes,
                out ParsedDocument? document,
                out SwitchStatementSyntax? originalSyntax,
                out SwitchStatementSyntax? annotatedSyntax,
                out List<PendingPin>? pins,
                out string? identityFailure))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure!,
                switchStatement);
        }

        SwitchSectionSyntax formatted = FormatInsertedSwitchSection(
            document!,
            annotatedSyntax!,
            sectionIndex,
            built.Syntax);
        SwitchStatementSyntax replacement = annotatedSyntax!.WithSections(
            annotatedSyntax.Sections.Insert(sectionIndex, formatted));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalSyntax!,
            replacement,
            FilterPinsForSyntax(replacement, pins!)));
    }

    private static OperationPlan PlanSwitchSectionReplacement(
        ReplaceSwitchSectionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!TryResolveSwitchSection(
                hirNodes,
                operation.TargetNodeId,
                operation.ExpectedSwitchStatementId,
                out HirSwitchStatement? switchStatement,
                out HirSwitchSection? section,
                out int sectionIndex))
        {
            HirNode? target = hirNodes.GetValueOrDefault(operation.TargetNodeId);
            return target is null
                ? MissingTarget(operation.TargetNodeId)
                : KindMismatch(target, operation.TargetNodeId, "a section of the expected switch");
        }

        if (!section!.Labels.Select(static label => label.Id)
            .SequenceEqual(operation.ExpectedLabelIds))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "The switch-section labels changed. Refresh the Surface before relabeling.",
                section);
        }

        int existingDefaultsOutsideSection = switchStatement!.Sections
            .Where(candidate => candidate.Id != section.Id)
            .SelectMany(static candidate => candidate.Labels)
            .Count(static label => label is HirDefaultSwitchLabel);
        if (existingDefaultsOutsideSection > 0 &&
            operation.NewLabels.Any(static label => label is DefaultSwitchLabelPatch))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                "A switch cannot contain more than one default label.",
                section);
        }

        if (!patchIndex.TryGetStatement(
                switchStatement.Id,
                out HirPatchIndex.StatementLocation? location) ||
            !patchIndex.TryGetBlock(
                location!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation) ||
            !TryGetSwitchGoverningType(
                switchStatement,
                boundNodes,
                types,
                out TypeDescriptor? governingType))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                "The switch governing expression no longer has one graph-safe semantic type.",
                switchStatement);
        }

        SwitchSectionBuildResult built = BuildSwitchSection(
            new SwitchSectionPatch(operation.NewLabels),
            governingType!,
            blockLocation!,
            location.Index,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (built.Syntax is null)
        {
            return DiagnosticPlan(
                built.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                built.DiagnosticMessage ?? "The replacement switch labels are invalid.",
                section);
        }

        if (!TryPrepareSwitchMutation(
                documents, switchStatement, hirNodes, out ParsedDocument? document,
                out SwitchStatementSyntax? originalSyntax,
                out SwitchStatementSyntax? annotatedSyntax,
                out List<PendingPin>? pins, out string? identityFailure))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure!,
                switchStatement);
        }

        SwitchSectionSyntax current = annotatedSyntax!.Sections[sectionIndex];
        SwitchSectionSyntax labelsOnly = FormatReplacementSwitchLabels(
            document!,
            current,
            built.Syntax.Labels);
        SwitchSectionSyntax changed = current.WithLabels(labelsOnly.Labels);
        SwitchStatementSyntax replacement = annotatedSyntax!.WithSections(
            annotatedSyntax.Sections.Replace(current, changed));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalSyntax!,
            replacement,
            FilterPinsForSyntax(replacement, pins!)));
    }

    private static OperationPlan PlanSwitchSectionMove(
        MoveSwitchSectionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!TryResolveSwitchSection(
                hirNodes, operation.TargetNodeId, operation.ExpectedSwitchStatementId,
                out HirSwitchStatement? switchStatement, out HirSwitchSection? section,
                out int sectionIndex))
        {
            HirNode? target = hirNodes.GetValueOrDefault(operation.TargetNodeId);
            return target is null
                ? MissingTarget(operation.TargetNodeId)
                : KindMismatch(target, operation.TargetNodeId, "a section of the expected switch");
        }

        if (!SwitchSectionSiblingsMatch(
                switchStatement!,
                sectionIndex,
                operation.ExpectedSourcePreviousSectionId,
                operation.ExpectedSourceNextSectionId))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The source switch-section order changed. Refresh the Surface before moving it.",
                section!);
        }

        HirSwitchSection[] remaining = switchStatement!.Sections
            .Where(candidate => candidate.Id != section!.Id)
            .ToArray();
        if (!TryGetSwitchSectionInsertionIndex(
                remaining,
                operation.ExpectedDestinationPreviousSectionId,
                operation.ExpectedDestinationNextSectionId,
                out int destinationIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The destination switch-section gap changed. Refresh the Surface before moving it.",
                section!);
        }

        var reorderedIds = remaining.Select(static candidate => candidate.Id).ToList();
        reorderedIds.Insert(destinationIndex, section!.Id);
        if (reorderedIds.SequenceEqual(
                switchStatement.Sections.Select(static candidate => candidate.Id)))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                "The switch section already occupies the requested position.",
                section);
        }

        if (!TryPrepareSwitchMutation(
                documents, switchStatement, hirNodes, out ParsedDocument? document,
                out SwitchStatementSyntax? originalSyntax,
                out SwitchStatementSyntax? annotatedSyntax,
                out List<PendingPin>? pins, out string? identityFailure))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure!,
                switchStatement);
        }

        var syntaxSections = annotatedSyntax!.Sections.ToList();
        SwitchSectionSyntax moved = syntaxSections[sectionIndex];
        syntaxSections.RemoveAt(sectionIndex);
        syntaxSections.Insert(destinationIndex, moved);
        SwitchStatementSyntax replacement = annotatedSyntax!.WithSections(
            SyntaxFactory.List(syntaxSections));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalSyntax!,
            replacement,
            FilterPinsForSyntax(replacement, pins!)));
    }

    private static OperationPlan PlanSwitchSectionDeletion(
        DeleteSwitchSectionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!TryResolveSwitchSection(
                hirNodes, operation.TargetNodeId, operation.ExpectedSwitchStatementId,
                out HirSwitchStatement? switchStatement, out HirSwitchSection? section,
                out int sectionIndex))
        {
            HirNode? target = hirNodes.GetValueOrDefault(operation.TargetNodeId);
            return target is null
                ? MissingTarget(operation.TargetNodeId)
                : KindMismatch(target, operation.TargetNodeId, "a section of the expected switch");
        }

        if (!SwitchSectionSiblingsMatch(
                switchStatement!,
                sectionIndex,
                operation.ExpectedPreviousSectionId,
                operation.ExpectedNextSectionId) ||
            !section!.Labels.Select(static label => label.Id)
                .SequenceEqual(operation.ExpectedLabelIds))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The switch section or its labels changed. Refresh the Surface before deleting it.",
                section!);
        }

        if (section.Body.Statements.Count > 1 ||
            section.Body.Statements.Count == 1 &&
            section.Body.Statements[0] is not HirBreakStatement)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnsafeSwitchSectionDeletion,
                "Only an empty switch section or a generated break-only section can be deleted. " +
                "Delete authored body statements explicitly first.",
                section);
        }

        if (!TryPrepareSwitchMutation(
                documents, switchStatement!, hirNodes, out ParsedDocument? document,
                out SwitchStatementSyntax? originalSyntax,
                out SwitchStatementSyntax? annotatedSyntax,
                out List<PendingPin>? pins, out string? identityFailure))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure!,
                switchStatement!);
        }

        SwitchSectionSyntax syntaxSection = originalSyntax!.Sections[sectionIndex];
        if (syntaxSection.DescendantTrivia(descendIntoTrivia: true).Any(IsMeaningfulTrivia))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnsafeSwitchSectionDeletion,
                "The switch section contains comments or directives that cannot be discarded safely.",
                section);
        }

        SwitchStatementSyntax replacement = annotatedSyntax!.WithSections(
            annotatedSyntax.Sections.RemoveAt(sectionIndex));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalSyntax,
            replacement,
            FilterPinsForSyntax(replacement, pins!)));
    }

}
