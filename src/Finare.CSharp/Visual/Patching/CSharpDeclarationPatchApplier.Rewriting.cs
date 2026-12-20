using System.Text.Json;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;
using Finare.Core;
using Finare.Core.Hir;

namespace Finare.CSharp;

public sealed partial class CSharpDeclarationPatchApplier
{
    private static void ApplyAssetChanges(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<AssetUpdatePlan> updates,
        IReadOnlyList<AssetRemovePlan> removes)
    {
        foreach (AssetUpdatePlan update in updates)
        {
            RewriteContext context = contexts[update.Asset.Span.FilePath];
            TypeDeclarationSyntax type = GetAnnotatedNode<TypeDeclarationSyntax>(
                context.Root,
                AssetAnnotationKind,
                update.Asset.Id);
            TypeDeclarationSyntax replacement = RewriteAssetPath(type, update.ReplacementAssetPath)
                .WithAdditionalAnnotations(AssetAnnotation(update.Asset.Id));
            context.Root = context.Root.ReplaceNode(type, replacement);
        }

        foreach (AssetRemovePlan remove in removes)
        {
            RewriteContext context = contexts[remove.Asset.Span.FilePath];
            TypeDeclarationSyntax type = GetAnnotatedNode<TypeDeclarationSyntax>(
                context.Root,
                AssetAnnotationKind,
                remove.Asset.Id);
            context.Root = context.Root.RemoveNode(type, SyntaxRemoveOptions.KeepExteriorTrivia) ??
                throw new InvalidOperationException("Removing a Script Asset removed the source root.");
        }
    }

    private static void ApplyClassBaseChanges(IReadOnlyList<ClassBaseUpdatePlan> updates)
    {
        foreach (ClassBaseUpdatePlan update in updates)
        {
            AttributeSyntax attribute = GetAnnotatedNode<AttributeSyntax>(
                update.Context.Root,
                ClassBaseAnnotationKind,
                update.Asset.Id);
            AttributeArgumentListSyntax arguments = attribute.ArgumentList ??
                SyntaxFactory.AttributeArgumentList();
            int baseIndex = -1;
            for (int index = 0; index < arguments.Arguments.Count; index++)
            {
                AttributeArgumentSyntax argument = arguments.Arguments[index];
                if (argument.NameEquals?.Name.Identifier.ValueText == "BaseClassPath")
                {
                    baseIndex = index;
                    break;
                }
            }

            if (update.ReplacementBaseClassPath is null)
            {
                if (baseIndex >= 0)
                {
                    AttributeArgumentSyntax removed = arguments.Arguments[baseIndex];
                    bool removesTrailingSeparator = baseIndex == arguments.Arguments.Count - 1;
                    bool hasSeparator = arguments.Arguments.Count > 1;
                    SyntaxTriviaList preservedTrivia = CollectRemovedArgumentTrivia(
                        removed,
                        hasSeparator
                            ? removesTrailingSeparator
                                ? arguments.Arguments.GetSeparator(baseIndex - 1)
                                : arguments.Arguments.GetSeparator(baseIndex)
                            : default,
                        removesTrailingSeparator,
                        hasSeparator);
                    SeparatedSyntaxList<AttributeArgumentSyntax> remaining =
                        arguments.Arguments.RemoveAt(baseIndex);
                    if (remaining.Count > 0)
                    {
                        int neighborIndex = baseIndex < remaining.Count
                            ? baseIndex
                            : remaining.Count - 1;
                        AttributeArgumentSyntax neighbor = remaining[neighborIndex];
                        neighbor = neighborIndex == baseIndex
                            ? neighbor.WithLeadingTrivia(
                                preservedTrivia.AddRange(neighbor.GetLeadingTrivia()))
                            : neighbor.WithTrailingTrivia(
                                neighbor.GetTrailingTrivia().AddRange(preservedTrivia));
                        remaining = remaining.Replace(remaining[neighborIndex], neighbor);
                    }
                    else
                    {
                        arguments = arguments.WithOpenParenToken(
                            arguments.OpenParenToken.WithTrailingTrivia(
                                arguments.OpenParenToken.TrailingTrivia.AddRange(preservedTrivia)));
                    }
                    arguments = arguments.WithArguments(remaining);
                }
            }
            else
            {
                if (baseIndex >= 0)
                {
                    AttributeArgumentSyntax original = arguments.Arguments[baseIndex];
                    ExpressionSyntax replacementExpression = SyntaxFactory.LiteralExpression(
                            SyntaxKind.StringLiteralExpression,
                            SyntaxFactory.Literal(update.ReplacementBaseClassPath))
                        .WithTriviaFrom(original.Expression);
                    SyntaxTrivia[] outerTrivia = original.Expression.GetLeadingTrivia()
                        .Concat(original.Expression.GetTrailingTrivia())
                        .ToArray();
                    SyntaxTrivia[] innerTrivia = original.Expression.DescendantTokens()
                        .SelectMany(static token => token.LeadingTrivia.Concat(token.TrailingTrivia))
                        .Where(trivia => !outerTrivia.Any(outer => outer.Span == trivia.Span))
                        .ToArray();
                    if (innerTrivia.Length > 0)
                    {
                        replacementExpression = replacementExpression.WithTrailingTrivia(
                            SyntaxFactory.TriviaList(innerTrivia).AddRange(
                                original.Expression.GetTrailingTrivia()));
                    }
                    AttributeArgumentSyntax replacement = original.WithExpression(replacementExpression);
                    arguments = arguments.WithArguments(
                        arguments.Arguments.Replace(original, replacement));
                }
                else
                {
                    AttributeArgumentSyntax replacement = SyntaxFactory.AttributeArgument(
                            SyntaxFactory.LiteralExpression(
                                SyntaxKind.StringLiteralExpression,
                                SyntaxFactory.Literal(update.ReplacementBaseClassPath)))
                        .WithNameEquals(SyntaxFactory.NameEquals(
                            SyntaxFactory.IdentifierName("BaseClassPath")));
                    arguments = arguments.WithArguments(arguments.Arguments.Add(replacement));
                }
            }

            AttributeSyntax rewritten = attribute.WithArgumentList(arguments)
                .WithAdditionalAnnotations(ClassBaseAnnotation(update.Asset.Id));
            update.Context.Root = update.Context.Root.ReplaceNode(attribute, rewritten);
        }
    }

