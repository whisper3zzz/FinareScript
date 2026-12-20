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
    private static OperationPlan PlanStatementInsertion(
        InsertStatementPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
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

        if (target is not HirBlockStatement block ||
            !patchIndex.TryGetBlock(block.Id, out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "a block statement");
        }

        if (!TryGetInsertionIndex(
                block,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId,
                out int insertionIndex))
        {
            return SiblingFailure(
                block,
                operation.ExpectedPreviousSiblingId,
                operation.ExpectedNextSiblingId);
        }

        if (block.Statements.Take(insertionIndex).Any(static statement =>
                statement is HirReturnStatement or HirBreakStatement or HirContinueStatement))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "A statement cannot be inserted after terminal control flow because it would be unreachable.",
                block);
        }

        if (operation.NewStatement is ReturnPatchStatement or BreakPatchStatement or ContinuePatchStatement &&
            insertionIndex != block.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "A terminal control-transfer statement can be inserted only at the end of an explicit block.",
                block);
        }

        if (operation.NewStatement is LocalAssignmentPatchStatement &&
            !graphSafetyIndex.IsInsertionReachable(blockLocation!, insertionIndex))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A local assignment requires a CFG-reachable insertion gap.",
                block);
        }

        StatementBuildResult statementResult = operation.NewStatement switch
        {
            LocalLiteralDeclarationPatchStatement local => BuildLocalLiteralStatement(
                local,
                blockLocation!.Method,
                types),
            LocalDeclarationPatchStatement local => BuildLocalStatement(
                local,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            LocalAssignmentPatchStatement assignment => BuildLocalAssignmentStatement(
                assignment,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            IfPatchStatement ifStatement => BuildIfStatement(
                ifStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            WhilePatchStatement whileStatement => BuildWhileStatement(
                whileStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            DoWhilePatchStatement doWhileStatement => BuildDoWhileStatement(
                doWhileStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            ForPatchStatement forStatement => BuildForStatement(
                forStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            ForEachPatchStatement forEachStatement => BuildForEachStatement(
                forEachStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            SwitchPatchStatement switchStatement => BuildSwitchStatement(
                switchStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types),
            BreakPatchStatement => BuildControlTransferStatement(
                isContinue: false,
                blockLocation!,
                insertionIndex,
                patchIndex,
                graphSafetyIndex),
            ContinuePatchStatement => BuildControlTransferStatement(
                isContinue: true,
                blockLocation!,
                insertionIndex,
                patchIndex,
                graphSafetyIndex),
            ReturnPatchStatement returnStatement => BuildReturnStatement(
                returnStatement,
                blockLocation!,
                insertionIndex,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                methods,
                types),
            _ => StatementBuildResult.Failure(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                $"Inserted statement payload '{operation.NewStatement.GetType().Name}' is not supported."),
        };
        if (statementResult.Syntax is null)
        {
            return DiagnosticPlan(
                statementResult.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidStatement,
                statementResult.DiagnosticMessage ?? "The inserted statement payload is invalid.",
                block);
        }

        if (!TryFindEditableStatementContainer(
                documents,
                block,
                out ParsedDocument? document,
                out EditableStatementContainer? container) ||
            container!.Statements.Count != block.Statements.Count)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidStatement,
                "Statement insertion requires an explicit C# block or switch-section body whose " +
                "statement list matches the analyzed HIR block.",
                block);
        }

        (List<StatementSyntax> annotatedStatements, List<PendingPin> pins) =
            AnnotateStatementTrees(document!, container.Statements, block.Statements);
        InsertionFormatting formatting = GetInsertionFormatting(
            document!,
            container,
            insertionIndex);
        StatementSyntax newStatement = FormatInsertedStatement(statementResult.Syntax, formatting);
        annotatedStatements.Insert(insertionIndex, newStatement);
        var blockAnnotation = new SyntaxAnnotation(IdentityAnnotationKind, block.Id.Value);
        SyntaxNode replacement = container.WithStatements(
                SyntaxFactory.List(annotatedStatements))
            .WithAdditionalAnnotations(blockAnnotation);
        pins.Add(new PendingPin(block.Id, "block", blockAnnotation));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            container.Syntax,
            replacement,
            pins));
    }

    private static OperationPlan PlanAssignmentValueReplacement(
        ReplaceAssignmentValuePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirAssignmentExpression assignment ||
            !patchIndex.TryGetExpression(
                assignment.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation) ||
            expressionLocation!.ParentExpression is not null ||
            expressionLocation.ContainingStatement is not HirExpressionStatement expressionStatement ||
            expressionStatement.Expression.Id != assignment.Id ||
            !patchIndex.TryGetStatement(
                expressionStatement.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "a root simple-assignment expression statement");
        }

        if (!string.Equals(assignment.Operator, operation.ExpectedOperator, StringComparison.Ordinal) ||
            !string.Equals(assignment.Operator, "=", StringComparison.Ordinal) ||
            assignment.Target.Id != operation.ExpectedTargetNodeId ||
            assignment.Value.Id != operation.ExpectedValueNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Assignment shape precondition failed for '{assignment.Id}'. Current operator/target/value " +
                $"are '{assignment.Operator}', '{assignment.Target.Id}', and '{assignment.Value.Id}'.",
                assignment);
        }

        if (assignment.Target is not HirIdentifierExpression targetIdentifier ||
            !boundNodes.TryGetValue(targetIdentifier.Id, out BoundNodeInfo? targetBinding) ||
            targetBinding.ReferencedSymbolId != operation.ExpectedTargetDefinitionId ||
            !hirNodes.TryGetValue(
                operation.ExpectedTargetDefinitionId,
                out HirNode? targetDefinition) ||
            targetDefinition is not HirVariableDeclarationStatement variable ||
            !string.Equals(variable.Name, operation.ExpectedTargetName, StringComparison.Ordinal) ||
            !string.Equals(targetIdentifier.Name, operation.ExpectedTargetName, StringComparison.Ordinal))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "Assignment target no longer resolves to the expected named local definition.",
                assignment);
        }

        OperationPlan? assignmentTypeFailure = RequireType(
            assignment,
            operation.ExpectedTypeId,
            "assignment",
            boundNodes);
        OperationPlan? targetTypeFailure = RequireType(
            assignment.Target,
            operation.ExpectedTypeId,
            "assignment target",
            boundNodes);
        OperationPlan? valueTypeFailure = RequireType(
            assignment.Value,
            operation.ExpectedTypeId,
            "assignment value",
            boundNodes);
        OperationPlan? definitionTypeFailure = RequireType(
            variable,
            operation.ExpectedTypeId,
            "assignment target definition",
            boundNodes);
        if (assignmentTypeFailure is not null || targetTypeFailure is not null ||
            valueTypeFailure is not null || definitionTypeFailure is not null)
        {
            return assignmentTypeFailure ?? targetTypeFailure ??
                valueTypeFailure ?? definitionTypeFailure!;
        }

        if (!graphSafetyIndex.IsInsertionReachable(blockLocation!, statementLocation.Index))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "An assignment value can be edited only when its statement is CFG-reachable.",
                assignment);
        }

        ExpressionBuildResult newValue = BuildPatchExpression(
            operation.NewValue,
            blockLocation!,
            statementLocation.Index,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types);
        if (newValue.Syntax is null || newValue.Type?.Id != operation.ExpectedTypeId)
        {
            return DiagnosticPlan(
                newValue.DiagnosticCode ?? SemanticPatchDiagnosticCodes.TypeMismatch,
                newValue.DiagnosticMessage ?? "The replacement assignment value is invalid.",
                assignment);
        }

        if (!TryFindSyntax(
                documents,
                expressionStatement,
                out ParsedDocument? document,
                out ExpressionStatementSyntax? statementSyntax) ||
            statementSyntax!.Expression is not AssignmentExpressionSyntax)
        {
            return MissingSyntax(expressionStatement, "assignment expression statement");
        }

        HashSet<SemanticId> removedIds = assignment.Value
            .DescendantsAndSelf()
            .Select(static node => node.Id)
            .ToHashSet();
        if (!TryAnnotateExpressions(
                document!,
                statementSyntax,
                expressionStatement,
                removedIds,
                out StatementSyntax? annotatedStatement,
                out IReadOnlyDictionary<SemanticId, SyntaxAnnotation>? expressionAnnotations,
                out IReadOnlyList<PendingPin>? expressionPins) ||
            !expressionAnnotations!.TryGetValue(
                assignment.Id,
                out SyntaxAnnotation? assignmentAnnotation))
        {
            return MissingSyntax(assignment, "assignment expression");
        }

        AssignmentExpressionSyntax annotatedAssignment = annotatedStatement!
            .GetAnnotatedNodes(assignmentAnnotation)
            .OfType<AssignmentExpressionSyntax>()
            .Single();
        if (annotatedAssignment.Right
            .DescendantTrivia(descendIntoTrivia: true)
            .Any(IsMeaningfulTrivia))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidReplacement,
                "The existing assignment value contains comments or directives that cannot be " +
                "discarded safely.",
                assignment.Value);
        }

        ExpressionSyntax formattedValue = FormatReplacementExpression(
            newValue.Syntax,
            annotatedAssignment.Right);
        AssignmentExpressionSyntax updatedAssignment = annotatedAssignment.WithRight(formattedValue);
        StatementSyntax updatedStatement = annotatedStatement.ReplaceNode(
            annotatedAssignment,
            updatedAssignment);
        var statementAnnotation = new SyntaxAnnotation(
            IdentityAnnotationKind,
            expressionStatement.Id.Value);
        updatedStatement = updatedStatement.WithAdditionalAnnotations(statementAnnotation);
        var pins = new List<PendingPin>(expressionPins!)
        {
            new(expressionStatement.Id, GetIdentityKind(expressionStatement), statementAnnotation),
        };
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            statementSyntax,
            updatedStatement,
            pins));
    }

    private static OperationPlan PlanForConditionReplacement(
        ReplaceForConditionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirForStatement { Condition: not null } loop ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "a for statement with a condition");
        }

        if (loop.Condition.Id != operation.ExpectedConditionNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"For condition precondition failed: current endpoint is '{loop.Condition.Id}', " +
                $"not '{operation.ExpectedConditionNodeId}'.",
                loop);
        }

        return PlanStatementExpressionReplacement(
            "for condition",
            loop,
            loop.Condition,
            operation.ExpectedConditionTypeId,
            operation.NewCondition,
            requireBoolean: true,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents,
            loop.Id);
    }

    private static OperationPlan PlanForDeclarationInitializerReplacement(
        ReplaceForDeclarationInitializerPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirForVariableDeclarator { Initializer: not null } variable ||
            !patchIndex.TryGetDeclaringFor(variable.Id, out HirForStatement? loop) ||
            loop!.Id != operation.ExpectedForStatementId ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "an initialized variable declared by the expected for statement");
        }

        if (!string.Equals(variable.Name, operation.ExpectedName, StringComparison.Ordinal) ||
            variable.Initializer.Id != operation.ExpectedInitializerNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "For declaration initializer no longer has the expected name or value endpoint.",
                variable);
        }

        OperationPlan? variableTypeFailure = RequireType(
            variable,
            operation.ExpectedTypeId,
            "for variable",
            boundNodes);
        if (variableTypeFailure is not null)
        {
            return variableTypeFailure;
        }

        return PlanStatementExpressionReplacement(
            "for declaration initializer",
            loop,
            variable.Initializer,
            operation.ExpectedTypeId,
            operation.NewInitializer,
            requireBoolean: false,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanForAssignmentInitializerValueReplacement(
        ReplaceForAssignmentInitializerValuePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirAssignmentExpression assignment ||
            !patchIndex.TryGetExpression(
                assignment.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation) ||
            expressionLocation!.ParentExpression is not null ||
            expressionLocation.ContainingStatement is not HirForStatement loop ||
            loop.Id != operation.ExpectedForStatementId ||
            operation.InitializerIndex >= loop.Initializers.Count ||
            loop.Initializers[operation.InitializerIndex].Id != assignment.Id ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "the indexed assignment initializer of the expected for statement");
        }

        if (!string.Equals(assignment.Operator, operation.ExpectedOperator, StringComparison.Ordinal) ||
            assignment.Target.Id != operation.ExpectedTargetNodeId ||
            assignment.Value.Id != operation.ExpectedValueNodeId ||
            assignment.Target is not HirIdentifierExpression targetIdentifier ||
            !boundNodes.TryGetValue(targetIdentifier.Id, out BoundNodeInfo? targetBinding) ||
            targetBinding.ReferencedSymbolId != operation.ExpectedTargetDefinitionId ||
            !hirNodes.TryGetValue(operation.ExpectedTargetDefinitionId, out HirNode? definition) ||
            definition is not HirVariableDeclarationStatement targetVariable ||
            !string.Equals(targetIdentifier.Name, operation.ExpectedTargetName, StringComparison.Ordinal) ||
            !string.Equals(targetVariable.Name, operation.ExpectedTargetName, StringComparison.Ordinal))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "For assignment initializer no longer has the expected operator, target, or value.",
                assignment);
        }

        OperationPlan? assignmentTypeFailure = RequireType(
            assignment,
            operation.ExpectedTypeId,
            "for assignment initializer",
            boundNodes);
        OperationPlan? targetTypeFailure = RequireType(
            assignment.Target,
            operation.ExpectedTypeId,
            "for assignment initializer target",
            boundNodes);
        OperationPlan? valueTypeFailure = RequireType(
            assignment.Value,
            operation.ExpectedTypeId,
            "for assignment initializer value",
            boundNodes);
        OperationPlan? definitionTypeFailure = RequireType(
            targetVariable,
            operation.ExpectedTypeId,
            "for assignment initializer target definition",
            boundNodes);
        if (assignmentTypeFailure is not null || targetTypeFailure is not null ||
            valueTypeFailure is not null || definitionTypeFailure is not null)
        {
            return assignmentTypeFailure ?? targetTypeFailure ?? valueTypeFailure ??
                definitionTypeFailure!;
        }

        return PlanStatementExpressionReplacement(
            "for assignment initializer value",
            loop,
            assignment.Value,
            operation.ExpectedTypeId,
            operation.NewValue,
            requireBoolean: false,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanForIncrementorReplacement(
        ReplaceForIncrementorPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirUnaryExpression incrementor ||
            !patchIndex.TryGetExpression(
                incrementor.Id,
                out HirPatchIndex.ExpressionLocation? expressionLocation) ||
            expressionLocation!.ParentExpression is not null ||
            expressionLocation.ContainingStatement is not HirForStatement loop ||
            loop.Id != operation.ExpectedForStatementId ||
            operation.IncrementorIndex >= loop.Incrementors.Count ||
            loop.Incrementors[operation.IncrementorIndex].Id != incrementor.Id ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "the indexed mutation incrementor of the expected for statement");
        }

        if (incrementor.Operator != operation.ExpectedOperator ||
            incrementor.IsPostfix != operation.ExpectedIsPostfix ||
            incrementor.Operand.Id != operation.ExpectedOperandNodeId ||
            incrementor.Operand is not HirIdentifierExpression operandIdentifier ||
            !boundNodes.TryGetValue(operandIdentifier.Id, out BoundNodeInfo? operandBinding) ||
            operandBinding.ReferencedSymbolId != operation.ExpectedOperandDefinitionId ||
            !string.Equals(
                operandIdentifier.Name,
                operation.ExpectedOperandName,
                StringComparison.Ordinal) ||
            !hirNodes.TryGetValue(operation.ExpectedOperandDefinitionId, out HirNode? operandDefinition))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                "For incrementor no longer has the expected mutation or bound operand.",
                incrementor);
        }

        OperationPlan? incrementorTypeFailure = RequireType(
            incrementor,
            operation.ExpectedTypeId,
            "for incrementor",
            boundNodes);
        OperationPlan? operandTypeFailure = RequireType(
            incrementor.Operand,
            operation.ExpectedTypeId,
            "for incrementor operand",
            boundNodes);
        OperationPlan? definitionTypeFailure = RequireType(
            operandDefinition,
            operation.ExpectedTypeId,
            "for incrementor operand definition",
            boundNodes);
        if (incrementorTypeFailure is not null || operandTypeFailure is not null ||
            definitionTypeFailure is not null)
        {
            return incrementorTypeFailure ?? operandTypeFailure ?? definitionTypeFailure!;
        }

        if (!types.TryGetValue(operation.ExpectedTypeId, out TypeDescriptor? mutationType) ||
            (!IsArithmeticOperatorType(mutationType) && mutationType.Kind != UnifiedTypeKind.Enum))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                "The for incrementor type no longer supports ++ or --.",
                incrementor);
        }

        if (!graphSafetyIndex.IsInsertionReachable(blockLocation!, statementLocation!.Index))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                "A for incrementor can be edited only when its loop is CFG-reachable.",
                incrementor);
        }

        ExpressionBuildResult newOperand = BuildPatchExpression(
            operation.NewOperand,
            blockLocation!,
            statementLocation.Index,
            hirNodes,
            patchIndex,
            graphSafetyIndex,
            boundNodes,
            types,
            authoredForLocals: null,
            loop.Id);
        if (newOperand.Syntax is not IdentifierNameSyntax ||
            newOperand.Type?.Id != operation.ExpectedTypeId)
        {
            return DiagnosticPlan(
                newOperand.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                newOperand.DiagnosticMessage ??
                    "A replacement for incrementor operand must be one same-typed writable local.",
                incrementor);
        }

        if (!TryFindSyntax(
                documents,
                incrementor,
                out ParsedDocument? document,
                out ExpressionSyntax? syntax) ||
            syntax is not PrefixUnaryExpressionSyntax and not PostfixUnaryExpressionSyntax)
        {
            return MissingSyntax(incrementor, "for incrementor");
        }

        if (syntax.DescendantTrivia(descendIntoTrivia: true).Any(IsMeaningfulTrivia))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidReplacement,
                "The existing for incrementor contains comments or directives that cannot be " +
                "discarded safely.",
                incrementor);
        }

        SyntaxKind kind = (operation.NewOperator, operation.NewIsPostfix) switch
        {
            ("++", false) => SyntaxKind.PreIncrementExpression,
            ("--", false) => SyntaxKind.PreDecrementExpression,
            ("++", true) => SyntaxKind.PostIncrementExpression,
            ("--", true) => SyntaxKind.PostDecrementExpression,
            _ => SyntaxKind.None,
        };
        if (kind == SyntaxKind.None)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                "The replacement for incrementor operator is unsupported.",
                incrementor);
        }

        var pins = new List<PendingPin>();
        ExpressionSyntax operandSyntax = newOperand.Syntax;
        LocalReferencePatchExpression authoredOperand =
            (LocalReferencePatchExpression)operation.NewOperand;
        if (authoredOperand.SourceDefinitionId == operation.ExpectedOperandDefinitionId &&
            string.Equals(
                authoredOperand.ExpectedName,
                operation.ExpectedOperandName,
                StringComparison.Ordinal))
        {
            var operandAnnotation = new SyntaxAnnotation(
                IdentityAnnotationKind,
                incrementor.Operand.Id.Value);
            operandSyntax = operandSyntax.WithAdditionalAnnotations(operandAnnotation);
            pins.Add(new PendingPin(
                incrementor.Operand.Id,
                GetIdentityKind(incrementor.Operand),
                operandAnnotation));
        }

        ExpressionSyntax replacement = operation.NewIsPostfix
            ? SyntaxFactory.PostfixUnaryExpression(kind, operandSyntax)
            : SyntaxFactory.PrefixUnaryExpression(kind, operandSyntax);
        var incrementorAnnotation = new SyntaxAnnotation(
            IdentityAnnotationKind,
            incrementor.Id.Value);
        replacement = FormatReplacementExpression(replacement, syntax)
            .WithAdditionalAnnotations(incrementorAnnotation);
        pins.Add(new PendingPin(incrementor.Id, GetIdentityKind(incrementor), incrementorAnnotation));
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            syntax,
            replacement,
            pins));
    }

    private static OperationPlan PlanWhileConditionReplacement(
        ReplaceWhileConditionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirWhileStatement loop ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "a while statement");
        }

        if (loop.Condition.Id != operation.ExpectedConditionNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"While condition precondition failed: current endpoint is '{loop.Condition.Id}', " +
                $"not '{operation.ExpectedConditionNodeId}'.",
                loop);
        }

        return PlanStatementExpressionReplacement(
            "while condition",
            loop,
            loop.Condition,
            operation.ExpectedConditionTypeId,
            operation.NewCondition,
            requireBoolean: true,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanIfConditionReplacement(
        ReplaceIfConditionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirIfStatement branch ||
            !patchIndex.TryGetStatement(
                branch.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "an if statement");
        }

        if (branch.Condition.Id != operation.ExpectedConditionNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"If condition precondition failed: current endpoint is '{branch.Condition.Id}', " +
                $"not '{operation.ExpectedConditionNodeId}'.",
                branch);
        }

        return PlanStatementExpressionReplacement(
            "if condition",
            branch,
            branch.Condition,
            operation.ExpectedConditionTypeId,
            operation.NewCondition,
            requireBoolean: true,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanDoWhileConditionReplacement(
        ReplaceDoWhileConditionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirDoWhileStatement loop ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "a do-while statement");
        }

        if (loop.Condition.Id != operation.ExpectedConditionNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Do-while condition precondition failed: current endpoint is " +
                $"'{loop.Condition.Id}', not '{operation.ExpectedConditionNodeId}'.",
                loop);
        }

        return PlanStatementExpressionReplacement(
            "do-while condition",
            loop,
            loop.Condition,
            operation.ExpectedConditionTypeId,
            operation.NewCondition,
            requireBoolean: true,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanForEachCollectionReplacement(
        ReplaceForEachCollectionPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirForEachStatement loop ||
            !patchIndex.TryGetStatement(
                loop.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(target, operation.TargetNodeId, "a foreach statement");
        }

        if (loop.Collection.Id != operation.ExpectedCollectionNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Foreach collection precondition failed: current endpoint is " +
                $"'{loop.Collection.Id}', not '{operation.ExpectedCollectionNodeId}'.",
                loop);
        }

        return PlanStatementExpressionReplacement(
            "foreach collection",
            loop,
            loop.Collection,
            operation.ExpectedCollectionTypeId,
            operation.NewCollection,
            requireBoolean: false,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents,
            requireForEachCollection: true);
    }

    private static OperationPlan PlanLocalInitializerReplacement(
        ReplaceLocalInitializerPatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents)
    {
        if (!hirNodes.TryGetValue(operation.TargetNodeId, out HirNode? target))
        {
            return MissingTarget(operation.TargetNodeId);
        }

        if (target is not HirVariableDeclarationStatement { Initializer: not null } variable ||
            !patchIndex.TryGetStatement(
                variable.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "a local declaration with an initializer");
        }

        if (!string.Equals(variable.Name, operation.ExpectedName, StringComparison.Ordinal) ||
            variable.Initializer.Id != operation.ExpectedInitializerNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Local initializer precondition failed for '{variable.Id}'. Current name/endpoint " +
                $"are '{variable.Name}' and '{variable.Initializer.Id}'.",
                variable);
        }

        OperationPlan? variableTypeFailure = RequireType(
            variable,
            operation.ExpectedTypeId,
            "local declaration",
            boundNodes);
        if (variableTypeFailure is not null)
        {
            return variableTypeFailure;
        }

        return PlanStatementExpressionReplacement(
            "local initializer",
            variable,
            variable.Initializer,
            operation.ExpectedTypeId,
            operation.NewInitializer,
            requireBoolean: false,
            blockLocation!,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanReturnValueReplacement(
        ReplaceReturnValuePatchOperation operation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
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

        if (target is not HirReturnStatement { Expression: not null } returnStatement ||
            !patchIndex.TryGetStatement(
                returnStatement.Id,
                out HirPatchIndex.StatementLocation? statementLocation) ||
            !patchIndex.TryGetBlock(
                statementLocation!.ParentBlock.Id,
                out HirPatchIndex.BlockLocation? blockLocation))
        {
            return KindMismatch(
                target,
                operation.TargetNodeId,
                "a value-return statement");
        }

        if (returnStatement.Expression.Id != operation.ExpectedValueNodeId)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.PreconditionFailed,
                $"Return value precondition failed: current endpoint is " +
                $"'{returnStatement.Expression.Id}', not '{operation.ExpectedValueNodeId}'.",
                returnStatement);
        }

        if (!methods.TryGetValue(blockLocation!.Method.Id, out MethodDescriptor? method) ||
            method.ReturnTypeId != operation.ExpectedReturnTypeId ||
            blockLocation.Method.IsAsync ||
            !types.TryGetValue(operation.ExpectedReturnTypeId, out TypeDescriptor? returnType) ||
            !returnType.IsGraphSafe ||
            returnType.Kind is UnifiedTypeKind.Void or UnifiedTypeKind.TaskLike)
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                $"Return replacement type '{operation.ExpectedReturnTypeId}' does not match a " +
                $"supported graph-safe value return of method '{blockLocation.Method.Name}'.",
                returnStatement);
        }

        return PlanStatementExpressionReplacement(
            "return value",
            returnStatement,
            returnStatement.Expression,
            operation.ExpectedReturnTypeId,
            operation.NewValue,
            requireBoolean: false,
            blockLocation,
            statementLocation!,
            hirNodes,
            patchIndex,
            boundNodes,
            types,
            graphSafetyIndex,
            documents);
    }

    private static OperationPlan PlanStatementExpressionReplacement(
        string role,
        HirStatement containingStatement,
        HirExpression currentExpression,
        SemanticId expectedTypeId,
        PatchExpression newExpression,
        bool requireBoolean,
        HirPatchIndex.BlockLocation blockLocation,
        HirPatchIndex.StatementLocation statementLocation,
        IReadOnlyDictionary<SemanticId, HirNode> hirNodes,
        HirPatchIndex patchIndex,
        IReadOnlyDictionary<SemanticId, BoundNodeInfo> boundNodes,
        IReadOnlyDictionary<SemanticId, TypeDescriptor> types,
        GraphPatchSafetyIndex graphSafetyIndex,
        IReadOnlyDictionary<string, ParsedDocument> documents,
        SemanticId? forHeaderLoopId = null,
        bool requireForEachCollection = false)
    {
        OperationPlan? typeFailure = RequireType(
            currentExpression,
            expectedTypeId,
            role,
            boundNodes);
        if (typeFailure is not null)
        {
            return typeFailure;
        }

        if (!graphSafetyIndex.IsInsertionReachable(blockLocation, statementLocation.Index))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.UnreachableInsertion,
                $"A {role} can be edited only when its containing statement is CFG-reachable.",
                containingStatement);
        }

        ExpressionBuildResult replacement = requireForEachCollection
            ? BuildForEachCollectionExpression(
                newExpression,
                blockLocation,
                statementLocation.Index,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types)
            : BuildPatchExpression(
                newExpression,
                blockLocation,
                statementLocation.Index,
                hirNodes,
                patchIndex,
                graphSafetyIndex,
                boundNodes,
                types,
                authoredForLocals: null,
                forHeaderLoopId);
        if (replacement.Syntax is null || replacement.Type is null)
        {
            return DiagnosticPlan(
                replacement.DiagnosticCode ?? SemanticPatchDiagnosticCodes.InvalidGraphExpression,
                replacement.DiagnosticMessage ?? $"The replacement {role} is invalid.",
                containingStatement);
        }

        if (replacement.Type.Id != expectedTypeId ||
            requireBoolean &&
            (replacement.Type.Kind != UnifiedTypeKind.Boolean ||
                !string.Equals(
                    replacement.Type.MetadataName,
                    "System.Boolean",
                    StringComparison.Ordinal)))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.TypeMismatch,
                requireBoolean
                    ? $"A replacement {role} must have semantic type 'System.Boolean'."
                    : $"A replacement {role} must preserve semantic type '{expectedTypeId}'.",
                containingStatement);
        }

        if (!TryFindSyntax(
                documents,
                currentExpression,
                out ParsedDocument? document,
                out ExpressionSyntax? syntax))
        {
            return MissingSyntax(currentExpression, role);
        }

        if (syntax!.DescendantTrivia(descendIntoTrivia: true).Any(IsMeaningfulTrivia))
        {
            return DiagnosticPlan(
                SemanticPatchDiagnosticCodes.InvalidReplacement,
                $"The existing {role} contains comments or directives that cannot be discarded safely.",
                currentExpression);
        }

        ExpressionSyntax formatted = FormatReplacementExpression(replacement.Syntax, syntax);
        return SuccessPlan(document!, new PendingReplacement(
            document!.Source.LogicalPath,
            syntax,
            formatted,
            []));
    }

}
