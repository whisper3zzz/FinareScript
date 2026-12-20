using Finare.Core;
using Finare.Core.Hir;
using Finare.Semantics;

namespace Finare.CSharp;

public sealed partial class CSharpPatchPlanApplier
{
    private static bool TryResolveInsertionGap(
        HirBlockStatement block,
        SemanticId? expectedPreviousSiblingId,
        SemanticId? expectedNextSiblingId,
        out SemanticId? previousSiblingId,
        out SemanticId? nextSiblingId)
    {
        IReadOnlyList<HirStatement> statements = block.Statements;
        int previousIndex = expectedPreviousSiblingId is SemanticId expectedPrevious
            ? FindStatementIndex(statements, expectedPrevious)
            : -1;
        int nextIndex = expectedNextSiblingId is SemanticId expectedNext
            ? FindStatementIndex(statements, expectedNext)
            : -1;

        if (expectedPreviousSiblingId is null && expectedNextSiblingId is null)
        {
            previousSiblingId = statements.Count == 0 ? null : statements[^1].Id;
            nextSiblingId = null;
            return true;
        }

        if (expectedPreviousSiblingId is null)
        {
            if (nextIndex < 0)
            {
                previousSiblingId = null;
                nextSiblingId = null;
                return false;
            }

            previousSiblingId = nextIndex == 0 ? null : statements[nextIndex - 1].Id;
            nextSiblingId = statements[nextIndex].Id;
            return true;
        }

        if (expectedNextSiblingId is null)
        {
            if (previousIndex < 0)
            {
                previousSiblingId = null;
                nextSiblingId = null;
                return false;
            }

            previousSiblingId = statements[^1].Id;
            nextSiblingId = null;
            return true;
        }

        if (previousIndex >= 0 && nextIndex >= 0 && previousIndex >= nextIndex)
        {
            previousSiblingId = null;
            nextSiblingId = null;
            return false;
        }

        if (nextIndex >= 0)
        {
            previousSiblingId = nextIndex == 0 ? null : statements[nextIndex - 1].Id;
            nextSiblingId = statements[nextIndex].Id;
            return true;
        }

        if (previousIndex >= 0)
        {
            previousSiblingId = statements[previousIndex].Id;
            nextSiblingId = previousIndex == statements.Count - 1
                ? null
                : statements[previousIndex + 1].Id;
            return true;
        }

        previousSiblingId = null;
        nextSiblingId = null;
        return false;
    }

    private static int FindStatementIndex(
        IReadOnlyList<HirStatement> statements,
        SemanticId statementId)
    {
        for (int index = 0; index < statements.Count; index++)
        {
            if (statements[index].Id == statementId)
            {
                return index;
            }
        }

        return -1;
    }

    private static HirVariableDeclarationStatement? FindIntroducedDefinition(
        HirCompilationUnit compilation,
        IntroduceTemporaryPatchPlanStep step)
    {
        HirVariableDeclarationStatement[] candidates = compilation
            .DescendantsAndSelf()
            .OfType<HirVariableDeclarationStatement>()
            .Where(variable => variable.Name == step.Name &&
                variable.Initializer?.DescendantsAndSelf().Any(
                    node => node.Id == step.TargetNodeId) == true)
            .ToArray();
        return candidates.Length == 1 ? candidates[0] : null;
    }

