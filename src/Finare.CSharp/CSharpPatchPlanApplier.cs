using Finare.Core;
using Finare.Core.Hir;
using Finare.Semantics;

namespace Finare.CSharp;

public sealed partial class CSharpPatchPlanApplier
{
    private readonly CSharpSemanticPipeline pipeline = new();
    private readonly CSharpSourcePatchApplier stageApplier = new();

    public CSharpPatchResult Apply(
        CSharpCompilationRequest request,
        SemanticPatchPlanDocument plan)
    {
        ArgumentNullException.ThrowIfNull(request);
        SemanticPatchPlanJson.Validate(plan);

        CSharpAnalysisResult original = pipeline.Analyze(request);
        if (!original.Succeeded || original.Hir is null || original.Semantics is null)
        {
            return Failure(original.Diagnostics);
        }

        if (plan.SourceCompilationId != original.Hir.Id)
        {
            return Failure(new UnifiedDiagnostic(
                SemanticPatchDiagnosticCodes.BaselineMismatch,
                UnifiedDiagnosticSeverity.Error,
                $"Patch-plan baseline '{plan.SourceCompilationId}' does not match current source " +
                $"compilation '{original.Hir.Id}'. Re-analyze before applying the plan.",
                SourceSpan.Unknown("<patch-plan>")));
        }

        if (plan.SemanticConfigurationId != original.Semantics.ConfigurationId)
        {
            return Failure(new UnifiedDiagnostic(
                SemanticPatchDiagnosticCodes.ConfigurationMismatch,
                UnifiedDiagnosticSeverity.Error,
                $"Patch-plan semantic configuration '{plan.SemanticConfigurationId}' does not match " +
                $"current configuration '{original.Semantics.ConfigurationId}'.",
                SourceSpan.Unknown("<patch-plan>")));
        }

        IReadOnlyList<UnifiedDiagnostic>? initialFailures = ValidateInitialContexts(
            request,
            original,
            plan);
        if (initialFailures is not null)
        {
            return Failure(initialFailures);
        }

        CSharpCompilationRequest currentRequest = request;
        var producedDefinitions = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var producedBranches = new Dictionary<string, ProducedIfBranches>(StringComparer.Ordinal);
        var producedLoops = new Dictionary<string, ProducedLoop>(StringComparer.Ordinal);
        var producedReturns = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var producedExpressions = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        CSharpPatchResult? lastResult = null;
        foreach (SemanticPatchPlanStep step in plan.Steps)
        {
            CSharpAnalysisResult current = pipeline.Analyze(currentRequest);
            if (!current.Succeeded || current.Hir is null || current.Semantics is null)
            {
                return Failure(current.Diagnostics);
            }

            if (!TryCreateCurrentOperation(
                    step,
                    current,
                    producedDefinitions,
                    producedBranches,
                    producedLoops,
                    producedReturns,
                    producedExpressions,
                    out SemanticPatchOperation? operation,
                    out UnifiedDiagnostic? operationFailure))
            {
                return Failure(operationFailure!);
            }

            SemanticPatchDocument stagePatch = SemanticPatchDocument.Create(
                current.Hir.Id,
                current.Semantics.ConfigurationId,
                [operation!]);
            CSharpPatchResult stageResult = stageApplier.Apply(currentRequest, stagePatch);
            if (!stageResult.Succeeded ||
                stageResult.PatchedRequest is null ||
                stageResult.Analysis?.Hir is null)
            {
                return Failure(stageResult.Diagnostics);
            }

            HirStatement? insertedStatement = operation is InsertStatementPatchOperation insertionOperation
                ? FindInsertedStatement(stageResult.Analysis.Hir, insertionOperation)
                : null;
            if (ProducesBranches(step))
            {
                if (insertedStatement is not HirIfStatement { Else: not null } insertedIf)
                {
                    return Failure(new UnifiedDiagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        UnifiedDiagnosticSeverity.Error,
                        $"Plan step '{step.StepId}' succeeded but its produced branch blocks could " +
                        "not be resolved for later steps.",
                        SourceSpan.Unknown("<patch-plan>"),
                        step.TargetNodeId));
                }

                producedBranches.Add(
                    step.StepId,
                    new ProducedIfBranches(insertedIf.Id, insertedIf.Then.Id, insertedIf.Else.Id));
            }

            if (ProducesLoop(step))
            {
                ProducedLoop? producedLoop = insertedStatement switch
                {
                    HirWhileStatement insertedWhile => new ProducedLoop(
                        insertedWhile.Id,
                        insertedWhile.Body.Id),
                    HirDoWhileStatement insertedDoWhile => new ProducedLoop(
                        insertedDoWhile.Id,
                        insertedDoWhile.Body.Id),
                    HirForStatement insertedFor => new ProducedLoop(
                        insertedFor.Id,
                        insertedFor.Body.Id),
                    HirForEachStatement insertedForEach => new ProducedLoop(
                        insertedForEach.Id,
                        insertedForEach.Body.Id),
                    _ => null,
                };
                if (producedLoop is null)
                {
                    return Failure(new UnifiedDiagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        UnifiedDiagnosticSeverity.Error,
                        $"Plan step '{step.StepId}' succeeded but its produced loop body could " +
                        "not be resolved for later steps.",
                        SourceSpan.Unknown("<patch-plan>"),
                        step.TargetNodeId));
                }

                producedLoops.Add(step.StepId, producedLoop.Value);
            }