    private static SyntaxTriviaList CollectRemovedArgumentTrivia(
        AttributeArgumentSyntax argument,
        SyntaxToken separator,
        bool separatorPrecedesArgument,
        bool hasSeparator)
    {
        var trivia = new List<SyntaxTrivia>();
        void AddTokenTrivia(SyntaxToken token)
        {
            trivia.AddRange(token.LeadingTrivia);
            trivia.AddRange(token.TrailingTrivia);
        }

        if (hasSeparator && separatorPrecedesArgument)
        {
            AddTokenTrivia(separator);
        }
        foreach (SyntaxToken token in argument.DescendantTokens())
        {
            AddTokenTrivia(token);
        }
        if (hasSeparator && !separatorPrecedesArgument)
        {
            AddTokenTrivia(separator);
        }
        return SyntaxFactory.TriviaList(trivia);
    }

    private static void ApplyFunctionChanges(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<FunctionUpdatePlan> updates,
        IReadOnlyList<FunctionRemovePlan> removes)
    {
        foreach (FunctionUpdatePlan update in updates)
        {
            RewriteContext context = contexts[update.Location.Method.Span.FilePath];
            MethodDeclarationSyntax method = GetAnnotatedNode<MethodDeclarationSyntax>(
                context.Root,
                FunctionAnnotationKind,
                update.Location.Function.Id);
            MethodDeclarationSyntax replacement = RewriteFunction(method, update.Replacement)
                .WithAdditionalAnnotations(FunctionAnnotation(update.Location.Function.Id));
            context.Root = context.Root.ReplaceNode(method, replacement);
        }

        foreach (FunctionRemovePlan remove in removes)
        {
            RewriteContext context = contexts[remove.Location.Method.Span.FilePath];
            MethodDeclarationSyntax method = GetAnnotatedNode<MethodDeclarationSyntax>(
                context.Root,
                FunctionAnnotationKind,
                remove.Location.Function.Id);
            context.Root = context.Root.RemoveNode(method, SyntaxRemoveOptions.KeepExteriorTrivia) ??
                throw new InvalidOperationException("Removing a script function removed the source root.");
        }
    }