    private static HirStatement? FindInsertedStatement(
        HirCompilationUnit compilation,
        InsertStatementPatchOperation operation)
    {
        if (!new HirPatchIndex(compilation).TryGetBlock(
                operation.TargetNodeId,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return null;
        }

        IReadOnlyList<HirStatement> statements = blockLocation!.Block.Statements;
        int insertionIndex = 0;
        if (operation.ExpectedPreviousSiblingId is SemanticId previousSiblingId)
        {
            int previousIndex = FindStatementIndex(statements, previousSiblingId);
            if (previousIndex < 0)
            {
                return null;
            }

            insertionIndex = previousIndex + 1;
        }

        if (insertionIndex < 0 || insertionIndex >= statements.Count)
        {
            return null;
        }

        if (operation.ExpectedNextSiblingId is SemanticId nextSiblingId)
        {
            if (insertionIndex + 1 >= statements.Count ||
                statements[insertionIndex + 1].Id != nextSiblingId)
            {
                return null;
            }
        }
        else if (insertionIndex != statements.Count - 1)
        {
            return null;
        }

        return statements[insertionIndex];
    }

    private static HirExpression? FindProducedExpression(
        HirCompilationUnit compilation,
        SemanticPatchOperation operation,
        HirStatement? insertedStatement)
    {
        IReadOnlyDictionary<SemanticId, HirNode> nodes = compilation
            .DescendantsAndSelf()
            .ToDictionary(static node => node.Id);
        return operation switch
        {
            ReplaceExpressionInputPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirExpression target &&
                TryGetHirExpressionInput(target, replacement.InputPort, out HirExpression? input) =>
                    input,
            ReplaceAssignmentValuePatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirAssignmentExpression assignment => assignment.Value,
            ReplaceWhileConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirWhileStatement loop => loop.Condition,
            ReplaceDoWhileConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirDoWhileStatement loop => loop.Condition,
            ReplaceForConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirForStatement loop => loop.Condition,
            ReplaceForEachCollectionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirForEachStatement loop => loop.Collection,
            ReplaceForDeclarationInitializerPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirForVariableDeclarator variable => variable.Initializer,
            ReplaceForAssignmentInitializerValuePatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirAssignmentExpression assignment => assignment.Value,
            ReplaceForIncrementorPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirUnaryExpression incrementor => incrementor.Operand,
            ReplaceIfConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirIfStatement branch => branch.Condition,
            ReplaceLocalInitializerPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirVariableDeclarationStatement variable => variable.Initializer,
            ReplaceReturnValuePatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? node) &&
                node is HirReturnStatement valueReturn => valueReturn.Expression,
            InsertStatementPatchOperation => GetInsertedExpression(insertedStatement),
            _ => null,
        };
    }

    private static HirExpression? GetInsertedExpression(HirStatement? statement) => statement switch
    {
        HirExpressionStatement { Expression: HirAssignmentExpression assignment } => assignment.Value,
        HirIfStatement branch => branch.Condition,
        HirWhileStatement loop => loop.Condition,
        HirDoWhileStatement loop => loop.Condition,
        HirForEachStatement loop => loop.Collection,
        HirReturnStatement valueReturn => valueReturn.Expression,
        _ => null,
    };

    private static HirNode? GetInsertedDefinition(HirStatement? statement) => statement switch
    {
        HirVariableDeclarationStatement variable => variable,
        HirForStatement { Declaration.Variables.Count: 1 } forStatement =>
            forStatement.Declaration.Variables[0],
        HirForEachStatement forEachStatement => forEachStatement.Variable,
        _ => null,
    };

    private static bool IsMatchingProducedLoop(
        HirStatement? statement,
        ProducedLoop producedLoop) => statement switch
        {
            HirWhileStatement loop =>
                loop.Id == producedLoop.LoopId && loop.Body.Id == producedLoop.BodyBlockId,
            HirDoWhileStatement loop =>
                loop.Id == producedLoop.LoopId && loop.Body.Id == producedLoop.BodyBlockId,
            HirForStatement loop =>
                loop.Id == producedLoop.LoopId && loop.Body.Id == producedLoop.BodyBlockId,
            HirForEachStatement loop =>
                loop.Id == producedLoop.LoopId && loop.Body.Id == producedLoop.BodyBlockId,
            _ => false,
        };

    private static bool ProducesLocal(SemanticPatchPlanStep step) =>
        step is IntroduceTemporaryPatchPlanStep or
            InsertStatementPatchPlanStep { NewStatement: LocalLiteralDeclarationPatchStatement } or
            InsertStatementPatchPlanStep
        {
            NewStatement: ForPatchStatement { Declaration: not null },
        } or
            InsertStatementPatchPlanStep
        {
            NewStatement: ForEachPatchStatement,
        } or
            InsertBranchStatementPatchPlanStep
        {
            NewStatement: LocalLiteralDeclarationPatchStatement
        } or
            InsertBranchStatementPatchPlanStep
        {
            NewStatement: ForPatchStatement { Declaration: not null },
        } or
            InsertBranchStatementPatchPlanStep
        {
            NewStatement: ForEachPatchStatement,
        } or
            InsertLoopBodyStatementPatchPlanStep
        {
            NewStatement: LocalLiteralDeclarationPatchStatement
        } or
            InsertLoopBodyStatementPatchPlanStep
        {
            NewStatement: ForPatchStatement { Declaration: not null },
        } or
            InsertLoopBodyStatementPatchPlanStep
        {
            NewStatement: ForEachPatchStatement,
        };

