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
    private const string IdentityAnnotationKind = "Finare.IdentityPin";
    private const string PatchLocatorAnnotationKind = "Finare.PatchLocator";
    private static readonly SymbolDisplayFormat ExactPatchTypeMetadataFormat = new(
        globalNamespaceStyle: SymbolDisplayGlobalNamespaceStyle.Omitted,
        typeQualificationStyle: SymbolDisplayTypeQualificationStyle.NameAndContainingTypesAndNamespaces,
        genericsOptions: SymbolDisplayGenericsOptions.IncludeTypeParameters,
        miscellaneousOptions:
            SymbolDisplayMiscellaneousOptions.EscapeKeywordIdentifiers |
            SymbolDisplayMiscellaneousOptions.IncludeNullableReferenceTypeModifier);
    private static readonly IReadOnlyDictionary<string, string> BinaryOperatorFamilies =
        new Dictionary<string, string>(StringComparer.Ordinal)
        {
            ["+"] = "arithmetic",
            ["-"] = "arithmetic",
            ["*"] = "arithmetic",
            ["/"] = "arithmetic",
            ["%"] = "arithmetic",
            ["<<"] = "shift",
            [">>"] = "shift",
            ["<"] = "relational",
            [">"] = "relational",
            ["<="] = "relational",
            [">="] = "relational",
            ["=="] = "equality",
            ["!="] = "equality",
            ["&"] = "bitwise",
            ["^"] = "bitwise",
            ["|"] = "bitwise",
            ["&&"] = "conditionalLogical",
            ["||"] = "conditionalLogical",
        };
    private static readonly IReadOnlyDictionary<string, string> UnaryOperatorFamilies =
        new Dictionary<string, string>(StringComparer.Ordinal)
        {
            ["+"] = "numericSign",
            ["-"] = "numericSign",
            ["!"] = "logicalNot",
            ["~"] = "bitwiseNot",
        };
    private static readonly IReadOnlySet<string> StableTemporaryBinaryOperators =
        new HashSet<string>(StringComparer.Ordinal)
        {
            "+",
            "-",
            "*",
            "<<",
            ">>",
            "<",
            ">",
            "<=",
            ">=",
            "==",
            "!=",
            "&",
            "^",
            "|",
        };
    private static readonly IReadOnlySet<string> GraphExpressionBinaryOperators =
        new HashSet<string>(StringComparer.Ordinal)
        {
            "+",
            "-",
            "*",
            "<<",
            ">>",
            "<",
            ">",
            "<=",
            ">=",
            "==",
            "!=",
            "&",
            "^",
            "|",
            "&&",
            "||",
            "??",
        };
    private static readonly IReadOnlySet<string> GraphExpressionUnaryOperators =
        new HashSet<string>(StringComparer.Ordinal)
        {
            "+",
            "-",
            "!",
            "~",
        };

    private readonly CSharpSemanticPipeline pipeline = new();

    public CSharpPatchResult Apply(
        CSharpCompilationRequest request,
        SemanticPatchDocument patch)
    {
        ArgumentNullException.ThrowIfNull(request);
        SemanticPatchJson.Validate(patch);

        CSharpAnalysisResult original = pipeline.Analyze(request);
        if (!original.Succeeded || original.Hir is null)
        {
            return Failure(original.Diagnostics);
        }

        if (patch.SourceCompilationId != original.Hir.Id)
        {
            return Failure(new UnifiedDiagnostic(
                SemanticPatchDiagnosticCodes.BaselineMismatch,
                UnifiedDiagnosticSeverity.Error,
                $"Patch baseline '{patch.SourceCompilationId}' does not match current source " +
                $"compilation '{original.Hir.Id}'. Re-analyze the source before applying the patch.",
                SourceSpan.Unknown("<patch>")));
        }

        if (original.Semantics is null ||
            patch.SemanticConfigurationId != original.Semantics.ConfigurationId)
        {
            return Failure(new UnifiedDiagnostic(
                SemanticPatchDiagnosticCodes.ConfigurationMismatch,
                UnifiedDiagnosticSeverity.Error,
                $"Patch semantic configuration '{patch.SemanticConfigurationId}' does not match current " +
                $"configuration '{original.Semantics?.ConfigurationId}'. Re-analyze the graph before " +
                "applying the patch.",
                SourceSpan.Unknown("<patch>")));
        }

        IReadOnlyDictionary<SemanticId, HirNode> hirNodes = original.Hir
            .DescendantsAndSelf()
            .ToDictionary(static node => node.Id);
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes = original.Semantics.Nodes
            .ToDictionary(static node => node.NodeId);
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods = original.Semantics.Methods
            .ToDictionary(static method => method.Id);
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types = original.Semantics.Types
            .ToDictionary(static type => type.Id);
        var patchIndex = new HirPatchIndex(original.Hir);
        var graphSafetyIndex = new GraphPatchSafetyIndex(
            original.Hir,
            original.Semantics,
            patchIndex);
        var useDefinitionIndex = new HirUseDefinitionIndex(original.Hir, boundNodes);
        GraphDocument graph = new HirGraphProjector().Project(
            original.Hir,
            original.Semantics,
            original.DeclarationReferences);
        var documents = request.Sources.ToDictionary(
            static source => source.LogicalPath,
            source => new ParsedDocument(
                source,
                CSharpSyntaxTree.ParseText(
                    source.Source,
                    request.Settings.ParseOptions,
                    source.LogicalPath)));
        var replacements = new Dictionary<string, List<PendingReplacement>>(StringComparer.Ordinal);

        foreach (SemanticPatchOperation operation in patch.Operations
                     .OrderBy(static operation => operation.TargetNodeId.Value, StringComparer.Ordinal))
        {
            OperationPlan plan = operation switch
            {
                ReplaceLiteralPatchOperation replace => PlanLiteralReplacement(
                    replace,
                    hirNodes,
                    documents),
                ChangeOperatorPatchOperation changeOperator => PlanOperatorChange(
                    changeOperator,
                    hirNodes,
                    boundNodes,
                    documents),
                ReconnectArgumentPatchOperation reconnectArgument => PlanArgumentReconnection(
                    reconnectArgument,
                    hirNodes,
                    boundNodes,
                    methods,
                    documents),
                ReplaceExpressionInputPatchOperation expressionInput =>
                    PlanExpressionInputReplacement(
                        expressionInput,
                        hirNodes,
                        patchIndex,
                        useDefinitionIndex,
                        boundNodes,
                        methods,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceAssignmentValuePatchOperation assignmentValue =>
                    PlanAssignmentValueReplacement(
                        assignmentValue,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceWhileConditionPatchOperation whileCondition =>
                    PlanWhileConditionReplacement(
                        whileCondition,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceDoWhileConditionPatchOperation doWhileCondition =>
                    PlanDoWhileConditionReplacement(
                        doWhileCondition,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceForConditionPatchOperation forCondition =>
                    PlanForConditionReplacement(
                        forCondition,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceForEachCollectionPatchOperation forEachCollection =>
                    PlanForEachCollectionReplacement(
                        forEachCollection,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceForDeclarationInitializerPatchOperation forDeclaration =>
                    PlanForDeclarationInitializerReplacement(
                        forDeclaration,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceForAssignmentInitializerValuePatchOperation forAssignment =>
                    PlanForAssignmentInitializerValueReplacement(
                        forAssignment,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceForIncrementorPatchOperation forIncrementor =>
                    PlanForIncrementorReplacement(
                        forIncrementor,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceIfConditionPatchOperation ifCondition =>
                    PlanIfConditionReplacement(
                        ifCondition,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceLocalInitializerPatchOperation localInitializer =>
                    PlanLocalInitializerReplacement(
                        localInitializer,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceReturnValuePatchOperation returnValue =>
                    PlanReturnValueReplacement(
                        returnValue,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        methods,
                        types,
                        graphSafetyIndex,
                        documents),
                InsertStatementPatchOperation insertStatement => PlanStatementInsertion(
                    insertStatement,
                    hirNodes,
                    patchIndex,
                    boundNodes,
                    methods,
                    types,
                    graphSafetyIndex,
                    documents),
                DeleteStatementPatchOperation deleteStatement => PlanStatementDeletion(
                    deleteStatement,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    documents),
                MoveStatementPatchOperation moveStatement => PlanStatementMove(
                    moveStatement,
                    hirNodes,
                    patchIndex,
                    boundNodes,
                    documents),
                DuplicateStatementPatchOperation duplicateStatement => PlanStatementDuplication(
                    duplicateStatement,
                    hirNodes,
                    patchIndex,
                    documents),
                DuplicateStatementRangePatchOperation duplicateStatements =>
                    PlanStatementRangeDuplication(
                        duplicateStatements,
                        hirNodes,
                        patchIndex,
                        useDefinitionIndex,
                        graphSafetyIndex,
                        documents),
                ExtractCallablePatchOperation extractCallable => PlanCallableExtraction(
                    extractCallable,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    types,
                    documents),
                CollapseStatementRangePatchOperation collapseStatements =>
                    PlanStatementCollapse(
                        collapseStatements,
                        hirNodes,
                        patchIndex,
                        documents),
                ExpandBlockPatchOperation expandBlock => PlanBlockExpansion(
                    expandBlock,
                    hirNodes,
                    patchIndex,
                    documents),
                InsertSwitchSectionPatchOperation insertSwitchSection =>
                    PlanSwitchSectionInsertion(
                        insertSwitchSection,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                ReplaceSwitchSectionPatchOperation replaceSwitchSection =>
                    PlanSwitchSectionReplacement(
                        replaceSwitchSection,
                        hirNodes,
                        patchIndex,
                        boundNodes,
                        types,
                        graphSafetyIndex,
                        documents),
                MoveSwitchSectionPatchOperation moveSwitchSection => PlanSwitchSectionMove(
                    moveSwitchSection,
                    hirNodes,
                    documents),
                DeleteSwitchSectionPatchOperation deleteSwitchSection =>
                    PlanSwitchSectionDeletion(
                        deleteSwitchSection,
                        hirNodes,
                        documents),
                IntroduceTemporaryPatchOperation introduceTemporary => PlanTemporaryIntroduction(
                    introduceTemporary,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types,
                    documents),
                ReconnectValuePatchOperation reconnectValue => PlanValueReconnection(
                    reconnectValue,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types,
                    graphSafetyIndex,
                    documents),
                ReconnectDataEdgePatchOperation reconnectDataEdge => PlanDataEdgeReconnection(
                    reconnectDataEdge,
                    graph,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types,
                    graphSafetyIndex,
                    documents),
                DisconnectDataEdgePatchOperation disconnectDataEdge => PlanDataEdgeDisconnection(
                    disconnectDataEdge,
                    graph,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types,
                    graphSafetyIndex,
                    documents),
                SetDataInputValuePatchOperation setDataInputValue => PlanDataInputValue(
                    setDataInputValue,
                    graph,
                    hirNodes,
                    patchIndex,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types,
                    graphSafetyIndex,
                    documents),
                _ => throw new InvalidOperationException(
                    $"Validated patch operation '{operation.GetType().Name}' was not handled."),
            };
            if (plan.Diagnostic is not null)
            {
                return Failure(plan.Diagnostic);
            }

            PendingReplacement replacement = plan.Replacement ??
                throw new InvalidOperationException("A successful patch plan did not contain a replacement.");
            if (!TryAddReplacement(replacements, replacement, out UnifiedDiagnostic? overlapDiagnostic))
            {
                return Failure(overlapDiagnostic!);
            }
        }

        IReadOnlyDictionary<string, IdentitySidecarDocument> effectiveSidecars = original.IdentitySidecars
            .ToDictionary(static sidecar => sidecar.SourcePath, StringComparer.Ordinal);
        CSharpSourceDocument[] patchedSources = request.Sources
            .Select(source => ReplaceDocument(
                source,
                documents[source.LogicalPath],
                replacements,
                effectiveSidecars.GetValueOrDefault(source.LogicalPath),
                hirNodes))
            .ToArray();
        var patchedRequest = new CSharpCompilationRequest(
            request.AssemblyName,
            patchedSources,
            request.ReferencePaths,
            request.EffectCatalog,
            request.Settings,
            request.RuntimeReferencePaths,
            request.IncludeDefaultReferences, request.SourceGeneratorPaths);
        CSharpAnalysisResult patchedAnalysis = pipeline.Analyze(patchedRequest);
        if (!patchedAnalysis.Succeeded)
        {
            return Failure(patchedAnalysis.Diagnostics);
        }

        SemanticPatchOperation? controlFlowOperation = patch.Operations.FirstOrDefault(
            static operation => operation is MoveStatementPatchOperation or
                DuplicateStatementPatchOperation or DuplicateStatementRangePatchOperation or
                ExtractCallablePatchOperation or
                CollapseStatementRangePatchOperation or ExpandBlockPatchOperation or
                InsertSwitchSectionPatchOperation or ReplaceSwitchSectionPatchOperation or
                MoveSwitchSectionPatchOperation or DeleteSwitchSectionPatchOperation ||
                operation is InsertStatementPatchOperation
                {
                    NewStatement: SwitchPatchStatement,
                });
        if (controlFlowOperation is not null)
        {
            try
            {
                GraphDocument patchedGraph = new HirGraphProjector().Project(
                    patchedAnalysis.Hir!,
                    patchedAnalysis.Semantics!,
                    patchedAnalysis.DeclarationReferences);
                _ = new GraphControlFlowAnalyzer().AnalyzeAndValidate(patchedGraph);
            }
            catch (InvalidOperationException exception)
            {
                HirNode? target = hirNodes.GetValueOrDefault(controlFlowOperation.TargetNodeId);
                return Failure(new UnifiedDiagnostic(
                    controlFlowOperation switch
                    {
                        MoveStatementPatchOperation =>
                            SemanticPatchDiagnosticCodes.InvalidControlFlowReconnection,
                        DuplicateStatementPatchOperation =>
                            SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                        DuplicateStatementRangePatchOperation =>
                            SemanticPatchDiagnosticCodes.InvalidStatementDuplication,
                        ExtractCallablePatchOperation =>
                            SemanticPatchDiagnosticCodes.InvalidCallableExtraction,
                        CollapseStatementRangePatchOperation =>
                            SemanticPatchDiagnosticCodes.InvalidRegionCollapse,
                        ExpandBlockPatchOperation =>
                            SemanticPatchDiagnosticCodes.InvalidRegionExpansion,
                        _ => SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                    },
                    UnifiedDiagnosticSeverity.Error,
                    "The structured control edit was rejected because its projected CFG is " +
                    $"invalid or irreducible: {exception.Message}",
                    target?.Span ?? SourceSpan.Unknown("<patch>"),
                    controlFlowOperation.TargetNodeId));
            }
        }

        UnifiedDiagnostic? authoredExpressionFailure =
            ValidateConditionalMemberAccessResults(patch, patchedRequest, patchedAnalysis);
        if (authoredExpressionFailure is not null)
        {
            return Failure(authoredExpressionFailure);
        }

        return new CSharpPatchResult(patchedRequest, patchedAnalysis, patchedAnalysis.Diagnostics);
    }

    private static UnifiedDiagnostic? ValidateConditionalMemberAccessResults(
        SemanticPatchDocument patch,
        CSharpCompilationRequest request,
        CSharpAnalysisResult analysis)
    {
        HirCompilationUnit hir = analysis.Hir ??
            throw new ArgumentException("Patched expression validation requires HIR.", nameof(analysis));
        BoundCompilation semantics = analysis.Semantics ??
            throw new ArgumentException(
                "Patched expression validation requires bound semantics.",
                nameof(analysis));
        IReadOnlyDictionary<SemanticId, HirNode> nodes = hir
            .DescendantsAndSelf()
            .ToDictionary(static node => node.Id);
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes = semantics.Nodes
            .ToDictionary(static node => node.NodeId);
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types = semantics.Types
            .ToDictionary(static type => type.Id);
        SyntaxTree[] syntaxTrees = request.Sources
            .Select(source => CSharpSyntaxTree.ParseText(
                source.Source,
                request.Settings.ParseOptions,
                source.LogicalPath))
            .ToArray();
        CSharpCompilation compilation = new CSharpCompilationHost().Create(request, syntaxTrees);
        IReadOnlyDictionary<string, ExactBindingContext> exactContexts = syntaxTrees
            .ToDictionary(
                static tree => tree.FilePath,
                tree => new ExactBindingContext(
                    compilation.GetSemanticModel(tree, ignoreAccessibility: false),
                    tree.GetRoot()),
                StringComparer.Ordinal);

        foreach (SemanticPatchOperation operation in patch.Operations)
        {
            PatchExpression? authored = GetAuthoredPatchExpression(operation);
            if (authored is null || !ContainsConditionalMemberAccess(authored))
            {
                continue;
            }

            HirExpression? actual = FindPatchedAuthoredExpression(operation, nodes);
            if (actual is null)
            {
                return new UnifiedDiagnostic(
                    SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                    UnifiedDiagnosticSeverity.Error,
                    "The emitted conditional member access could not be correlated with its " +
                    "post-patch HIR root.",
                    SourceSpan.Unknown("<patch>"),
                    operation.TargetNodeId);
            }

            if (!TryValidateAuthoredExpression(
                    authored,
                    actual,
                    boundNodes,
                    types,
                    exactContexts,
                    out string? failure))
            {
                return new UnifiedDiagnostic(
                    SemanticPatchDiagnosticCodes.TypeMismatch,
                    UnifiedDiagnosticSeverity.Error,
                    failure ?? "The emitted conditional member access changed semantic shape or type.",
                    actual.Span,
                    actual.Id);
            }
        }

        return null;
    }

    private static PatchExpression? GetAuthoredPatchExpression(
        SemanticPatchOperation operation) => operation switch
        {
            ReplaceExpressionInputPatchOperation replacement => replacement.NewInput,
            ReplaceAssignmentValuePatchOperation replacement => replacement.NewValue,
            ReplaceWhileConditionPatchOperation replacement => replacement.NewCondition,
            ReplaceDoWhileConditionPatchOperation replacement => replacement.NewCondition,
            ReplaceForConditionPatchOperation replacement => replacement.NewCondition,
            ReplaceForEachCollectionPatchOperation replacement => replacement.NewCollection,
            ReplaceForDeclarationInitializerPatchOperation replacement =>
                replacement.NewInitializer,
            ReplaceForAssignmentInitializerValuePatchOperation replacement => replacement.NewValue,
            ReplaceForIncrementorPatchOperation replacement => replacement.NewOperand,
            ReplaceIfConditionPatchOperation replacement => replacement.NewCondition,
            ReplaceLocalInitializerPatchOperation replacement => replacement.NewInitializer,
            ReplaceReturnValuePatchOperation replacement => replacement.NewValue,
            InsertStatementPatchOperation
            {
                NewStatement: LocalAssignmentPatchStatement assignment,
            } => assignment.Value,
            InsertStatementPatchOperation
            {
                NewStatement: LocalDeclarationPatchStatement local,
            } => local.Initializer,
            InsertStatementPatchOperation
            {
                NewStatement: IfPatchStatement branch,
            } => branch.Condition,
            InsertStatementPatchOperation
            {
                NewStatement: WhilePatchStatement loop,
            } => loop.Condition,
            InsertStatementPatchOperation
            {
                NewStatement: DoWhilePatchStatement loop,
            } => loop.Condition,
            InsertStatementPatchOperation
            {
                NewStatement: ForEachPatchStatement loop,
            } => loop.Collection,
            InsertStatementPatchOperation
            {
                NewStatement: ReturnPatchStatement { Expression: not null } valueReturn,
            } => valueReturn.Expression,
            _ => null,
        };

    private static bool ContainsConditionalMemberAccess(PatchExpression expression) => expression switch
    {
        ConditionalMemberAccessPatchExpression => true,
        UnaryPatchExpression unary => ContainsConditionalMemberAccess(unary.Operand),
        BinaryPatchExpression binary =>
            ContainsConditionalMemberAccess(binary.Left) ||
            ContainsConditionalMemberAccess(binary.Right),
        CastPatchExpression cast => ContainsConditionalMemberAccess(cast.Operand),
        ConditionalPatchExpression conditional =>
            ContainsConditionalMemberAccess(conditional.Condition) ||
            ContainsConditionalMemberAccess(conditional.WhenTrue) ||
            ContainsConditionalMemberAccess(conditional.WhenFalse),
        MemberAccessPatchExpression member => ContainsConditionalMemberAccess(member.Receiver),
        MemberInvocationPatchExpression invocation =>
            ContainsConditionalMemberAccess(invocation.Receiver) ||
            invocation.Arguments.Any(ContainsConditionalMemberAccess),
        _ => false,
    };

    private static HirExpression? FindPatchedAuthoredExpression(
        SemanticPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> nodes)
    {
        switch (operation)
        {
            case ReplaceExpressionInputPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirExpression target &&
                TryGetExpressionInput(
                    target,
                    replacement.InputPort,
                    out HirExpression? input,
                    out _):
                return input;
            case ReplaceAssignmentValuePatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirAssignmentExpression assignment:
                return assignment.Value;
            case ReplaceWhileConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirWhileStatement loop:
                return loop.Condition;
            case ReplaceDoWhileConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirDoWhileStatement loop:
                return loop.Condition;
            case ReplaceForConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirForStatement loop:
                return loop.Condition;
            case ReplaceForEachCollectionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirForEachStatement loop:
                return loop.Collection;
            case ReplaceForDeclarationInitializerPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirForVariableDeclarator variable:
                return variable.Initializer;
            case ReplaceForAssignmentInitializerValuePatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirAssignmentExpression assignment:
                return assignment.Value;
            case ReplaceForIncrementorPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirUnaryExpression incrementor:
                return incrementor.Operand;
            case ReplaceIfConditionPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirIfStatement branch:
                return branch.Condition;
            case ReplaceLocalInitializerPatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirVariableDeclarationStatement local:
                return local.Initializer;
            case ReplaceReturnValuePatchOperation replacement
                when nodes.TryGetValue(replacement.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirReturnStatement valueReturn:
                return valueReturn.Expression;
            case InsertStatementPatchOperation insertion
                when nodes.TryGetValue(insertion.TargetNodeId, out HirNode? targetNode) &&
                targetNode is HirBlockStatement block:
                return GetInsertedAuthoredExpression(FindInsertedStatement(block, insertion));
            default:
                return null;
        }
    }

    private static HirStatement? FindInsertedStatement(
        HirBlockStatement block,
        InsertStatementPatchOperation insertion)
    {
        int previousIndex = insertion.ExpectedPreviousSiblingId is SemanticId previousId
            ? block.Statements.ToList().FindIndex(statement => statement.Id == previousId)
            : -1;
        int nextIndex = insertion.ExpectedNextSiblingId is SemanticId nextId
            ? block.Statements.ToList().FindIndex(statement => statement.Id == nextId)
            : -1;
        int insertedIndex = previousIndex >= 0
            ? previousIndex + 1
            : nextIndex >= 0
                ? nextIndex - 1
                : block.Statements.Count == 1
                    ? 0
                    : -1;
        if (insertedIndex < 0 || insertedIndex >= block.Statements.Count)
        {
            return null;
        }

        if (nextIndex >= 0 && insertedIndex + 1 != nextIndex)
        {
            return null;
        }

        return block.Statements[insertedIndex];
    }

    private static HirExpression? GetInsertedAuthoredExpression(HirStatement? statement) => statement switch
    {
        HirExpressionStatement { Expression: HirAssignmentExpression assignment } => assignment.Value,
        HirIfStatement branch => branch.Condition,
        HirWhileStatement loop => loop.Condition,
        HirDoWhileStatement loop => loop.Condition,
        HirForEachStatement loop => loop.Collection,
        HirReturnStatement valueReturn => valueReturn.Expression,
        _ => null,
    };

    private static bool TryValidateAuthoredExpression(
        PatchExpression expected,
        HirExpression actual,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        IReadOnlyDictionary<string, ExactBindingContext> exactContexts,
        out string? failure)
    {
        boundNodes.TryGetValue(actual.Id, out BoundNodeInfo? binding);
        types.TryGetValue(expected.ExpectedTypeId, out TypeDescriptor? expectedType);
        TryGetExactExpressionType(actual, exactContexts, out ITypeSymbol? exactType);
        if (binding is null ||
            binding.TypeId != expected.ExpectedTypeId ||
            expectedType is null ||
            exactType is null ||
            !string.Equals(
                exactType.ToDisplayString(ExactPatchTypeMetadataFormat),
                expectedType.MetadataName,
                StringComparison.Ordinal))
        {
            string exactTypeName = exactType?.ToDisplayString(ExactPatchTypeMetadataFormat) ?? "<none>";
            failure = $"Graph-authored expression '{actual.Id}' has exact Roslyn type " +
                $"'{exactTypeName}' and converted semantic type '{binding?.TypeId}', not its " +
                $"declared exact type '{expectedType?.MetadataName}' " +
                $"('{expected.ExpectedTypeId}'). Hidden C# conversions are not permitted in the " +
                "shared-VM expression subset.";
            return false;
        }

        bool valid = (expected, actual) switch
        {
            (LiteralPatchExpression literal, HirLiteralExpression hirLiteral) =>
                string.Equals(literal.ValueText, hirLiteral.ValueText, StringComparison.Ordinal),
            (LocalReferencePatchExpression local, HirIdentifierExpression identifier) =>
                string.Equals(local.ExpectedName, identifier.Name, StringComparison.Ordinal) &&
                binding.ReferencedSymbolId == local.SourceDefinitionId,
            (UnaryPatchExpression unary, HirUnaryExpression hirUnary) =>
                !hirUnary.IsPostfix &&
                string.Equals(unary.Operator, hirUnary.Operator, StringComparison.Ordinal) &&
                TryValidateAuthoredExpression(
                    unary.Operand,
                    hirUnary.Operand,
                    boundNodes,
                    types,
                    exactContexts,
                    out _),
            (BinaryPatchExpression binary, HirBinaryExpression hirBinary) =>
                string.Equals(binary.Operator, hirBinary.Operator, StringComparison.Ordinal) &&
                TryValidateAuthoredExpression(
                    binary.Left,
                    hirBinary.Left,
                    boundNodes,
                    types,
                    exactContexts,
                    out _) &&
                TryValidateAuthoredExpression(
                    binary.Right,
                    hirBinary.Right,
                    boundNodes,
                    types,
                    exactContexts,
                    out _),
            (CastPatchExpression cast, HirCastExpression hirCast) =>
                string.Equals(cast.TypeName, hirCast.TypeName, StringComparison.Ordinal) &&
                TryValidateAuthoredExpression(
                    cast.Operand,
                    hirCast.Operand,
                    boundNodes,
                    types,
                    exactContexts,
                    out _),
            (ConditionalPatchExpression conditional, HirConditionalExpression hirConditional) =>
                TryValidateAuthoredExpression(
                    conditional.Condition,
                    hirConditional.Condition,
                    boundNodes,
                    types,
                    exactContexts,
                    out _) &&
                TryValidateAuthoredExpression(
                    conditional.WhenTrue,
                    hirConditional.WhenTrue,
                    boundNodes,
                    types,
                    exactContexts,
                    out _) &&
                TryValidateAuthoredExpression(
                    conditional.WhenFalse,
                    hirConditional.WhenFalse,
                    boundNodes,
                    types,
                    exactContexts,
                    out _),
            (
                ConditionalMemberAccessPatchExpression conditionalAccess,
                HirConditionalAccessExpression
                {
                    WhenNotNull: HirConditionalMemberBindingExpression memberBinding,
                } hirConditionalAccess) =>
                string.Equals(
                    conditionalAccess.MemberName,
                    memberBinding.MemberName,
                    StringComparison.Ordinal) &&
                TryValidateAuthoredExpression(
                    conditionalAccess.Receiver,
                    hirConditionalAccess.Receiver,
                    boundNodes,
                    types,
                    exactContexts,
                    out _),
            _ => false,
        };
        failure = valid
            ? null
            : $"Graph-authored expression '{actual.Id}' did not retain the declared closed " +
                $"'{expected.GetType().Name}' structure after Roslyn reanalysis.";
        return valid;
    }

    private static bool TryGetExactExpressionType(
        HirExpression expression,
        IReadOnlyDictionary<string, ExactBindingContext> contexts,
        out ITypeSymbol? type)
    {
        type = null;
        if (!contexts.TryGetValue(expression.Span.FilePath, out ExactBindingContext? context))
        {
            return false;
        }

        ExpressionSyntax[] matches = context.Root
            .DescendantNodesAndSelf()
            .OfType<ExpressionSyntax>()
            .Where(candidate => RoslynSourceSpan.FromNode(
                candidate,
                expression.Span.FilePath) == expression.Span)
            .ToArray();
        if (matches.Length != 1)
        {
            return false;
        }

        type = context.SemanticModel.GetTypeInfo(matches[0]).Type;
        return type is not null;
    }

    private sealed record ExactBindingContext(SemanticModel SemanticModel, SyntaxNode Root);

}