    private static void ApplyAdditions(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<AddPlan> adds)
    {
        foreach (IGrouping<SemanticId, AddPlan> assetAdds in adds.GroupBy(static add => add.Asset.Id))
        {
            AddPlan first = assetAdds.First();
            RewriteContext context = contexts[first.Asset.Span.FilePath];
            TypeDeclarationSyntax type = GetAnnotatedNode<TypeDeclarationSyntax>(
                context.Root,
                AssetAnnotationKind,
                first.Asset.Id);
            int insertionIndex = type.Members
                .Select((member, index) => new { member, index })
                .FirstOrDefault(static item => item.member is MethodDeclarationSyntax)
                ?.index ?? type.Members.Count;
            SyntaxList<MemberDeclarationSyntax> members = type.Members;
            foreach (AddPlan add in assetAdds)
            {
                members = members.Insert(
                    insertionIndex++,
                    CreateProperty(add.State, type, context.SemanticModel, first.Asset.ClassBinding is not null));
            }

            TypeDeclarationSyntax replacement = type.WithMembers(members)
                .WithAdditionalAnnotations(AssetAnnotation(first.Asset.Id));
            if (first.Asset.ClassBinding is not null && !replacement.Modifiers.Any(SyntaxKind.PartialKeyword))
                replacement = replacement.AddModifiers(SyntaxFactory.Token(SyntaxKind.PartialKeyword).WithTrailingTrivia(SyntaxFactory.Space));
            context.Root = context.Root.ReplaceNode(type, replacement);
        }
    }

    private static void ApplyFunctionAdditions(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<FunctionAddPlan> adds)
    {
        foreach (IGrouping<SemanticId, FunctionAddPlan> assetAdds in
                 adds.GroupBy(static add => add.Asset.Id))
        {
            FunctionAddPlan first = assetAdds.First();
            RewriteContext context = contexts[first.Asset.Span.FilePath];
            TypeDeclarationSyntax type = GetAnnotatedNode<TypeDeclarationSyntax>(
                context.Root,
                AssetAnnotationKind,
                first.Asset.Id);
            SyntaxList<MemberDeclarationSyntax> members = type.Members;
            foreach (FunctionAddPlan add in assetAdds)
            {
                members = members.Add(CreateFunction(add.Function, type));
            }
            TypeDeclarationSyntax replacement = type.WithMembers(members)
                .WithAdditionalAnnotations(AssetAnnotation(first.Asset.Id));
            if (first.Asset.ClassBinding is not null && !replacement.Modifiers.Any(SyntaxKind.PartialKeyword))
                replacement = replacement.AddModifiers(SyntaxFactory.Token(SyntaxKind.PartialKeyword).WithTrailingTrivia(SyntaxFactory.Space));
            context.Root = context.Root.ReplaceNode(type, replacement);
        }
    }