    private static bool ProducesBranches(SemanticPatchPlanStep step) =>
        step is InsertStatementPatchPlanStep { NewStatement: IfPatchStatement } or
            InsertBranchStatementPatchPlanStep { NewStatement: IfPatchStatement } or
            InsertLoopBodyStatementPatchPlanStep { NewStatement: IfPatchStatement };

    private static bool ProducesLoop(SemanticPatchPlanStep step) =>
        step is InsertStatementPatchPlanStep
        {
            NewStatement: WhilePatchStatement or DoWhilePatchStatement or ForPatchStatement or
                ForEachPatchStatement,
        } or
            InsertBranchStatementPatchPlanStep
        {
            NewStatement: WhilePatchStatement or DoWhilePatchStatement or ForPatchStatement or
                ForEachPatchStatement,
        } or
            InsertLoopBodyStatementPatchPlanStep
        {
            NewStatement: WhilePatchStatement or DoWhilePatchStatement or ForPatchStatement or
                ForEachPatchStatement,
        };

    private static bool ProducesLocalInitializer(SemanticPatchPlanStep step) =>
        step is InsertStatementPatchPlanStep
        {
            NewStatement: LocalLiteralDeclarationPatchStatement,
        } or
            InsertBranchStatementPatchPlanStep
        {
            NewStatement: LocalLiteralDeclarationPatchStatement,
        } or
            InsertLoopBodyStatementPatchPlanStep
        {
            NewStatement: LocalLiteralDeclarationPatchStatement,
        };

    private static bool ProducesReturnValue(SemanticPatchPlanStep step) =>
        step is InsertStatementPatchPlanStep
        {
            NewStatement: ReturnPatchStatement { Expression: not null },
        } or
            InsertBranchStatementPatchPlanStep
        {
            NewStatement: ReturnPatchStatement { Expression: not null },
        } or
            InsertLoopBodyStatementPatchPlanStep
        {
            NewStatement: ReturnPatchStatement { Expression: not null },
        };

    private static bool TryGetStepMethod(
        SemanticPatchPlanStep step,
        HirNode target,
        HirPatchIndex patchIndex,
        out HirMethodDeclaration? method)
    {
        if (step is ReplaceProducedExpressionInputPatchPlanStep)
        {
            return TryGetContainingMethod(target, patchIndex, out method);
        }

        switch (step)
        {
            case InsertStatementPatchPlanStep or
                InsertBranchStatementPatchPlanStep or
                InsertLoopBodyStatementPatchPlanStep or
                ReplaceProducedWhileConditionPatchPlanStep or
                ReplaceProducedDoWhileConditionPatchPlanStep or
                ReplaceProducedForConditionPatchPlanStep or
                ReplaceProducedForEachCollectionPatchPlanStep or
                ReplaceProducedIfConditionPatchPlanStep or
                ReplaceProducedLocalInitializerPatchPlanStep or
                ReplaceProducedReturnValuePatchPlanStep
                when target is HirBlockStatement block &&
                patchIndex.TryGetBlock(block.Id, out HirPatchIndex.BlockLocation? blockLocation):
                method = blockLocation!.Method;
                return true;
            case DeleteStatementPatchPlanStep when target is HirStatement statement &&
                patchIndex.TryGetStatement(
                    statement.Id,
                    out HirPatchIndex.StatementLocation? statementLocation):
                method = statementLocation!.Method;
                return true;
            case ReplaceWhileConditionPatchPlanStep when target is HirWhileStatement loop &&
                patchIndex.TryGetStatement(
                    loop.Id,
                    out HirPatchIndex.StatementLocation? loopLocation):
                method = loopLocation!.Method;
                return true;
            case ReplaceDoWhileConditionPatchPlanStep when target is HirDoWhileStatement loop &&
                patchIndex.TryGetStatement(
                    loop.Id,
                    out HirPatchIndex.StatementLocation? loopLocation):
                method = loopLocation!.Method;
                return true;
            case ReplaceForConditionPatchPlanStep when target is HirForStatement loop &&
                patchIndex.TryGetStatement(
                    loop.Id,
                    out HirPatchIndex.StatementLocation? loopLocation):
                method = loopLocation!.Method;
                return true;
            case ReplaceForEachCollectionPatchPlanStep when target is HirForEachStatement loop &&
                patchIndex.TryGetStatement(
                    loop.Id,
                    out HirPatchIndex.StatementLocation? loopLocation):
                method = loopLocation!.Method;
                return true;
            case ReplaceForDeclarationInitializerPatchPlanStep
                when target is HirForVariableDeclarator variable &&
                patchIndex.TryGetDeclaringFor(variable.Id, out HirForStatement? declaringLoop) &&
                patchIndex.TryGetStatement(
                    declaringLoop!.Id,
                    out HirPatchIndex.StatementLocation? declarationLocation):
                method = declarationLocation!.Method;
                return true;
            case ReplaceIfConditionPatchPlanStep or
                ReplaceLocalInitializerPatchPlanStep or
                ReplaceReturnValuePatchPlanStep
                when target is HirStatement editableStatement &&
                patchIndex.TryGetStatement(
                    editableStatement.Id,
                    out HirPatchIndex.StatementLocation? editableLocation):
                method = editableLocation!.Method;
                return true;
            default:
                if (target is HirExpression expression &&
                    patchIndex.TryGetExpression(
                        expression.Id,
                        out HirPatchIndex.ExpressionLocation? expressionLocation))
                {
                    method = expressionLocation!.Method;
                    return true;
                }

                method = null;
                return false;
        }
    }

