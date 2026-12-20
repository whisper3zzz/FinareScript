using Finare.Core;
using Finare.Core.Hir;
using Finare.Semantics;

namespace Finare.CSharp;

public sealed partial class CSharpPatchPlanApplier
{
    private static bool TryCreateCurrentOperation(
        SemanticPatchPlanStep step,
        CSharpAnalysisResult current,
        IReadOnlyDictionary<string, SemanticId> producedDefinitions,
        IReadOnlyDictionary<string, ProducedIfBranches> producedBranches,
        IReadOnlyDictionary<string, ProducedLoop> producedLoops,
        IReadOnlyDictionary<string, SemanticId> producedReturns,
        IReadOnlyDictionary<string, SemanticId> producedExpressions,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        HirCompilationUnit compilation = current.Hir ??
            throw new ArgumentException("Plan-step rebasing requires HIR.", nameof(current));
        if (!TryResolveProducedLocalReferences(
                step,
                producedDefinitions,
                out SemanticPatchPlanStep? resolvedStep,
                out diagnostic))
        {
            operation = null;
            return false;
        }

        step = resolvedStep!;
        IReadOnlyDictionary<SemanticId, HirNode> nodes = compilation
            .DescendantsAndSelf()
            .ToDictionary(static node => node.Id);
        var patchIndex = new HirPatchIndex(compilation);
        if (!nodes.TryGetValue(step.TargetNodeId, out HirNode? target))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Plan step '{step.StepId}' target '{step.TargetNodeId}' did not survive an earlier step.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        switch (step)
        {
            case ReplaceLiteralPatchPlanStep replace when target is HirLiteralExpression:
                operation = replace.ToOperation();
                diagnostic = null;
                return true;
            case ChangeOperatorPatchPlanStep changeOperator
                when target is HirUnaryExpression or HirBinaryExpression:
                operation = changeOperator.ToOperation();
                diagnostic = null;
                return true;
            case ReconnectArgumentPatchPlanStep reconnectArgument
                when target is HirInvocationExpression invocation:
                return TryRebaseArgumentReconnection(
                    reconnectArgument,
                    invocation,
                    out operation,
                    out diagnostic);
            case ReplaceExpressionInputPatchPlanStep expressionInput
                when target is HirExpression:
                operation = expressionInput.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedExpressionInputPatchPlanStep producedExpressionInput:
                return TryCreateProducedExpressionInputReplacement(
                    producedExpressionInput,
                    nodes,
                    producedExpressions,
                    out operation,
                    out diagnostic);
            case ReplaceAssignmentValuePatchPlanStep assignmentValue
                when target is HirAssignmentExpression:
                operation = assignmentValue.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceWhileConditionPatchPlanStep whileCondition
                when target is HirWhileStatement:
                operation = whileCondition.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedWhileConditionPatchPlanStep producedCondition:
                return TryCreateProducedWhileConditionReplacement(
                    producedCondition,
                    nodes,
                    producedLoops,
                    out operation,
                    out diagnostic);
            case ReplaceDoWhileConditionPatchPlanStep doWhileCondition
                when target is HirDoWhileStatement:
                operation = doWhileCondition.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedDoWhileConditionPatchPlanStep producedDoWhileCondition:
                return TryCreateProducedDoWhileConditionReplacement(
                    producedDoWhileCondition,
                    nodes,
                    producedLoops,
                    out operation,
                    out diagnostic);
            case ReplaceForConditionPatchPlanStep forCondition
                when target is HirForStatement:
                operation = forCondition.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedForConditionPatchPlanStep producedForCondition:
                return TryCreateProducedForConditionReplacement(
                    producedForCondition,
                    nodes,
                    producedLoops,
                    out operation,
                    out diagnostic);
            case ReplaceForEachCollectionPatchPlanStep forEachCollection
                when target is HirForEachStatement:
                operation = forEachCollection.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedForEachCollectionPatchPlanStep producedForEachCollection:
                return TryCreateProducedForEachCollectionReplacement(
                    producedForEachCollection,
                    nodes,
                    producedLoops,
                    out operation,
                    out diagnostic);
            case ReplaceForDeclarationInitializerPatchPlanStep forDeclaration
                when target is HirForVariableDeclarator:
                operation = forDeclaration.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceForAssignmentInitializerValuePatchPlanStep forAssignment
                when target is HirAssignmentExpression:
                operation = forAssignment.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceForIncrementorPatchPlanStep forIncrementor
                when target is HirUnaryExpression:
                operation = forIncrementor.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceIfConditionPatchPlanStep ifCondition
                when target is HirIfStatement:
                operation = ifCondition.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedIfConditionPatchPlanStep producedIfCondition:
                return TryCreateProducedIfConditionReplacement(
                    producedIfCondition,
                    nodes,
                    producedBranches,
                    out operation,
                    out diagnostic);
            case ReplaceLocalInitializerPatchPlanStep localInitializer
                when target is HirVariableDeclarationStatement:
                operation = localInitializer.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedLocalInitializerPatchPlanStep producedInitializer:
                return TryCreateProducedLocalInitializerReplacement(
                    producedInitializer,
                    nodes,
                    producedDefinitions,
                    out operation,
                    out diagnostic);
            case ReplaceReturnValuePatchPlanStep returnValue
                when target is HirReturnStatement:
                operation = returnValue.ToOperation();
                diagnostic = null;
                return true;
            case ReplaceProducedReturnValuePatchPlanStep producedReturn:
                return TryCreateProducedReturnValueReplacement(
                    producedReturn,
                    nodes,
                    producedReturns,
                    out operation,
                    out diagnostic);
            case InsertStatementPatchPlanStep insertion
                when patchIndex.TryGetBlock(
                    insertion.TargetNodeId,
                    out HirPatchIndex.BlockLocation? blockLocation):
                return TryRebaseInsertion(
                    insertion,
                    blockLocation!.Block,
                    out operation,
                    out diagnostic);
            case InsertBranchStatementPatchPlanStep branchInsertion:
                return TryCreateBranchInsertion(
                    branchInsertion,
                    patchIndex,
                    producedBranches,
                    out operation,
                    out diagnostic);
            case InsertLoopBodyStatementPatchPlanStep loopInsertion:
                return TryCreateLoopBodyInsertion(
                    loopInsertion,
                    patchIndex,
                    producedLoops,
                    out operation,
                    out diagnostic);
            case DeleteStatementPatchPlanStep deletion
                when patchIndex.TryGetStatement(
                    deletion.TargetNodeId,
                    out HirPatchIndex.StatementLocation? statementLocation):
                GetSiblings(
                    statementLocation!,
                    out SemanticId? deletionPreviousSiblingId,
                    out SemanticId? deletionNextSiblingId);
                operation = new DeleteStatementPatchOperation(
                    deletion.TargetNodeId,
                    statementLocation!.ParentBlock.Id,
                    deletionPreviousSiblingId,
                    deletionNextSiblingId);
                diagnostic = null;
                return true;
        }

        if (step is not (IntroduceTemporaryPatchPlanStep or ReconnectValuePatchPlanStep) ||
            target is not HirExpression expression ||
            !patchIndex.TryGetExpression(
                expression.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation) ||
            !patchIndex.TryGetStatement(
                expressionLocation!.ContainingStatement.Id,
                out HirPatchIndex.StatementLocation? expressionStatementLocation))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetKindMismatch,
                $"Plan step '{step.StepId}' no longer resolves to the required HIR shape.",
                target.Span,
                target.Id);
            return false;
        }

        GetSiblings(
            expressionStatementLocation!,
            out SemanticId? previousSiblingId,
            out SemanticId? nextSiblingId);
        operation = step switch
        {
            IntroduceTemporaryPatchPlanStep introduction => new IntroduceTemporaryPatchOperation(
                introduction.TargetNodeId,
                expressionLocation!.ContainingStatement.Id,
                expressionStatementLocation!.ParentBlock.Id,
                previousSiblingId,
                nextSiblingId,
                introduction.Name,
                introduction.TypeName,
                introduction.ExpectedTypeId),
            ReconnectValuePatchPlanStep reconnect when producedDefinitions.TryGetValue(
                reconnect.SourceStepId,
                out SemanticId sourceDefinitionId) => new ReconnectValuePatchOperation(
                    reconnect.TargetNodeId,
                    sourceDefinitionId,
                    expressionLocation!.ContainingStatement.Id,
                    expressionStatementLocation!.ParentBlock.Id,
                    previousSiblingId,
                    nextSiblingId,
                    reconnect.ExpectedTypeId,
                    reconnect.ExpectedTypeId),
            ReconnectValuePatchPlanStep => null,
            _ => throw new ArgumentOutOfRangeException(nameof(step), step.GetType().Name),
        };
        if (operation is not null)
        {
            diagnostic = null;
            return true;
        }

        var unresolved = (ReconnectValuePatchPlanStep)step;
        diagnostic = Diagnostic(
            SemanticPatchDiagnosticCodes.InvalidPatchPlan,
            $"Reconnect step '{unresolved.StepId}' could not resolve source step " +
            $"'{unresolved.SourceStepId}'.",
            expression.Span,
            expression.Id);
        return false;
    }

    private static bool TryResolveProducedLocalReferences(
        SemanticPatchPlanStep step,
        IReadOnlyDictionary<string, SemanticId> producedDefinitions,
        out SemanticPatchPlanStep? resolvedStep,
        out UnifiedDiagnostic? diagnostic)
    {
        IReadOnlyList<ProducedLocalReferencePatchExpression> references =
            SemanticPatchPlanExpressions.FindProducedLocalReferences(step);
        foreach (ProducedLocalReferencePatchExpression reference in references)
        {
            if (!producedDefinitions.ContainsKey(reference.SourceStepId))
            {
                resolvedStep = null;
                diagnostic = Diagnostic(
                    SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                    $"Plan step '{step.StepId}' could not resolve produced-local source step " +
                    $"'{reference.SourceStepId}'.",
                    SourceSpan.Unknown("<patch-plan>"),
                    step.TargetNodeId);
                return false;
            }
        }

        resolvedStep = SemanticPatchPlanExpressions.ResolveProducedLocalReferences(
            step,
            reference => new LocalReferencePatchExpression(
                producedDefinitions[reference.SourceStepId],
                reference.ExpectedName,
                reference.ExpectedTypeId));
        diagnostic = null;
        return true;
    }

    private static bool TryRebaseArgumentReconnection(
        ReconnectArgumentPatchPlanStep step,
        HirInvocationExpression invocation,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        int argumentIndex = FindArgumentIndex(invocation.Arguments, step.ExpectedArgumentNodeId);
        int sourceArgumentIndex = FindArgumentIndex(
            invocation.Arguments,
            step.ExpectedSourceArgumentNodeId);
        if (argumentIndex < 0 || sourceArgumentIndex < 0 || argumentIndex == sourceArgumentIndex)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Plan step '{step.StepId}' could not relocate both original invocation endpoints " +
                "after earlier stages.",
                invocation.Span,
                invocation.Id);
            return false;
        }

        operation = new ReconnectArgumentPatchOperation(
            step.TargetNodeId,
            argumentIndex,
            step.ExpectedArgumentNodeId,
            sourceArgumentIndex,
            step.ExpectedSourceArgumentNodeId,
            step.ExpectedArgumentTypeId,
            step.ExpectedSourceArgumentTypeId);
        diagnostic = null;
        return true;
    }

    private static int FindArgumentIndex(
        IReadOnlyList<HirExpression> arguments,
        SemanticId nodeId)
    {
        for (int index = 0; index < arguments.Count; index++)
        {
            if (arguments[index].Id == nodeId)
            {
                return index;
            }
        }

        return -1;
    }

    private static bool TryRebaseInsertion(
        InsertStatementPatchPlanStep step,
        HirBlockStatement block,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!TryResolveInsertionGap(
                block,
                step.ExpectedPreviousSiblingId,
                step.ExpectedNextSiblingId,
                out SemanticId? previousSiblingId,
                out SemanticId? nextSiblingId))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                $"Plan step '{step.StepId}' could not rebase its original insertion gap after " +
                "earlier stages.",
                block.Span,
                block.Id);
            return false;
        }

        operation = new InsertStatementPatchOperation(
            step.TargetNodeId,
            previousSiblingId,
            nextSiblingId,
            step.NewStatement);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateBranchInsertion(
        InsertBranchStatementPatchPlanStep step,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<string, ProducedIfBranches> producedBranches,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedBranches.TryGetValue(step.SourceStepId, out ProducedIfBranches branches))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                $"Branch insertion step '{step.StepId}' could not resolve source step " +
                $"'{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        SemanticId branchBlockId = step.Branch switch
        {
            IfBranchKind.Then => branches.ThenBlockId,
            IfBranchKind.Else => branches.ElseBlockId,
            _ => throw new ArgumentOutOfRangeException(nameof(step), step.Branch, null),
        };
        if (!patchIndex.TryGetBlock(
                branchBlockId,
                out HirPatchIndex.BlockLocation? branchLocation))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Branch insertion step '{step.StepId}' could not resolve the produced " +
                $"'{step.Branch}' block from source step '{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                branchBlockId);
            return false;
        }

        SemanticId? previousSiblingId = branchLocation!.Block.Statements.Count == 0
            ? null
            : branchLocation.Block.Statements[^1].Id;
        operation = new InsertStatementPatchOperation(
            branchBlockId,
            previousSiblingId,
            null,
            step.NewStatement);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateLoopBodyInsertion(
        InsertLoopBodyStatementPatchPlanStep step,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<string, ProducedLoop> producedLoops,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedLoops.TryGetValue(step.SourceStepId, out ProducedLoop loop))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                $"Loop-body insertion step '{step.StepId}' could not resolve source step " +
                $"'{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        if (!patchIndex.TryGetBlock(
                loop.BodyBlockId,
                out HirPatchIndex.BlockLocation? bodyLocation) ||
            !IsMatchingProducedLoop(bodyLocation!.EntryStatement, loop))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Loop-body insertion step '{step.StepId}' could not resolve the produced body " +
                $"from source step '{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                loop.BodyBlockId);
            return false;
        }

        SemanticId? previousSiblingId = bodyLocation.Block.Statements.Count == 0
            ? null
            : bodyLocation.Block.Statements[^1].Id;
        operation = new InsertStatementPatchOperation(
            loop.BodyBlockId,
            previousSiblingId,
            null,
            step.NewStatement);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedWhileConditionReplacement(
        ReplaceProducedWhileConditionPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, ProducedLoop> producedLoops,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedLoops.TryGetValue(step.SourceStepId, out ProducedLoop producedLoop) ||
            !nodes.TryGetValue(producedLoop.LoopId, out HirNode? node) ||
            node is not HirWhileStatement currentLoop ||
            currentLoop.Body.Id != producedLoop.BodyBlockId)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-while condition step '{step.StepId}' could not resolve loop source " +
                $"'{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceWhileConditionPatchOperation(
            currentLoop.Id,
            currentLoop.Condition.Id,
            step.NewCondition.ExpectedTypeId,
            step.NewCondition);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedForConditionReplacement(
        ReplaceProducedForConditionPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, ProducedLoop> producedLoops,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedLoops.TryGetValue(step.SourceStepId, out ProducedLoop producedLoop) ||
            !nodes.TryGetValue(producedLoop.LoopId, out HirNode? node) ||
            node is not HirForStatement { Condition: not null } currentLoop ||
            currentLoop.Body.Id != producedLoop.BodyBlockId)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-for condition step '{step.StepId}' could not resolve an explicit " +
                $"condition from loop source '{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceForConditionPatchOperation(
            currentLoop.Id,
            currentLoop.Condition.Id,
            step.NewCondition.ExpectedTypeId,
            step.NewCondition);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedDoWhileConditionReplacement(
        ReplaceProducedDoWhileConditionPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, ProducedLoop> producedLoops,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedLoops.TryGetValue(step.SourceStepId, out ProducedLoop producedLoop) ||
            !nodes.TryGetValue(producedLoop.LoopId, out HirNode? node) ||
            node is not HirDoWhileStatement currentLoop ||
            currentLoop.Body.Id != producedLoop.BodyBlockId)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-do-while condition step '{step.StepId}' could not resolve loop " +
                $"source '{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceDoWhileConditionPatchOperation(
            currentLoop.Id,
            currentLoop.Condition.Id,
            step.NewCondition.ExpectedTypeId,
            step.NewCondition);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedForEachCollectionReplacement(
        ReplaceProducedForEachCollectionPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, ProducedLoop> producedLoops,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedLoops.TryGetValue(step.SourceStepId, out ProducedLoop producedLoop) ||
            !nodes.TryGetValue(producedLoop.LoopId, out HirNode? node) ||
            node is not HirForEachStatement currentLoop ||
            currentLoop.Body.Id != producedLoop.BodyBlockId)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-foreach collection step '{step.StepId}' could not resolve loop " +
                $"source '{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceForEachCollectionPatchOperation(
            currentLoop.Id,
            currentLoop.Collection.Id,
            step.NewCollection.ExpectedTypeId,
            step.NewCollection);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedExpressionInputReplacement(
        ReplaceProducedExpressionInputPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, SemanticId> producedExpressions,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedExpressions.TryGetValue(step.SourceStepId, out SemanticId rootId) ||
            !nodes.TryGetValue(rootId, out HirNode? rootNode) ||
            rootNode is not HirExpression target)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-expression input step '{step.StepId}' could not resolve expression " +
                $"source step '{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        foreach (string pathPort in step.TargetPath)
        {
            if (!TryGetHirExpressionInput(target, pathPort, out HirExpression? child))
            {
                operation = null;
                diagnostic = Diagnostic(
                    SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                    $"Produced-expression input step '{step.StepId}' could not follow runtime " +
                    $"target-path port '{pathPort}' from source step '{step.SourceStepId}'.",
                    target.Span,
                    target.Id);
                return false;
            }

            target = child!;
        }

        if (!TryGetHirExpressionInput(target, step.InputPort, out HirExpression? input))
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.InvalidExpressionInputPort,
                $"Produced-expression input step '{step.StepId}' could not resolve runtime input " +
                $"port '{step.InputPort}'.",
                target.Span,
                target.Id);
            return false;
        }

        operation = new ReplaceExpressionInputPatchOperation(
            target.Id,
            step.InputPort,
            input!.Id,
            step.ExpectedInputTypeId,
            step.ExpectedTargetTypeId,
            step.NewInput);
        diagnostic = null;
        return true;
    }

    private static bool TryGetHirExpressionInput(
        HirExpression target,
        string inputPort,
        out HirExpression? input)
    {
        input = (target, inputPort) switch
        {
            (HirBinaryExpression binary, "left") => binary.Left,
            (HirBinaryExpression binary, "right") => binary.Right,
            (HirUnaryExpression unary, "operand") => unary.Operand,
            (HirCastExpression cast, "operand") => cast.Operand,
            (HirConditionalExpression conditional, "condition") => conditional.Condition,
            (HirConditionalExpression conditional, "whenTrue") => conditional.WhenTrue,
            (HirConditionalExpression conditional, "whenFalse") => conditional.WhenFalse,
            (HirConditionalAccessExpression conditionalAccess, "receiver") =>
                conditionalAccess.Receiver,
            _ => null,
        };
        if (input is not null)
        {
            return true;
        }

        if (target is not HirInvocationExpression invocation ||
            !inputPort.StartsWith("arg", StringComparison.Ordinal) ||
            !int.TryParse(inputPort.AsSpan(3), out int argumentIndex) ||
            argumentIndex < 0 ||
            argumentIndex >= invocation.Arguments.Count ||
            !string.Equals(inputPort, $"arg{argumentIndex}", StringComparison.Ordinal))
        {
            return false;
        }

        input = invocation.Arguments[argumentIndex];
        return true;
    }

    private static bool TryCreateProducedIfConditionReplacement(
        ReplaceProducedIfConditionPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, ProducedIfBranches> producedBranches,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedBranches.TryGetValue(step.SourceStepId, out ProducedIfBranches producedIf) ||
            !nodes.TryGetValue(producedIf.IfId, out HirNode? node) ||
            node is not HirIfStatement currentIf ||
            currentIf.Then.Id != producedIf.ThenBlockId ||
            currentIf.Else?.Id != producedIf.ElseBlockId)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-if condition step '{step.StepId}' could not resolve source step " +
                $"'{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceIfConditionPatchOperation(
            currentIf.Id,
            currentIf.Condition.Id,
            step.NewCondition.ExpectedTypeId,
            step.NewCondition);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedLocalInitializerReplacement(
        ReplaceProducedLocalInitializerPatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, SemanticId> producedDefinitions,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedDefinitions.TryGetValue(step.SourceStepId, out SemanticId definitionId) ||
            !nodes.TryGetValue(definitionId, out HirNode? node) ||
            node is not HirVariableDeclarationStatement { Initializer: not null } variable)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-local initializer step '{step.StepId}' could not resolve source step " +
                $"'{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceLocalInitializerPatchOperation(
            variable.Id,
            variable.Name,
            variable.Initializer.Id,
            step.NewInitializer.ExpectedTypeId,
            step.NewInitializer);
        diagnostic = null;
        return true;
    }

    private static bool TryCreateProducedReturnValueReplacement(
        ReplaceProducedReturnValuePatchPlanStep step,
        IReadOnlyDictionary<SemanticId, HirNode> nodes,
        IReadOnlyDictionary<string, SemanticId> producedReturns,
        out SemanticPatchOperation? operation,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!producedReturns.TryGetValue(step.SourceStepId, out SemanticId returnId) ||
            !nodes.TryGetValue(returnId, out HirNode? node) ||
            node is not HirReturnStatement { Expression: not null } returnStatement)
        {
            operation = null;
            diagnostic = Diagnostic(
                SemanticPatchDiagnosticCodes.TargetNotFound,
                $"Produced-return value step '{step.StepId}' could not resolve source step " +
                $"'{step.SourceStepId}'.",
                SourceSpan.Unknown("<patch-plan>"),
                step.TargetNodeId);
            return false;
        }

        operation = new ReplaceReturnValuePatchOperation(
            returnStatement.Id,
            returnStatement.Expression.Id,
            step.NewValue.ExpectedTypeId,
            step.NewValue);
        diagnostic = null;
        return true;
    }

}
