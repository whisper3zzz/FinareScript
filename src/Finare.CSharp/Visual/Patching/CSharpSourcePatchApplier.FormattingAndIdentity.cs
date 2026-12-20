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
    private static InsertionFormatting GetInsertionFormatting(
        ParsedDocument document,
        BlockSyntax block,
        int insertionIndex) => GetInsertionFormatting(
            document,
            new EditableStatementContainer(block, block.Statements),
            insertionIndex);

    private static InsertionFormatting GetInsertionFormatting(
        ParsedDocument document,
        EditableStatementContainer container,
        int insertionIndex)
    {
        string indentation;
        if (container.Statements.Count > 0)
        {
            StatementSyntax reference = insertionIndex < container.Statements.Count
                ? container.Statements[insertionIndex]
                : container.Statements[^1];
            indentation = GetLineIndentation(document, reference);
        }
        else if (container.Syntax is BlockSyntax block)
        {
            int blockColumn = block.OpenBraceToken.GetLocation().GetLineSpan().StartLinePosition.Character;
            indentation = new string(' ', blockColumn + 4);
        }
        else
        {
            SwitchSectionSyntax section = (SwitchSectionSyntax)container.Syntax;
            int labelColumn = section.Labels[0].GetLocation()
                .GetLineSpan().StartLinePosition.Character;
            indentation = new string(' ', labelColumn + 4);
        }

        return new InsertionFormatting(indentation, GetEndOfLine(document));
    }

    private static StatementSyntax FormatInsertedStatement(
        StatementSyntax statement,
        InsertionFormatting formatting)
    {
        if (statement is not (
                IfStatementSyntax or WhileStatementSyntax or DoStatementSyntax or ForStatementSyntax or
                ForEachStatementSyntax or SwitchStatementSyntax))
        {
            return statement
                .WithLeadingTrivia(SyntaxFactory.Whitespace(formatting.Indentation))
                .WithTrailingTrivia(SyntaxFactory.EndOfLine(formatting.EndOfLine));
        }

        string normalized = statement
            .NormalizeWhitespace(indentation: "    ", eol: formatting.EndOfLine)
            .ToFullString();
        string indented = formatting.Indentation + normalized.Replace(
            formatting.EndOfLine,
            formatting.EndOfLine + formatting.Indentation,
            StringComparison.Ordinal) + formatting.EndOfLine;
        StatementSyntax formatted = SyntaxFactory.ParseStatement(
            indented,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        return formatted.ContainsDiagnostics
            ? throw new InvalidOperationException(
                "A constructed structured statement could not be formatted.")
            : formatted;
    }

    private static StatementSyntax ReindentMovedStatement(
        StatementSyntax statement,
        string destinationIndentation)
    {
        SyntaxTriviaList leading = statement.GetLeadingTrivia();
        var rewritten = new List<SyntaxTrivia>(leading.Count + 1);
        bool atLineStart = true;
        foreach (SyntaxTrivia trivia in leading)
        {
            if (atLineStart && trivia.IsKind(SyntaxKind.WhitespaceTrivia))
            {
                rewritten.Add(SyntaxFactory.Whitespace(destinationIndentation));
                atLineStart = false;
                continue;
            }

            if (atLineStart && !trivia.IsKind(SyntaxKind.EndOfLineTrivia))
            {
                rewritten.Add(SyntaxFactory.Whitespace(destinationIndentation));
            }
            rewritten.Add(trivia);
            atLineStart = trivia.IsKind(SyntaxKind.EndOfLineTrivia);
        }
        if (atLineStart)
        {
            rewritten.Add(SyntaxFactory.Whitespace(destinationIndentation));
        }
        return statement.WithLeadingTrivia(SyntaxFactory.TriviaList(rewritten));
    }

    private static StatementSyntax ShiftStatementIndentation(
        StatementSyntax statement,
        string sourceIndentation,
        string destinationIndentation)
    {
        string fullText = statement.ToFullString();
        SyntaxTrivia[] lineIndentation = statement
            .DescendantTrivia(descendIntoTrivia: true)
            .Where(trivia => trivia.IsKind(SyntaxKind.WhitespaceTrivia) &&
                IsLineIndentationTrivia(statement, trivia, fullText) &&
                trivia.ToFullString().StartsWith(sourceIndentation, StringComparison.Ordinal))
            .ToArray();
        return statement.ReplaceTrivia(
            lineIndentation,
            (original, rewritten) => SyntaxFactory.Whitespace(
                destinationIndentation +
                rewritten.ToFullString()[sourceIndentation.Length..]));
    }

    private static bool IsLineIndentationTrivia(
        StatementSyntax statement,
        SyntaxTrivia trivia,
        string fullText)
    {
        int relativeStart = trivia.FullSpan.Start - statement.FullSpan.Start;
        if (relativeStart < 0 || relativeStart > fullText.Length)
        {
            return false;
        }
        int lineStart = relativeStart == 0
            ? 0
            : fullText.LastIndexOf('\n', relativeStart - 1) + 1;
        for (int index = lineStart; index < relativeStart; index++)
        {
            if (fullText[index] is not (' ' or '\t' or '\r'))
            {
                return false;
            }
        }
        return true;
    }

    private static bool HasSignificantBraceTrivia(BlockSyntax block) =>
        block.OpenBraceToken.LeadingTrivia
            .Concat(block.OpenBraceToken.TrailingTrivia)
            .Concat(block.CloseBraceToken.LeadingTrivia)
            .Concat(block.CloseBraceToken.TrailingTrivia)
            .Any(static trivia => !trivia.IsKind(SyntaxKind.WhitespaceTrivia) &&
                !trivia.IsKind(SyntaxKind.EndOfLineTrivia));

    private static ExpressionSyntax FormatReplacementExpression(
        ExpressionSyntax replacement,
        ExpressionSyntax original) => replacement
        .NormalizeWhitespace()
        .WithoutLeadingTrivia()
        .WithoutTrailingTrivia()
        .WithTriviaFrom(original);

    private static string GetLineIndentation(ParsedDocument document, SyntaxNode node)
    {
        SourceText text = document.SyntaxTree.GetText();
        TextLine line = text.Lines.GetLineFromPosition(node.SpanStart);
        string indentation = text.ToString(TextSpan.FromBounds(line.Start, node.SpanStart));
        return indentation.All(static character => character is ' ' or '\t')
            ? indentation
            : new string(' ', node.GetLocation().GetLineSpan().StartLinePosition.Character);
    }

    private static string GetEndOfLine(ParsedDocument document) =>
        document.Source.Source.Contains("\r\n", StringComparison.Ordinal)
            ? "\r\n"
            : "\n";

    private static bool TypeNameMatches(string typeName, TypeDescriptor type) =>
        string.Equals(typeName, type.DisplayName, StringComparison.Ordinal) ||
        string.Equals(typeName, type.MetadataName, StringComparison.Ordinal);

    private static bool TryAddReplacement(
        IDictionary<string, List<PendingReplacement>> replacements,
        PendingReplacement replacement,
        out UnifiedDiagnostic? diagnostic)
    {
        if (!replacements.TryGetValue(replacement.DocumentPath, out List<PendingReplacement>? documentEdits))
        {
            documentEdits = [];
            replacements.Add(replacement.DocumentPath, documentEdits);
        }

        PendingReplacement? overlap = documentEdits.FirstOrDefault(
            existing => existing.Original.Span.OverlapsWith(replacement.Original.Span));
        if (overlap is not null)
        {
            diagnostic = new UnifiedDiagnostic(
                SemanticPatchDiagnosticCodes.OverlappingOperations,
                UnifiedDiagnosticSeverity.Error,
                $"Patch operations overlap at source spans {overlap.Original.Span} and " +
                $"{replacement.Original.Span}; split them into sequential patches.",
                RoslynSourceSpan.FromNode(replacement.Original, replacement.DocumentPath));
            return false;
        }

        documentEdits.Add(replacement);
        diagnostic = null;
        return true;
    }

    private static CSharpSourceDocument ReplaceDocument(
        CSharpSourceDocument source,
        ParsedDocument document,
        IReadOnlyDictionary<string, List<PendingReplacement>> replacements,
        IdentitySidecarDocument? effectiveSidecar,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes)
    {
        if (!replacements.TryGetValue(source.LogicalPath, out List<PendingReplacement>? documentReplacements))
        {
            return effectiveSidecar is null
                ? source
                : new CSharpSourceDocument(source.LogicalPath, source.Source, effectiveSidecar);
        }

        IReadOnlyDictionary<TextSpan, PendingReplacement> bySpan = documentReplacements
            .ToDictionary(static replacement => replacement.Original.Span);
        var globalAnnotations = new Dictionary<SyntaxNode, List<SyntaxAnnotation>>();
        var globalPins = new List<PendingPin>();
        if (effectiveSidecar is not null)
        {
            foreach (IdentityEntry entry in effectiveSidecar.Entries)
            {
                if (!hirNodes.TryGetValue(entry.Id, out HirNode? hirNode) ||
                    !string.Equals(hirNode.Span.FilePath, source.LogicalPath, StringComparison.Ordinal) ||
                    !TryFindIdentitySyntax(document, hirNode, out SyntaxNode? syntax) ||
                    documentReplacements.Any(replacement =>
                        replacement.Original.Span.Contains(syntax!.Span)))
                {
                    continue;
                }

                var annotation = new SyntaxAnnotation(IdentityAnnotationKind, entry.Id.Value);
                if (!globalAnnotations.TryGetValue(
                        syntax!,
                        out List<SyntaxAnnotation>? syntaxAnnotations))
                {
                    syntaxAnnotations = [];
                    globalAnnotations.Add(syntax!, syntaxAnnotations);
                }
                syntaxAnnotations.Add(annotation);
                globalPins.Add(new PendingPin(entry.Id, entry.Kind, annotation));
            }
        }

        SyntaxNode[] changedNodes = documentReplacements
            .Select(static replacement => replacement.Original)
            .Concat(globalAnnotations.Keys)
            .ToArray();
        SyntaxNode changedRoot = document.Root.ReplaceNodes(
            changedNodes,
            (original, rewritten) => bySpan.TryGetValue(original.Span, out PendingReplacement? replacement)
                ? replacement.Syntax
                : rewritten.WithAdditionalAnnotations(globalAnnotations[original].ToArray()));
        CSharpIdentityPin[] pins = effectiveSidecar is null
            ? []
            : documentReplacements.SelectMany(static replacement => replacement.Pins)
                .Concat(globalPins)
                .Select(pin => new CSharpIdentityPin(
                    pin.Id,
                    pin.Kind,
                    RoslynSourceSpan.FromNode(
                        changedRoot.GetAnnotatedNodes(pin.Annotation).Single(),
                        source.LogicalPath)))
                .ToArray();
        return new CSharpSourceDocument(
            source.LogicalPath,
            changedRoot.ToFullString(),
            effectiveSidecar,
            pins);
    }

    private static bool TryFindIdentitySyntax(
        ParsedDocument document,
        HirNode hirNode,
        out SyntaxNode? syntax)
    {
        SyntaxNode[] matches = document.Root
            .DescendantNodesAndSelf()
            .Where(candidate => IdentitySyntaxMatches(hirNode, candidate) &&
                RoslynSourceSpan.FromNode(candidate, document.Source.LogicalPath) == hirNode.Span)
            .ToArray();
        syntax = matches.Length == 1 ? matches[0] : null;
        return syntax is not null;
    }

    private static bool IdentitySyntaxMatches(HirNode hirNode, SyntaxNode syntax) => hirNode switch
    {
        HirMethodDeclaration => syntax is MethodDeclarationSyntax,
        HirParameter => syntax is ParameterSyntax,
        HirBlockStatement => syntax is BlockSyntax or SwitchSectionSyntax,
        HirVariableDeclarationStatement => syntax is LocalDeclarationStatementSyntax,
        HirExpressionStatement => syntax is ExpressionStatementSyntax,
        HirIfStatement => syntax is IfStatementSyntax,
        HirWhileStatement => syntax is WhileStatementSyntax,
        HirDoWhileStatement => syntax is DoStatementSyntax,
        HirForStatement => syntax is ForStatementSyntax,
        HirForEachStatement => syntax is ForEachStatementSyntax,
        HirSwitchStatement => syntax is SwitchStatementSyntax,
        HirSwitchSection => syntax is SwitchSectionSyntax,
        HirSwitchLabel => syntax is SwitchLabelSyntax,
        HirConstantPattern => syntax is ConstantPatternSyntax or ExpressionSyntax,
        HirDeclarationPattern => syntax is DeclarationPatternSyntax,
        HirTypePattern => syntax is TypePatternSyntax,
        HirVarPattern => syntax is VarPatternSyntax,
        HirDiscardPattern => syntax is DiscardPatternSyntax,
        HirRelationalPattern => syntax is RelationalPatternSyntax,
        HirLogicalPattern => syntax is BinaryPatternSyntax,
        HirNotPattern => syntax is UnaryPatternSyntax,
        HirParenthesizedPattern => syntax is ParenthesizedPatternSyntax,
        HirPatternVariable => syntax is VariableDesignationSyntax,
        HirForEachVariable => syntax is TypeSyntax,
        HirForVariableDeclaration => syntax is VariableDeclarationSyntax,
        HirForVariableDeclarator => syntax is VariableDeclaratorSyntax,
        HirBreakStatement => syntax is BreakStatementSyntax,
        HirContinueStatement => syntax is ContinueStatementSyntax,
        HirReturnStatement => syntax is ReturnStatementSyntax,
        HirLiteralExpression => syntax is LiteralExpressionSyntax,
        HirIdentifierExpression => syntax is IdentifierNameSyntax,
        HirThisExpression => syntax is ThisExpressionSyntax,
        HirMemberAccessExpression => syntax is MemberAccessExpressionSyntax,
        HirConditionalAccessExpression => syntax is ConditionalAccessExpressionSyntax,
        HirConditionalMemberBindingExpression => syntax is MemberBindingExpressionSyntax,
        HirInvocationExpression => syntax is InvocationExpressionSyntax,
        HirBinaryExpression => syntax is BinaryExpressionSyntax,
        HirUnaryExpression => syntax is PrefixUnaryExpressionSyntax or PostfixUnaryExpressionSyntax,
        HirAssignmentExpression => syntax is AssignmentExpressionSyntax,
        HirAwaitExpression => syntax is AwaitExpressionSyntax,
        HirCastExpression => syntax is CastExpressionSyntax,
        HirConditionalExpression => syntax is ConditionalExpressionSyntax,
        _ => false,
    };

    private static bool IdentitySyntaxMatches(string kind, SyntaxNode syntax) => kind switch
    {
        "function" => syntax is MethodDeclarationSyntax,
        "state" => syntax is PropertyDeclarationSyntax,
        "parameter" => syntax is ParameterSyntax,
        "block" => syntax is BlockSyntax or SwitchSectionSyntax,
        "variableDeclaration" => syntax is LocalDeclarationStatementSyntax,
        "expressionStatement" => syntax is ExpressionStatementSyntax,
        "if" => syntax is IfStatementSyntax,
        "while" => syntax is WhileStatementSyntax,
        "doWhile" => syntax is DoStatementSyntax,
        "for" => syntax is ForStatementSyntax,
        "forEach" => syntax is ForEachStatementSyntax,
        "forEachVariable" => syntax is TypeSyntax,
        "switch" => syntax is SwitchStatementSyntax,
        "switchSection" => syntax is SwitchSectionSyntax,
        "switchLabel" => syntax is SwitchLabelSyntax,
        "constantPattern" => syntax is ConstantPatternSyntax or ExpressionSyntax,
        "declarationPattern" => syntax is DeclarationPatternSyntax,
        "typePattern" => syntax is TypePatternSyntax,
        "varPattern" => syntax is VarPatternSyntax,
        "discardPattern" => syntax is DiscardPatternSyntax,
        "relationalPattern" => syntax is RelationalPatternSyntax,
        "logicalPattern" => syntax is BinaryPatternSyntax,
        "notPattern" => syntax is UnaryPatternSyntax,
        "parenthesizedPattern" => syntax is ParenthesizedPatternSyntax,
        "patternVariable" => syntax is VariableDesignationSyntax,
        "forVariableDeclaration" => syntax is VariableDeclarationSyntax,
        "forVariable" => syntax is VariableDeclaratorSyntax,
        "break" => syntax is BreakStatementSyntax,
        "continue" => syntax is ContinueStatementSyntax,
        "return" => syntax is ReturnStatementSyntax,
        "literal" => syntax is LiteralExpressionSyntax,
        "identifier" => syntax is IdentifierNameSyntax,
        "this" => syntax is ThisExpressionSyntax,
        "memberAccess" => syntax is MemberAccessExpressionSyntax,
        "conditionalAccess" => syntax is ConditionalAccessExpressionSyntax,
        "conditionalMemberBinding" => syntax is MemberBindingExpressionSyntax,
        "invocation" => syntax is InvocationExpressionSyntax,
        "binary" => syntax is BinaryExpressionSyntax,
        "unary" => syntax is PrefixUnaryExpressionSyntax or PostfixUnaryExpressionSyntax,
        "assignment" => syntax is AssignmentExpressionSyntax,
        "await" => syntax is AwaitExpressionSyntax,
        "cast" => syntax is CastExpressionSyntax,
        "conditional" => syntax is ConditionalExpressionSyntax,
        _ => false,
    };

    private static OperationPlan? RequireType(
        HirNode node,
        SemanticId expectedTypeId,
        string role,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes)
    {
        if (!boundNodes.TryGetValue(node.Id, out BoundNodeInfo? binding) ||
            binding.TypeId is not SemanticId actualTypeId ||
            actualTypeId != expectedTypeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Semantic type precondition for {role} failed: expected '{expectedTypeId}', but the " +
                $"current type is '{binding?.TypeId}'.",
                node);
        }

        return null;
    }

    private static bool HasEffects(
        HirExpression expression,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes) => expression
        .DescendantsAndSelf()
        .Any(node => node is HirAssignmentExpression or HirAwaitExpression ||
            node is HirUnaryExpression { Operator: "++" or "--" } ||
            boundNodes.TryGetValue(node.Id, out BoundNodeInfo? binding) &&
            binding.Effects != MethodEffects.None);

    private static bool AreOperatorsCompatible(
        IReadOnlyDictionary<string, string> families,
        string expectedOperator,
        string newOperator) =>
        families.TryGetValue(expectedOperator, out string? expectedFamily) &&
        families.TryGetValue(newOperator, out string? newFamily) &&
        expectedFamily == newFamily;

    private static bool TryFindSyntax<TSyntax>(
        IReadOnlyDictionary<string, ParsedDocument> documents,
        HirNode node,
        out ParsedDocument? document,
        out TSyntax? syntax)
        where TSyntax : SyntaxNode
    {
        if (!documents.TryGetValue(node.Span.FilePath, out document))
        {
            syntax = null;
            return false;
        }

        ParsedDocument resolvedDocument = document;
        syntax = resolvedDocument.Root
            .DescendantNodes()
            .OfType<TSyntax>()
            .SingleOrDefault(candidate => RoslynSourceSpan.FromNode(
                candidate,
                resolvedDocument.Source.LogicalPath) == node.Span);
        return syntax is not null;
    }

    private static bool TryFindEditableStatementContainer(
        IReadOnlyDictionary<string, ParsedDocument> documents,
        HirBlockStatement block,
        out ParsedDocument? document,
        out EditableStatementContainer? container)
    {
        if (TryFindSyntax(documents, block, out document, out BlockSyntax? blockSyntax))
        {
            container = new EditableStatementContainer(blockSyntax!, blockSyntax!.Statements);
            return true;
        }

        if (TryFindSyntax(
                documents,
                block,
                out document,
                out SwitchSectionSyntax? sectionSyntax))
        {
            container = new EditableStatementContainer(
                sectionSyntax!,
                sectionSyntax!.Statements);
            return true;
        }

        container = null;
        return false;
    }

    private static bool TryCreateEditableStatementContainer(
        SyntaxNode syntax,
        out EditableStatementContainer? container)
    {
        container = syntax switch
        {
            BlockSyntax block => new EditableStatementContainer(block, block.Statements),
            SwitchSectionSyntax section => new EditableStatementContainer(
                section,
                section.Statements),
            _ => null,
        };
        return container is not null;
    }

    private static bool TryParseLiteral(
        string text,
        out LiteralExpressionSyntax? literal)
    {
        ExpressionSyntax expression = SyntaxFactory.ParseExpression(
            text,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        literal = expression as LiteralExpressionSyntax;
        return literal is not null &&
            !literal.ContainsDiagnostics &&
            literal.SpanStart == 0 &&
            literal.Span.Length == text.Length;
    }

    private static bool TryParseBinaryOperator(
        string operatorText,
        out BinaryExpressionSyntax? binary)
    {
        ExpressionSyntax expression = SyntaxFactory.ParseExpression(
            $"left {operatorText} right",
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        binary = expression as BinaryExpressionSyntax;
        return binary is not null &&
            !binary.ContainsDiagnostics &&
            binary.OperatorToken.Text == operatorText;
    }

    private static bool TryParseUnaryOperator(
        string operatorText,
        out PrefixUnaryExpressionSyntax? unary)
    {
        ExpressionSyntax expression = SyntaxFactory.ParseExpression(
            $"{operatorText}operand",
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        unary = expression as PrefixUnaryExpressionSyntax;
        return unary is not null &&
            !unary.ContainsDiagnostics &&
            unary.OperatorToken.Text == operatorText;
    }

    private static string GetIdentityKind(HirExpression expression) => expression switch
    {
        HirLiteralExpression => "literal",
        HirIdentifierExpression => "identifier",
        HirThisExpression => "this",
        HirMemberAccessExpression => "memberAccess",
        HirConditionalAccessExpression => "conditionalAccess",
        HirConditionalMemberBindingExpression => "conditionalMemberBinding",
        HirInvocationExpression => "invocation",
        HirBinaryExpression => "binary",
        HirUnaryExpression => "unary",
        HirAssignmentExpression => "assignment",
        HirAwaitExpression => "await",
        HirCastExpression => "cast",
        HirConditionalExpression => "conditional",
        _ => throw new ArgumentOutOfRangeException(nameof(expression), expression.GetType().Name),
    };

    private static string GetIdentityKind(HirStatement statement) => statement switch
    {
        HirBlockStatement => "block",
        HirVariableDeclarationStatement => "variableDeclaration",
        HirExpressionStatement => "expressionStatement",
        HirIfStatement => "if",
        HirWhileStatement => "while",
        HirDoWhileStatement => "doWhile",
        HirForStatement => "for",
        HirForEachStatement => "forEach",
        HirSwitchStatement => "switch",
        HirBreakStatement => "break",
        HirContinueStatement => "continue",
        HirReturnStatement => "return",
        _ => throw new ArgumentOutOfRangeException(nameof(statement), statement.GetType().Name),
    };

    private static OperationPlan MissingTarget(SemanticId targetId) => new(
        null,
        new UnifiedDiagnostic(
            SemanticPatchDiagnosticCodes.TargetNotFound,
            UnifiedDiagnosticSeverity.Error,
            $"Patch target '{targetId}' was not found in the current HIR.",
            SourceSpan.Unknown("<patch>"),
            targetId));

    private static OperationPlan MissingSyntax(HirNode target, string syntaxKind) => DiagnosticPlan(
        SemanticPatchDiagnosticCodes.TargetNotFound,
        $"Roslyn syntax for {syntaxKind} target '{target.Id}' was not found at its HIR source span.",
        target);

    private static OperationPlan KindMismatch(
        HirNode target,
        SemanticId targetId,
        string expectedKind) => DiagnosticPlan(
        SemanticPatchDiagnosticCodes.TargetKindMismatch,
        $"Patch target '{targetId}' is '{target.GetType().Name}', not {expectedKind}.",
        target);

    private static OperationPlan OperatorPreconditionFailure(
        ChangeOperatorPatchOperation operation,
        string actualOperator,
        HirNode target) => DiagnosticPlan(
        SemanticPatchDiagnosticCodes.PreconditionFailed,
        $"Operator precondition failed: expected '{operation.ExpectedOperator}', but the current operator " +
        $"is '{actualOperator}'.",
        target);

    private static OperationPlan InvalidOperatorFamily(
        ChangeOperatorPatchOperation operation,
        string arity,
        HirNode target) => DiagnosticPlan(
        SemanticPatchDiagnosticCodes.InvalidOperator,
        $"Cannot change {arity} operator '{operation.ExpectedOperator}' to '{operation.NewOperator}': " +
        "both operators must be supported and belong to the same result-preserving operator family.",
        target);

    private static OperationPlan InvalidOperatorSyntax(
        ChangeOperatorPatchOperation operation,
        HirNode target) => DiagnosticPlan(
        SemanticPatchDiagnosticCodes.InvalidOperator,
        $"'{operation.NewOperator}' is not one supported C# operator token for this expression.",
        target);

    private static OperationPlan SiblingFailure(
        HirNode target,
        SemanticId? expectedPreviousSiblingId,
        SemanticId? expectedNextSiblingId,
        SemanticId? expectedParentBlockId = null) => DiagnosticPlan(
        SemanticPatchDiagnosticCodes.SiblingPreconditionFailed,
        $"Statement position precondition failed for '{target.Id}'. Expected parent " +
        $"'{expectedParentBlockId}', previous sibling '{expectedPreviousSiblingId}', and next sibling " +
        $"'{expectedNextSiblingId}'. Re-analyze the block before editing it.",
        target);

    private static OperationPlan DiagnosticPlan(
        string code,
        string message,
        HirNode target) => new(
        null,
        new UnifiedDiagnostic(
            code,
            UnifiedDiagnosticSeverity.Error,
            message,
            target.Span,
            target.Id));

    private static OperationPlan SuccessPlan(
        ParsedDocument document,
        PendingReplacement replacement) =>
        replacement.DocumentPath == document.Source.LogicalPath
            ? new OperationPlan(replacement, null)
            : throw new InvalidOperationException("A planned replacement was assigned to the wrong document.");

    private static CSharpPatchResult Failure(params UnifiedDiagnostic[] diagnostics) =>
        new(null, null, diagnostics);

    private static CSharpPatchResult Failure(IReadOnlyList<UnifiedDiagnostic> diagnostics) =>
        new(null, null, diagnostics);

    private sealed record ParsedDocument(CSharpSourceDocument Source, SyntaxTree SyntaxTree)
    {
        public SyntaxNode Root { get; } = SyntaxTree.GetRoot();
    }

    private sealed class StatementCopyRenameRewriter(
        IReadOnlyDictionary<int, string> declarationRenames,
        IReadOnlyDictionary<int, string> referenceRenames) : CSharpSyntaxRewriter
    {
        public override SyntaxNode? VisitVariableDeclarator(VariableDeclaratorSyntax node)
        {
            VariableDeclaratorSyntax rewritten =
                (VariableDeclaratorSyntax)base.VisitVariableDeclarator(node)!;
            return declarationRenames.TryGetValue(node.SpanStart, out string? newName)
                ? rewritten.WithIdentifier(
                    SyntaxFactory.Identifier(newName).WithTriviaFrom(rewritten.Identifier))
                : rewritten;
        }

        public override SyntaxNode? VisitIdentifierName(IdentifierNameSyntax node)
        {
            IdentifierNameSyntax rewritten = (IdentifierNameSyntax)base.VisitIdentifierName(node)!;
            return referenceRenames.TryGetValue(node.SpanStart, out string? newName)
                ? rewritten.WithIdentifier(
                    SyntaxFactory.Identifier(newName).WithTriviaFrom(rewritten.Identifier))
                : rewritten;
        }
    }

    private sealed record CallableValue(
        SemanticId Id,
        string Name,
        string TypeName);

    private sealed record OperationPlan(
        PendingReplacement? Replacement,
        UnifiedDiagnostic? Diagnostic);

    private sealed record StatementBuildResult(
        StatementSyntax? Syntax,
        string? DiagnosticCode,
        string? DiagnosticMessage)
    {
        public static StatementBuildResult Success(StatementSyntax syntax) => new(syntax, null, null);

        public static StatementBuildResult Failure(string code, string message) => new(null, code, message);
    }

    private sealed record ExpressionBuildResult(
        ExpressionSyntax? Syntax,
        TypeDescriptor? Type,
        string? DiagnosticCode,
        string? DiagnosticMessage)
    {
        public static ExpressionBuildResult Success(ExpressionSyntax syntax, TypeDescriptor type) =>
            new(syntax, type, null, null);

        public static ExpressionBuildResult Failure(string code, string message) =>
            new(null, null, code, message);
    }

    private sealed record SwitchSectionBuildResult(
        SwitchSectionSyntax? Syntax,
        string? DiagnosticCode,
        string? DiagnosticMessage)
    {
        public static SwitchSectionBuildResult Success(SwitchSectionSyntax syntax) =>
            new(syntax, null, null);

        public static SwitchSectionBuildResult Failure(string code, string message) =>
            new(null, code, message);
    }

    private sealed record SwitchPatternBuildResult(
        string? Text,
        string? DiagnosticCode,
        string? DiagnosticMessage)
    {
        public static SwitchPatternBuildResult Success(string text) =>
            new(text, null, null);

        public static SwitchPatternBuildResult Failure(string code, string message) =>
            new(null, code, message);
    }

    private readonly record struct AuthoredForLocal(
        string Name,
        TypeDescriptor Type);

    private sealed record PendingReplacement(
        string DocumentPath,
        SyntaxNode Original,
        SyntaxNode Syntax,
        IReadOnlyList<PendingPin> Pins);

    private sealed record PendingPin(
        SemanticId Id,
        string Kind,
        SyntaxAnnotation Annotation);

    private sealed record EditableStatementContainer(
        SyntaxNode Syntax,
        SyntaxList<StatementSyntax> Statements)
    {
        public SyntaxNode WithStatements(SyntaxList<StatementSyntax> statements) => Syntax switch
        {
            BlockSyntax block => block.WithStatements(statements),
            SwitchSectionSyntax section => section.WithStatements(statements),
            _ => throw new InvalidOperationException(
                $"Unsupported editable statement container '{Syntax.GetType().Name}'."),
        };
    }

    private readonly record struct InsertionFormatting(
        string Indentation,
        string EndOfLine);
}