            if (ProducesReturnValue(step))
            {
                if (insertedStatement is not HirReturnStatement { Expression: not null } insertedReturn)
                {
                    return Failure(new UnifiedDiagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        UnifiedDiagnosticSeverity.Error,
                        $"Plan step '{step.StepId}' succeeded but its produced return value could " +
                        "not be resolved for later steps.",
                        SourceSpan.Unknown("<patch-plan>"),
                        step.TargetNodeId));
                }

                producedReturns.Add(step.StepId, insertedReturn.Id);
            }

            HirNode? introduced = step switch
            {
                IntroduceTemporaryPatchPlanStep introduction => FindIntroducedDefinition(
                    stageResult.Analysis.Hir,
                    introduction),
                InsertStatementPatchPlanStep or
                    InsertBranchStatementPatchPlanStep or
                    InsertLoopBodyStatementPatchPlanStep =>
                    GetInsertedDefinition(insertedStatement),
                _ => null,
            };
            if (ProducesLocal(step))
            {
                if (introduced is null)
                {
                    return Failure(new UnifiedDiagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        UnifiedDiagnosticSeverity.Error,
                        $"Plan step '{step.StepId}' succeeded but its produced local could not be " +
                        "resolved for later steps.",
                        SourceSpan.Unknown("<patch-plan>"),
                        step.TargetNodeId));
                }

                producedDefinitions.Add(step.StepId, introduced.Id);
            }

            if (SemanticPatchPlanExpressions.GetAuthoredExpression(step) is not null)
            {
                HirExpression? producedExpression = FindProducedExpression(
                    stageResult.Analysis.Hir,
                    operation!,
                    insertedStatement);
                if (producedExpression is null)
                {
                    return Failure(new UnifiedDiagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        UnifiedDiagnosticSeverity.Error,
                        $"Plan step '{step.StepId}' succeeded but its produced expression root " +
                        "could not be resolved for later steps.",
                        SourceSpan.Unknown("<patch-plan>"),
                        step.TargetNodeId));
                }

                producedExpressions.Add(step.StepId, producedExpression.Id);
            }

            currentRequest = AdvanceRequest(
                stageResult.PatchedRequest,
                stageResult.Analysis);
            lastResult = new CSharpPatchResult(
                currentRequest,
                stageResult.Analysis,
                stageResult.Diagnostics);
        }

        return lastResult ?? throw new InvalidOperationException(
            "A validated semantic patch plan completed without executing any steps.");
    }

    private IReadOnlyList<UnifiedDiagnostic>? ValidateInitialContexts(
        CSharpCompilationRequest request,
        CSharpAnalysisResult analysis,
        SemanticPatchPlanDocument plan)
    {
        HirCompilationUnit compilation = analysis.Hir ??
            throw new ArgumentException("Initial plan validation requires HIR.", nameof(analysis));
        BoundCompilation semantics = analysis.Semantics ??
            throw new ArgumentException("Initial plan validation requires bound semantics.", nameof(analysis));
        IReadOnlyDictionary<SemanticId, HirNode> nodes = compilation
            .DescendantsAndSelf()
            .ToDictionary(static node => node.Id);
        var patchIndex = new HirPatchIndex(compilation);
        var producerMethods = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var branchProducerMethods = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var loopProducerMethods = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var localInitializerProducerMethods = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var returnProducerMethods = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        var expressionProducerMethods = new Dictionary<string, SemanticId>(StringComparer.Ordinal);
        foreach (SemanticPatchPlanStep step in plan.Steps)
        {
            if (!nodes.TryGetValue(step.TargetNodeId, out HirNode? target))
            {
                return [Diagnostic(
                    SemanticPatchDiagnosticCodes.TargetNotFound,
                    $"Patch-plan target '{step.TargetNodeId}' was not found in the initial HIR.",
                    SourceSpan.Unknown("<patch-plan>"),
                    step.TargetNodeId)];
            }

            if (!TryGetStepMethod(step, target, patchIndex, out HirMethodDeclaration? method))
            {
                return [Diagnostic(
                    SemanticPatchDiagnosticCodes.TargetKindMismatch,
                    $"Patch-plan target '{step.TargetNodeId}' does not have the structure required " +
                    $"by step '{step.StepId}'.",
                    target.Span,
                    target.Id)];
            }

            CSharpSourceDocument source = request.Sources.Single(
                candidate => candidate.LogicalPath == target.Span.FilePath);
            if (source.IdentitySidecar is null)
            {
                return [Diagnostic(
                    SemanticPatchDiagnosticCodes.PlanRequiresPersistentIdentity,
                    "A multi-stage patch plan requires a persistent identity sidecar on every " +
                    "target document so later stages can resolve nodes after source spans change.",
                    target.Span,
                    target.Id)];
            }

            IReadOnlyList<ProducedLocalReferencePatchExpression> producedReferences =
                SemanticPatchPlanExpressions.FindProducedLocalReferences(step);
            foreach (ProducedLocalReferencePatchExpression reference in producedReferences)
            {
                if (!producerMethods.TryGetValue(
                        reference.SourceStepId,
                        out SemanticId valueProducerMethodId) ||
                    valueProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Plan step '{step.StepId}' and produced-local source step " +
                        $"'{reference.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }

            if (step is ReconnectValuePatchPlanStep reconnect)
            {
                UnifiedDiagnostic? reconnectFailure = ValidateInitialReconnection(
                    reconnect,
                    target,
                    semantics,
                    patchIndex,
                    producerMethods,
                    method!);
                if (reconnectFailure is not null)
                {
                    return [reconnectFailure];
                }
            }
            else if (step is InsertBranchStatementPatchPlanStep branchInsertion)
            {
                if (!branchProducerMethods.TryGetValue(
                        branchInsertion.SourceStepId,
                        out SemanticId branchProducerMethodId) ||
                    branchProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Branch insertion step '{branchInsertion.StepId}' and source step " +
                        $"'{branchInsertion.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is InsertLoopBodyStatementPatchPlanStep loopInsertion)
            {
                if (!loopProducerMethods.TryGetValue(
                        loopInsertion.SourceStepId,
                        out SemanticId loopProducerMethodId) ||
                    loopProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Loop-body insertion step '{loopInsertion.StepId}' and source step " +
                        $"'{loopInsertion.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedWhileConditionPatchPlanStep producedCondition)
            {
                if (!loopProducerMethods.TryGetValue(
                        producedCondition.SourceStepId,
                        out SemanticId loopProducerMethodId) ||
                    loopProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-while condition step '{producedCondition.StepId}' and source " +
                        $"step '{producedCondition.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedDoWhileConditionPatchPlanStep producedDoCondition)
            {
                if (!loopProducerMethods.TryGetValue(
                        producedDoCondition.SourceStepId,
                        out SemanticId loopProducerMethodId) ||
                    loopProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-do-while condition step '{producedDoCondition.StepId}' and " +
                        $"source step '{producedDoCondition.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedForConditionPatchPlanStep producedForCondition)
            {
                if (!loopProducerMethods.TryGetValue(
                        producedForCondition.SourceStepId,
                        out SemanticId loopProducerMethodId) ||
                    loopProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-for condition step '{producedForCondition.StepId}' and source " +
                        $"step '{producedForCondition.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedForEachCollectionPatchPlanStep producedForEachCollection)
            {
                if (!loopProducerMethods.TryGetValue(
                        producedForEachCollection.SourceStepId,
                        out SemanticId loopProducerMethodId) ||
                    loopProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-foreach collection step '{producedForEachCollection.StepId}' " +
                        $"and source step '{producedForEachCollection.SourceStepId}' target " +
                        "different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedIfConditionPatchPlanStep producedIfCondition)
            {
                if (!branchProducerMethods.TryGetValue(
                        producedIfCondition.SourceStepId,
                        out SemanticId branchProducerMethodId) ||
                    branchProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-if condition step '{producedIfCondition.StepId}' and source " +
                        $"step '{producedIfCondition.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedLocalInitializerPatchPlanStep producedInitializer)
            {
                if (!localInitializerProducerMethods.TryGetValue(
                        producedInitializer.SourceStepId,
                        out SemanticId localProducerMethodId) ||
                    localProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-local initializer step '{producedInitializer.StepId}' and " +
                        $"source step '{producedInitializer.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedReturnValuePatchPlanStep producedReturn)
            {
                if (!returnProducerMethods.TryGetValue(
                        producedReturn.SourceStepId,
                        out SemanticId returnProducerMethodId) ||
                    returnProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-return value step '{producedReturn.StepId}' and source step " +
                        $"'{producedReturn.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            else if (step is ReplaceProducedExpressionInputPatchPlanStep producedExpressionInput)
            {
                if (!expressionProducerMethods.TryGetValue(
                        producedExpressionInput.SourceStepId,
                        out SemanticId expressionProducerMethodId) ||
                    expressionProducerMethodId != method!.Id)
                {
                    return [Diagnostic(
                        SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                        $"Produced-expression input step '{producedExpressionInput.StepId}' and " +
                        $"source step '{producedExpressionInput.SourceStepId}' target different methods.",
                        target.Span,
                        target.Id)];
                }
            }
            // A produced value does not exist in the external baseline. Its method relationship
            // was checked above; the complete operation is validated against the reanalyzed
            // in-memory source when that stage executes.
            else if (producedReferences.Count == 0)
            {
                SemanticPatchOperation initialOperation = GetInitialOperation(step);
                CSharpPatchResult validationResult = stageApplier.Apply(
                    request,
                    SemanticPatchDocument.Create(
                        compilation.Id,
                        semantics.ConfigurationId,
                        [initialOperation]));
                if (!validationResult.Succeeded)
                {
                    return validationResult.Diagnostics;
                }
            }

            if (ProducesLocal(step))
            {
                producerMethods.Add(step.StepId, method!.Id);
            }

            if (ProducesBranches(step))
            {
                branchProducerMethods.Add(step.StepId, method!.Id);
            }

            if (ProducesLoop(step))
            {
                loopProducerMethods.Add(step.StepId, method!.Id);
            }

            if (ProducesLocalInitializer(step))
            {
                localInitializerProducerMethods.Add(step.StepId, method!.Id);
            }

            if (ProducesReturnValue(step))
            {
                returnProducerMethods.Add(step.StepId, method!.Id);
            }

            if (SemanticPatchPlanExpressions.GetAuthoredExpression(step) is not null)
            {
                expressionProducerMethods.Add(step.StepId, method!.Id);
            }
        }

        return null;
    }

    private static UnifiedDiagnostic? ValidateInitialReconnection(
        ReconnectValuePatchPlanStep reconnect,
        HirNode target,
        BoundCompilation semantics,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<string, SemanticId> producerMethods,
        HirMethodDeclaration method)
    {
        if (target is not HirExpression expression ||
            !patchIndex.TryGetExpression(
                expression.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation))
        {
            return Diagnostic(
                SemanticPatchDiagnosticCodes.TargetKindMismatch,
                $"Patch-plan target '{reconnect.TargetNodeId}' is not an indexed expression.",
                target.Span,
                target.Id);
        }

        if (expressionLocation!.ContainingStatement.Id != reconnect.ExpectedContainingStatementId)
        {
            return Diagnostic(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Plan step '{reconnect.StepId}' expected containing statement " +
                $"'{reconnect.ExpectedContainingStatementId}', but its target is inside " +
                $"'{expressionLocation.ContainingStatement.Id}'.",
                expression.Span,
                expression.Id);
        }

        if (!patchIndex.TryGetStatement(
                reconnect.ExpectedContainingStatementId,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            statementLocation!.ParentBlock.Id != reconnect.ExpectedParentBlockId ||
            !SiblingsMatch(
                statementLocation,
                reconnect.ExpectedPreviousSiblingId,
                reconnect.ExpectedNextSiblingId))
        {
            return Diagnostic(
                SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
                $"Initial parent-block or sibling preconditions failed for plan step " +
                $"'{reconnect.StepId}'.",
                expression.Span,
                expression.Id);
        }

        BoundNodeInfo? binding = semantics.Nodes.SingleOrDefault(
            candidate => candidate.NodeId == expression.Id);
        if (binding?.TypeId != reconnect.ExpectedTypeId)
        {
            return Diagnostic(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Plan step '{reconnect.StepId}' expected target type " +
                $"'{reconnect.ExpectedTypeId}', but the current type is '{binding?.TypeId}'.",
                expression.Span,
                expression.Id);
        }

        if (!producerMethods.TryGetValue(reconnect.SourceStepId, out SemanticId producerMethodId) ||
            producerMethodId != method.Id)
        {
            return Diagnostic(
                SemanticPatchDiagnosticCodes.InvalidPatchPlan,
                $"Reconnect step '{reconnect.StepId}' and source step " +
                $"'{reconnect.SourceStepId}' target different methods.",
                expression.Span,
                expression.Id);
        }

        return null;
    }

}