    private static void ApplyLifecycleAdditions(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<LifecycleAddPlan> adds)
    {
        foreach (IGrouping<SemanticId, LifecycleAddPlan> assetAdds in
                 adds.GroupBy(static add => add.Asset.Id))
        {
            LifecycleAddPlan first = assetAdds.First();
            RewriteContext context = contexts[first.Asset.Span.FilePath];
            TypeDeclarationSyntax type = GetAnnotatedNode<TypeDeclarationSyntax>(
                context.Root,
                AssetAnnotationKind,
                first.Asset.Id);
            SyntaxList<MemberDeclarationSyntax> members = type.Members;
            foreach (LifecycleAddPlan add in assetAdds)
            {
                members = members.Add(CreateLifecycleHook(add.Hook, type));
            }
            TypeDeclarationSyntax replacement = type.WithMembers(members)
                .WithAdditionalAnnotations(AssetAnnotation(first.Asset.Id));
            if (first.Asset.ClassBinding is not null && !replacement.Modifiers.Any(SyntaxKind.PartialKeyword))
                replacement = replacement.AddModifiers(SyntaxFactory.Token(SyntaxKind.PartialKeyword).WithTrailingTrivia(SyntaxFactory.Space));
            context.Root = context.Root.ReplaceNode(type, replacement);
        }
    }

    private static bool TryApplyAssetAdditions(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<AssetAddPlan> adds,
        out UnifiedDiagnostic? failure)
    {
        failure = null;
        foreach (AssetAddPlan add in adds)
        {
            RewriteContext context = contexts[add.Source.LogicalPath];
            CompilationUnitSyntax root = (CompilationUnitSyntax)context.Root;
            FileScopedNamespaceDeclarationSyntax? fileNamespace = root.Members
                .OfType<FileScopedNamespaceDeclarationSyntax>()
                .SingleOrDefault();
            if (fileNamespace is not null &&
                !string.Equals(
                    fileNamespace.Name.ToString(),
                    add.Asset.Namespace,
                    StringComparison.Ordinal))
            {
                failure = InvalidReplacement(
                    $"Source '{add.Source.LogicalPath}' uses file-scoped namespace " +
                    $"'{fileNamespace.Name}'; the new Script Asset must use the same namespace.",
                    SourceSpan.Unknown(add.Source.LogicalPath));
                return false;
            }

            string newline = context.Root.SyntaxTree.GetText().ToString()
                .Contains("\r\n", StringComparison.Ordinal)
                    ? "\r\n"
                    : "\n";
            string declaration = RenderAsset(add.Asset, fileNamespace is not null, newline);
            string source = context.Root.ToFullString().TrimEnd() + newline + newline + declaration + newline;
            context.Root = CSharpSyntaxTree.ParseText(
                source,
                context.Tree.Options as CSharpParseOptions,
                add.Source.LogicalPath).GetRoot();
        }
        return true;
    }

    private static void ApplyEventAdditions(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<EventAddPlan> eventAdds)
    {
        foreach (IGrouping<SemanticId, EventAddPlan> assetAdds in
                 eventAdds.GroupBy(static add => add.Asset.Id))
        {
            EventAddPlan first = assetAdds.First();
            RewriteContext context = contexts[first.Asset.Span.FilePath];
            TypeDeclarationSyntax type = GetAnnotatedNode<TypeDeclarationSyntax>(
                context.Root,
                AssetAnnotationKind,
                first.Asset.Id);
            SyntaxList<MemberDeclarationSyntax> members = type.Members;
            foreach (EventAddPlan add in assetAdds)
            {
                members = members.Add(CreateEventHandler(add.Handler, type));
            }
            TypeDeclarationSyntax replacement = type.WithMembers(members)
                .WithAdditionalAnnotations(AssetAnnotation(first.Asset.Id));
            if (first.Asset.ClassBinding is not null && !replacement.Modifiers.Any(SyntaxKind.PartialKeyword))
                replacement = replacement.AddModifiers(SyntaxFactory.Token(SyntaxKind.PartialKeyword).WithTrailingTrivia(SyntaxFactory.Space));
            context.Root = context.Root.ReplaceNode(type, replacement);
        }
    }

