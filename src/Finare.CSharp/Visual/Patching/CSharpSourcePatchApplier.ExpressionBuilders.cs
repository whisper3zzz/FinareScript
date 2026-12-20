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
    private static ExpressionBuildResult BuildPatchExpression(
        PatchExpression expression,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        IReadOnlyDictionary<int, AuthoredForLocal>? authoredForLocals = null,
        SemanticId? forHeaderLoopId = null)
    {
        if (!types.TryGetValue(expression.ExpectedTypeId, out TypeDescriptor? expectedType) ||
            !IsStableGraphExpressionType(expectedType))
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Graph-authored expression type '{expression.ExpectedTypeId}' is missing or outside " +
                "the graph-safe scalar subset.");
        }

        switch (expression)
        {
            case LiteralPatchExpression literal:
                if (!TryParseLiteral(literal.ValueText, out LiteralExpressionSyntax? literalSyntax) ||
                    literalSyntax!.Token.Value is not object value ||
                    !string.Equals(
                        value.GetType().FullName,
                        expectedType.MetadataName,
                        StringComparison.Ordinal))
                {
                    return ExpressionBuildResult.Failure(
                        SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                        $"Literal '{literal.ValueText}' is not one scalar C# literal with expected type " +
                        $"'{expectedType.MetadataName}'. Signed literals must use an explicit unary payload.");
                }

                return ExpressionBuildResult.Success(literalSyntax.WithoutTrivia(), expectedType);

            case DefaultPatchExpression defaultExpression:
                {
                    TypeSyntax typeSyntax = SyntaxFactory.ParseTypeName(
                        defaultExpression.TypeName,
                        options: CSharpToHirLowerer.ParseOptions,
                        consumeFullText: true);
                    if (typeSyntax.ContainsDiagnostics ||
                        typeSyntax.Span.Length != defaultExpression.TypeName.Length ||
                        !TypeNameMatches(defaultExpression.TypeName, expectedType))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            $"Default type '{defaultExpression.TypeName}' does not match semantic " +
                            $"type '{expression.ExpectedTypeId}'.");
                    }

                    string? defaultText = expectedType.MetadataName switch
                    {
                        "System.Boolean" => "false",
                        "System.Char" => "'\\0'",
                        "System.SByte" => "(sbyte)0",
                        "System.Byte" => "(byte)0",
                        "System.Int16" => "(short)0",
                        "System.UInt16" => "(ushort)0",
                        "System.Int32" => "0",
                        "System.UInt32" => "0U",
                        "System.Int64" => "0L",
                        "System.UInt64" => "0UL",
                        "System.Single" => "0.0f",
                        "System.Double" => "0.0",
                        "System.String" => "\"\"",
                        _ when expectedType.Kind == UnifiedTypeKind.Enum =>
                            $"({defaultExpression.TypeName})0",
                        _ => null,
                    };
                    if (defaultText is null)
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            $"Type '{expectedType.DisplayName}' has no bounded graph default value.");
                    }
                    ExpressionSyntax syntax = SyntaxFactory.ParseExpression(
                        defaultText,
                        options: CSharpToHirLowerer.ParseOptions,
                        consumeFullText: true);
                    if (syntax.ContainsDiagnostics || syntax.Span.Length != defaultText.Length)
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            $"Type '{expectedType.DisplayName}' default could not be represented in C#.");
                    }
                    return ExpressionBuildResult.Success(syntax.WithoutTrivia(), expectedType);
                }

            case LocalReferencePatchExpression local:
                return BuildLocalReferenceExpression(
                    local,
                    expectedType,
                    blockLocation,
                    insertionIndex,
                    hirNodes,
                    patchIndex,
                    graphSafetyIndex,
                    boundNodes,
                    forHeaderLoopId);

            case ForLocalReferencePatchExpression forLocal:
                if (authoredForLocals is null ||
                    !authoredForLocals.TryGetValue(
                        forLocal.VariableIndex,
                        out AuthoredForLocal authoredLocal) ||
                    !string.Equals(
                        forLocal.ExpectedName,
                        authoredLocal.Name,
                        StringComparison.Ordinal) ||
                    forLocal.ExpectedTypeId != authoredLocal.Type.Id)
                {
                    return ExpressionBuildResult.Failure(
                        SemanticPatchDiagnosticCodes.ValueSourceNotAvailable,
                        $"For-local source '{forLocal.VariableIndex}:{forLocal.ExpectedName}' " +
                        "does not resolve to a currently declared for variable.");
                }

                return ExpressionBuildResult.Success(
                    SyntaxFactory.IdentifierName(authoredLocal.Name),
                    authoredLocal.Type);

            case UnaryPatchExpression unary:
                {
                    if (!GraphExpressionUnaryOperators.Contains(unary.Operator) ||
                        !TryParseUnaryOperator(unary.Operator, out PrefixUnaryExpressionSyntax? parsedUnary))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            $"Unary operator '{unary.Operator}' is outside the graph-authored expression subset.");
                    }

                    ExpressionBuildResult operand = BuildPatchExpression(
                        unary.Operand,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (operand.Syntax is null || operand.Type is null)
                    {
                        return operand;
                    }

                    if (!IsValidGraphUnaryType(unary.Operator, operand.Type, expectedType))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            $"Unary operator '{unary.Operator}' does not preserve the declared operand/result " +
                            "types in the bounded scalar subset.");
                    }

                    ExpressionSyntax operandSyntax = ParenthesizeCompositeExpression(operand.Syntax);
                    PrefixUnaryExpressionSyntax syntax = SyntaxFactory.PrefixUnaryExpression(
                        parsedUnary!.Kind(),
                        parsedUnary.OperatorToken.WithoutTrivia(),
                        operandSyntax);
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            case BinaryPatchExpression binary:
                {
                    if (!GraphExpressionBinaryOperators.Contains(binary.Operator) ||
                        !TryParseBinaryOperator(binary.Operator, out BinaryExpressionSyntax? parsedBinary))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            $"Binary operator '{binary.Operator}' is outside the graph-authored expression subset.");
                    }

                    ExpressionBuildResult left = BuildPatchExpression(
                        binary.Left,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (left.Syntax is null || left.Type is null)
                    {
                        return left;
                    }

                    ExpressionBuildResult right = BuildPatchExpression(
                        binary.Right,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (right.Syntax is null || right.Type is null)
                    {
                        return right;
                    }

                    if (!IsValidGraphBinaryType(binary.Operator, left.Type, right.Type, expectedType))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            $"Binary operator '{binary.Operator}' does not match the declared operand/result " +
                            "types in the bounded scalar subset.");
                    }

                    BinaryExpressionSyntax syntax = SyntaxFactory.BinaryExpression(
                        parsedBinary!.Kind(),
                        ParenthesizeCompositeExpression(left.Syntax),
                        parsedBinary.OperatorToken.WithoutTrivia(),
                        ParenthesizeCompositeExpression(right.Syntax));
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            case CastPatchExpression cast:
                {
                    ExpressionBuildResult operand = BuildPatchExpression(
                        cast.Operand,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (operand.Syntax is null || operand.Type is null)
                    {
                        return operand;
                    }

                    TypeSyntax typeSyntax = SyntaxFactory.ParseTypeName(
                        cast.TypeName,
                        options: CSharpToHirLowerer.ParseOptions,
                        consumeFullText: true);
                    if (typeSyntax.ContainsDiagnostics ||
                        typeSyntax.SpanStart != 0 ||
                        typeSyntax.Span.Length != cast.TypeName.Length ||
                        !TypeNameMatches(cast.TypeName, expectedType))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            $"Cast type '{cast.TypeName}' does not match semantic type " +
                            $"'{expression.ExpectedTypeId}'.");
                    }

                    CastExpressionSyntax syntax = SyntaxFactory.CastExpression(
                        typeSyntax.WithoutTrivia(),
                        ParenthesizeCompositeExpression(operand.Syntax));
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            case ConditionalPatchExpression conditional:
                {
                    ExpressionBuildResult condition = BuildPatchExpression(
                        conditional.Condition,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (condition.Syntax is null || condition.Type is null)
                    {
                        return condition;
                    }

                    ExpressionBuildResult whenTrue = BuildPatchExpression(
                        conditional.WhenTrue,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (whenTrue.Syntax is null || whenTrue.Type is null)
                    {
                        return whenTrue;
                    }

                    ExpressionBuildResult whenFalse = BuildPatchExpression(
                        conditional.WhenFalse,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (whenFalse.Syntax is null || whenFalse.Type is null)
                    {
                        return whenFalse;
                    }

                    if (!IsBoolean(condition.Type) ||
                        !IsSameType(whenTrue.Type, expectedType) ||
                        !IsSameType(whenFalse.Type, expectedType))
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            "A conditional expression requires a Boolean condition and two branches " +
                            "whose semantic types exactly match its declared result type.");
                    }

                    ConditionalExpressionSyntax syntax = SyntaxFactory.ConditionalExpression(
                        ParenthesizeCompositeExpression(condition.Syntax),
                        ParenthesizeCompositeExpression(whenTrue.Syntax),
                        ParenthesizeCompositeExpression(whenFalse.Syntax));
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            case ConditionalMemberAccessPatchExpression conditionalAccess:
                {
                    if (!SyntaxFacts.IsValidIdentifier(conditionalAccess.MemberName) ||
                        SyntaxFacts.GetKeywordKind(conditionalAccess.MemberName) != SyntaxKind.None)
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            $"Conditional member name '{conditionalAccess.MemberName}' is not one " +
                            "unescaped C# identifier.");
                    }

                    ExpressionBuildResult receiver = BuildPatchExpression(
                        conditionalAccess.Receiver,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        types,
                        authoredForLocals,
                        forHeaderLoopId);
                    if (receiver.Syntax is null || receiver.Type is null)
                    {
                        return receiver;
                    }

                    if ((receiver.Type.Kind != UnifiedTypeKind.String &&
                            receiver.Type.Nullability != UnifiedNullability.Nullable) ||
                        expectedType.Nullability != UnifiedNullability.Nullable)
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.TypeMismatch,
                            "A conditional member access requires a reference-like or nullable " +
                            "receiver and a nullable declared result type.");
                    }

                    ConditionalAccessExpressionSyntax syntax =
                        SyntaxFactory.ConditionalAccessExpression(
                            ParenthesizeCompositeExpression(receiver.Syntax),
                            SyntaxFactory.MemberBindingExpression(
                                SyntaxFactory.IdentifierName(conditionalAccess.MemberName)));
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            case MemberAccessPatchExpression memberAccess:
                {
                    if (memberAccess.Receiver is not LocalReferencePatchExpression receiverReference ||
                        !SyntaxFacts.IsValidIdentifier(memberAccess.MemberName) ||
                        SyntaxFacts.GetKeywordKind(memberAccess.MemberName) != SyntaxKind.None ||
                        !types.TryGetValue(
                            receiverReference.ExpectedTypeId,
                            out TypeDescriptor? receiverType) ||
                        !receiverType.IsGraphSafe)
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            "A member access requires a graph-safe local receiver and one C# member name.");
                    }

                    ExpressionBuildResult receiver = BuildLocalReferenceExpression(
                        receiverReference,
                        receiverType,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        forHeaderLoopId);
                    if (receiver.Syntax is null)
                    {
                        return receiver;
                    }

                    MemberAccessExpressionSyntax syntax = SyntaxFactory.MemberAccessExpression(
                        SyntaxKind.SimpleMemberAccessExpression,
                        receiver.Syntax,
                        SyntaxFactory.IdentifierName(memberAccess.MemberName));
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            case MemberInvocationPatchExpression invocation:
                {
                    if (invocation.Receiver is not LocalReferencePatchExpression receiverReference ||
                        !SyntaxFacts.IsValidIdentifier(invocation.MemberName) ||
                        SyntaxFacts.GetKeywordKind(invocation.MemberName) != SyntaxKind.None ||
                        !types.TryGetValue(
                            receiverReference.ExpectedTypeId,
                            out TypeDescriptor? receiverType) ||
                        !receiverType.IsGraphSafe)
                    {
                        return ExpressionBuildResult.Failure(
                            SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                            "A member invocation requires a graph-safe local receiver and one C# method name.");
                    }

                    ExpressionBuildResult receiver = BuildLocalReferenceExpression(
                        receiverReference,
                        receiverType,
                        blockLocation,
                        insertionIndex,
                        hirNodes,
                        patchIndex,
                        graphSafetyIndex,
                        boundNodes,
                        forHeaderLoopId);
                    if (receiver.Syntax is null)
                    {
                        return receiver;
                    }

                    var arguments = new List<ArgumentSyntax>(invocation.Arguments.Count);
                    foreach (PatchExpression argument in invocation.Arguments)
                    {
                        ExpressionBuildResult authoredArgument = BuildPatchExpression(
                            argument,
                            blockLocation,
                            insertionIndex,
                            hirNodes,
                            patchIndex,
                            graphSafetyIndex,
                            boundNodes,
                            types,
                            authoredForLocals,
                            forHeaderLoopId);
                        if (authoredArgument.Syntax is null)
                        {
                            return authoredArgument;
                        }
                        arguments.Add(SyntaxFactory.Argument(authoredArgument.Syntax));
                    }

                    MemberAccessExpressionSyntax target = SyntaxFactory.MemberAccessExpression(
                        SyntaxKind.SimpleMemberAccessExpression,
                        receiver.Syntax,
                        SyntaxFactory.IdentifierName(invocation.MemberName));
                    InvocationExpressionSyntax syntax = SyntaxFactory.InvocationExpression(
                        target,
                        SyntaxFactory.ArgumentList(SyntaxFactory.SeparatedList(arguments)));
                    return ExpressionBuildResult.Success(syntax, expectedType);
                }

            default:
                return ExpressionBuildResult.Failure(
                    SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                    $"Graph-authored expression '{expression.GetType().Name}' is not supported.");
        }
    }

    private static ExpressionBuildResult BuildLocalReferenceExpression(
        LocalReferencePatchExpression local,
        TypeDescriptor expectedType,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        SemanticId? forHeaderLoopId)
    {
        if (!hirNodes.TryGetValue(local.SourceDefinitionId, out HirNode? source))
        {
            return UnavailableGraphSource(local, "was not found in the current HIR");
        }

        string? actualName = source switch
        {
            HirParameter parameter when blockLocation.Method.Parameters.Any(
                candidate => candidate.Id == parameter.Id) => parameter.Name,
            HirVariableDeclarationStatement variable when
                patchIndex.TryGetStatement(
                    variable.Id,
                    out HirPatchIndex.StatementLocation? sourceLocation) &&
                sourceLocation!.Method.Id == blockLocation.Method.Id &&
                patchIndex.DoesStatementDominateInsertion(
                    variable.Id,
                    blockLocation.Block.Id,
                    insertionIndex) &&
                graphSafetyIndex.DoesDefinitionDominateInsertion(
                    variable.Id,
                    blockLocation,
                    insertionIndex) => variable.Name,
            HirForVariableDeclarator variable when
                forHeaderLoopId is SemanticId loopId &&
                patchIndex.IsForVariableDeclaredBy(variable.Id, loopId) ||
                patchIndex.IsForVariableInScopeAtBlock(
                    variable.Id,
                    blockLocation.Block.Id) &&
                graphSafetyIndex.DoesDefinitionDominateInsertion(
                    variable.Id,
                    blockLocation,
                    insertionIndex) => variable.Name,
            HirForEachVariable variable when
                patchIndex.IsForEachVariableInScopeAtBlock(
                    variable.Id,
                    blockLocation.Block.Id) &&
                graphSafetyIndex.DoesDefinitionDominateInsertion(
                    variable.Id,
                    blockLocation,
                    insertionIndex) => variable.Name,
            _ => null,
        };
        if (actualName is null)
        {
            return UnavailableGraphSource(
                local,
                "is not a parameter or a local that lexically and CFG-dominates the reachable insertion gap");
        }

        if (!string.Equals(actualName, local.ExpectedName, StringComparison.Ordinal) ||
            HasNameConflict(blockLocation.Method, actualName, local.SourceDefinitionId))
        {
            return UnavailableGraphSource(
                local,
                $"is named '{actualName}', not '{local.ExpectedName}', or is shadowed");
        }

        if (!boundNodes.TryGetValue(local.SourceDefinitionId, out BoundNodeInfo? binding) ||
            binding.TypeId != local.ExpectedTypeId)
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Graph value source '{local.SourceDefinitionId}' no longer has expected type " +
                $"'{local.ExpectedTypeId}'.");
        }

        return ExpressionBuildResult.Success(
            SyntaxFactory.IdentifierName(actualName),
            expectedType);
    }

    private static ExpressionBuildResult BuildForEachCollectionExpression(
        PatchExpression expression,
        HirPatchIndex.BlockLocation blockLocation,
        int insertionIndex,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types)
    {
        if (expression is not LocalReferencePatchExpression local ||
            !types.TryGetValue(expression.ExpectedTypeId, out TypeDescriptor? collectionType) ||
            !IsForEachCollectionType(collectionType))
        {
            return ExpressionBuildResult.Failure(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                "A foreach collection must be a local/parameter reference with exact System.String, " +
                "graph-safe one-dimensional array/sync-or-async enumerable, or borrowed " +
                "Span<T>/ReadOnlySpan<T> type.");
        }

        return BuildLocalReferenceExpression(
            local,
            collectionType,
            blockLocation,
            insertionIndex,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            forHeaderLoopId: null);
    }

    private static bool IsForEachCollectionType(TypeDescriptor type) =>
        (type.IsGraphSafe &&
            type.Kind is UnifiedTypeKind.String or UnifiedTypeKind.Array or
                UnifiedTypeKind.Enumerable or UnifiedTypeKind.AsyncEnumerable) ||
        (type.Kind == UnifiedTypeKind.BorrowedSequence && type.ElementTypeId is not null);

    private static bool ForEachCollectionElementMatches(
        TypeDescriptor collectionType,
        TypeDescriptor elementType) => collectionType.Kind switch
        {
            UnifiedTypeKind.String =>
                string.Equals(elementType.MetadataName, "System.Char", StringComparison.Ordinal),
            UnifiedTypeKind.Array when collectionType.MetadataName.EndsWith("[]", StringComparison.Ordinal) =>
                string.Equals(
                    collectionType.MetadataName[..^2],
                    elementType.MetadataName,
                    StringComparison.Ordinal),
            UnifiedTypeKind.Enumerable or UnifiedTypeKind.AsyncEnumerable or
                UnifiedTypeKind.BorrowedSequence =>
                collectionType.ElementTypeId == elementType.Id,
            _ => false,
        };

    private static ExpressionBuildResult UnavailableGraphSource(
        LocalReferencePatchExpression local,
        string reason) => ExpressionBuildResult.Failure(
        SemanticPatchDiagnosticCodes.ValueSourceNotAvailable,
        $"Graph value source '{local.SourceDefinitionId}' {reason}.");

    private static bool IsStableGraphExpressionType(TypeDescriptor type) =>
        type.IsGraphSafe &&
        (type.Kind is UnifiedTypeKind.Boolean or
            UnifiedTypeKind.Integer or
            UnifiedTypeKind.FloatingPoint or
            UnifiedTypeKind.Enum or
            UnifiedTypeKind.String) &&
        !string.Equals(type.MetadataName, "System.Decimal", StringComparison.Ordinal);

    private static bool IsValidGraphUnaryType(
        string operatorText,
        TypeDescriptor operand,
        TypeDescriptor result)
    {
        if (operatorText == "!")
        {
            return IsBoolean(operand) && IsSameType(operand, result);
        }

        if (operatorText == "~")
        {
            return IsSameType(operand, result) &&
                (operand.Kind == UnifiedTypeKind.Enum || IsIntegralOperatorType(operand));
        }

        if (operatorText == "+")
        {
            return IsSameType(operand, result) && IsArithmeticOperatorType(operand);
        }

        return operatorText == "-" &&
            IsSameType(operand, result) &&
            operand.MetadataName is "System.Int32" or "System.Int64" or "System.Single" or "System.Double";
    }

    private static bool IsValidGraphBinaryType(
        string operatorText,
        TypeDescriptor left,
        TypeDescriptor right,
        TypeDescriptor result)
    {
        if (operatorText is "+" or "-" or "*")
        {
            return IsSameType(left, right) && IsSameType(left, result) &&
                IsArithmeticOperatorType(left);
        }

        if (operatorText is "<<" or ">>")
        {
            return IsSameType(left, result) &&
                IsIntegralOperatorType(left) &&
                string.Equals(right.MetadataName, "System.Int32", StringComparison.Ordinal);
        }

        if (operatorText is "<" or ">" or "<=" or ">=")
        {
            return IsSameType(left, right) && IsArithmeticOperatorType(left) && IsBoolean(result);
        }

        if (operatorText is "==" or "!=")
        {
            return IsSameType(left, right) &&
                (IsBoolean(left) || IsArithmeticOperatorType(left) || left.Kind == UnifiedTypeKind.Enum) &&
                IsBoolean(result);
        }

        if (operatorText is "&&" or "||")
        {
            return IsBoolean(left) && IsBoolean(right) && IsBoolean(result);
        }

        if (operatorText == "??")
        {
            return left.Nullability == UnifiedNullability.Nullable &&
                IsSameType(right, result) &&
                IsSameTypeIgnoringNullability(left, result);
        }

        return (operatorText is "&" or "^" or "|") &&
            IsSameType(left, right) &&
            IsSameType(left, result) &&
            (IsBoolean(left) || IsIntegralOperatorType(left) || left.Kind == UnifiedTypeKind.Enum);
    }

    private static bool IsBoolean(TypeDescriptor type) =>
        type.Kind == UnifiedTypeKind.Boolean &&
        string.Equals(type.MetadataName, "System.Boolean", StringComparison.Ordinal);

    private static bool IsArithmeticOperatorType(TypeDescriptor type) =>
        type.MetadataName is
            "System.Int32" or
            "System.UInt32" or
            "System.Int64" or
            "System.UInt64" or
            "System.Single" or
            "System.Double";

    private static bool IsIntegralOperatorType(TypeDescriptor type) =>
        type.MetadataName is
            "System.Int32" or
            "System.UInt32" or
            "System.Int64" or
            "System.UInt64";

    private static bool IsSameType(TypeDescriptor left, TypeDescriptor right) => left.Id == right.Id;

    private static bool IsSameTypeIgnoringNullability(
        TypeDescriptor left,
        TypeDescriptor right) =>
        left.Kind == right.Kind &&
        string.Equals(
            left.MetadataName.TrimEnd('?'),
            right.MetadataName.TrimEnd('?'),
            StringComparison.Ordinal);

    private static ExpressionSyntax ParenthesizeCompositeExpression(ExpressionSyntax expression) =>
        expression is LiteralExpressionSyntax or IdentifierNameSyntax
            ? expression
            : SyntaxFactory.ParenthesizedExpression(expression);

    private static bool TryCreateLocalLiteralStatement(
        LocalLiteralDeclarationPatchStatement local,
        out LocalDeclarationStatementSyntax? statement)
    {
        statement = null;
        if (!SyntaxFacts.IsValidIdentifier(local.Name) ||
            SyntaxFacts.GetKeywordKind(local.Name) != SyntaxKind.None ||
            !TryParseLiteral(local.ValueText, out LiteralExpressionSyntax? literal))
        {
            return false;
        }

        TypeSyntax type = SyntaxFactory.ParseTypeName(
            local.TypeName,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (type.ContainsDiagnostics || type.SpanStart != 0 || type.Span.Length != local.TypeName.Length)
        {
            return false;
        }

        EqualsValueClauseSyntax initializer = SyntaxFactory.EqualsValueClause(
            SyntaxFactory.Token(SyntaxKind.EqualsToken)
                .WithLeadingTrivia(SyntaxFactory.Space)
                .WithTrailingTrivia(SyntaxFactory.Space),
            literal!.WithoutTrivia());
        VariableDeclaratorSyntax variable = SyntaxFactory.VariableDeclarator(
                SyntaxFactory.Identifier(local.Name))
            .WithInitializer(initializer);
        VariableDeclarationSyntax declaration = SyntaxFactory.VariableDeclaration(
            type.WithoutTrivia().WithTrailingTrivia(SyntaxFactory.Space),
            SyntaxFactory.SingletonSeparatedList(variable));
        statement = SyntaxFactory.LocalDeclarationStatement(declaration);
        return true;
    }

    private static bool TryCreateTemporaryStatement(
        string name,
        string typeName,
        ExpressionSyntax initializerExpression,
        out LocalDeclarationStatementSyntax? statement)
    {
        statement = null;
        if (!SyntaxFacts.IsValidIdentifier(name) ||
            SyntaxFacts.GetKeywordKind(name) != SyntaxKind.None)
        {
            return false;
        }

        TypeSyntax type = SyntaxFactory.ParseTypeName(
            typeName,
            options: CSharpToHirLowerer.ParseOptions,
            consumeFullText: true);
        if (type.ContainsDiagnostics || type.SpanStart != 0 || type.Span.Length != typeName.Length)
        {
            return false;
        }

        EqualsValueClauseSyntax initializer = SyntaxFactory.EqualsValueClause(
            SyntaxFactory.Token(SyntaxKind.EqualsToken)
                .WithLeadingTrivia(SyntaxFactory.Space)
                .WithTrailingTrivia(SyntaxFactory.Space),
            initializerExpression.WithoutLeadingTrivia().WithoutTrailingTrivia());
        VariableDeclaratorSyntax variable = SyntaxFactory.VariableDeclarator(
                SyntaxFactory.Identifier(name))
            .WithInitializer(initializer);
        VariableDeclarationSyntax declaration = SyntaxFactory.VariableDeclaration(
            type.WithoutTrivia().WithTrailingTrivia(SyntaxFactory.Space),
            SyntaxFactory.SingletonSeparatedList(variable));
        statement = SyntaxFactory.LocalDeclarationStatement(declaration);
        return true;
    }

}
