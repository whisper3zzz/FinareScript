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
    private static string? FindLocalOrderingFailure(
        IReadOnlyList<HirStatement> statements,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes)
    {
        IReadOnlyDictionary<SemanticId, int> declarationIndices = statements
            .Select((statement, index) => (statement, index))
            .Where(static item => item.statement is HirVariableDeclarationStatement)
            .ToDictionary(static item => item.statement.Id, static item => item.index);
        for (int statementIndex = 0; statementIndex < statements.Count; statementIndex++)
        {
            foreach (HirExpression expression in statements[statementIndex]
                         .DescendantsAndSelf()
                         .OfType<HirExpression>())
            {
                if (!boundNodes.TryGetValue(expression.Id, out BoundNodeInfo? binding) ||
                    binding.ReferencedSymbolId is not SemanticId definitionId ||
                    !declarationIndices.TryGetValue(definitionId, out int declarationIndex) ||
                    declarationIndex < statementIndex)
                {
                    continue;
                }

                HirVariableDeclarationStatement declaration =
                    (HirVariableDeclarationStatement)statements[declarationIndex];
                return $"Moving this statement would place use '{expression.Id}' before local " +
                    $"'{declaration.Name}' is declared.";
            }
        }

        return null;
    }

    private static bool HasNonFinalTerminal(IReadOnlyList<HirStatement> statements)
    {
        int terminalIndex = statements
            .Select((candidate, index) => (candidate, index))
            .Where(static item => item.candidate is
                HirReturnStatement or HirBreakStatement or HirContinueStatement)
            .Select(static item => item.index)
            .DefaultIfEmpty(-1)
            .First();
        return terminalIndex >= 0 && terminalIndex != statements.Count - 1;
    }

    private static bool TryResolveSwitchSection(
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        SemanticId sectionId,
        SemanticId expectedSwitchId,
        out HirSwitchStatement? switchStatement,
        out HirSwitchSection? section,
        out int sectionIndex)
    {
        switchStatement = hirNodes.Values
            .OfType<HirSwitchStatement>()
            .SingleOrDefault(candidate => candidate.Id == expectedSwitchId &&
                candidate.Sections.Any(item => item.Id == sectionId));
        sectionIndex = switchStatement?.Sections
            .Select((item, index) => (item, index))
            .Where(item => item.item.Id == sectionId)
            .Select(static item => item.index)
            .SingleOrDefault() ?? -1;
        section = sectionIndex >= 0 ? switchStatement!.Sections[sectionIndex] : null;
        return section is not null;
    }

    private static bool TryGetSwitchGoverningType(
        HirSwitchStatement switchStatement,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        out TypeDescriptor? type)
    {
        type = null;
        return boundNodes.TryGetValue(
                switchStatement.GoverningExpression.Id,
                out BoundNodeInfo? binding) &&
            binding.TypeId is SemanticId typeId &&
            types.TryGetValue(typeId, out type) &&
            type.IsGraphSafe;
    }

    private static bool TryGetSwitchSectionInsertionIndex(
        IReadOnlyList<HirSwitchSection> sections,
        SemanticId? expectedPreviousSectionId,
        SemanticId? expectedNextSectionId,
        out int index)
    {
        if (expectedPreviousSectionId is null && expectedNextSectionId is null)
        {
            index = 0;
            return sections.Count == 0;
        }

        if (expectedPreviousSectionId is null)
        {
            index = 0;
            return sections.Count > 0 && sections[0].Id == expectedNextSectionId;
        }

        if (expectedNextSectionId is null)
        {
            index = sections.Count;
            return sections.Count > 0 && sections[^1].Id == expectedPreviousSectionId;
        }

        int previousIndex = sections
            .Select((section, sectionIndex) => (section, sectionIndex))
            .Where(item => item.section.Id == expectedPreviousSectionId)
            .Select(static item => item.sectionIndex)
            .DefaultIfEmpty(-1)
            .Single();
        index = previousIndex + 1;
        return previousIndex >= 0 && index < sections.Count &&
            sections[index].Id == expectedNextSectionId;
    }

    private static bool SwitchSectionSiblingsMatch(
        HirSwitchStatement switchStatement,
        int sectionIndex,
        SemanticId? expectedPreviousSectionId,
        SemanticId? expectedNextSectionId)
    {
        SemanticId? previous = sectionIndex == 0
            ? null
            : switchStatement.Sections[sectionIndex - 1].Id;
        SemanticId? next = sectionIndex == switchStatement.Sections.Count - 1
            ? null
            : switchStatement.Sections[sectionIndex + 1].Id;
        return previous == expectedPreviousSectionId && next == expectedNextSectionId;
    }

    private static bool TryPrepareSwitchMutation(
        IReadOnlyDictionary<string, ParsedDocument> documents,
        HirSwitchStatement switchStatement,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        out ParsedDocument? document,
        out SwitchStatementSyntax? originalSyntax,
        out SwitchStatementSyntax? annotatedSyntax,
        out List<PendingPin>? pins,
        out string? failure)
    {
        if (!TryFindSyntax(
                documents,
                switchStatement,
                out document,
                out originalSyntax) ||
            originalSyntax!.Sections.Count != switchStatement.Sections.Count)
        {
            annotatedSyntax = null;
            pins = null;
            failure = "The switch syntax no longer matches the analyzed HIR.";
            return false;
        }

        if (document!.Source.IdentitySidecar is null)
        {
            annotatedSyntax = null;
            pins = null;
            failure = "Switch-section authoring requires a .usids sidecar so unaffected " +
                "sections, labels, patterns, and body statements retain semantic identity.";
            return false;
        }

        IReadOnlyDictionary<SemanticId, IdentityEntry> entries = document.Source.IdentitySidecar
            .Entries.ToDictionary(static entry => entry.Id);
        SwitchStatementSyntax sourceSyntax = originalSyntax!;
        var annotations = new Dictionary<SyntaxNode, List<SyntaxAnnotation>>();
        pins = [];
        foreach (HirNode node in switchStatement.DescendantsAndSelf())
        {
            if (!entries.TryGetValue(node.Id, out IdentityEntry? entry) ||
                !TryFindIdentitySyntax(document, node, out SyntaxNode? syntax) ||
                !sourceSyntax.FullSpan.Contains(syntax!.FullSpan))
            {
                continue;
            }

            var annotation = new SyntaxAnnotation(IdentityAnnotationKind, node.Id.Value);
            if (!annotations.TryGetValue(syntax, out List<SyntaxAnnotation>? nodeAnnotations))
            {
                nodeAnnotations = [];
                annotations.Add(syntax, nodeAnnotations);
            }
            nodeAnnotations.Add(annotation);
            pins.Add(new PendingPin(node.Id, entry.Kind, annotation));
        }

        SyntaxNode[] descendants = annotations.Keys
            .Where(candidate => candidate != sourceSyntax)
            .ToArray();
        annotatedSyntax = sourceSyntax.ReplaceNodes(
            descendants,
            (original, rewritten) => rewritten.WithAdditionalAnnotations(
                annotations[original].ToArray()));
        if (annotations.TryGetValue(sourceSyntax, out List<SyntaxAnnotation>? rootAnnotations))
        {
            annotatedSyntax = annotatedSyntax.WithAdditionalAnnotations(rootAnnotations.ToArray());
        }

        failure = null;
        return true;
    }

    private static bool TryPrepareMethodMutation(
        IReadOnlyDictionary<string, ParsedDocument> documents,
        HirMethodDeclaration method,
        out ParsedDocument? document,
        out MethodDeclarationSyntax? originalSyntax,
        out MethodDeclarationSyntax? annotatedSyntax,
        out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? identityAnnotations,
        out List<PendingPin>? pins,
        out string? failure)
    {
        if (!TryFindSyntax(documents, method, out document, out originalSyntax))
        {
            annotatedSyntax = null;
            identityAnnotations = null;
            pins = null;
            failure = "The containing method syntax no longer matches the analyzed HIR.";
            return false;
        }

        if (document!.Source.IdentitySidecar is null)
        {
            annotatedSyntax = null;
            identityAnnotations = null;
            pins = null;
            failure = "A structural method edit requires a .usids sidecar so all identities in " +
                "the containing method survive the mutation.";
            return false;
        }

        IReadOnlyDictionary<SemanticId, IdentityEntry> entries = document.Source.IdentitySidecar
            .Entries.ToDictionary(static entry => entry.Id);
        MethodDeclarationSyntax sourceSyntax = originalSyntax!;
        var annotations = new Dictionary<SyntaxNode, List<SyntaxAnnotation>>();
        var annotationsById = new Dictionary<SemanticId, SyntaxAnnotation>();
        pins = [];
        foreach (HirNode node in method.DescendantsAndSelf())
        {
            if (!entries.TryGetValue(node.Id, out IdentityEntry? entry) ||
                !TryFindIdentitySyntax(document, node, out SyntaxNode? syntax) ||
                !sourceSyntax.FullSpan.Contains(syntax!.FullSpan))
            {
                continue;
            }

            var annotation = new SyntaxAnnotation(IdentityAnnotationKind, node.Id.Value);
            if (!annotations.TryGetValue(syntax, out List<SyntaxAnnotation>? nodeAnnotations))
            {
                nodeAnnotations = [];
                annotations.Add(syntax, nodeAnnotations);
            }
            nodeAnnotations.Add(annotation);
            annotationsById.Add(node.Id, annotation);
            pins.Add(new PendingPin(node.Id, entry.Kind, annotation));
        }

        SyntaxNode[] descendants = annotations.Keys
            .Where(candidate => candidate != sourceSyntax)
            .ToArray();
        annotatedSyntax = (MethodDeclarationSyntax)sourceSyntax.ReplaceNodes(
            descendants,
            (original, rewritten) => rewritten.WithAdditionalAnnotations(
                annotations[original].ToArray()));
        if (annotations.TryGetValue(sourceSyntax, out List<SyntaxAnnotation>? rootAnnotations))
        {
            annotatedSyntax = annotatedSyntax.WithAdditionalAnnotations(rootAnnotations.ToArray());
        }

        identityAnnotations = annotationsById;
        failure = null;
        return true;
    }

    private static bool HasEscapingCallableControlTransfer(
        IReadOnlyList<StatementSyntax> selectedStatements)
    {
        bool IsInsideSelection(SyntaxNode node) => selectedStatements
            .Any(statement => statement.Span.Contains(node.Span));
        foreach (StatementSyntax statement in selectedStatements)
        {
            if (statement.DescendantNodesAndSelf().OfType<ReturnStatementSyntax>().Any())
            {
                return true;
            }
            foreach (BreakStatementSyntax @break in statement
                         .DescendantNodesAndSelf()
                         .OfType<BreakStatementSyntax>())
            {
                SyntaxNode? target = @break.Ancestors().FirstOrDefault(static ancestor => ancestor is
                    ForStatementSyntax or ForEachStatementSyntax or WhileStatementSyntax or
                    DoStatementSyntax or SwitchStatementSyntax);
                if (target is null || !IsInsideSelection(target))
                {
                    return true;
                }
            }
            foreach (ContinueStatementSyntax @continue in statement
                         .DescendantNodesAndSelf()
                         .OfType<ContinueStatementSyntax>())
            {
                SyntaxNode? target = @continue.Ancestors().FirstOrDefault(static ancestor => ancestor is
                    ForStatementSyntax or ForEachStatementSyntax or WhileStatementSyntax or
                    DoStatementSyntax);
                if (target is null || !IsInsideSelection(target))
                {
                    return true;
                }
            }
        }
        return false;
    }

    private static bool TryDescribeCallableValue(
        HirNode definition,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        out CallableValue? value)
    {
        string? name = definition switch
        {
            HirParameter parameter => parameter.Name,
            HirVariableDeclarationStatement local => local.Name,
            HirForVariableDeclarator variable => variable.Name,
            HirForEachVariable variable => variable.Name,
            HirPatternVariable variable => variable.Name,
            _ => null,
        };
        if (name is null ||
            !boundNodes.TryGetValue(definition.Id, out BoundNodeInfo? binding) ||
            binding.TypeId is not SemanticId typeId ||
            !types.TryGetValue(typeId, out TypeDescriptor? type) ||
            !type.IsGraphSafe || type.Kind is UnifiedTypeKind.Void or UnifiedTypeKind.TaskLike ||
            string.IsNullOrWhiteSpace(type.DisplayName))
        {
            value = null;
            return false;
        }

        TypeSyntax typeSyntax = SyntaxFactory.ParseTypeName(
            type.DisplayName,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (typeSyntax.ContainsDiagnostics ||
            typeSyntax is IdentifierNameSyntax { Identifier.ValueText: "var" })
        {
            value = null;
            return false;
        }
        value = new CallableValue(definition.Id, name, typeSyntax.ToString());
        return true;
    }

    private static string EscapeCallableIdentifier(string name) =>
        SyntaxFacts.GetKeywordKind(name) != SyntaxKind.None ||
        SyntaxFacts.GetContextualKeywordKind(name) != SyntaxKind.None
            ? "@" + name
            : name;

    private static IdentifierNameSyntax ParseCallableIdentifier(string name)
    {
        ExpressionSyntax expression = SyntaxFactory.ParseExpression(
            EscapeCallableIdentifier(name),
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        return expression as IdentifierNameSyntax ??
            throw new InvalidOperationException($"Callable value name '{name}' is not a C# identifier.");
    }

    private static SyntaxToken ParseCallableIdentifierToken(string name) =>
        ParseCallableIdentifier(name).Identifier;

    private static bool TryPrepareTypeMutation(
        IReadOnlyDictionary<string, ParsedDocument> documents,
        HirMethodDeclaration method,
        out ParsedDocument? document,
        out TypeDeclarationSyntax? originalType,
        out TypeDeclarationSyntax? annotatedType,
        out MethodDeclarationSyntax? annotatedMethod,
        out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? identityAnnotations,
        out List<PendingPin>? pins,
        out string? failure)
    {
        if (!TryFindSyntax(
                documents,
                method,
                out document,
                out MethodDeclarationSyntax? originalMethod) ||
            originalMethod!.Parent is not TypeDeclarationSyntax sourceType)
        {
            originalType = null;
            annotatedType = null;
            annotatedMethod = null;
            identityAnnotations = null;
            pins = null;
            failure = "The containing method and declaring type no longer match the analyzed HIR.";
            return false;
        }
        originalType = sourceType;
        if (document!.Source.IdentitySidecar is null)
        {
            annotatedType = null;
            annotatedMethod = null;
            identityAnnotations = null;
            pins = null;
            failure = "A callable extraction requires a .usids sidecar so every identity in the " +
                "declaring type survives method insertion.";
            return false;
        }

        var annotations = new Dictionary<SyntaxNode, List<SyntaxAnnotation>>();
        var annotationsById = new Dictionary<SemanticId, SyntaxAnnotation>();
        pins = [];
        foreach (IdentityEntry entry in document.Source.IdentitySidecar.Entries.Where(entry =>
                     entry.Anchor.Start >= sourceType.SpanStart &&
                     entry.Anchor.Start + entry.Anchor.Length <= sourceType.Span.End))
        {
            SyntaxNode[] matches = sourceType.DescendantNodesAndSelf()
                .Where(candidate => candidate.SpanStart == entry.Anchor.Start &&
                    candidate.Span.Length == entry.Anchor.Length &&
                    IdentitySyntaxMatches(entry.Kind, candidate))
                .ToArray();
            if (matches.Length != 1)
            {
                annotatedType = null;
                annotatedMethod = null;
                identityAnnotations = null;
                pins = null;
                failure = $"Identity '{entry.Id}' could not be pinned exactly once inside the declaring type.";
                return false;
            }

            var annotation = new SyntaxAnnotation(IdentityAnnotationKind, entry.Id.Value);
            if (!annotations.TryGetValue(matches[0], out List<SyntaxAnnotation>? nodeAnnotations))
            {
                nodeAnnotations = [];
                annotations.Add(matches[0], nodeAnnotations);
            }
            nodeAnnotations.Add(annotation);
            annotationsById.Add(entry.Id, annotation);
            pins.Add(new PendingPin(entry.Id, entry.Kind, annotation));
        }

        var methodLocator = new SyntaxAnnotation(PatchLocatorAnnotationKind, method.Id.Value);
        if (!annotations.TryGetValue(originalMethod, out List<SyntaxAnnotation>? methodAnnotations))
        {
            methodAnnotations = [];
            annotations.Add(originalMethod, methodAnnotations);
        }
        methodAnnotations.Add(methodLocator);

        SyntaxNode[] descendants = annotations.Keys
            .Where(candidate => candidate != sourceType)
            .ToArray();
        annotatedType = (TypeDeclarationSyntax)sourceType.ReplaceNodes(
            descendants,
            (original, rewritten) => rewritten.WithAdditionalAnnotations(
                annotations[original].ToArray()));
        if (annotations.TryGetValue(sourceType, out List<SyntaxAnnotation>? rootAnnotations))
        {
            annotatedType = annotatedType.WithAdditionalAnnotations(rootAnnotations.ToArray());
        }
        annotatedMethod = annotatedType.GetAnnotatedNodes(methodLocator)
            .OfType<MethodDeclarationSyntax>()
            .SingleOrDefault();
        if (annotatedMethod is null)
        {
            annotatedType = null;
            identityAnnotations = null;
            pins = null;
            failure = "The containing method locator was lost while pinning its declaring type.";
            return false;
        }

        identityAnnotations = annotationsById;
        failure = null;
        return true;
    }

    private static List<PendingPin> FilterPinsForSyntax(
        SyntaxNode syntax,
        IEnumerable<PendingPin> pins) => pins
        .Where(pin => syntax.GetAnnotatedNodes(pin.Annotation).Any())
        .ToList();

    private static SwitchSectionSyntax FormatInsertedSwitchSection(
        ParsedDocument document,
        SwitchStatementSyntax switchSyntax,
        int insertionIndex,
        SwitchSectionSyntax section)
    {
        string sectionIndent;
        if (switchSyntax.Sections.Count > 0)
        {
            SwitchSectionSyntax reference = insertionIndex < switchSyntax.Sections.Count
                ? switchSyntax.Sections[insertionIndex]
                : switchSyntax.Sections[^1];
            sectionIndent = GetLineIndentation(document, reference.Labels[0]);
        }
        else
        {
            int braceColumn = switchSyntax.OpenBraceToken.GetLocation()
                .GetLineSpan().StartLinePosition.Character;
            sectionIndent = new string(' ', braceColumn + 4);
        }

        string endOfLine = GetEndOfLine(document);
        string statementIndent = sectionIndent + "    ";
        SyntaxList<SwitchLabelSyntax> labels = SyntaxFactory.List(section.Labels.Select(label =>
            label.WithLeadingTrivia(SyntaxFactory.Whitespace(sectionIndent))
                .WithColonToken(label.ColonToken.WithTrailingTrivia(
                    SyntaxFactory.EndOfLine(endOfLine)))));
        SyntaxList<StatementSyntax> statements = SyntaxFactory.List(section.Statements.Select(
            statement => statement
                .WithLeadingTrivia(SyntaxFactory.Whitespace(statementIndent))
                .WithTrailingTrivia(SyntaxFactory.EndOfLine(endOfLine))));
        return section.WithLabels(labels).WithStatements(statements);
    }

    private static SwitchSectionSyntax FormatReplacementSwitchLabels(
        ParsedDocument document,
        SwitchSectionSyntax current,
        SyntaxList<SwitchLabelSyntax> labels)
    {
        string indentation = GetLineIndentation(document, current.Labels[0]);
        string endOfLine = GetEndOfLine(document);
        SyntaxList<SwitchLabelSyntax> formatted = SyntaxFactory.List(labels.Select(label =>
            label.WithLeadingTrivia(SyntaxFactory.Whitespace(indentation))
                .WithColonToken(label.ColonToken.WithTrailingTrivia(
                    SyntaxFactory.EndOfLine(endOfLine)))));
        return current.WithLabels(formatted);
    }

    private static OperationPlan PlanValueReconnection(
        ReconnectValuePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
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

        if (!hirNodes.TryGetValue(operation.SourceDefinitionId, out HirNode? sourceNode) ||
            sourceNode is not HirVariableDeclarationStatement sourceDefinition ||
            !patchIndex.TryGetStatement(
                operation.SourceDefinitionId,
                out HirPatchIndex.StatementLocation? sourceLocation))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.ValueSourceNotAvailable,
                $"Value source '{operation.SourceDefinitionId}' is not a local definition in the current HIR.",
                expression);
        }

        if (expressionLocation!.ContainingStatement.Id != operation.ExpectedContainingStatementId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Value reconnection expected containing statement " +
                $"'{operation.ExpectedContainingStatementId}', but expression '{expression.Id}' is currently " +
                $"inside '{expressionLocation.ContainingStatement.Id}'.",
                expression);
        }

        if (!patchIndex.TryGetStatement(
                expressionLocation.ContainingStatement.Id,
                out HirPatchIndex.StatementLocation? consumerLocation) ||
            consumerLocation!.ParentBlock.Id != operation.ExpectedParentBlockId ||
            !StatementSiblingsMatch(
                consumerLocation,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId))
        {
            return SiblingFailure(
                expressionLocation.ContainingStatement,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId,
                operation.ExpectedParentBlockId);
        }

        if (sourceLocation!.Method.Id != expressionLocation.Method.Id ||
            !patchIndex.DoesStatementDominate(
                sourceDefinition.Id,
                expressionLocation.ContainingStatement.Id) ||
            !graphSafetyIndex.DoesDefinitionDominateStatement(
                sourceDefinition.Id,
                consumerLocation!))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.ValueSourceNotAvailable,
                $"Local '{sourceDefinition.Name}' does not lexically and CFG-dominate reachable " +
                $"expression '{expression.Id}' in the same method.",
                expression);
        }

        if (expressionLocation.ContainingStatement
            .DescendantsAndSelf()
            .OfType<HirAssignmentExpression>()
            .Any(assignment => assignment.Target
                .DescendantsAndSelf()
                .Any(node => node.Id == expression.Id)))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnsafeValueReconnection,
                "Value reconnection cannot retarget the writable side of an assignment.",
                expression);
        }

        if (HasNameConflict(
                expressionLocation.Method,
                sourceDefinition.Name,
                sourceDefinition.Id))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.ValueSourceNotAvailable,
                $"Local '{sourceDefinition.Name}' is shadowed by another parameter or local in method " +
                $"'{expressionLocation.Method.Name}'.",
                expression);
        }

        if (useDefinitionIndex.References(expression, sourceDefinition.Id))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Expression '{expression.Id}' already references local '{sourceDefinition.Name}'.",
                expression);
        }

        if (operation.ExpectedTargetTypeId != operation.ExpectedSourceTypeId ||
            !types.TryGetValue(operation.ExpectedSourceTypeId, out TypeDescriptor? sourceType) ||
            !sourceType.IsGraphSafe)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                "Value reconnection requires the same graph-safe semantic type on source and target.",
                expression);
        }

        OperationPlan? targetTypeFailure = RequireType(
            expression,
            operation.ExpectedTargetTypeId,
            "consumer expression",
            boundNodes);
        if (targetTypeFailure is not null)
        {
            return targetTypeFailure;
        }

        OperationPlan? sourceTypeFailure = RequireType(
            sourceDefinition,
            operation.ExpectedSourceTypeId,
            "source local",
            boundNodes);
        if (sourceTypeFailure is not null)
        {
            return sourceTypeFailure;
        }

        if (!IsStablePureExpression(
                expression,
                useDefinitionIndex,
                boundNodes,
                methods,
                types))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnsafeValueReconnection,
                "The consumer expression cannot be removed because it may read state, mutate, throw, " +
                "allocate, or change conditional evaluation.",
                expression);
        }

        HirBlockStatement parentBlock = consumerLocation.ParentBlock;
        if (!TryFindSyntax(
                documents,
                parentBlock,
                out ParsedDocument? document,
                out BlockSyntax? blockSyntax) ||
            blockSyntax!.Statements.Count != parentBlock.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "Value reconnection currently requires an explicit C# block whose statement list " +
                "matches the analyzed HIR block.",
                parentBlock);
        }

        StatementSyntax containingSyntax = blockSyntax.Statements[consumerLocation.Index];
        if (RoslynSourceSpan.FromNode(
                containingSyntax,
                document!.Source.LogicalPath) != expressionLocation.ContainingStatement.Span)
        {
            return MissingSyntax(expressionLocation.ContainingStatement, "statement");
        }

        HashSet<SemanticId> removedIds = expression
            .DescendantsAndSelf()
            .Select(static node => node.Id)
            .ToHashSet();
        (List<StatementSyntax> annotatedStatements, List<PendingPin> pins) =
            AnnotateStatements(blockSyntax, parentBlock.Statements);
        if (!TryAnnotateExpressions(
                document!,
                containingSyntax,
                expressionLocation.ContainingStatement,
                removedIds,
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
        if (annotatedTarget
            .DescendantTrivia(descendIntoTrivia: true)
            .Any(IsMeaningfulTrivia))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnsafeValueReconnection,
                "The consumer expression contains comments or directives that cannot be discarded safely.",
                expression);
        }

        IdentifierNameSyntax replacementIdentifier = SyntaxFactory.IdentifierName(sourceDefinition.Name)
            .WithTriviaFrom(annotatedTarget);
        StatementSyntax updatedContaining = annotatedContaining.ReplaceNode(
            annotatedTarget,
            replacementIdentifier);
        annotatedStatements[consumerLocation.Index] = updatedContaining;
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

    private static SyntaxNode RemoveStatementPreservingComments(
        ParsedDocument document,
        EditableStatementContainer container,
        int statementIndex)
    {
        StatementSyntax target = container.Statements[statementIndex];
        SyntaxTriviaList preservedTrivia = GetPreservedDeletionTrivia(document, target);
        SyntaxList<StatementSyntax> statements = container.Statements.RemoveAt(statementIndex);
        if (preservedTrivia.Count == 0)
        {
            return container.WithStatements(statements);
        }

        if (statementIndex < statements.Count)
        {
            StatementSyntax next = statements[statementIndex];
            statements = statements.Replace(
                next,
                next.WithLeadingTrivia(preservedTrivia.AddRange(next.GetLeadingTrivia())));
            return container.WithStatements(statements);
        }

        if (container.Syntax is BlockSyntax block)
        {
            return block
                .WithStatements(statements)
                .WithCloseBraceToken(block.CloseBraceToken.WithLeadingTrivia(
                    preservedTrivia.AddRange(block.CloseBraceToken.LeadingTrivia)));
        }

        SwitchSectionSyntax section = (SwitchSectionSyntax)container.Syntax;
        SwitchLabelSyntax firstLabel = section.Labels[0];
        return section
            .WithStatements(statements)
            .WithLabels(section.Labels.Replace(
                firstLabel,
                firstLabel.WithLeadingTrivia(
                    preservedTrivia.AddRange(firstLabel.GetLeadingTrivia()))));
    }

    private static SyntaxList<StatementSyntax> GetStatements(SyntaxNode container) => container switch
    {
        BlockSyntax block => block.Statements,
        SwitchSectionSyntax section => section.Statements,
        _ => throw new InvalidOperationException(
            $"Unsupported editable statement container '{container.GetType().Name}'."),
    };

    private static SyntaxNode WithStatements(
        SyntaxNode container,
        SyntaxList<StatementSyntax> statements) => container switch
        {
            BlockSyntax block => block.WithStatements(statements),
            SwitchSectionSyntax section => section.WithStatements(statements),
            _ => throw new InvalidOperationException(
                $"Unsupported editable statement container '{container.GetType().Name}'."),
        };

    private static SyntaxTriviaList GetPreservedDeletionTrivia(
        ParsedDocument document,
        StatementSyntax statement)
    {
        var preserved = new List<SyntaxTrivia>();
        SyntaxTriviaList leading = statement.GetLeadingTrivia();
        if (leading.Any(IsMeaningfulTrivia))
        {
            preserved.AddRange(leading);
            while (preserved.Count > 0 &&
                preserved[^1].IsKind(SyntaxKind.WhitespaceTrivia))
            {
                preserved.RemoveAt(preserved.Count - 1);
            }

            EnsureEndsWithNewLine(preserved, document);
        }

        SyntaxTrivia[] trailing = statement.GetTrailingTrivia()
            .SkipWhile(static trivia =>
                trivia.IsKind(SyntaxKind.WhitespaceTrivia) ||
                trivia.IsKind(SyntaxKind.EndOfLineTrivia))
            .ToArray();
        if (trailing.Any(IsMeaningfulTrivia))
        {
            preserved.Add(SyntaxFactory.Whitespace(GetLineIndentation(document, statement)));
            preserved.AddRange(trailing);
            EnsureEndsWithNewLine(preserved, document);
        }

        return SyntaxFactory.TriviaList(preserved);
    }

    private static bool IsMeaningfulTrivia(SyntaxTrivia trivia) =>
        !trivia.IsKind(SyntaxKind.WhitespaceTrivia) &&
        !trivia.IsKind(SyntaxKind.EndOfLineTrivia);

    private static void EnsureEndsWithNewLine(
        List<SyntaxTrivia> trivia,
        ParsedDocument document)
    {
        if (trivia.Count == 0 || !trivia[^1].IsKind(SyntaxKind.EndOfLineTrivia))
        {
            trivia.Add(SyntaxFactory.EndOfLine(GetEndOfLine(document)));
        }
    }

    private static OperationPlan? ValidateDeletionSafety(
        HirPatchIndex.StatementLocation location,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods)
    {
        switch (location.Statement)
        {
            case HirVariableDeclarationStatement variable:
                if (useDefinitionIndex.HasUses(variable.Id))
                {
                    return DiagnosticPlan(
                        SemanticPatchDiagnosticCodes.SymbolStillReferenced,
                        $"Local '{variable.Name}' cannot be deleted while another HIR node references it.",
                        variable);
                }

                if (variable.Initializer is not null and not HirLiteralExpression)
                {
                    return DiagnosticPlan(
                        SemanticPatchDiagnosticCodes.UnsafeDeletion,
                        "This slice deletes a local declaration only when it has no initializer or one " +
                        "literal initializer; broader expressions may read, throw, or have effects.",
                        variable);
                }

                return null;
            case HirExpressionStatement { Expression: HirInvocationExpression invocation } expression:
                if (!boundNodes.TryGetValue(invocation.Id, out BoundNodeInfo? invocationBinding) ||
                    invocationBinding.InvokedMethodId is not SemanticId methodId ||
                    !methods.TryGetValue(methodId, out MethodDescriptor? method) ||
                    !method.IsStatic ||
                    method.Effects != MethodEffects.None ||
                    invocation.Arguments.Any(argument =>
                        argument is not (
                            HirLiteralExpression or HirIdentifierExpression or HirThisExpression) ||
                        HasEffects(argument, boundNodes)))
                {
                    return DiagnosticPlan(
                        SemanticPatchDiagnosticCodes.UnsafeDeletion,
                        "An expression statement can be deleted only when it is a resolved pure static call " +
                        "with literal, identifier, or this arguments.",
                        expression);
                }

                return null;
            case HirExpressionStatement expression:
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.UnsafeDeletion,
                    "Assignment, await, unary mutation, and unresolved expression statements cannot be deleted.",
                    expression);
            default:
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvalidStatement,
                    $"Deleting '{location.Statement.GetType().Name}' is outside this patch slice.",
                    location.Statement);
        }
    }

    private static (List<StatementSyntax> Statements, List<PendingPin> Pins) AnnotateStatements(
        BlockSyntax block,
        IReadOnlyList<HirStatement> hirStatements) => AnnotateStatements(
            block.Statements,
            hirStatements);

    private static (List<StatementSyntax> Statements, List<PendingPin> Pins) AnnotateStatements(
        SyntaxList<StatementSyntax> syntaxStatements,
        IReadOnlyList<HirStatement> hirStatements)
    {
        if (syntaxStatements.Count != hirStatements.Count)
        {
            throw new ArgumentException("Roslyn and HIR statement counts must match.", nameof(hirStatements));
        }

        var statements = new List<StatementSyntax>(hirStatements.Count);
        var pins = new List<PendingPin>(hirStatements.Count + 1);
        for (int index = 0; index < hirStatements.Count; index++)
        {
            HirStatement hirStatement = hirStatements[index];
            var annotation = new SyntaxAnnotation(IdentityAnnotationKind, hirStatement.Id.Value);
            statements.Add(syntaxStatements[index].WithAdditionalAnnotations(annotation));
            pins.Add(new PendingPin(
                hirStatement.Id,
                GetIdentityKind(hirStatement),
                annotation));
        }

        return (statements, pins);
    }

    private static (List<StatementSyntax> Statements, List<PendingPin> Pins) AnnotateStatementTrees(
        ParsedDocument document,
        BlockSyntax block,
        IReadOnlyList<HirStatement> hirStatements) => AnnotateStatementTrees(
            document,
            block.Statements,
            hirStatements);

    private static (List<StatementSyntax> Statements, List<PendingPin> Pins) AnnotateStatementTrees(
        ParsedDocument document,
        SyntaxList<StatementSyntax> syntaxStatements,
        IReadOnlyList<HirStatement> hirStatements)
    {
        if (syntaxStatements.Count != hirStatements.Count)
        {
            throw new ArgumentException("Roslyn and HIR statement counts must match.", nameof(hirStatements));
        }

        var statements = new List<StatementSyntax>(hirStatements.Count);
        var pins = new List<PendingPin>();
        for (int index = 0; index < hirStatements.Count; index++)
        {
            HirStatement hirStatement = hirStatements[index];
            if (!TryAnnotateExpressions(
                    document,
                    syntaxStatements[index],
                    hirStatement,
                    null,
                    out StatementSyntax? annotated,
                    out _,
                    out IReadOnlyList<PendingPin>? expressionPins))
            {
                throw new InvalidOperationException(
                    $"Could not pin expressions in existing statement '{hirStatement.Id}'.");
            }

            var statementAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, hirStatement.Id.Value);
            statements.Add(annotated!.WithAdditionalAnnotations(statementAnnotation));
            pins.Add(new PendingPin(
                hirStatement.Id,
                GetIdentityKind(hirStatement),
                statementAnnotation));
            pins.AddRange(expressionPins!);
        }

        return (statements, pins);
    }

    private static bool TryAnnotateExpressions(
        ParsedDocument document,
        StatementSyntax syntax,
        HirStatement statement,
        IReadOnlySet<SemanticId>? unpinnedExpressionIds,
        out StatementSyntax? annotated,
        out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? annotations,
        out IReadOnlyList<PendingPin>? pins)
    {
        ExpressionSyntax[] syntaxExpressions = syntax
            .DescendantNodes()
            .OfType<ExpressionSyntax>()
            .ToArray();
        var annotationBySyntax = new Dictionary<ExpressionSyntax, SyntaxAnnotation>();
        var annotationById = new Dictionary<SemanticId, SyntaxAnnotation>();
        var pendingPins = new List<PendingPin>();
        foreach (HirExpression expression in statement
                     .DescendantsAndSelf()
                     .OfType<HirExpression>())
        {
            ExpressionSyntax[] matches = syntaxExpressions
                .Where(candidate => RoslynSourceSpan.FromNode(
                    candidate,
                    document.Source.LogicalPath) == expression.Span)
                .ToArray();
            if (matches.Length != 1)
            {
                annotated = null;
                annotations = null;
                pins = null;
                return false;
            }

            bool shouldPin = unpinnedExpressionIds?.Contains(expression.Id) != true;
            var annotation = new SyntaxAnnotation(
                shouldPin ? IdentityAnnotationKind : PatchLocatorAnnotationKind,
                expression.Id.Value);
            annotationBySyntax.Add(matches[0], annotation);
            annotationById.Add(expression.Id, annotation);
            if (shouldPin)
            {
                pendingPins.Add(new PendingPin(
                    expression.Id,
                    GetIdentityKind(expression),
                    annotation));
            }
        }

        annotated = syntax.ReplaceNodes(
            annotationBySyntax.Keys,
            (original, rewritten) => rewritten.WithAdditionalAnnotations(annotationBySyntax[original]));
        annotations = annotationById;
        pins = pendingPins;
        return true;
    }

    private static bool HasNameConflict(
        HirMethodDeclaration method,
        string name,
        SemanticId? exceptDefinitionId = null) =>
        method.Parameters.Any(parameter =>
            parameter.Name == name && parameter.Id != exceptDefinitionId) ||
        method.DescendantsAndSelf()
            .OfType<HirVariableDeclarationStatement>()
            .Any(variable => variable.Name == name && variable.Id != exceptDefinitionId) ||
        method.DescendantsAndSelf()
            .OfType<HirForVariableDeclarator>()
            .Any(variable => variable.Name == name && variable.Id != exceptDefinitionId) ||
        method.DescendantsAndSelf()
            .OfType<HirForEachVariable>()
            .Any(variable => variable.Name == name && variable.Id != exceptDefinitionId);

    private static bool IsStablePureExpression(
        HirExpression expression,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types) => expression switch
        {
            HirLiteralExpression => true,
            HirIdentifierExpression identifier => useDefinitionIndex.IsValueReference(identifier),
            HirBinaryExpression binary =>
                StableTemporaryBinaryOperators.Contains(binary.Operator) &&
                HasStableOperatorType(binary.Left, boundNodes, types) &&
                HasStableOperatorType(binary.Right, boundNodes, types) &&
                IsStablePureExpression(binary.Left, useDefinitionIndex, boundNodes, methods, types) &&
                IsStablePureExpression(binary.Right, useDefinitionIndex, boundNodes, methods, types),
            HirUnaryExpression { Operator: not ("++" or "--") } unary =>
                HasStableOperatorType(unary.Operand, boundNodes, types) &&
                IsStablePureExpression(unary.Operand, useDefinitionIndex, boundNodes, methods, types),
            HirCastExpression cast =>
                HasStableOperatorType(cast, boundNodes, types) &&
                HasStableOperatorType(cast.Operand, boundNodes, types) &&
                IsStablePureExpression(cast.Operand, useDefinitionIndex, boundNodes, methods, types),
            HirConditionalExpression conditional =>
                HasStableOperatorType(conditional.Condition, boundNodes, types) &&
                HasStableOperatorType(conditional.WhenTrue, boundNodes, types) &&
                HasStableOperatorType(conditional.WhenFalse, boundNodes, types) &&
                IsStablePureExpression(
                    conditional.Condition,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types) &&
                IsStablePureExpression(
                    conditional.WhenTrue,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types) &&
                IsStablePureExpression(
                    conditional.WhenFalse,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types),
            HirConditionalAccessExpression conditionalAccess =>
                IsStablePureExpression(
                    conditionalAccess.Receiver,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types) &&
                IsStablePureExpression(
                    conditionalAccess.WhenNotNull,
                    useDefinitionIndex,
                    boundNodes,
                    methods,
                    types),
            HirConditionalMemberBindingExpression => true,
            HirInvocationExpression invocation =>
                boundNodes.TryGetValue(invocation.Id, out BoundNodeInfo? invocationBinding) &&
                invocationBinding.InvokedMethodId is SemanticId methodId &&
                methods.TryGetValue(methodId, out MethodDescriptor? method) &&
                method.IsStatic &&
                method.Effects == MethodEffects.None &&
                invocationBinding.TypeId is SemanticId invocationTypeId &&
                types.TryGetValue(invocationTypeId, out TypeDescriptor? invocationType) &&
                invocationType.IsGraphSafe &&
                invocation.Arguments.All(argument =>
                    IsStablePureExpression(argument, useDefinitionIndex, boundNodes, methods, types)),
            _ => false,
        };

    private static bool HasStableOperatorType(
        HirExpression expression,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types) =>
        boundNodes.TryGetValue(expression.Id, out BoundNodeInfo? binding) &&
        binding.TypeId is SemanticId typeId &&
        types.TryGetValue(typeId, out TypeDescriptor? type) &&
        (type.Kind is UnifiedTypeKind.Boolean or
            UnifiedTypeKind.Integer or
            UnifiedTypeKind.FloatingPoint or
            UnifiedTypeKind.Enum) &&
        !string.Equals(type.MetadataName, "System.Decimal", StringComparison.Ordinal);

    private static bool TryGetInsertionIndex(
        HirBlockStatement block,
        SemanticId? expectedPreviousSiblingId,
        SemanticId? expectedNextSiblingId,
        out int index) => TryGetInsertionIndex(
            block.Statements,
            expectedPreviousSiblingId,
            expectedNextSiblingId,
            out index);

    private static bool TryGetInsertionIndex(
        IReadOnlyList<HirStatement> statements,
        SemanticId? expectedPreviousSiblingId,
        SemanticId? expectedNextSiblingId,
        out int index)
    {
        if (expectedPreviousSiblingId is null && expectedNextSiblingId is null)
        {
            index = 0;
            return statements.Count == 0;
        }

        if (expectedPreviousSiblingId is null)
        {
            index = 0;
            return statements.Count > 0 && statements[0].Id == expectedNextSiblingId;
        }

        if (expectedNextSiblingId is null)
        {
            index = statements.Count;
            return statements.Count > 0 && statements[^1].Id == expectedPreviousSiblingId;
        }

        int previousIndex = statements
            .Select((statement, statementIndex) => (statement, statementIndex))
            .Where(item => item.statement.Id == expectedPreviousSiblingId)
            .Select(static item => item.statementIndex)
            .DefaultIfEmpty(-1)
            .Single();
        index = previousIndex + 1;
        return previousIndex >= 0 &&
            index < statements.Count &&
            statements[index].Id == expectedNextSiblingId;
    }

    private static bool StatementSiblingsMatch(
        HirPatchIndex.StatementLocation location,
        SemanticId? expectedPreviousSiblingId,
        SemanticId? expectedNextSiblingId)
    {
        SemanticId? currentPrevious = location.Index == 0
            ? null
            : location.ParentBlock.Statements[location.Index - 1].Id;
        SemanticId? currentNext = location.Index == location.ParentBlock.Statements.Count - 1
            ? null
            : location.ParentBlock.Statements[location.Index + 1].Id;
        return currentPrevious == expectedPreviousSiblingId && currentNext == expectedNextSiblingId;
    }

}