    private static TypeDeclarationSyntax RewriteAssetPath(
        TypeDeclarationSyntax type,
        string assetPath)
    {
        AttributeSyntax? attribute = type.AttributeLists
            .SelectMany(static list => list.Attributes)
            .SingleOrDefault(static candidate => IsScriptAssetAttribute(candidate.Name.ToString()));
        AttributeArgumentSyntax argument = SyntaxFactory.AttributeArgument(
            SyntaxFactory.LiteralExpression(
                SyntaxKind.StringLiteralExpression,
                SyntaxFactory.Literal(assetPath)));
        if (attribute is null)
        {
            AttributeListSyntax list = SyntaxFactory.AttributeList(
                SyntaxFactory.SingletonSeparatedList(
                    SyntaxFactory.Attribute(
                        SyntaxFactory.ParseName("global::Finare.ScriptAsset"),
                        SyntaxFactory.AttributeArgumentList(
                            SyntaxFactory.SingletonSeparatedList(argument)))));
            return type.WithAttributeLists(type.AttributeLists.Insert(0, list));
        }

        AttributeArgumentListSyntax arguments = attribute.ArgumentList ??
            SyntaxFactory.AttributeArgumentList();
        SeparatedSyntaxList<AttributeArgumentSyntax> values = arguments.Arguments.Count == 0
            ? SyntaxFactory.SingletonSeparatedList(argument)
            : arguments.Arguments.Replace(arguments.Arguments[0], argument);
        AttributeSyntax replacement = attribute.WithArgumentList(arguments.WithArguments(values));
        return type.ReplaceNode(attribute, replacement);
    }

    private static MethodDeclarationSyntax RewriteFunction(
        MethodDeclarationSyntax method,
        ScriptFunctionPatchSpec spec)
    {
        SyntaxTokenList modifiers = new(method.Modifiers
            .Where(static modifier => !modifier.IsKind(SyntaxKind.StaticKeyword)));
        if (spec.IsStatic)
        {
            modifiers = modifiers.Add(SyntaxFactory.Token(
                SyntaxTriviaList.Empty,
                SyntaxKind.StaticKeyword,
                SyntaxFactory.TriviaList(SyntaxFactory.Space)));
        }
        SeparatedSyntaxList<ParameterSyntax> parameters = SyntaxFactory.SeparatedList(
            spec.Parameters.Select(parameter => SyntaxFactory.Parameter(
                    SyntaxFactory.Identifier(parameter.Name))
                .WithType(SyntaxFactory.ParseTypeName(parameter.TypeName)
                    .WithTrailingTrivia(SyntaxFactory.Space))));
        return method
            .WithReturnType(SyntaxFactory.ParseTypeName(spec.ReturnTypeName)
                .WithTrailingTrivia(SyntaxFactory.Space))
            .WithIdentifier(SyntaxFactory.Identifier(
                method.Identifier.LeadingTrivia,
                spec.Name,
                method.Identifier.TrailingTrivia))
            .WithModifiers(modifiers)
            .WithParameterList(method.ParameterList.WithParameters(parameters).NormalizeWhitespace());
    }

    private static MethodDeclarationSyntax CreateFunction(
        ScriptFunctionPatchSpec spec,
        TypeDeclarationSyntax containingType)
    {
        string parameters = string.Join(
            ", ",
            spec.Parameters.Select(static parameter => $"{parameter.TypeName} {parameter.Name}"));
        string staticModifier = spec.IsStatic ? " static" : string.Empty;
        string body = CreateDefaultFunctionBody(spec.ReturnTypeName);
        string source = "[global::Finare.Visual]\n" +
            $"public{staticModifier} {spec.ReturnTypeName} {spec.Name}({parameters})\n" +
            $"{{\n{body}\n}}";
        MethodDeclarationSyntax method = SyntaxFactory.ParseMemberDeclaration(source)
            as MethodDeclarationSyntax ??
            throw new InvalidOperationException("A validated script function did not parse as a method.");
        return NormalizeMethod(method, containingType);
    }

    private static MethodDeclarationSyntax CreateLifecycleHook(
        string hook,
        TypeDeclarationSyntax containingType)
    {
        string signature = hook switch
        {
            "beginPlay" => "OnBeginPlay()",
            "tick" => "OnTick(float deltaSeconds)",
            "endPlay" => "OnEndPlay()",
            _ => throw new InvalidOperationException($"Unsupported lifecycle hook '{hook}'."),
        };
        MethodDeclarationSyntax method = SyntaxFactory.ParseMemberDeclaration(
            $"protected override void {signature}\n{{\n}}") as MethodDeclarationSyntax ??
            throw new InvalidOperationException("A validated lifecycle hook did not parse as a method.");
        return NormalizeMethod(method, containingType);
    }