    private static bool TryGetContainingMethod(
        HirNode target,
        HirPatchIndex patchIndex,
        out HirMethodDeclaration? method)
    {
        if (target is HirBlockStatement block &&
            patchIndex.TryGetBlock(block.Id, out HirPatchIndex.BlockLocation? blockLocation))
        {
            method = blockLocation!.Method;
            return true;
        }

        if (target is HirStatement statement &&
            patchIndex.TryGetStatement(
                statement.Id,
                out HirPatchIndex.StatementLocation? statementLocation))
        {
            method = statementLocation!.Method;
            return true;
        }

        if (target is HirExpression expression &&
            patchIndex.TryGetExpression(
                expression.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation))
        {
            method = expressionLocation!.Method;
            return true;
        }

        method = null;
        return false;
    }

    private static SemanticPatchOperation GetInitialOperation(SemanticPatchPlanStep step) => step switch
    {
        ReplaceLiteralPatchPlanStep replace => replace.ToOperation(),
        ChangeOperatorPatchPlanStep changeOperator => changeOperator.ToOperation(),
        ReconnectArgumentPatchPlanStep reconnectArgument => reconnectArgument.ToOperation(),
        ReplaceExpressionInputPatchPlanStep expressionInput => expressionInput.ToOperation(),
        ReplaceProducedExpressionInputPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-expression input edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceAssignmentValuePatchPlanStep assignmentValue => assignmentValue.ToOperation(),
        ReplaceWhileConditionPatchPlanStep whileCondition => whileCondition.ToOperation(),
        ReplaceProducedWhileConditionPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-while condition edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceDoWhileConditionPatchPlanStep doWhileCondition => doWhileCondition.ToOperation(),
        ReplaceProducedDoWhileConditionPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-do-while condition edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceForConditionPatchPlanStep forCondition => forCondition.ToOperation(),
        ReplaceProducedForConditionPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-for condition edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceForEachCollectionPatchPlanStep forEachCollection =>
            forEachCollection.ToOperation(),
        ReplaceProducedForEachCollectionPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-foreach collection edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceForDeclarationInitializerPatchPlanStep forDeclaration =>
            forDeclaration.ToOperation(),
        ReplaceForAssignmentInitializerValuePatchPlanStep forAssignment =>
            forAssignment.ToOperation(),
        ReplaceForIncrementorPatchPlanStep forIncrementor => forIncrementor.ToOperation(),
        ReplaceIfConditionPatchPlanStep ifCondition => ifCondition.ToOperation(),
        ReplaceProducedIfConditionPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-if condition edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceLocalInitializerPatchPlanStep initializer => initializer.ToOperation(),
        ReplaceProducedLocalInitializerPatchPlanStep => throw new ArgumentException(
            "A symbolic produced-local initializer edit cannot become an initial standalone operation.",
            nameof(step)),
        ReplaceReturnValuePatchPlanStep returnValue => returnValue.ToOperation(),
        ReplaceProducedReturnValuePatchPlanStep => throw new ArgumentException(
            "A symbolic produced-return value edit cannot become an initial standalone operation.",
            nameof(step)),
        InsertStatementPatchPlanStep insertion => insertion.ToOperation(),
        InsertBranchStatementPatchPlanStep => throw new ArgumentException(
            "A symbolic branch insertion cannot become an initial standalone operation.",
            nameof(step)),
        InsertLoopBodyStatementPatchPlanStep => throw new ArgumentException(
            "A symbolic loop-body insertion cannot become an initial standalone operation.",
            nameof(step)),
        DeleteStatementPatchPlanStep deletion => deletion.ToOperation(),
        IntroduceTemporaryPatchPlanStep introduction => introduction.ToOperation(),
        ReconnectValuePatchPlanStep => throw new ArgumentException(
            "A symbolic value reconnection cannot become an initial standalone operation.",
            nameof(step)),
        _ => throw new ArgumentOutOfRangeException(nameof(step), step.GetType().Name),
    };

