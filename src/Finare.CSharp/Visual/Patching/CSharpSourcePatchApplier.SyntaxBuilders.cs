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
    private static StatementBuildResult BuildLocalLiteralStatement(
        LocalLiteralDeclarationPatchStatement local,
        HirMethodDeclaration method,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!types.TryGetValue(local.ExpectedTypeId, out TypeDescriptor? expectedType) ||
            !expectedType.IsGraphSafe ||
            !TypeNameMatches(local.TypeName, expectedType))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Inserted local type '{local.TypeName}' does not match graph-safe semantic type " +
                $"'{local.ExpectedTypeId}'. The type must already exist in the bound compilation.");
        }

        if (HasNameConflict(method, local.Name))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.NameConflict,
                $"A parameter or local named '{local.Name}' already exists in method '{method.Name}'.");
        }

        if (!TryCreateLocalLiteralStatement(local, out LocalDeclarationStatementSyntax? statement))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "The local-literal payload could not be represented as one C# local declaration.");
        }

        return StatementBuildResult.Success(statement!);
    }

    private static StatementBuildResult BuildLocalStatement(
        LocalDeclarationPatchStatement local,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!types.TryGetValue(local.ExpectedTypeId, out TypeDescriptor? expectedType) ||
            !expectedType.IsGraphSafe ||
            !TypeNameMatches(local.TypeName, expectedType))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Inserted local type '{local.TypeName}' does not match graph-safe semantic type " +
                $"'{local.ExpectedTypeId}'.");
        }

        if (HasNameConflict(blockLocation.Method, local.Name))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.NameConflict,
                $"A parameter or local named '{local.Name}' already exists in method " +
                $"'{blockLocation.Method.Name}'.");
        }

        ExpressionBuildResult initializer = BuildPatchExpression(
            local.Initializer,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (initializer.Syntax is null || initializer.Type is null ||
            !IsSameType(initializer.Type, expectedType))
        {
            return StatementBuildResult.Failure(
                initializer.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                initializer.DiagnosticMessage ??
                    "The local initializer does not match its declared semantic type.");
        }

        TypeSyntax typeSyntax = SyntaxFactory.ParseTypeName(
            local.TypeName,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (typeSyntax.ContainsDiagnostics || typeSyntax.Span.Length != local.TypeName.Length ||
            !SyntaxFacts.IsValidIdentifier(local.Name) ||
            SyntaxFacts.GetKeywordKind(local.Name) != SyntaxKind.None)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "The local name or explicit type cannot be represented as one C# declaration.");
        }

        LocalDeclarationStatementSyntax statement = SyntaxFactory.LocalDeclarationStatement(
                SyntaxFactory.VariableDeclaration(typeSyntax.WithoutTrivia())
                    .AddVariables(SyntaxFactory.VariableDeclarator(local.Name)
                        .WithInitializer(SyntaxFactory.EqualsValueClause(initializer.Syntax))))
            .NormalizeWhitespace()
            .WithoutLeadingTrivia()
            .WithoutTrailingTrivia();
        return StatementBuildResult.Success(statement);
    }

    private static StatementBuildResult BuildLocalAssignmentStatement(
        LocalAssignmentPatchStatement assignment,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!hirNodes.TryGetValue(
                assignment.TargetDefinitionId,
                out HirNode? targetNode) ||
            targetNode is not HirVariableDeclarationStatement target ||
            !patchIndex.TryGetStatement(
                target.Id,
                out HirPatchIndex.StatementLocation? targetLocation) ||
            targetLocation!.Method.Id != blockLocation.Method.Id)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.AssignmentTargetNotAvailable,
                $"Assignment target '{assignment.TargetDefinitionId}' is not a local in the target method.");
        }

        if (!string.Equals(target.Name, assignment.ExpectedName, StringComparison.Ordinal) ||
            HasNameConflict(blockLocation.Method, target.Name, target.Id))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.AssignmentTargetNotAvailable,
                $"Assignment target '{assignment.TargetDefinitionId}' is no longer the unshadowed local " +
                $"named '{assignment.ExpectedName}'.");
        }

        if (!patchIndex.DoesStatementDominateInsertion(
                target.Id,
                blockLocation.Block.Id,
                insertionIndex) ||
            !graphSafetyIndex.DoesDefinitionDominateInsertion(
                target.Id,
                blockLocation,
                insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.AssignmentTargetNotAvailable,
                $"Local '{target.Name}' is not in scope on every reachable CFG path to the insertion gap.");
        }

        if (!types.TryGetValue(assignment.ExpectedTypeId, out TypeDescriptor? targetType) ||
            !targetType.IsGraphSafe ||
            !boundNodes.TryGetValue(target.Id, out BoundNodeInfo? targetBinding) ||
            targetBinding.TypeId != assignment.ExpectedTypeId)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Local '{target.Name}' no longer has graph-safe semantic type " +
                $"'{assignment.ExpectedTypeId}'.");
        }

        ExpressionBuildResult value = BuildPatchExpression(
            assignment.Value,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (value.Syntax is null || value.Type?.Id != assignment.ExpectedTypeId)
        {
            return StatementBuildResult.Failure(
                value.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                value.DiagnosticMessage ?? "The local assignment value is invalid.");
        }

        AssignmentExpressionSyntax assignmentSyntax = SyntaxFactory.AssignmentExpression(
            SyntaxKind.SimpleAssignmentExpression,
            SyntaxFactory.IdentifierName(target.Name).WithTrailingTrivia(SyntaxFactory.Space),
            value.Syntax)
            .WithOperatorToken(SyntaxFactory.Token(SyntaxKind.EqualsToken)
                .WithTrailingTrivia(SyntaxFactory.Space));
        StatementSyntax statement = SyntaxFactory.ExpressionStatement(assignmentSyntax)
            .NormalizeWhitespace()
            .WithoutLeadingTrivia()
            .WithoutTrailingTrivia();
        return StatementBuildResult.Success(statement);
    }

    private static StatementBuildResult BuildIfStatement(
        IfPatchStatement ifStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        ExpressionBuildResult condition = BuildPatchExpression(
            ifStatement.Condition,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (condition.Syntax is null || condition.Type is null)
        {
            return StatementBuildResult.Failure(
                condition.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                condition.DiagnosticMessage ?? "The graph-authored if condition is invalid.");
        }

        if (condition.Type.Kind != UnifiedTypeKind.Boolean ||
            !string.Equals(condition.Type.MetadataName, "System.Boolean", StringComparison.Ordinal))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"An if condition must have semantic type 'System.Boolean', not " +
                $"'{condition.Type.MetadataName}' ('{ifStatement.Condition.ExpectedTypeId}').");
        }

        IfStatementSyntax syntax = SyntaxFactory
            .IfStatement(condition.Syntax, SyntaxFactory.Block())
            .WithElse(SyntaxFactory.ElseClause(SyntaxFactory.Block()));
        return StatementBuildResult.Success(syntax);
    }

    private static StatementBuildResult BuildWhileStatement(
        WhilePatchStatement whileStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A graph-authored while requires a CFG-reachable insertion gap.");
        }

        ExpressionBuildResult condition = BuildPatchExpression(
            whileStatement.Condition,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (condition.Syntax is null || condition.Type is null)
        {
            return StatementBuildResult.Failure(
                condition.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                condition.DiagnosticMessage ?? "The graph-authored while condition is invalid.");
        }

        if (condition.Type.Kind != UnifiedTypeKind.Boolean ||
            !string.Equals(condition.Type.MetadataName, "System.Boolean", StringComparison.Ordinal))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"A while condition must have semantic type 'System.Boolean', not " +
                $"'{condition.Type.MetadataName}' ('{whileStatement.Condition.ExpectedTypeId}').");
        }

        WhileStatementSyntax syntax = SyntaxFactory.WhileStatement(
            condition.Syntax,
            SyntaxFactory.Block());
        return StatementBuildResult.Success(syntax);
    }

    private static StatementBuildResult BuildForStatement(
        ForPatchStatement forStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A graph-authored for requires a CFG-reachable insertion gap.");
        }

        var authoredLocals = new Dictionary<int, AuthoredForLocal>();
        VariableDeclarationSyntax? declarationSyntax = null;
        if (forStatement.Declaration is not null)
        {
            if (forStatement.Declaration.Variables.Count != 1)
            {
                return StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidStatement,
                    "The bounded for constructor requires exactly one declaration variable.");
            }

            ForVariableDeclaratorPatch variable = forStatement.Declaration.Variables[0];
            if (!types.TryGetValue(variable.ExpectedTypeId, out TypeDescriptor? variableType) ||
                !IsStableGraphExpressionType(variableType) ||
                !TypeNameMatches(forStatement.Declaration.TypeName, variableType))
            {
                return StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.TypeMismatch,
                    $"For variable type '{forStatement.Declaration.TypeName}' does not match " +
                    $"graph-safe semantic type '{variable.ExpectedTypeId}'.");
            }

            if (!SyntaxFacts.IsValidIdentifier(variable.Name) ||
                SyntaxFacts.GetKeywordKind(variable.Name) != SyntaxKind.None)
            {
                return StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidStatement,
                    $"For variable name '{variable.Name}' is not one unescaped C# identifier.");
            }

            if (HasNameConflict(blockLocation.Method, variable.Name))
            {
                return StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.NameConflict,
                    $"A parameter or local named '{variable.Name}' already exists in method " +
                    $"'{blockLocation.Method.Name}'.");
            }

            ExpressionBuildResult initializer = BuildPatchExpression(
                variable.Initializer,
                blockLocation,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types,
                authoredLocals);
            if (initializer.Syntax is null || initializer.Type?.Id != variable.ExpectedTypeId)
            {
                return StatementBuildResult.Failure(
                    initializer.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                    initializer.DiagnosticMessage ?? "The for declaration initializer is invalid.");
            }

            TypeSyntax typeSyntax = SyntaxFactory.ParseTypeName(
                forStatement.Declaration.TypeName,
                options: CSharpToHirLowerer.ParseOptions,
                consumeFullText: true);
            if (typeSyntax.ContainsDiagnostics ||
                typeSyntax.SpanStart != 0 ||
                typeSyntax.Span.Length != forStatement.Declaration.TypeName.Length)
            {
                return StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidStatement,
                    $"For variable type '{forStatement.Declaration.TypeName}' is not one C# type name.");
            }

            VariableDeclaratorSyntax variableSyntax = SyntaxFactory.VariableDeclarator(
                    SyntaxFactory.Identifier(variable.Name))
                .WithInitializer(SyntaxFactory.EqualsValueClause(initializer.Syntax));
            declarationSyntax = SyntaxFactory.VariableDeclaration(
                typeSyntax.WithoutTrivia(),
                SyntaxFactory.SingletonSeparatedList(variableSyntax));
            authoredLocals.Add(0, new AuthoredForLocal(variable.Name, variableType));
        }

        var initializerSyntaxes = new List<ExpressionSyntax>(forStatement.Initializers.Count);
        foreach (ForAssignmentPatchExpression initializer in forStatement.Initializers)
        {
            ExpressionBuildResult builtInitializer = BuildForAssignmentExpression(
                initializer,
                blockLocation,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types);
            if (builtInitializer.Syntax is null)
            {
                return StatementBuildResult.Failure(
                    builtInitializer.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidStatement,
                    builtInitializer.DiagnosticMessage ?? "A for assignment initializer is invalid.");
            }

            initializerSyntaxes.Add(builtInitializer.Syntax);
        }

        ExpressionSyntax? conditionSyntax = null;
        if (forStatement.Condition is not null)
        {
            ExpressionBuildResult condition = BuildPatchExpression(
                forStatement.Condition,
                blockLocation,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types,
                authoredLocals);
            if (condition.Syntax is null || condition.Type is null)
            {
                return StatementBuildResult.Failure(
                    condition.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                    condition.DiagnosticMessage ?? "The graph-authored for condition is invalid.");
            }

            if (!IsBoolean(condition.Type))
            {
                return StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.TypeMismatch,
                    $"A for condition must have semantic type 'System.Boolean', not " +
                    $"'{condition.Type.MetadataName}' ('{forStatement.Condition.ExpectedTypeId}').");
            }

            conditionSyntax = condition.Syntax;
        }

        var incrementorSyntaxes = new List<ExpressionSyntax>(forStatement.Incrementors.Count);
        foreach (ForMutationPatchExpression incrementor in forStatement.Incrementors)
        {
            ExpressionBuildResult builtIncrementor = BuildForMutationExpression(
                incrementor,
                blockLocation,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types,
                authoredLocals);
            if (builtIncrementor.Syntax is null)
            {
                return StatementBuildResult.Failure(
                    builtIncrementor.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidStatement,
                    builtIncrementor.DiagnosticMessage ?? "A for mutation incrementor is invalid.");
            }

            incrementorSyntaxes.Add(builtIncrementor.Syntax);
        }

        ForStatementSyntax syntax = SyntaxFactory.ForStatement(SyntaxFactory.Block())
            .WithDeclaration(declarationSyntax)
            .WithInitializers(SyntaxFactory.SeparatedList(initializerSyntaxes))
            .WithCondition(conditionSyntax)
            .WithIncrementors(SyntaxFactory.SeparatedList(incrementorSyntaxes));
        return StatementBuildResult.Success(syntax);
    }

    private static StatementBuildResult BuildDoWhileStatement(
        DoWhilePatchStatement doWhileStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A graph-authored do-while requires a CFG-reachable insertion gap.");
        }

        ExpressionBuildResult condition = BuildPatchExpression(
            doWhileStatement.Condition,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (condition.Syntax is null || condition.Type is null)
        {
            return StatementBuildResult.Failure(
                condition.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                condition.DiagnosticMessage ?? "The graph-authored do-while condition is invalid.");
        }

        if (condition.Type.Kind != UnifiedTypeKind.Boolean ||
            !string.Equals(condition.Type.MetadataName, "System.Boolean", StringComparison.Ordinal))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"A do-while condition must have semantic type 'System.Boolean', not " +
                $"'{condition.Type.MetadataName}' " +
                $"('{doWhileStatement.Condition.ExpectedTypeId}').");
        }

        DoStatementSyntax syntax = SyntaxFactory.DoStatement(
            SyntaxFactory.Token(SyntaxKind.DoKeyword),
            SyntaxFactory.Block(),
            SyntaxFactory.Token(SyntaxKind.WhileKeyword),
            SyntaxFactory.Token(SyntaxKind.OpenParenToken),
            condition.Syntax,
            SyntaxFactory.Token(SyntaxKind.CloseParenToken),
            SyntaxFactory.Token(SyntaxKind.SemicolonToken));
        return StatementBuildResult.Success(syntax);
    }

    private static StatementBuildResult BuildForEachStatement(
        ForEachPatchStatement forEachStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A graph-authored foreach requires a CFG-reachable insertion gap.");
        }

        if (!types.TryGetValue(
                forEachStatement.ExpectedElementTypeId,
                out TypeDescriptor? elementType) ||
            !IsStableGraphExpressionType(elementType) ||
            !TypeNameMatches(forEachStatement.TypeName, elementType))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Foreach element type '{forEachStatement.TypeName}' does not match graph-safe " +
                $"semantic type '{forEachStatement.ExpectedElementTypeId}'.");
        }

        if (!SyntaxFacts.IsValidIdentifier(forEachStatement.VariableName) ||
            SyntaxFacts.GetKeywordKind(forEachStatement.VariableName) != SyntaxKind.None)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                $"Foreach variable name '{forEachStatement.VariableName}' is not one unescaped " +
                "C# identifier.");
        }

        if (HasNameConflict(blockLocation.Method, forEachStatement.VariableName))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.NameConflict,
                $"A parameter or local named '{forEachStatement.VariableName}' already exists in " +
                $"method '{blockLocation.Method.Name}'.");
        }

        ExpressionBuildResult collection = BuildForEachCollectionExpression(
            forEachStatement.Collection,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (collection.Syntax is null || collection.Type is null)
        {
            return StatementBuildResult.Failure(
                collection.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                collection.DiagnosticMessage ?? "The graph-authored foreach collection is invalid.");
        }

        if (!ForEachCollectionElementMatches(collection.Type, elementType))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Foreach collection type '{collection.Type.MetadataName}' does not yield exact " +
                $"element type '{elementType.MetadataName}'.");
        }

        TypeSyntax typeSyntax = SyntaxFactory.ParseTypeName(
            forEachStatement.TypeName,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (typeSyntax.ContainsDiagnostics ||
            typeSyntax.SpanStart != 0 ||
            typeSyntax.Span.Length != forEachStatement.TypeName.Length)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                $"Foreach element type '{forEachStatement.TypeName}' is not one C# type name.");
        }

        ForEachStatementSyntax syntax = SyntaxFactory.ForEachStatement(
            default,
            default,
            SyntaxFactory.Token(SyntaxKind.ForEachKeyword),
            SyntaxFactory.Token(SyntaxKind.OpenParenToken),
            typeSyntax.WithoutTrivia(),
            SyntaxFactory.Identifier(forEachStatement.VariableName),
            SyntaxFactory.Token(SyntaxKind.InKeyword),
            collection.Syntax,
            SyntaxFactory.Token(SyntaxKind.CloseParenToken),
            SyntaxFactory.Block());
        return StatementBuildResult.Success(syntax);
    }

    private static StatementBuildResult BuildSwitchStatement(
        SwitchPatchStatement switchStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A graph-authored switch requires a CFG-reachable insertion gap.");
        }

        ExpressionBuildResult governing = BuildPatchExpression(
            switchStatement.GoverningExpression,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (governing.Syntax is null || governing.Type is null ||
            governing.Type.Id != switchStatement.ExpectedGoverningTypeId)
        {
            return StatementBuildResult.Failure(
                governing.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                governing.DiagnosticMessage ??
                    "The switch governing expression no longer matches its expected type.");
        }

        var sections = new List<SwitchSectionSyntax>(switchStatement.Sections.Count);
        foreach (SwitchSectionPatch section in switchStatement.Sections)
        {
            SwitchSectionBuildResult built = BuildSwitchSection(
                section,
                governing.Type,
                blockLocation,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types);
            if (built.Syntax is null)
            {
                return StatementBuildResult.Failure(
                    built.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                    built.DiagnosticMessage ?? "The graph-authored switch section is invalid.");
            }

            sections.Add(built.Syntax);
        }

        SwitchStatementSyntax syntax = SyntaxFactory.SwitchStatement(governing.Syntax)
            .WithSections(SyntaxFactory.List(sections));
        return StatementBuildResult.Success(syntax);
    }

    private static SwitchSectionBuildResult BuildSwitchSection(
        SwitchSectionPatch section,
        TypeDescriptor governingType,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        var labels = new List<SwitchLabelSyntax>(section.Labels.Count);
        var patternNames = new HashSet<string>(StringComparer.Ordinal);
        foreach (SwitchLabelPatch label in section.Labels)
        {
            if (label is DefaultSwitchLabelPatch)
            {
                labels.Add(SyntaxFactory.DefaultSwitchLabel());
                continue;
            }

            PatternSwitchLabelPatch patternLabel = (PatternSwitchLabelPatch)label;
            SwitchPatternBuildResult pattern = BuildSwitchPatternText(
                patternLabel.Pattern,
                governingType,
                blockLocation,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types,
                patternNames);
            if (pattern.Text is null)
            {
                return SwitchSectionBuildResult.Failure(
                    pattern.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                    pattern.DiagnosticMessage ?? "The graph-authored switch pattern is invalid.");
            }

            string guardText = string.Empty;
            if (patternLabel.Guard is not null)
            {
                ExpressionBuildResult guard = BuildPatchExpression(
                    patternLabel.Guard,
                    blockLocation,
                    insertionIndex,
                    hirNodes,
                    patchIndex,
                    graphSafetyIndex,
                    boundNodes,
                    types);
                if (guard.Syntax is null || guard.Type is null ||
                    guard.Type.Kind != UnifiedTypeKind.Boolean ||
                    !string.Equals(
                        guard.Type.MetadataName,
                        "System.Boolean",
                        StringComparison.Ordinal))
                {
                    return SwitchSectionBuildResult.Failure(
                        guard.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                        guard.DiagnosticMessage ??
                            "A graph-authored switch guard must have semantic type System.Boolean.");
                }

                guardText = $" when {guard.Syntax.WithoutTrivia()}";
            }

            StatementSyntax parsed = SyntaxFactory.ParseStatement(
                $"switch (__unifiedValue) {{ case {pattern.Text}{guardText}: break; }}",
                options: CSharpToHirLowerer.ParseOptions,
                consumeFullText: true);
            if (parsed is not SwitchStatementSyntax parsedSwitch ||
                parsed.ContainsDiagnostics ||
                parsedSwitch.Sections.Count != 1 ||
                parsedSwitch.Sections[0].Labels.Count != 1)
            {
                return SwitchSectionBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                    $"Switch pattern '{pattern.Text}' could not be represented as one C# case label.");
            }

            labels.Add(parsedSwitch.Sections[0].Labels[0].WithoutTrivia());
        }

        return SwitchSectionBuildResult.Success(SyntaxFactory.SwitchSection(
            SyntaxFactory.List(labels),
            SyntaxFactory.SingletonList<StatementSyntax>(SyntaxFactory.BreakStatement())));
    }

    private static SwitchPatternBuildResult BuildSwitchPatternText(
        SwitchPatternPatch pattern,
        TypeDescriptor governingType,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        ISet<string> patternNames)
    {
        switch (pattern)
        {
            case ConstantSwitchPatternPatch constant:
                {
                    ExpressionBuildResult value = BuildPatchExpression(
                        constant.Value,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types);
                    if (value.Syntax is null || value.Type?.Id != governingType.Id)
                    {
                        return SwitchPatternBuildResult.Failure(
                            value.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                            value.DiagnosticMessage ??
                                "A constant switch pattern must exactly match the governing type.");
                    }

                    return SwitchPatternBuildResult.Success(value.Syntax.WithoutTrivia().ToString());
                }
            case DeclarationSwitchPatternPatch declaration:
                {
                    if (!TryResolvePatternType(
                            declaration.TypeName,
                            declaration.ExpectedTypeId,
                            types,
                            out TypeSyntax? typeSyntax,
                            out string? typeFailure))
                    {
                        return SwitchPatternBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            typeFailure!);
                    }

                    string designation = declaration.IsDiscard ? "_" : declaration.VariableName;
                    if (!declaration.IsDiscard && !ValidatePatternVariable(
                            designation,
                            blockLocation.Method,
                            patternNames,
                            out string? variableFailure))
                    {
                        return SwitchPatternBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.NameConflict,
                            variableFailure!);
                    }

                    return SwitchPatternBuildResult.Success($"{typeSyntax} {designation}");
                }
            case TypeSwitchPatternPatch typePattern:
                return TryResolvePatternType(
                        typePattern.TypeName,
                        typePattern.ExpectedTypeId,
                        types,
                        out TypeSyntax? matchedTypeSyntax,
                        out string? matchedTypeFailure)
                    ? SwitchPatternBuildResult.Success(matchedTypeSyntax!.ToString())
                    : SwitchPatternBuildResult.Failure(
                        SemanticPatchDiagnosticCodes.TypeMismatch,
                        matchedTypeFailure!);
            case VarSwitchPatternPatch varPattern:
                {
                    string designation = varPattern.IsDiscard ? "_" : varPattern.VariableName;
                    if (!varPattern.IsDiscard && !ValidatePatternVariable(
                            designation,
                            blockLocation.Method,
                            patternNames,
                            out string? variableFailure))
                    {
                        return SwitchPatternBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.NameConflict,
                            variableFailure!);
                    }

                    return SwitchPatternBuildResult.Success($"var {designation}");
                }
            case DiscardSwitchPatternPatch:
                return SwitchPatternBuildResult.Success("_");
            case RelationalSwitchPatternPatch relational:
                {
                    ExpressionBuildResult value = BuildPatchExpression(
                        relational.Value,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types);
                    if (value.Syntax is null || value.Type?.Id != governingType.Id)
                    {
                        return SwitchPatternBuildResult.Failure(
                            value.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                            value.DiagnosticMessage ??
                                "A relational switch pattern must exactly match the governing type.");
                    }

                    return SwitchPatternBuildResult.Success(
                        $"{relational.Operator} {value.Syntax.WithoutTrivia()}");
                }
            case LogicalSwitchPatternPatch logical:
                {
                    SwitchPatternBuildResult left = BuildSwitchPatternText(
                        logical.Left, governingType, blockLocation, insertionIndex, hirNodes,
                        patchIndex, graphSafetyIndex, boundNodes, types, patternNames);
                    if (left.Text is null)
                    {
                        return left;
                    }
                    SwitchPatternBuildResult right = BuildSwitchPatternText(
                        logical.Right, governingType, blockLocation, insertionIndex, hirNodes,
                        patchIndex, graphSafetyIndex, boundNodes, types, patternNames);
                    return right.Text is null
                        ? right
                        : SwitchPatternBuildResult.Success(
                            $"{left.Text} {logical.Operator} {right.Text}");
                }
            case NotSwitchPatternPatch notPattern:
                {
                    SwitchPatternBuildResult operand = BuildSwitchPatternText(
                        notPattern.Operand, governingType, blockLocation, insertionIndex, hirNodes,
                        patchIndex, graphSafetyIndex, boundNodes, types, patternNames);
                    return operand.Text is null
                        ? operand
                        : SwitchPatternBuildResult.Success($"not {operand.Text}");
                }
            case ParenthesizedSwitchPatternPatch parenthesized:
                {
                    SwitchPatternBuildResult inner = BuildSwitchPatternText(
                        parenthesized.Inner, governingType, blockLocation, insertionIndex, hirNodes,
                        patchIndex, graphSafetyIndex, boundNodes, types, patternNames);
                    return inner.Text is null
                        ? inner
                        : SwitchPatternBuildResult.Success($"({inner.Text})");
                }
            default:
                return SwitchPatternBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidSwitchSection,
                    $"Switch pattern payload '{pattern.GetType().Name}' is not supported.");
        }
    }

    private static bool TryResolvePatternType(
        string typeName,
        SemanticId expectedTypeId,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        out TypeSyntax? syntax,
        out string? failure)
    {
        if (!types.TryGetValue(expectedTypeId, out TypeDescriptor? type) ||
            !type.IsGraphSafe || !TypeNameMatches(typeName, type))
        {
            syntax = null;
            failure = $"Pattern type '{typeName}' does not match graph-safe semantic type " +
                $"'{expectedTypeId}'.";
            return false;
        }

        syntax = SyntaxFactory.ParseTypeName(
            typeName,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (syntax.ContainsDiagnostics || syntax.SpanStart != 0 ||
            syntax.Span.Length != typeName.Length)
        {
            syntax = null;
            failure = $"Pattern type '{typeName}' is not one C# type name.";
            return false;
        }

        failure = null;
        return true;
    }

    private static bool ValidatePatternVariable(
        string name,
        HirMethodDeclaration method,
        ISet<string> patternNames,
        out string? failure)
    {
        if (!SyntaxFacts.IsValidIdentifier(name) ||
            SyntaxFacts.GetKeywordKind(name) != SyntaxKind.None)
        {
            failure = $"Pattern variable '{name}' is not one unescaped C# identifier.";
            return false;
        }

        if (HasNameConflict(method, name) || !patternNames.Add(name))
        {
            failure = $"Pattern variable '{name}' conflicts with an existing or authored name.";
            return false;
        }

        failure = null;
        return true;
    }

    private static ExpressionBuildResult BuildForAssignmentExpression(
        ForAssignmentPatchExpression assignment,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!hirNodes.TryGetValue(assignment.TargetDefinitionId, out HirNode? targetNode) ||
            targetNode is not HirVariableDeclarationStatement target ||
            !patchIndex.TryGetStatement(
                target.Id,
                out HirPatchIndex.StatementLocation? targetLocation) ||
            targetLocation!.Method.Id != blockLocation.Method.Id ||
            !string.Equals(target.Name, assignment.ExpectedName, StringComparison.Ordinal) ||
            HasNameConflict(blockLocation.Method, target.Name, target.Id) ||
            !patchIndex.DoesStatementDominateInsertion(
                target.Id,
                blockLocation.Block.Id,
                insertionIndex) ||
            !graphSafetyIndex.DoesDefinitionDominateInsertion(
                target.Id,
                blockLocation,
                insertionIndex))
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.AssignmentTargetNotAvailable,
                $"For initializer target '{assignment.TargetDefinitionId}' is not an unshadowed " +
                "dominating local in the target method.");
        }

        if (!types.TryGetValue(assignment.ExpectedTypeId, out TypeDescriptor? targetType) ||
            !IsStableGraphExpressionType(targetType) ||
            !boundNodes.TryGetValue(target.Id, out BoundNodeInfo? targetBinding) ||
            targetBinding.TypeId != assignment.ExpectedTypeId)
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"For initializer target '{target.Name}' no longer has graph-safe semantic type " +
                $"'{assignment.ExpectedTypeId}'.");
        }

        ExpressionBuildResult value = BuildPatchExpression(
            assignment.Value,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (value.Syntax is null || value.Type?.Id != assignment.ExpectedTypeId)
        {
            return value.Syntax is null
                ? value
                : ExpressionBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.TypeMismatch,
                    "A for assignment initializer value must exactly match its target type.");
        }

        AssignmentExpressionSyntax syntax = SyntaxFactory.AssignmentExpression(
            SyntaxKind.SimpleAssignmentExpression,
            SyntaxFactory.IdentifierName(target.Name),
            value.Syntax);
        return ExpressionBuildResult.Success(syntax, targetType);
    }

    private static ExpressionBuildResult BuildForMutationExpression(
        ForMutationPatchExpression mutation,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        IReadOnlyDictionary<int, AuthoredForLocal> authoredLocals)
    {
        if (!types.TryGetValue(mutation.ExpectedTypeId, out TypeDescriptor? mutationType) ||
            (!IsArithmeticOperatorType(mutationType) && mutationType.Kind != UnifiedTypeKind.Enum))
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"For mutation type '{mutation.ExpectedTypeId}' does not support ++ or --.");
        }

        ExpressionBuildResult operand = BuildPatchExpression(
            mutation.Operand,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types,
            authoredLocals);
        if (operand.Syntax is not IdentifierNameSyntax || operand.Type?.Id != mutation.ExpectedTypeId)
        {
            return operand.Syntax is null
                ? operand
                : ExpressionBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                    "A for mutation operand must resolve to one same-typed writable local.");
        }

        SyntaxKind kind = (mutation.Operator, mutation.IsPostfix) switch
        {
            ("++", false) => SyntaxKind.PreIncrementExpression,
            ("--", false) => SyntaxKind.PreDecrementExpression,
            ("++", true) => SyntaxKind.PostIncrementExpression,
            ("--", true) => SyntaxKind.PostDecrementExpression,
            _ => SyntaxKind.None,
        };
        if (kind == SyntaxKind.None)
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                $"For incrementor operator '{mutation.Operator}' is not supported.");
        }

        ExpressionSyntax syntax = mutation.IsPostfix
            ? SyntaxFactory.PostfixUnaryExpression(kind, operand.Syntax)
            : SyntaxFactory.PrefixUnaryExpression(kind, operand.Syntax);
        return ExpressionBuildResult.Success(syntax, mutationType);
    }

    private static StatementBuildResult BuildControlTransferStatement(
        bool isContinue,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex)
    {
        bool hasTarget = isContinue
            ? patchIndex.TryGetNearestEnclosingLoop(
                blockLocation.Block.Id,
                out HirStatement? target)
            : patchIndex.TryGetNearestEnclosingBreakable(
                blockLocation.Block.Id,
                out target);
        if (!hasTarget)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                $"A graph-authored {(isContinue ? "continue" : "break")} requires an enclosing " +
                (isContinue
                    ? "while, do, for, or foreach loop in the current HIR."
                    : "loop or switch in the current HIR."));
        }

        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, insertionIndex))
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                $"A graph-authored {(isContinue ? "continue" : "break")} requires a reachable " +
                $"insertion gap inside '{target!.Id}'.");
        }

        return StatementBuildResult.Success(isContinue
            ? SyntaxFactory.ContinueStatement()
            : SyntaxFactory.BreakStatement());
    }

    private static StatementBuildResult BuildReturnStatement(
        ReturnPatchStatement returnStatement,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (!methods.TryGetValue(blockLocation.Method.Id, out MethodDescriptor? method) ||
            method.ReturnTypeId != returnStatement.ExpectedReturnTypeId ||
            !types.TryGetValue(returnStatement.ExpectedReturnTypeId, out TypeDescriptor? returnType) ||
            !returnType.IsGraphSafe)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Return payload type '{returnStatement.ExpectedReturnTypeId}' does not match the " +
                $"graph-safe return type of method '{blockLocation.Method.Name}'.");
        }

        if (blockLocation.Method.IsAsync || returnType.Kind == UnifiedTypeKind.TaskLike)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "Return insertion for async or task-like methods is outside the current bounded slice.");
        }

        if (returnType.Kind == UnifiedTypeKind.Void)
        {
            return returnStatement.Expression is null
                ? StatementBuildResult.Success(SyntaxFactory.ReturnStatement())
                : StatementBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.TypeMismatch,
                    "A void method return cannot carry a value expression.");
        }

        if (returnStatement.Expression is null)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Method '{blockLocation.Method.Name}' requires a return value of semantic type " +
                $"'{returnStatement.ExpectedReturnTypeId}'.");
        }

        if (returnStatement.Expression.ExpectedTypeId != returnStatement.ExpectedReturnTypeId)
        {
            return StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Return expression type '{returnStatement.Expression.ExpectedTypeId}' does not match " +
                $"method return type '{returnStatement.ExpectedReturnTypeId}'.");
        }

        ExpressionBuildResult expression = BuildPatchExpression(
            returnStatement.Expression,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (expression.Syntax is null || expression.Type?.Id != returnStatement.ExpectedReturnTypeId)
        {
            return StatementBuildResult.Failure(
                expression.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                expression.DiagnosticMessage ?? "The graph-authored return expression is invalid.");
        }

        ReturnStatementSyntax syntax = SyntaxFactory
            .ReturnStatement(expression.Syntax)
            .WithReturnKeyword(SyntaxFactory.Token(SyntaxKind.ReturnKeyword)
                .WithTrailingTrivia(SyntaxFactory.Space))
            .NormalizeWhitespace()
            .WithoutLeadingTrivia()
            .WithoutTrailingTrivia();
        return StatementBuildResult.Success(syntax);
    }

}
