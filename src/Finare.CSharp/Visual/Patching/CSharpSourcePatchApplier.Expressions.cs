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
    private static OperationPlan PlanLiteralReplacement(
        ReplaceLiteralPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirLiteralExpression literal)
        {
            return KindMismatch(target, operation.TargetNodeId, "a literal");
        }

        if (!string.Equals(literal.ValueText, operation.ExpectedValueText, StringComparison.Ordinal))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Literal precondition failed: expected '{operation.ExpectedValueText}', " +
                $"but the current value is '{literal.ValueText}'.",
                literal);
        }

        if (!TryFindSyntax(documents, literal, out ParsedDocument? document, out LiteralExpressionSyntax? syntax))
        {
            return MissingSyntax(literal, "literal");
        }

        if (!TryParseLiteral(operation.NewValueText, out LiteralExpressionSyntax? parsed))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidReplacement,
                $"Replacement '{operation.NewValueText}' is not one complete C# literal expression.",
                literal);
        }

        var annotation = new SyntaxAnnotation(IdentityAnnotationKind, literal.Id.Value);
        LiteralExpressionSyntax replacement = parsed!
            .WithTriviaFrom(syntax!)
            .WithAdditionalAnnotations(annotation);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            syntax!,
            replacement,
            [new PendingPin(literal.Id, "literal", annotation)]));
    }

    private static OperationPlan PlanOperatorChange(
        ChangeOperatorPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        return target switch
        {
            HirBinaryExpression binary => PlanBinaryOperatorChange(
                operation,
                binary,
                boundNodes,
                documents),
            HirUnaryExpression unary => PlanUnaryOperatorChange(
                operation,
                unary,
                boundNodes,
                documents),
            _ => KindMismatch(target, operation.TargetNodeId, "a unary or binary expression"),
        };
    }

    private static OperationPlan PlanBinaryOperatorChange(
        ChangeOperatorPatchOperation operation,
        HirBinaryExpression binary,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        OperationPlan? resultTypeFailure = RequireType(
            binary,
            operation.ExpectedResultTypeId,
            "operator result",
            boundNodes);
        if (resultTypeFailure is not null)
        {
            return resultTypeFailure;
        }

        if (!string.Equals(binary.Operator, operation.ExpectedOperator, StringComparison.Ordinal))
        {
            return OperatorPreconditionFailure(operation, binary.Operator, binary);
        }

        if (operation.ExpectedRightOperandTypeId is not SemanticId expectedRightTypeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "A binary operator patch requires an expected right-operand type ID.",
                binary);
        }

        OperationPlan? leftTypeFailure = RequireType(
            binary.Left,
            operation.ExpectedOperandTypeId,
            "left operand",
            boundNodes);
        if (leftTypeFailure is not null)
        {
            return leftTypeFailure;
        }

        OperationPlan? rightTypeFailure = RequireType(
            binary.Right,
            expectedRightTypeId,
            "right operand",
            boundNodes);
        if (rightTypeFailure is not null)
        {
            return rightTypeFailure;
        }

        if (!AreOperatorsCompatible(
                BinaryOperatorFamilies,
                operation.ExpectedOperator,
                operation.NewOperator))
        {
            return InvalidOperatorFamily(operation, "binary", binary);
        }

        if (!TryFindSyntax(documents, binary, out ParsedDocument? document, out BinaryExpressionSyntax? syntax))
        {
            return MissingSyntax(binary, "binary expression");
        }

        if (!TryParseBinaryOperator(operation.NewOperator, out BinaryExpressionSyntax? parsed))
        {
            return InvalidOperatorSyntax(operation, binary);
        }

        var annotation = new SyntaxAnnotation(IdentityAnnotationKind, binary.Id.Value);
        SyntaxToken operatorToken = SyntaxFactory.Token(
            syntax!.OperatorToken.LeadingTrivia,
            parsed!.OperatorToken.Kind(),
            operation.NewOperator,
            operation.NewOperator,
            syntax.OperatorToken.TrailingTrivia);
        BinaryExpressionSyntax replacement = SyntaxFactory.BinaryExpression(
                parsed.Kind(),
                syntax.Left,
                operatorToken,
                syntax.Right)
            .WithAdditionalAnnotations(annotation);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            syntax,
            replacement,
            [new PendingPin(binary.Id, "binary", annotation)]));
    }

    private static OperationPlan PlanUnaryOperatorChange(
        ChangeOperatorPatchOperation operation,
        HirUnaryExpression unary,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        OperationPlan? resultTypeFailure = RequireType(
            unary,
            operation.ExpectedResultTypeId,
            "operator result",
            boundNodes);
        if (resultTypeFailure is not null)
        {
            return resultTypeFailure;
        }

        if (!string.Equals(unary.Operator, operation.ExpectedOperator, StringComparison.Ordinal))
        {
            return OperatorPreconditionFailure(operation, unary.Operator, unary);
        }

        if (operation.ExpectedRightOperandTypeId is not null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "A unary operator patch cannot specify a right-operand type ID.",
                unary);
        }

        OperationPlan? operandTypeFailure = RequireType(
            unary.Operand,
            operation.ExpectedOperandTypeId,
            "operand",
            boundNodes);
        if (operandTypeFailure is not null)
        {
            return operandTypeFailure;
        }

        if (!AreOperatorsCompatible(
                UnaryOperatorFamilies,
                operation.ExpectedOperator,
                operation.NewOperator))
        {
            return InvalidOperatorFamily(operation, "unary", unary);
        }

        if (!TryFindSyntax(documents, unary, out ParsedDocument? document, out PrefixUnaryExpressionSyntax? syntax))
        {
            return MissingSyntax(unary, "unary expression");
        }

        if (!TryParseUnaryOperator(operation.NewOperator, out PrefixUnaryExpressionSyntax? parsed))
        {
            return InvalidOperatorSyntax(operation, unary);
        }

        var annotation = new SyntaxAnnotation(IdentityAnnotationKind, unary.Id.Value);
        SyntaxToken operatorToken = SyntaxFactory.Token(
            syntax!.OperatorToken.LeadingTrivia,
            parsed!.OperatorToken.Kind(),
            operation.NewOperator,
            operation.NewOperator,
            syntax.OperatorToken.TrailingTrivia);
        PrefixUnaryExpressionSyntax replacement = SyntaxFactory.PrefixUnaryExpression(
                parsed.Kind(),
                operatorToken,
                syntax.Operand)
            .WithAdditionalAnnotations(annotation);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            syntax,
            replacement,
            [new PendingPin(unary.Id, "unary", annotation)]));
    }

    private static OperationPlan PlanArgumentReconnection(
        ReconnectArgumentPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirInvocationExpression invocation)
        {
            return KindMismatch(target, operation.TargetNodeId, "an invocation");
        }

        if (operation.ArgumentIndex >= invocation.Arguments.Count ||
            operation.SourceArgumentIndex >= invocation.Arguments.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.ArgumentIndexOutOfRange,
                $"Invocation '{invocation.Id}' has {invocation.Arguments.Count} arguments, but the patch " +
                $"requested indices {operation.ArgumentIndex} and {operation.SourceArgumentIndex}.",
                invocation);
        }

        HirExpression argument = invocation.Arguments[operation.ArgumentIndex];
        HirExpression sourceArgument = invocation.Arguments[operation.SourceArgumentIndex];
        if (argument.Id != operation.ExpectedArgumentNodeId ||
            sourceArgument.Id != operation.ExpectedSourceArgumentNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Invocation argument precondition failed. Current endpoints are '{argument.Id}' and " +
                $"'{sourceArgument.Id}', not '{operation.ExpectedArgumentNodeId}' and " +
                $"'{operation.ExpectedSourceArgumentNodeId}'.",
                invocation);
        }

        if (!boundNodes.TryGetValue(invocation.Id, out BoundNodeInfo? invocationBinding) ||
            invocationBinding.InvokedMethodId is not SemanticId methodId ||
            !methods.TryGetValue(methodId, out MethodDescriptor? method) ||
            method.Parameters.Count != invocation.Arguments.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvocationShapeNotSupported,
                "Argument reconnection currently requires a resolved, non-expanded positional invocation " +
                "whose argument count equals its parameter count.",
                invocation);
        }

        SemanticId argumentParameterType = method.Parameters[operation.ArgumentIndex].TypeId;
        SemanticId sourceParameterType = method.Parameters[operation.SourceArgumentIndex].TypeId;
        if (argumentParameterType != operation.ExpectedArgumentTypeId ||
            sourceParameterType != operation.ExpectedSourceArgumentTypeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Invocation parameter type precondition failed. Current port types are " +
                $"'{argumentParameterType}' and '{sourceParameterType}'.",
                invocation);
        }

        OperationPlan? argumentTypeFailure = RequireType(
            argument,
            operation.ExpectedArgumentTypeId,
            $"argument {operation.ArgumentIndex}",
            boundNodes);
        if (argumentTypeFailure is not null)
        {
            return argumentTypeFailure;
        }

        OperationPlan? sourceTypeFailure = RequireType(
            sourceArgument,
            operation.ExpectedSourceArgumentTypeId,
            $"argument {operation.SourceArgumentIndex}",
            boundNodes);
        if (sourceTypeFailure is not null)
        {
            return sourceTypeFailure;
        }

        if (operation.ExpectedArgumentTypeId != operation.ExpectedSourceArgumentTypeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Cannot exchange invocation ports with types '{operation.ExpectedArgumentTypeId}' and " +
                $"'{operation.ExpectedSourceArgumentTypeId}'. This patch slice permits only exact type matches.",
                invocation);
        }

        if (HasEffects(argument, boundNodes) || HasEffects(sourceArgument, boundNodes))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.EffectOrderViolation,
                "Cannot reconnect effectful arguments because exchanging their positions would change " +
                "C# left-to-right evaluation order.",
                invocation);
        }

        if (!TryFindSyntax(
                documents,
                invocation,
                out ParsedDocument? document,
                out InvocationExpressionSyntax? syntax))
        {
            return MissingSyntax(invocation, "invocation");
        }

        SeparatedSyntaxList<ArgumentSyntax> arguments = syntax!.ArgumentList.Arguments;
        if (arguments.Count != invocation.Arguments.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvocationShapeNotSupported,
                "Roslyn argument syntax no longer matches the analyzed invocation shape.",
                invocation);
        }

        var invocationAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, invocation.Id.Value);
        var argumentAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, argument.Id.Value);
        var sourceAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, sourceArgument.Id.Value);
        ArgumentSyntax[] updatedArguments = arguments.ToArray();
        ExpressionSyntax targetExpression = arguments[operation.ArgumentIndex].Expression;
        ExpressionSyntax sourceExpression = arguments[operation.SourceArgumentIndex].Expression;
        updatedArguments[operation.ArgumentIndex] = arguments[operation.ArgumentIndex].WithExpression(
            sourceExpression
                .WithTriviaFrom(targetExpression)
                .WithAdditionalAnnotations(sourceAnnotation));
        updatedArguments[operation.SourceArgumentIndex] = arguments[operation.SourceArgumentIndex].WithExpression(
            targetExpression
                .WithTriviaFrom(sourceExpression)
                .WithAdditionalAnnotations(argumentAnnotation));
        SeparatedSyntaxList<ArgumentSyntax> updatedList = SyntaxFactory.SeparatedList(
            updatedArguments,
            arguments.GetSeparators());
        InvocationExpressionSyntax replacement = syntax
            .WithArgumentList(syntax.ArgumentList.WithArguments(updatedList))
            .WithAdditionalAnnotations(invocationAnnotation);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            syntax,
            replacement,
            [
                new PendingPin(invocation.Id, "invocation", invocationAnnotation),
                new PendingPin(argument.Id, GetIdentityKind(argument), argumentAnnotation),
                new PendingPin(sourceArgument.Id, GetIdentityKind(sourceArgument), sourceAnnotation),
            ]));
    }

    private static OperationPlan PlanDataEdgeReconnection(
        ReconnectDataEdgePatchOperation operation,
        GraphDocument graph,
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

        GraphFunction? function = graph.Functions.SingleOrDefault(candidate =>
            candidate.Nodes.Any(node => node.Id == operation.TargetNodeId));
        GraphNode? targetGraphNode = function?.Nodes.SingleOrDefault(
            node => node.Id == operation.TargetNodeId);
        GraphNode? sourceGraphNode = function?.Nodes.SingleOrDefault(
            node => node.Id == operation.NewSourceNodeId);
        GraphEdge? expectedEdge = function?.Edges.SingleOrDefault(
            edge => edge.Id == operation.ExpectedEdgeId);
        GraphPort? targetPort = targetGraphNode?.Ports.SingleOrDefault(port =>
            port.Direction == GraphPortDirection.Input && port.Kind == GraphPortKind.Data &&
            string.Equals(port.Name, operation.TargetPort, StringComparison.Ordinal));
        GraphPort? sourcePort = sourceGraphNode?.Ports.SingleOrDefault(port =>
            port.Direction == GraphPortDirection.Output && port.Kind == GraphPortKind.Data &&
            string.Equals(port.Name, operation.NewSourcePort, StringComparison.Ordinal));
        if (function is null || targetGraphNode is null || sourceGraphNode is null ||
            targetPort is null || sourcePort is null || expectedEdge is null ||
            expectedEdge.Kind != GraphEdgeKind.Data ||
            expectedEdge.FromNode != operation.ExpectedSourceNodeId ||
            !string.Equals(
                expectedEdge.FromPort,
                operation.ExpectedSourcePort,
                StringComparison.Ordinal) ||
            expectedEdge.ToNode != operation.TargetNodeId ||
            !string.Equals(expectedEdge.ToPort, operation.TargetPort, StringComparison.Ordinal))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Data-edge precondition '{operation.ExpectedEdgeId}' no longer matches " +
                $"'{operation.ExpectedSourceNodeId}.{operation.ExpectedSourcePort} -> " +
                $"{operation.TargetNodeId}.{operation.TargetPort}'.",
                target);
        }

        if (!hirNodes.TryGetValue(operation.NewSourceNodeId, out HirNode? sourceNode) ||
            sourceNode is not HirExpression sourceExpression)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidDataEdgeReconnection,
                "Data-edge reconnection requires HIR-backed target and expression source nodes.",
                target);
        }

        if (sourceExpression.DescendantsAndSelf().Any(node => node.Id == target.Id))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidDataEdgeReconnection,
                "A data edge cannot reconnect an expression into itself or one of its descendants.",
                target);
        }

        if (!boundNodes.TryGetValue(sourceExpression.Id, out BoundNodeInfo? sourceBinding) ||
            sourceBinding.TypeId != operation.ExpectedTypeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Graph source '{sourceExpression.Id}' no longer has expected type " +
                $"'{operation.ExpectedTypeId}'.",
                sourceExpression);
        }

        if (!IsStablePureExpression(
                sourceExpression,
                useDefinitionIndex,
                boundNodes,
                methods,
                types))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.EffectOrderViolation,
                "The selected source is not a stable pure expression and cannot be copied " +
                "without changing evaluation count or effect order.",
                sourceExpression);
        }

        if (!TryProjectRewireExpression(
                sourceExpression,
                hirNodes,
                boundNodes,
                out PatchExpression? newInput,
                out string? projectionFailure))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                projectionFailure ?? "The selected graph source cannot be authored as C#.",
                sourceExpression);
        }

        SemanticPatchOperation? replacement = target switch
        {
            HirExpression expression when TryGetExpressionInput(
                expression,
                operation.TargetPort,
                out HirExpression? currentInput,
                out _) && boundNodes.TryGetValue(expression.Id, out BoundNodeInfo? targetBinding) &&
                targetBinding.TypeId is SemanticId targetTypeId =>
                new ReplaceExpressionInputPatchOperation(
                    expression.Id,
                    operation.TargetPort,
                    currentInput!.Id,
                    operation.ExpectedTypeId,
                    targetTypeId,
                    newInput!),
            HirVariableDeclarationStatement { Initializer: not null } variable
                when operation.TargetPort == "value" => new ReplaceLocalInitializerPatchOperation(
                    variable.Id,
                    variable.Name,
                    variable.Initializer.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirAssignmentExpression assignment
                when operation.TargetPort == "assignedValue" &&
                assignment.Target is HirIdentifierExpression identifier &&
                boundNodes.TryGetValue(identifier.Id, out BoundNodeInfo? identifierBinding) &&
                identifierBinding.ReferencedSymbolId is SemanticId definitionId =>
                new ReplaceAssignmentValuePatchOperation(
                    assignment.Id,
                    assignment.Operator,
                    identifier.Id,
                    definitionId,
                    identifier.Name,
                    assignment.Value.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirIfStatement branch when operation.TargetPort == "condition" =>
                new ReplaceIfConditionPatchOperation(
                    branch.Id,
                    branch.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirWhileStatement loop when operation.TargetPort == "condition" =>
                new ReplaceWhileConditionPatchOperation(
                    loop.Id,
                    loop.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirDoWhileStatement loop when operation.TargetPort == "condition" =>
                new ReplaceDoWhileConditionPatchOperation(
                    loop.Id,
                    loop.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirForStatement { Condition: not null } loop when operation.TargetPort == "condition" =>
                new ReplaceForConditionPatchOperation(
                    loop.Id,
                    loop.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirForEachStatement loop when operation.TargetPort == "collection" =>
                new ReplaceForEachCollectionPatchOperation(
                    loop.Id,
                    loop.Collection.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            HirReturnStatement { Expression: not null } valueReturn
                when operation.TargetPort == "value" => new ReplaceReturnValuePatchOperation(
                    valueReturn.Id,
                    valueReturn.Expression.Id,
                    operation.ExpectedTypeId,
                    newInput!),
            _ => null,
        };
        if (replacement is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidExpressionInputPort,
                $"Graph target '{operation.TargetNodeId}' does not expose reconnectable data " +
                $"input '{operation.TargetPort}'.",
                target);
        }

        return replacement switch
        {
            ReplaceExpressionInputPatchOperation input => PlanExpressionInputReplacement(
                input,
                hirNodes,
                patchIndex,
                useDefinitionIndex,
                boundNodes,
                methods,
                types,
                graphSafetyIndex,
                documents),
            ReplaceAssignmentValuePatchOperation assignment => PlanAssignmentValueReplacement(
                assignment,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceIfConditionPatchOperation branch => PlanIfConditionReplacement(
                branch,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceWhileConditionPatchOperation loop => PlanWhileConditionReplacement(
                loop,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceDoWhileConditionPatchOperation loop => PlanDoWhileConditionReplacement(
                loop,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceForConditionPatchOperation loop => PlanForConditionReplacement(
                loop,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceForEachCollectionPatchOperation loop => PlanForEachCollectionReplacement(
                loop,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceLocalInitializerPatchOperation local => PlanLocalInitializerReplacement(
                local,
                hirNodes,
                patchIndex,
                boundNodes,
                types,
                graphSafetyIndex,
                documents),
            ReplaceReturnValuePatchOperation valueReturn => PlanReturnValueReplacement(
                valueReturn,
                hirNodes,
                patchIndex,
                boundNodes,
                methods,
                types,
                graphSafetyIndex,
                documents),
            _ => throw new InvalidOperationException(
                $"Data-edge replacement '{replacement.GetType().Name}' was not handled."),
        };
    }

    private static OperationPlan PlanDataEdgeDisconnection(
        DisconnectDataEdgePatchOperation operation,
        GraphDocument graph,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents) => PlanDataInputReplacement(
            new DataInputEdit(
                operation.TargetNodeId,
                operation.TargetPort,
                operation.ExpectedEdgeId,
                operation.ExpectedSourceNodeId,
                operation.ExpectedSourcePort,
                operation.ExpectedTypeId,
                null),
            graph,
            hirNodes,
            patchIndex,
            useDefinitionIndex,
            boundNodes,
            methods,
            types,
            graphSafetyIndex,
            documents);

    private static OperationPlan PlanDataInputValue(
        SetDataInputValuePatchOperation operation,
        GraphDocument graph,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        HirUseDefinitionIndex useDefinitionIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, MethodDescriptor> methods,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents) => PlanDataInputReplacement(
            new DataInputEdit(
                operation.TargetNodeId,
                operation.TargetPort,
                operation.ExpectedEdgeId,
                operation.ExpectedSourceNodeId,
                operation.ExpectedSourcePort,
                operation.ExpectedTypeId,
                operation.NewValue),
            graph,
            hirNodes,
            patchIndex,
            useDefinitionIndex,
            boundNodes,
            methods,
            types,
            graphSafetyIndex,
            documents);

    private readonly record struct DataInputEdit(
        SemanticId TargetNodeId,
        string TargetPort,
        SemanticId ExpectedEdgeId,
        SemanticId ExpectedSourceNodeId,
        string ExpectedSourcePort,
        SemanticId ExpectedTypeId,
        PatchExpression? NewValue);

    private static OperationPlan PlanDataInputReplacement(
        DataInputEdit operation,
        GraphDocument graph,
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

        GraphFunction? function = graph.Functions.SingleOrDefault(candidate =>
            candidate.Nodes.Any(node => node.Id == operation.TargetNodeId));
        GraphNode? targetGraphNode = function?.Nodes.SingleOrDefault(
            node => node.Id == operation.TargetNodeId);
        GraphEdge? expectedEdge = function?.Edges.SingleOrDefault(
            edge => edge.Id == operation.ExpectedEdgeId);
        GraphPort? targetPort = targetGraphNode?.Ports.SingleOrDefault(port =>
            port.Direction == GraphPortDirection.Input && port.Kind == GraphPortKind.Data &&
            string.Equals(port.Name, operation.TargetPort, StringComparison.Ordinal));
        if (function is null || targetGraphNode is null || targetPort is null ||
            expectedEdge is null || expectedEdge.Kind != GraphEdgeKind.Data ||
            expectedEdge.FromNode != operation.ExpectedSourceNodeId ||
            !string.Equals(
                expectedEdge.FromPort,
                operation.ExpectedSourcePort,
                StringComparison.Ordinal) ||
            expectedEdge.ToNode != operation.TargetNodeId ||
            !string.Equals(expectedEdge.ToPort, operation.TargetPort, StringComparison.Ordinal))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Data-edge precondition '{operation.ExpectedEdgeId}' no longer matches " +
                $"'{operation.ExpectedSourceNodeId}.{operation.ExpectedSourcePort} -> " +
                $"{operation.TargetNodeId}.{operation.TargetPort}'.",
                target);
        }

        if (!types.TryGetValue(operation.ExpectedTypeId, out TypeDescriptor? expectedType) ||
            !expectedType.IsGraphSafe)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Data-edge input no longer has graph-safe type '{operation.ExpectedTypeId}'.",
                target);
        }

        PatchExpression newInput = operation.NewValue ??
            new DefaultPatchExpression(expectedType.DisplayName, expectedType.Id);
        if (newInput.ExpectedTypeId != expectedType.Id)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Data-input replacement type '{newInput.ExpectedTypeId}' no longer matches " +
                $"'{expectedType.Id}'.",
                target);
        }
        SemanticPatchOperation? replacement = target switch
        {
            HirExpression expression when TryGetExpressionInput(
                expression,
                operation.TargetPort,
                out HirExpression? currentInput,
                out _) && boundNodes.TryGetValue(expression.Id, out BoundNodeInfo? targetBinding) &&
                targetBinding.TypeId is SemanticId targetTypeId =>
                new ReplaceExpressionInputPatchOperation(
                    expression.Id,
                    operation.TargetPort,
                    currentInput!.Id,
                    operation.ExpectedTypeId,
                    targetTypeId,
                    newInput),
            HirVariableDeclarationStatement { Initializer: not null } variable
                when operation.TargetPort == "value" => new ReplaceLocalInitializerPatchOperation(
                    variable.Id,
                    variable.Name,
                    variable.Initializer.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirAssignmentExpression assignment
                when operation.TargetPort == "assignedValue" &&
                assignment.Target is HirIdentifierExpression identifier &&
                boundNodes.TryGetValue(identifier.Id, out BoundNodeInfo? identifierBinding) &&
                identifierBinding.ReferencedSymbolId is SemanticId definitionId =>
                new ReplaceAssignmentValuePatchOperation(
                    assignment.Id,
                    assignment.Operator,
                    identifier.Id,
                    definitionId,
                    identifier.Name,
                    assignment.Value.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirIfStatement branch when operation.TargetPort == "condition" =>
                new ReplaceIfConditionPatchOperation(
                    branch.Id,
                    branch.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirWhileStatement loop when operation.TargetPort == "condition" =>
                new ReplaceWhileConditionPatchOperation(
                    loop.Id,
                    loop.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirDoWhileStatement loop when operation.TargetPort == "condition" =>
                new ReplaceDoWhileConditionPatchOperation(
                    loop.Id,
                    loop.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirForStatement { Condition: not null } loop when operation.TargetPort == "condition" =>
                new ReplaceForConditionPatchOperation(
                    loop.Id,
                    loop.Condition.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirForEachStatement loop when operation.TargetPort == "collection" =>
                new ReplaceForEachCollectionPatchOperation(
                    loop.Id,
                    loop.Collection.Id,
                    operation.ExpectedTypeId,
                    newInput),
            HirReturnStatement { Expression: not null } valueReturn
                when operation.TargetPort == "value" => new ReplaceReturnValuePatchOperation(
                    valueReturn.Id,
                    valueReturn.Expression.Id,
                    operation.ExpectedTypeId,
                    newInput),
            _ => null,
        };
        if (replacement is null)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidExpressionInputPort,
                $"Graph target '{operation.TargetNodeId}' does not expose disconnectable data " +
                $"input '{operation.TargetPort}'.",
                target);
        }

        return replacement switch
        {
            ReplaceExpressionInputPatchOperation input => PlanExpressionInputReplacement(
                input, hirNodes, patchIndex, useDefinitionIndex, boundNodes, methods, types,
                graphSafetyIndex, documents),
            ReplaceAssignmentValuePatchOperation assignment => PlanAssignmentValueReplacement(
                assignment, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceIfConditionPatchOperation branch => PlanIfConditionReplacement(
                branch, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceWhileConditionPatchOperation loop => PlanWhileConditionReplacement(
                loop, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceDoWhileConditionPatchOperation loop => PlanDoWhileConditionReplacement(
                loop, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceForConditionPatchOperation loop => PlanForConditionReplacement(
                loop, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceForEachCollectionPatchOperation loop => PlanForEachCollectionReplacement(
                loop, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceLocalInitializerPatchOperation local => PlanLocalInitializerReplacement(
                local, hirNodes, patchIndex, boundNodes, types, graphSafetyIndex, documents),
            ReplaceReturnValuePatchOperation valueReturn => PlanReturnValueReplacement(
                valueReturn, hirNodes, patchIndex, boundNodes, methods, types, graphSafetyIndex,
                documents),
            _ => throw new InvalidOperationException(
                $"Data-edge disconnection replacement '{replacement.GetType().Name}' was not handled."),
        };
    }

    private static bool TryProjectRewireExpression(
        HirExpression source,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        out PatchExpression? expression,
        out string? failure)
    {
        expression = null;
        failure = null;
        if (!boundNodes.TryGetValue(source.Id, out BoundNodeInfo? binding) ||
            binding.TypeId is not SemanticId typeId)
        {
            failure = $"Graph source '{source.Id}' has no bound semantic type.";
            return false;
        }

        switch (source)
        {
            case HirLiteralExpression literal:
                expression = new LiteralPatchExpression(literal.ValueText, typeId);
                return true;
            case HirIdentifierExpression identifier
                when binding.ReferencedSymbolId is SemanticId definitionId &&
                hirNodes.TryGetValue(definitionId, out HirNode? definition) &&
                definition is HirParameter or HirVariableDeclarationStatement or
                    HirForVariableDeclarator or HirForEachVariable:
                expression = new LocalReferencePatchExpression(
                    definitionId,
                    identifier.Name,
                    typeId);
                return true;
            case HirUnaryExpression { IsPostfix: false } unary
                when TryProjectRewireExpression(
                    unary.Operand,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? operand,
                    out failure):
                expression = new UnaryPatchExpression(unary.Operator, operand!, typeId);
                return true;
            case HirBinaryExpression binary
                when TryProjectRewireExpression(
                    binary.Left,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? left,
                    out failure) && TryProjectRewireExpression(
                    binary.Right,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? right,
                    out failure):
                expression = new BinaryPatchExpression(binary.Operator, left!, right!, typeId);
                return true;
            case HirCastExpression cast
                when TryProjectRewireExpression(
                    cast.Operand,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? castOperand,
                    out failure):
                expression = new CastPatchExpression(cast.TypeName, castOperand!, typeId);
                return true;
            case HirConditionalExpression conditional
                when TryProjectRewireExpression(
                    conditional.Condition,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? condition,
                    out failure) && TryProjectRewireExpression(
                    conditional.WhenTrue,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? whenTrue,
                    out failure) && TryProjectRewireExpression(
                    conditional.WhenFalse,
                    hirNodes,
                    boundNodes,
                    out PatchExpression? whenFalse,
                    out failure):
                expression = new ConditionalPatchExpression(
                    condition!,
                    whenTrue!,
                    whenFalse!,
                    typeId);
                return true;
            default:
                failure ??= $"Graph source '{source.Id}' of kind " +
                    $"'{source.GetType().Name}' is not a supported pure reconnect expression.";
                return false;
        }
    }

    private static OperationPlan PlanExpressionInputReplacement(
        ReplaceExpressionInputPatchOperation operation,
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

        if (target is not HirExpression targetExpression ||
            !patchIndex.TryGetExpression(
                targetExpression.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation) ||
            !patchIndex.TryGetStatement(
                expressionLocation!.ContainingStatement.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "an indexed expression with an editable Graph input port");
        }

        if (!TryGetExpressionInput(
                targetExpression,
                operation.InputPort,
                out HirExpression? currentInput,
                out int? invocationArgumentIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidExpressionInputPort,
                $"Expression '{targetExpression.Id}' of kind " +
                $"'{targetExpression.GetType().Name}' does not expose supported Graph input " +
                $"port '{operation.InputPort}'.",
                targetExpression);
        }

        if (currentInput!.Id != operation.ExpectedInputNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Expression input precondition failed for '{targetExpression.Id}." +
                $"{operation.InputPort}': current endpoint is '{currentInput.Id}', not " +
                $"'{operation.ExpectedInputNodeId}'.",
                targetExpression);
        }

        OperationPlan? targetTypeFailure = RequireType(
            targetExpression,
            operation.ExpectedTargetTypeId,
            "expression-input target",
            boundNodes);
        OperationPlan? inputTypeFailure = RequireType(
            currentInput,
            operation.ExpectedInputTypeId,
            $"expression input '{operation.InputPort}'",
            boundNodes);
        if (targetTypeFailure is not null || inputTypeFailure is not null)
        {
            return targetTypeFailure ?? inputTypeFailure!;
        }

        if (targetExpression is HirInvocationExpression invocation)
        {
            if (invocationArgumentIndex is not int argumentIndex ||
                !boundNodes.TryGetValue(invocation.Id, out BoundNodeInfo? invocationBinding) ||
                invocationBinding.InvokedMethodId is not SemanticId methodId ||
                !methods.TryGetValue(methodId, out MethodDescriptor? method) ||
                method.Parameters.Count != invocation.Arguments.Count)
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.InvocationShapeNotSupported,
                    "Invocation input editing requires a resolved, non-expanded positional " +
                    "invocation whose argument count equals its parameter count.",
                    invocation);
            }

            if (method.Parameters[argumentIndex].TypeId != operation.ExpectedInputTypeId)
            {
                return DiagnosticPlan(
                    SemanticPatchDiagnosticCodes.PreconditionFailed,
                    $"Invocation port '{operation.InputPort}' currently declares parameter type " +
                    $"'{method.Parameters[argumentIndex].TypeId}', not " +
                    $"'{operation.ExpectedInputTypeId}'.",
                    invocation);
            }
        }

        if (!graphSafetyIndex.IsInsertionReachable(blockLocation!, statementLocation.Index))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "An expression input can be edited only when its containing statement is " +
                "CFG-reachable.",
                expressionLocation.ContainingStatement);
        }

        if (!IsStablePureExpression(
                currentInput,
                useDefinitionIndex,
                boundNodes,
                methods,
                types))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.EffectOrderViolation,
                $"Expression input '{targetExpression.Id}.{operation.InputPort}' is not a stable, " +
                "effect-free subtree. This bounded replacement cannot remove or reorder state " +
                "reads, mutation, throws, short-circuit evaluation, or unknown effects.",
                currentInput);
        }

        ExpressionBuildResult newInput = BuildPatchExpression(
            operation.NewInput,
            blockLocation!,
            statementLocation.Index,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (newInput.Syntax is null || newInput.Type?.Id != operation.ExpectedInputTypeId)
        {
            return DiagnosticPlan(
                newInput.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                newInput.DiagnosticMessage ??
                $"The replacement for input port '{operation.InputPort}' is invalid.",
                targetExpression);
        }

        if (!TryFindSyntax(
                documents,
                expressionLocation.ContainingStatement,
                out ParsedDocument? document,
                out StatementSyntax? statementSyntax))
        {
            return MissingSyntax(
                expressionLocation.ContainingStatement,
                "expression-input containing statement");
        }

        HashSet<SemanticId> removedIds = currentInput
            .DescendantsAndSelf()
            .Select(static node => node.Id)
            .ToHashSet();
        if (!TryAnnotateExpressions(
                document!,
                statementSyntax!,
                expressionLocation.ContainingStatement,
                removedIds,
                out StatementSyntax? annotatedStatement,
                out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? expressionAnnotations,
                out IReadOnlyList<PendingPin>? expressionPins) ||
            !expressionAnnotations!.TryGetValue(
                currentInput.Id,
                out SyntaxAnnotation? inputAnnotation))
        {
            return MissingSyntax(currentInput, $"expression input '{operation.InputPort}'");
        }

        ExpressionSyntax annotatedInput = annotatedStatement!
            .GetAnnotatedNodes(inputAnnotation)
            .OfType<ExpressionSyntax>()
            .Single();
        if (annotatedInput.DescendantTrivia(descendIntoTrivia: true).Any(IsMeaningfulTrivia))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidReplacement,
                $"Expression input '{targetExpression.Id}.{operation.InputPort}' contains comments " +
                "or directives that cannot be discarded safely.",
                currentInput);
        }

        ExpressionSyntax formattedInput = FormatReplacementExpression(
            ParenthesizeCompositeExpression(newInput.Syntax),
            annotatedInput);
        StatementSyntax updatedStatement = annotatedStatement.ReplaceNode(
            annotatedInput,
            formattedInput);
        var statementAnnotation = new SyntaxAnnotation(
            IdentityAnnotationKind,
            expressionLocation.ContainingStatement.Id.Value);
        updatedStatement = updatedStatement.WithAdditionalAnnotations(statementAnnotation);
        var pins = new List<PendingPin>(expressionPins!)
        {
            new(
                expressionLocation.ContainingStatement.Id,
                GetIdentityKind(expressionLocation.ContainingStatement),
                statementAnnotation),
        };
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            statementSyntax!,
            updatedStatement,
            pins));
    }

    private static bool TryGetExpressionInput(
        HirExpression target,
        string inputPort,
        out HirExpression? input,
        out int? invocationArgumentIndex)
    {
        invocationArgumentIndex = null;
        input = (target, inputPort) switch
        {
            (HirBinaryExpression binary, "left") => binary.Left,
            (HirBinaryExpression binary, "right") => binary.Right,
            (HirUnaryExpression unary, "operand")
                when GraphExpressionUnaryOperators.Contains(unary.Operator) => unary.Operand,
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

        invocationArgumentIndex = argumentIndex;
        input = invocation.Arguments[argumentIndex];
        return true;
    }

}