    private readonly record struct ProducedIfBranches(
        SemanticId IfId,
        SemanticId ThenBlockId,
        SemanticId ElseBlockId);

    private readonly record struct ProducedLoop(
        SemanticId LoopId,
        SemanticId BodyBlockId);

    private static CSharpCompilationRequest AdvanceRequest(
        CSharpCompilationRequest patchedRequest,
        CSharpAnalysisResult analysis)
    {
        IReadOnlyDictionary<string, IdentitySidecarDocument> sidecars = analysis.IdentitySidecars
            .ToDictionary(static sidecar => sidecar.SourcePath, StringComparer.Ordinal);
        CSharpSourceDocument[] sources = patchedRequest.Sources
            .Select(source => new CSharpSourceDocument(
                source.LogicalPath,
                source.Source,
                sidecars.GetValueOrDefault(source.LogicalPath) ?? source.IdentitySidecar))
            .ToArray();
        return new CSharpCompilationRequest(
            patchedRequest.AssemblyName,
            sources,
            patchedRequest.ReferencePaths,
            patchedRequest.EffectCatalog,
            patchedRequest.Settings,
            patchedRequest.RuntimeReferencePaths,
            patchedRequest.IncludeDefaultReferences, patchedRequest.SourceGeneratorPaths);
    }

    private static bool SiblingsMatch(
        HirPatchIndex.StatementLocation location,
        SemanticId? expectedPreviousSiblingId,
        SemanticId? expectedNextSiblingId)
    {
        GetSiblings(location, out SemanticId? previousSiblingId, out SemanticId? nextSiblingId);
        return previousSiblingId == expectedPreviousSiblingId && nextSiblingId == expectedNextSiblingId;
    }

    private static void GetSiblings(
        HirPatchIndex.StatementLocation location,
        out SemanticId? previousSiblingId,
        out SemanticId? nextSiblingId)
    {
        previousSiblingId = location.Index == 0
            ? null
            : location.ParentBlock.Statements[location.Index - 1].Id;
        nextSiblingId = location.Index == location.ParentBlock.Statements.Count - 1
            ? null
            : location.ParentBlock.Statements[location.Index + 1].Id;
    }

    private static UnifiedDiagnostic Diagnostic(
        string code,
        string message,
        SourceSpan span,
        SemanticId? nodeId = null) => new(
        code,
        UnifiedDiagnosticSeverity.Error,
        message,
        span,
        nodeId);

    private static CSharpPatchResult Failure(params UnifiedDiagnostic[] diagnostics) =>
        new(null, null, diagnostics);

    private static CSharpPatchResult Failure(IReadOnlyList<UnifiedDiagnostic> diagnostics) =>
        new(null, null, diagnostics);
}
