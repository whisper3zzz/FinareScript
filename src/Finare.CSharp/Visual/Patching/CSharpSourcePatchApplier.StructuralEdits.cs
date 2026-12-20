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
    private static OperationPlan PlanStatementDeletion(
        DeleteStatementPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirStatement statement ||
            !patchIndex.TryGetStatement(statement.Id, out HirPatchIndex.StatementLocation? location))
        {
            return KindMismatch(target, operation.TargetNodeId, "a statement");
        }

        if (location!.ParentBlock.Id != operation.ExpectedParentBlockId ||
            !StatementSiblingsMatch(
                location,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId))
        {
            return SiblingFailure(
                statement,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId,
                operation.ExpectedParentBlockId);
        }

        OperationPlan? safetyFailure = ValidateDeletionSafety(
            location,
            useDefinitionIndex,
            boundNodes,
            methods);
        if (safetyFailure is not null)
        {
            return safetyFailure;
        }

        HirBlockStatement parentBlock = location.ParentBlock;
        if (!TryFindEditableStatementContainer(
                documents,
                parentBlock,
                out ParsedDocument? document,
                out EditableStatementContainer? container) ||
            container!.Statements.Count != parentBlock.Statements.Count ||
            RoslynSourceSpan.FromNode(
                container.Statements[location.Index],
                document!.Source.LogicalPath) != statement.Span)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "Statement deletion requires an explicit C# block or switch-section body whose " +
                "statement list matches the analyzed HIR block.",
                statement);
        }

        SyntaxNode removed = RemoveStatementPreservingComments(
            document!,
            container,
            location.Index);
        SyntaxList<StatementSyntax> removedStatements = GetStatements(removed);
        HirStatement[] survivingHir = parentBlock.Statements
            .Where((_, index) => index != location.Index)
            .ToArray();
        (List<StatementSyntax> annotatedStatements, List<PendingPin> pins) =
            AnnotateStatements(removedStatements, survivingHir);
        var blockAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, parentBlock.Id.Value);
        SyntaxNode replacement = WithStatements(
                removed,
                SyntaxFactory.List(annotatedStatements))
            .WithAdditionalAnnotations(blockAnnotation);
        pins.Add(new PendingPin(parentBlock.Id, "block", blockAnnotation));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            container.Syntax,
            replacement,
            pins));
    }

    private static OperationPlan PlanTemporaryIntroduction(
        IntroduceTemporaryPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirExpression expression ||
            !patchIndex.TryGetExpression(
                expression.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "an expression");
        }

        if (expressionLocation!.ContainingStatement.Id != operation.ExpectedContainingStatementId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Temporary introduction expected containing statement " +
                $"'{operation.ExpectedContainingStatementId}', but expression '{expression.Id}' is currently " +
                $"inside '{expressionLocation.ContainingStatement.Id}'.",
                expression);
        }

        if (!patchIndex.TryGetStatement(
                expressionLocation.ContainingStatement.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            statementLocation!.ParentBlock.Id != operation.ExpectedParentBlockId ||
            !StatementSiblingsMatch(
                statementLocation,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId))
        {
            return SiblingFailure(
                expressionLocation.ContainingStatement,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId,
                operation.ExpectedParentBlockId);
        }

        HirExpression? containingExpression = expressionLocation.ContainingStatement switch
        {
            HirReturnStatement { Expression: not null } returnStatement => returnStatement.Expression,
            HirVariableDeclarationStatement { Initializer: not null } variable => variable.Initializer,
            _ => null,
        };
        if (containingExpression is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "Temporary introduction currently requires a return value or local initializer " +
                "inside an explicit block.",
                expressionLocation.ContainingStatement);
        }

        if (!types.TryGetValue(operation.ExpectedTypeId, out TypeDescriptor? expectedType) ||
            !expectedType.IsGraphSafe ||
            !TypeNameMatches(operation.TypeName, expectedType))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Temporary type '{operation.TypeName}' does not match graph-safe semantic type " +
                $"'{operation.ExpectedTypeId}'.",
                expression);
        }

        OperationPlan? typeFailure = RequireType(
            expression,
            operation.ExpectedTypeId,
            "temporary expression",
            boundNodes);
        if (typeFailure is not null)
        {
            return typeFailure;
        }

        if (HasNameConflict(expressionLocation.Method, operation.Name))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.NameConflict,
                $"A parameter or local named '{operation.Name}' already exists in method " +
                $"'{expressionLocation.Method.Name}'.",
                expression);
        }

        if (!IsStablePureExpression(
                containingExpression,
                useDefinitionIndex,
                boundNodes,
                methods,
                types))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnsafeTemporaryIntroduction,
                "Temporary introduction would move evaluation within a statement that is not a " +
                "stable, effect-free value expression.",
                expression);
        }

        HirBlockStatement parentBlock = statementLocation.ParentBlock;
        if (!TryFindSyntax(
                documents,
                parentBlock,
                out ParsedDocument? document,
                out BlockSyntax? blockSyntax) ||
            blockSyntax!.Statements.Count != parentBlock.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "Temporary introduction currently requires an explicit C# block whose statement list " +
                "matches the analyzed HIR block.",
                parentBlock);
        }

        StatementSyntax containingSyntax = blockSyntax.Statements[statementLocation.Index];
        if (RoslynSourceSpan.FromNode(
                containingSyntax,
                document!.Source.LogicalPath) != expressionLocation.ContainingStatement.Span)
        {
            return MissingSyntax(expressionLocation.ContainingStatement, "statement");
        }

        (List<StatementSyntax> annotatedStatements, List<PendingPin> pins) =
            AnnotateStatements(blockSyntax, parentBlock.Statements);
        if (!TryAnnotateExpressions(
                document!,
                containingSyntax,
                expressionLocation.ContainingStatement,
                null,
                out StatementSyntax? annotatedContaining,
                out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? expressionAnnotations,
                out IReadOnlyList<PendingPin>? expressionPins) ||
            !expressionAnnotations!.TryGetValue(expression.Id, out SyntaxAnnotation? targetAnnotation))
        {
            return MissingSyntax(expression, "expression");
        }

        SyntaxAnnotation statementAnnotation = pins
            .Single(pin => pin.Id == expressionLocation.ContainingStatement.Id)
            .Annotation;
        annotatedContaining = annotatedContaining!.WithAdditionalAnnotations(statementAnnotation);

        ExpressionSyntax annotatedTarget = annotatedContaining
            .GetAnnotatedNodes(targetAnnotation)
            .OfType<ExpressionSyntax>()
            .Single();
        if (!TryCreateTemporaryStatement(
                operation.Name,
                operation.TypeName,
                annotatedTarget,
                out LocalDeclarationStatementSyntax? temporaryStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "The temporary name, type, or initializer could not be represented as one C# " +
                "local declaration.",
                expression);
        }

        IdentifierNameSyntax replacementIdentifier = SyntaxFactory.IdentifierName(operation.Name)
            .WithTriviaFrom(annotatedTarget);
        StatementSyntax updatedContaining = annotatedContaining.ReplaceNode(
            annotatedTarget,
            replacementIdentifier);
        annotatedStatements[statementLocation.Index] = updatedContaining;
        InsertionFormatting formatting = GetInsertionFormatting(
            document!,
            blockSyntax,
            statementLocation.Index);
        temporaryStatement = temporaryStatement!
            .WithLeadingTrivia(SyntaxFactory.Whitespace(formatting.Indentation))
            .WithTrailingTrivia(SyntaxFactory.EndOfLine(formatting.EndOfLine));
        annotatedStatements.Insert(statementLocation.Index, temporaryStatement);

        pins.AddRange(expressionPins!);
        var blockAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, parentBlock.Id.Value);
        BlockSyntax replacement = blockSyntax
            .WithStatements(SyntaxFactory.List(annotatedStatements))
            .WithAdditionalAnnotations(blockAnnotation);
        pins.Add(new PendingPin(parentBlock.Id, "block", blockAnnotation));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            blockSyntax,
            replacement,
            pins));
    }

    private static OperationPlan PlanStatementMove(
        MoveStatementPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirStatement statement ||
            !patchIndex.TryGetStatement(statement.Id, out HirPatchIndex.StatementLocation? location))
        {
            return KindMismatch(target, operation.TargetNodeId, "a movable statement");
        }

        if (location!.ParentBlock.Id != operation.ExpectedSourceParentBlockId ||
            !StatementSiblingsMatch(
                location,
                operation.ExpectedSourcePreviousSiblingId,
                operation.ExpectedSourceNextSiblingId))
        {
            return SiblingFailure(
                statement,
                operation.ExpectedSourcePreviousSiblingId,
                operation.ExpectedSourceNextSiblingId,
                operation.ExpectedSourceParentBlockId);
        }

        if (!patchIndex.TryGetBlock(
                operation.DestinationParentBlockId,
                out HirPatchIndex.BlockLocation? destinationLocation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                $"The destination block '{operation.DestinationParentBlockId}' no longer exists. " +
                "Refresh the graph before reconnecting the wire.",
                statement);
        }

        HirBlockStatement sourceBlock = location.ParentBlock;
        HirBlockStatement destinationBlock = destinationLocation!.Block;
        bool crossesRegion = destinationBlock.Id != sourceBlock.Id;
        if (destinationLocation.Method.Id != location.Method.Id)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                "A control wire cannot move a statement between functions. Select a destination " +
                "inside the same Visual method.",
                statement);
        }

        if (crossesRegion && statement is not (
                HirVariableDeclarationStatement or HirExpressionStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                "Cross-region control reconnection currently moves only a variable declaration or " +
                "expression statement. Use the explicit branch, loop, switch, or terminal-statement " +
                "transform for this node.",
                statement);
        }

        HirStatement[] sourceRemaining = sourceBlock.Statements
            .Where(candidate => candidate.Id != statement.Id)
            .ToArray();
        IReadOnlyList<HirStatement> destinationCandidates = crossesRegion
            ? destinationBlock.Statements
            : sourceRemaining;
        if (!TryGetInsertionIndex(
                destinationCandidates,
                operation.ExpectedDestinationPreviousSiblingId,
                operation.ExpectedDestinationNextSiblingId,
                out int destinationIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The control-flow destination gap changed after the Surface was generated. " +
                "Refresh the graph before reconnecting the wire.",
                statement);
        }

        var destinationStatements = destinationCandidates.ToList();
        destinationStatements.Insert(destinationIndex, statement);
        if (!crossesRegion && destinationStatements.Select(static candidate => candidate.Id).SequenceEqual(
                sourceBlock.Statements.Select(static candidate => candidate.Id)))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                "The selected control output already precedes this statement; the reconnection " +
                "would not change structured control flow.",
                statement);
        }

        if (HasNonFinalTerminal(sourceRemaining) || HasNonFinalTerminal(destinationStatements))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                "A return, break, or continue must remain the final statement of its structured block.",
                statement);
        }

        string? dependencyFailure = FindLocalOrderingFailure(sourceRemaining, boundNodes) ??
            FindLocalOrderingFailure(destinationStatements, boundNodes);
        if (dependencyFailure is not null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                dependencyFailure,
                statement);
        }

        if (!TryFindEditableStatementContainer(
                documents,
                sourceBlock,
                out ParsedDocument? sourceDocument,
                out EditableStatementContainer? sourceContainer) ||
            sourceContainer!.Statements.Count != sourceBlock.Statements.Count ||
            !TryFindEditableStatementContainer(
                documents,
                destinationBlock,
                out ParsedDocument? destinationDocument,
                out EditableStatementContainer? destinationContainer) ||
            destinationContainer!.Statements.Count != destinationBlock.Statements.Count ||
            sourceDocument!.Source.LogicalPath != destinationDocument!.Source.LogicalPath)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                "Statement movement requires an explicit C# block or switch-section body whose " +
                "statement order still matches the analyzed HIR.",
                statement);
        }

        if (sourceDocument.Source.IdentitySidecar is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                "Control-flow reconnection requires a .usids identity sidecar so every moved " +
                "statement and nested expression keeps its semantic identity.",
                statement);
        }

        if (!crossesRegion)
        {
            (List<StatementSyntax> annotatedStatements, List<PendingPin> pins) =
                AnnotateStatementTrees(
                    sourceDocument,
                    sourceContainer.Statements,
                    sourceBlock.Statements);
            StatementSyntax movedSyntax = annotatedStatements[location.Index];
            annotatedStatements.RemoveAt(location.Index);
            annotatedStatements.Insert(destinationIndex, movedSyntax);
            var blockAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, sourceBlock.Id.Value);
            SyntaxNode replacement = sourceContainer.WithStatements(
                    SyntaxFactory.List(annotatedStatements))
                .WithAdditionalAnnotations(blockAnnotation);
            pins.Add(new PendingPin(sourceBlock.Id, "block", blockAnnotation));
            return SuccessPlan(sourceDocument, new PendingReplacement(
                sourceDocument.Source.LogicalPath,
                sourceContainer.Syntax,
                replacement,
                pins));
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
            !identityAnnotations!.TryGetValue(sourceBlock.Id, out SyntaxAnnotation? sourceAnnotation) ||
            !identityAnnotations.TryGetValue(destinationBlock.Id, out SyntaxAnnotation? destinationAnnotation) ||
            !identityAnnotations.TryGetValue(statement.Id, out SyntaxAnnotation? statementAnnotation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure ??
                    "Cross-region control reconnection could not pin the source block, destination " +
                    "block, and moved statement in the persistent identity sidecar.",
                statement);
        }

        SyntaxNode annotatedSourceSyntax = annotatedMethod!
            .GetAnnotatedNodes(sourceAnnotation)
            .Single();
        SyntaxNode annotatedDestinationSyntax = annotatedMethod
            .GetAnnotatedNodes(destinationAnnotation)
            .Single();
        StatementSyntax movedStatement = annotatedMethod
            .GetAnnotatedNodes(statementAnnotation)
            .OfType<StatementSyntax>()
            .Single();
        if (!TryCreateEditableStatementContainer(
                annotatedSourceSyntax,
                out EditableStatementContainer? annotatedSource) ||
            !TryCreateEditableStatementContainer(
                annotatedDestinationSyntax,
                out EditableStatementContainer? annotatedDestination) ||
            annotatedDestinationSyntax.Ancestors().Contains(movedStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                "The destination is not an independent explicit block or switch-section body. " +
                "Move the enclosing structure with its dedicated transform instead.",
                statement);
        }

        InsertionFormatting destinationFormatting = GetInsertionFormatting(
            document!,
            destinationContainer,
            destinationIndex);
        movedStatement = ReindentMovedStatement(movedStatement, destinationFormatting.Indentation);
        SyntaxNode[] changedContainers = [annotatedSource!.Syntax, annotatedDestination!.Syntax];
        SyntaxNode replacementMethod = annotatedMethod.ReplaceNodes(
            changedContainers,
            (original, rewritten) =>
            {
                if (!TryCreateEditableStatementContainer(
                        rewritten,
                        out EditableStatementContainer? rewrittenContainer))
                {
                    throw new InvalidOperationException(
                        "A tracked statement container changed syntax kind during movement.");
                }

                var statements = rewrittenContainer!.Statements.ToList();
                if (original == annotatedSource.Syntax)
                {
                    int sourceIndex = statements.FindIndex(candidate =>
                        candidate.HasAnnotation(statementAnnotation));
                    if (sourceIndex < 0)
                    {
                        throw new InvalidOperationException(
                            "The moved statement disappeared from its tracked source block.");
                    }
                    statements.RemoveAt(sourceIndex);
                }
                else
                {
                    statements.Insert(destinationIndex, movedStatement);
                }
                return rewrittenContainer.WithStatements(SyntaxFactory.List(statements));
            });
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalMethod!,
            replacementMethod,
            FilterPinsForSyntax(replacementMethod, methodPins!)));
    }

    private static OperationPlan PlanStatementDuplication(
        DuplicateStatementPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirStatement statement ||
            !patchIndex.TryGetStatement(statement.Id, out HirPatchIndex.StatementLocation? location))
        {
            return KindMismatch(target, operation.TargetNodeId, "a duplicable statement");
        }

        if (location!.ParentBlock.Id != operation.ExpectedParentBlockId ||
            !StatementSiblingsMatch(
                location,
                operation.ExpectedSourcePreviousSiblingId,
                operation.ExpectedSourceNextSiblingId))
        {
            return SiblingFailure(
                statement,
                operation.ExpectedSourcePreviousSiblingId,
                operation.ExpectedSourceNextSiblingId,
                operation.ExpectedParentBlockId);
        }

        if (statement is HirReturnStatement or HirBreakStatement or HirContinueStatement)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "Return, break, and continue statements cannot be duplicated because the copy " +
                "would introduce an ambiguous or unreachable control-flow terminal.",
                statement);
        }

        HirBlockStatement block = location.ParentBlock;
        if (!TryGetInsertionIndex(
                block,
                operation.ExpectedDestinationPreviousSiblingId,
                operation.ExpectedDestinationNextSiblingId,
                out int insertionIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The statement-copy destination gap changed after the Surface was generated. " +
                "Refresh the graph before pasting.",
                statement);
        }

        if (block.Statements.Take(insertionIndex).Any(static candidate => candidate is
                HirReturnStatement or HirBreakStatement or HirContinueStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "A copied statement cannot be inserted after return, break, or continue in the " +
                "same structured block.",
                statement);
        }

        if (statement is HirVariableDeclarationStatement local)
        {
            if (operation.NewLocalName is null ||
                string.Equals(operation.NewLocalName, local.Name, StringComparison.Ordinal) ||
                !SyntaxFacts.IsValidIdentifier(operation.NewLocalName) ||
                SyntaxFacts.GetKeywordKind(operation.NewLocalName) != SyntaxKind.None)
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                    "Duplicating a local declaration requires a different valid C# local name.",
                    statement);
            }

            if (HasNameConflict(location.Method, operation.NewLocalName))
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.NameConflict,
                    $"A parameter or local named '{operation.NewLocalName}' already exists in " +
                    $"method '{location.Method.Name}'.",
                    statement);
            }
        }
        else if (operation.NewLocalName is not null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "A replacement local name is valid only when duplicating a local declaration.",
                statement);
        }

        if (!TryFindEditableStatementContainer(
                documents,
                block,
                out ParsedDocument? sourceDocument,
                out EditableStatementContainer? sourceContainer) ||
            sourceContainer!.Statements.Count != block.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "Statement duplication requires an explicit C# block or switch-section body whose " +
                "statement order still matches the analyzed HIR.",
                statement);
        }

        if (sourceDocument!.Source.IdentitySidecar is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                "Statement duplication requires a .usids identity sidecar so the original subtree " +
                "keeps its identities while the copy receives fresh identities.",
                statement);
        }

        if (!TryFindIdentitySyntax(sourceDocument, statement, out SyntaxNode? sourceSyntaxNode) ||
            sourceSyntaxNode is not StatementSyntax sourceSyntax)
        {
            return MissingSyntax(statement, "duplicated statement");
        }

        if (sourceSyntax.ContainsDirectives)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "A statement containing preprocessor directives cannot be duplicated safely.",
                statement);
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
            !identityAnnotations!.TryGetValue(block.Id, out SyntaxAnnotation? blockAnnotation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure ??
                    "Statement duplication could not pin the containing block and original " +
                    "statement subtree in the persistent identity sidecar.",
                statement);
        }

        SyntaxNode annotatedBlockSyntax = annotatedMethod!
            .GetAnnotatedNodes(blockAnnotation)
            .Single();
        if (!TryCreateEditableStatementContainer(
                annotatedBlockSyntax,
                out EditableStatementContainer? annotatedContainer))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "The statement-copy destination is no longer an explicit block or switch-section " +
                "body. Refresh the graph before pasting.",
                statement);
        }

        StatementSyntax copiedStatement = sourceSyntax;
        if (statement is HirVariableDeclarationStatement)
        {
            if (copiedStatement is not LocalDeclarationStatementSyntax
                {
                    Declaration.Variables.Count: 1,
                } localSyntax)
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                    "The copied local declaration no longer maps to one C# variable declarator.",
                    statement);
            }

            VariableDeclaratorSyntax declarator = localSyntax.Declaration.Variables[0];
            copiedStatement = localSyntax.ReplaceNode(
                declarator,
                declarator.WithIdentifier(
                    SyntaxFactory.Identifier(operation.NewLocalName!)
                        .WithTriviaFrom(declarator.Identifier)));
        }

        InsertionFormatting formatting = GetInsertionFormatting(
            document!,
            sourceContainer,
            insertionIndex);
        copiedStatement = ReindentMovedStatement(copiedStatement, formatting.Indentation);
        var statements = annotatedContainer!.Statements.ToList();
        statements.Insert(insertionIndex, copiedStatement);
        SyntaxNode replacementContainer = annotatedContainer.WithStatements(
            SyntaxFactory.List(statements));
        SyntaxNode replacementMethod = annotatedMethod.ReplaceNode(
            annotatedContainer.Syntax,
            replacementContainer);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalMethod!,
            replacementMethod,
            FilterPinsForSyntax(replacementMethod, methodPins!)));
    }

    private static OperationPlan PlanStatementRangeDuplication(
        DuplicateStatementRangePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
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
            return KindMismatch(target, operation.TargetNodeId, "the first statement of a copied range");
        }

        HirBlockStatement sourceBlock = firstLocation!.ParentBlock;
        int firstIndex = firstLocation.Index;
        int rangeCount = operation.ExpectedStatementIds.Count;
        if (sourceBlock.Id != operation.ExpectedSourceParentBlockId ||
            firstIndex + rangeCount > sourceBlock.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The copied statement range no longer belongs to its expected source block.",
                firstStatement);
        }
        HirStatement[] sourceStatements = sourceBlock.Statements
            .Skip(firstIndex)
            .Take(rangeCount)
            .ToArray();
        SemanticId? actualSourcePrevious = firstIndex == 0
            ? null
            : sourceBlock.Statements[firstIndex - 1].Id;
        int sourceNextIndex = firstIndex + rangeCount;
        SemanticId? actualSourceNext = sourceNextIndex == sourceBlock.Statements.Count
            ? null
            : sourceBlock.Statements[sourceNextIndex].Id;
        if (!sourceStatements.Select(static statement => statement.Id)
                .SequenceEqual(operation.ExpectedStatementIds) ||
            actualSourcePrevious != operation.ExpectedSourcePreviousSiblingId ||
            actualSourceNext != operation.ExpectedSourceNextSiblingId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The copied statement range or its outer source gaps changed after the Surface was generated.",
                firstStatement);
        }
        if (sourceStatements.Any(static statement => statement is
                HirReturnStatement or HirBreakStatement or HirContinueStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "A copied range cannot directly contain return, break, or continue statements.",
                firstStatement);
        }

        if (!patchIndex.TryGetBlock(
                operation.DestinationParentBlockId,
                out HirPatchIndex.BlockLocation? destinationLocation) ||
            destinationLocation!.Method.Id != firstLocation.Method.Id ||
            !TryGetInsertionIndex(
                destinationLocation.Block,
                operation.ExpectedDestinationPreviousSiblingId,
                operation.ExpectedDestinationNextSiblingId,
                out int insertionIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                "The statement-copy destination method, block, or exact gap changed. Refresh before pasting.",
                firstStatement);
        }
        HirBlockStatement destinationBlock = destinationLocation.Block;
        if (!graphSafetyIndex.IsInsertionReachable(destinationLocation, insertionIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "The selected statement range cannot be pasted into an unreachable destination gap.",
                firstStatement);
        }
        if (destinationBlock.Statements.Take(insertionIndex).Any(static candidate => candidate is
                HirReturnStatement or HirBreakStatement or HirContinueStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "A copied range cannot be inserted after return, break, or continue in a structured block.",
                firstStatement);
        }

        Dictionary<SemanticId, StatementCopyLocalRename> renames = operation.LocalRenames
            .ToDictionary(static rename => rename.SourceStatementId);
        HirVariableDeclarationStatement[] copiedLocals = sourceStatements
            .OfType<HirVariableDeclarationStatement>()
            .ToArray();
        if (renames.Count != copiedLocals.Length)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "Every direct local declaration in a copied range requires exactly one fresh-name mapping.",
                firstStatement);
        }
        foreach (HirVariableDeclarationStatement local in copiedLocals)
        {
            if (!renames.TryGetValue(local.Id, out StatementCopyLocalRename? rename) ||
                !string.Equals(rename.ExpectedName, local.Name, StringComparison.Ordinal) ||
                !SyntaxFacts.IsValidIdentifier(rename.NewName) ||
                SyntaxFacts.GetKeywordKind(rename.NewName) != SyntaxKind.None ||
                HasNameConflict(firstLocation.Method, rename.NewName))
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.NameConflict,
                    $"Copied local '{local.Name}' has a stale or conflicting destination name.",
                    local);
            }
        }

        HashSet<SemanticId> copiedDefinitionIds = sourceStatements
            .SelectMany(static statement => statement.DescendantsAndSelf())
            .Where(static node => node is HirVariableDeclarationStatement or
                HirForVariableDeclarator or HirForEachVariable or HirPatternVariable)
            .Select(static node => node.Id)
            .ToHashSet();
        foreach (HirExpression expression in sourceStatements
                     .SelectMany(static statement => statement.DescendantsAndSelf())
                     .OfType<HirExpression>())
        {
            if (!useDefinitionIndex.TryGetReferencedDefinition(expression, out HirNode? definition) ||
                definition is HirParameter || copiedDefinitionIds.Contains(definition!.Id))
            {
                continue;
            }
            if (!graphSafetyIndex.DoesDefinitionDominateInsertion(
                    definition.Id,
                    destinationLocation,
                    insertionIndex))
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.ValueSourceNotAvailable,
                    $"Copied value reference '{expression.Id}' would no longer bind to definition " +
                    $"'{definition.Id}' at the destination gap.",
                    expression);
            }
        }

        if (!TryFindEditableStatementContainer(
                documents,
                sourceBlock,
                out ParsedDocument? sourceDocument,
                out EditableStatementContainer? sourceContainer) ||
            sourceContainer!.Statements.Count != sourceBlock.Statements.Count ||
            !TryFindEditableStatementContainer(
                documents,
                destinationBlock,
                out ParsedDocument? destinationDocument,
                out EditableStatementContainer? destinationContainer) ||
            destinationContainer!.Statements.Count != destinationBlock.Statements.Count ||
            sourceDocument != destinationDocument)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "Statement-range duplication requires explicit source and destination containers in one method document.",
                firstStatement);
        }
        if (sourceDocument!.Source.IdentitySidecar is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                "Statement-range duplication requires a .usids sidecar so only copied subtrees receive fresh IDs.",
                firstStatement);
        }

        var sourceSyntax = new List<StatementSyntax>(sourceStatements.Length);
        foreach (HirStatement sourceStatement in sourceStatements)
        {
            if (!TryFindIdentitySyntax(
                    sourceDocument,
                    sourceStatement,
                    out SyntaxNode? sourceSyntaxNode) ||
                sourceSyntaxNode is not StatementSyntax statementSyntax ||
                statementSyntax.ContainsDirectives)
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                    "Every copied member must map to one directive-free C# statement.",
                    sourceStatement);
            }
            sourceSyntax.Add(statementSyntax);
        }

        var declarationRenames = new Dictionary<int, string>();
        var referenceRenames = new Dictionary<int, string>();
        foreach (HirVariableDeclarationStatement local in copiedLocals)
        {
            StatementCopyLocalRename rename = renames[local.Id];
            if (!TryFindIdentitySyntax(sourceDocument, local, out SyntaxNode? localSyntaxNode) ||
                localSyntaxNode is not LocalDeclarationStatementSyntax
                {
                    Declaration.Variables.Count: 1,
                } localSyntax)
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                    "A copied local declaration no longer maps to one C# variable declarator.",
                    local);
            }
            declarationRenames.Add(
                localSyntax.Declaration.Variables[0].SpanStart,
                rename.NewName);
            foreach (HirExpression reference in sourceStatements
                         .SelectMany(static statement => statement.DescendantsAndSelf())
                         .OfType<HirExpression>()
                         .Where(expression => useDefinitionIndex.References(expression, local.Id)))
            {
                if (!TryFindIdentitySyntax(sourceDocument, reference, out SyntaxNode? referenceSyntax) ||
                    referenceSyntax is not IdentifierNameSyntax identifier)
                {
                    return DiagnosticPlan(
                        SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                        "A copied local reference could not be correlated with its C# identifier.",
                        reference);
                }
                referenceRenames.Add(identifier.SpanStart, rename.NewName);
            }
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
                destinationBlock.Id,
                out SyntaxAnnotation? destinationAnnotation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                identityFailure ??
                    "Statement-range duplication could not pin the containing method and destination block.",
                firstStatement);
        }

        SyntaxNode annotatedDestinationSyntax = annotatedMethod!
            .GetAnnotatedNodes(destinationAnnotation)
            .Single();
        if (!TryCreateEditableStatementContainer(
                annotatedDestinationSyntax,
                out EditableStatementContainer? annotatedDestination))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                "The statement-copy destination is no longer an explicit block or switch-section body.",
                firstStatement);
        }

        var renameRewriter = new StatementCopyRenameRewriter(
            declarationRenames,
            referenceRenames);
        InsertionFormatting formatting = GetInsertionFormatting(
            document!,
            destinationContainer,
            insertionIndex);
        StatementSyntax[] copiedStatements = sourceSyntax
            .Select(statement => (StatementSyntax)renameRewriter.Visit(statement)!)
            .Select(statement => ReindentMovedStatement(statement, formatting.Indentation))
            .ToArray();
        var destinationStatements = annotatedDestination!.Statements.ToList();
        destinationStatements.InsertRange(insertionIndex, copiedStatements);
        SyntaxNode replacementContainer = annotatedDestination.WithStatements(
            SyntaxFactory.List(destinationStatements));
        SyntaxNode replacementMethod = annotatedMethod.ReplaceNode(
            annotatedDestination.Syntax,
            replacementContainer);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            originalMethod!,
            replacementMethod,
            FilterPinsForSyntax(replacementMethod, methodPins!)));
    }

}