    private static MethodDeclarationSyntax NormalizeMethod(
        MethodDeclarationSyntax method,
        TypeDeclarationSyntax containingType)
    {
        string newline = containingType.SyntaxTree?.GetText().ToString()
            .Contains("\r\n", StringComparison.Ordinal) == true
                ? "\r\n"
                : "\n";
        int indentationWidth = containingType.GetLocation()
            .GetLineSpan().StartLinePosition.Character + 4;
        string indentation = new(' ', indentationWidth);
        string normalized = method
            .WithoutLeadingTrivia()
            .WithoutTrailingTrivia()
            .NormalizeWhitespace(indentation: "    ", eol: newline)
            .ToFullString()
            .Replace(newline, newline + indentation, StringComparison.Ordinal);
        method = SyntaxFactory.ParseMemberDeclaration(normalized) as MethodDeclarationSyntax ??
            throw new InvalidOperationException("A normalized script function did not parse as a method.");
        return method
            .WithLeadingTrivia(
                SyntaxFactory.EndOfLine(newline),
                SyntaxFactory.Whitespace(indentation))
            .WithTrailingTrivia(SyntaxFactory.EndOfLine(newline));
    }

    private static string CreateDefaultFunctionBody(string returnTypeName)
    {
        string type = returnTypeName.Replace("global::", string.Empty, StringComparison.Ordinal).Trim();
        return type switch
        {
            "void" => string.Empty,
            "bool" or "System.Boolean" => "    return false;",
            "float" or "System.Single" => "    return 0.0f;",
            "double" or "System.Double" => "    return 0.0d;",
            "decimal" or "System.Decimal" => "    return 0.0m;",
            "string" or "System.String" => "    return \"\";",
            _ => "    return 0;",
        };
    }

    private static string RenderAsset(
        ScriptAssetPatchSpec spec,
        bool insideFileScopedNamespace,
        string newline)
    {
        string baseType = spec.BaseTypeName ??
            (spec.IncludeActorLifecycle
                ? "global::Finare.Unreal.UnrealActorScript"
                : string.Empty);
        string inheritance = baseType.Length == 0 ? string.Empty : $" : {baseType}";
        var lines = new List<string>
        {
            $"[global::Finare.ScriptAsset({SymbolDisplay.FormatLiteral(spec.AssetPath, true)})]",
            $"public sealed class {spec.Name}{inheritance}",
            "{",
        };
        if (spec.IncludeActorLifecycle)
        {
            lines.Add("    protected override void OnBeginPlay()");
            lines.Add("    {");
            lines.Add("    }");
            lines.Add(string.Empty);
            lines.Add("    protected override void OnTick(float deltaSeconds)");
            lines.Add("    {");
            lines.Add("    }");
            lines.Add(string.Empty);
            lines.Add("    protected override void OnEndPlay()");
            lines.Add("    {");
            lines.Add("    }");
        }
        lines.Add("}");
        string type = string.Join(newline, lines);
        if (insideFileScopedNamespace || spec.Namespace.Length == 0)
        {
            return type;
        }
        string indented = string.Join(
            newline,
            type.Split(["\r\n", "\n"], StringSplitOptions.None)
                .Select(static line => line.Length == 0 ? line : "    " + line));
        return $"namespace {spec.Namespace}{newline}{{{newline}{indented}{newline}}}";
    }

    private static bool IsScriptAssetAttribute(string name) =>
        name is "ScriptAsset" or "ScriptAssetAttribute" or "Finare.ScriptAsset" or
        "Finare.ScriptAssetAttribute" or "global::Finare.ScriptAsset" or
        "global::Finare.ScriptAssetAttribute";

}
