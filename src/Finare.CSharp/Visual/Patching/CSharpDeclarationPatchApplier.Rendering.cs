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
    private static MethodDeclarationSyntax CreateEventHandler(
        UnrealEventHandlerPatchSpec spec,
        TypeDeclarationSyntax containingType)
    {
        string source = RenderEventHandler(spec);
        MethodDeclarationSyntax method = SyntaxFactory.ParseMemberDeclaration(source)
            as MethodDeclarationSyntax ??
            throw new InvalidOperationException(
                "A validated Unreal Event Entry did not parse as a method.");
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
            throw new InvalidOperationException(
                "A normalized Unreal Event Entry did not parse as a method.");
        return method
            .WithLeadingTrivia(
                SyntaxFactory.EndOfLine(newline),
                SyntaxFactory.Whitespace(indentation))
            .WithTrailingTrivia(SyntaxFactory.EndOfLine(newline));
    }

    private static string RenderEventHandler(UnrealEventHandlerPatchSpec spec)
    {
        string eventPath = SymbolDisplay.FormatLiteral(spec.EventPath, quote: true);
        var bindingArguments = new List<string>
        {
            $"typeof({spec.SourceTypeName})",
            eventPath,
        };
        if (spec.Source == "host")
        {
            bindingArguments.Add(
                "Source = global::Finare.Unreal.UnrealEventSource.Host");
        }
        if (spec.SourceMember is not null)
        {
            bindingArguments.Add(
                "SourceMember = " + SymbolDisplay.FormatLiteral(spec.SourceMember, quote: true));
        }
        string parameters = string.Join(
            ", ",
            spec.Parameters.Select(static parameter => $"{parameter.TypeName} {parameter.Name}"));
        return "[global::Finare.Visual]\n" +
            $"[global::Finare.Unreal.UnrealEvent({string.Join(", ", bindingArguments)})]\n" +
            $"private void {spec.Name}({parameters})\n{{\n}}";
    }

    private static PropertyDeclarationSyntax RewriteProperty(
        PropertyDeclarationSyntax property,
        ScriptStatePatchSpec spec,
        SemanticModel semanticModel,
        bool rewriteInitializer)
    {
        SyntaxTriviaList leading = property.GetLeadingTrivia();
        SyntaxTriviaList trailing = property.GetTrailingTrivia();
        SyntaxList<AttributeListSyntax> attributes = RemoveExposureAttributes(property.AttributeLists);
        AttributeListSyntax? exposure = CreateExposureAttribute(spec.Exposure);
        if (exposure is not null)
        {
            attributes = attributes.Add(exposure);
        }

        PropertyDeclarationSyntax updated = property
            .WithAttributeLists(attributes)
            .WithType(SyntaxFactory.ParseTypeName(spec.TypeName))
            .WithIdentifier(SyntaxFactory.Identifier(
                property.Identifier.LeadingTrivia,
                spec.Name,
                property.Identifier.TrailingTrivia))
            .WithInitializer(rewriteInitializer
                ? SyntaxFactory.EqualsValueClause(
                    SyntaxFactory.ParseExpression(RenderDefault(
                        spec,
                        semanticModel,
                        property.SpanStart)))
                : property.Initializer)
            .WithSemicolonToken(property.SemicolonToken.IsKind(SyntaxKind.None)
                ? SyntaxFactory.Token(SyntaxKind.SemicolonToken)
                : property.SemicolonToken);
        string newline = property.SyntaxTree?.GetText().ToString().Contains("\r\n", StringComparison.Ordinal) == true
            ? "\r\n"
            : "\n";
        int indentationWidth = property.GetLocation().GetLineSpan().StartLinePosition.Character;
        return NormalizeProperty(updated, indentationWidth, newline)
            .WithLeadingTrivia(leading)
            .WithTrailingTrivia(trailing);
    }

    private static bool TargetsCurrentInstanceProperty(
        ExpressionSyntax left,
        IPropertySymbol property,
        SemanticModel semanticModel)
    {
        ISymbol? target = semanticModel.GetSymbolInfo(left).Symbol;
        if (!SymbolEqualityComparer.Default.Equals(target, property))
        {
            return false;
        }

        return left is IdentifierNameSyntax ||
            left is MemberAccessExpressionSyntax
            {
                Expression: ThisExpressionSyntax or BaseExpressionSyntax,
            };
    }

    private static PropertyDeclarationSyntax CreateProperty(
        ScriptStatePatchSpec spec,
        TypeDeclarationSyntax containingType,
        SemanticModel semanticModel,
        bool nativeState)
    {
        string source = RenderProperty(
            spec,
            semanticModel,
            containingType.SpanStart);
        PropertyDeclarationSyntax property = SyntaxFactory.ParseMemberDeclaration(source)
            as PropertyDeclarationSyntax ??
            throw new InvalidOperationException("A validated state specification did not parse as a property.");
        // Adding a state to a class with generated native properties must keep
        // its existing ownership model instead of introducing a mirrored value.
        // containingType already includes earlier edits in this transaction;
        // it is no longer a node from semanticModel's original syntax tree.
        if (nativeState || containingType.Members.OfType<PropertyDeclarationSyntax>().Any(existing =>
                existing.Modifiers.Any(SyntaxKind.PartialKeyword)))
        {
            property = property.AddModifiers(SyntaxFactory.Token(SyntaxKind.PartialKeyword));
        }
        string newline = containingType.SyntaxTree?.GetText().ToString().Contains("\r\n", StringComparison.Ordinal) == true
            ? "\r\n"
            : "\n";
        int indentationWidth = containingType.GetLocation().GetLineSpan().StartLinePosition.Character + 4;
        return NormalizeProperty(property, indentationWidth, newline)
            .WithLeadingTrivia(
                SyntaxFactory.EndOfLine(newline),
                SyntaxFactory.Whitespace(new string(' ', indentationWidth)))
            .WithTrailingTrivia(SyntaxFactory.EndOfLine(newline));
    }

    private static PropertyDeclarationSyntax NormalizeProperty(
        PropertyDeclarationSyntax property,
        int indentationWidth,
        string newline)
    {
        string normalized = property
            .WithoutLeadingTrivia()
            .WithoutTrailingTrivia()
            .NormalizeWhitespace(indentation: "    ", eol: newline)
            .ToFullString();
        if (indentationWidth > 0)
        {
            normalized = normalized.Replace(
                newline,
                newline + new string(' ', indentationWidth),
                StringComparison.Ordinal);
        }

        return SyntaxFactory.ParseMemberDeclaration(normalized) as PropertyDeclarationSyntax ??
            throw new InvalidOperationException("A normalized script-state property did not parse.");
    }

    private static string RenderProperty(
        ScriptStatePatchSpec spec,
        SemanticModel semanticModel,
        int position)
    {
        string exposure = RenderExposureAttribute(spec.Exposure);
        return $"{exposure}public {spec.TypeName} {spec.Name} {{ get; set; }} = " +
            $"{RenderDefault(spec, semanticModel, position)};";
    }

    private static string RenderDefault(
        ScriptStatePatchSpec spec,
        SemanticModel? semanticModel = null,
        int position = 0)
    {
        if (spec.TypeKind == ScriptStateTypeKind.String)
        {
            return spec.DefaultValue.ValueKind == JsonValueKind.Null
                ? "null"
                : Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(
                    spec.DefaultValue.GetString()!,
                    quote: true);
        }

        if (spec.TypeKind == ScriptStateTypeKind.Enum)
        {
            string enumValue = spec.DefaultValue.GetString() ?? string.Empty;
            return long.TryParse(
                    enumValue,
                    System.Globalization.NumberStyles.Integer,
                    System.Globalization.CultureInfo.InvariantCulture,
                    out long numericValue)
                ? $"new {spec.TypeName}({numericValue}L)"
                : $"{spec.TypeName}.{enumValue}";
        }

        if (spec.TypeKind is ScriptStateTypeKind.Name or ScriptStateTypeKind.Text)
        {
            string text = Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(
                spec.DefaultValue.GetString()!,
                quote: true);
            return $"new {spec.TypeName}({text})";
        }

        if (spec.TypeKind is ScriptStateTypeKind.Object or ScriptStateTypeKind.Class)
        {
            return "default";
        }

        if (spec.TypeKind is ScriptStateTypeKind.SoftObject or ScriptStateTypeKind.SoftClass)
        {
            string path = spec.DefaultValue.GetString() ?? string.Empty;
            return path.Length == 0
                ? "default"
                : $"new {spec.TypeName}(" +
                    Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(path, quote: true) + ")";
        }

        if (spec.TypeKind is ScriptStateTypeKind.Array or ScriptStateTypeKind.Set or ScriptStateTypeKind.Map)
        {
            TypeSyntax collectionSyntax = SyntaxFactory.ParseTypeName(spec.TypeName);
            ITypeSymbol? collectionSymbol = semanticModel?.GetSpeculativeTypeInfo(
                position,
                collectionSyntax,
                SpeculativeBindingOption.BindAsTypeOrNamespace).Type;
            string[] typeArguments;
            ITypeSymbol[] elementSymbols;
            if (collectionSymbol is INamedTypeSymbol namedCollection)
            {
                string[] explicitArguments = GetCollectionTypeArguments(collectionSyntax);
                typeArguments = explicitArguments.Length == namedCollection.TypeArguments.Length
                    ? explicitArguments
                    : namedCollection.TypeArguments
                        .Select(static argument => argument.ToDisplayString(SymbolDisplayFormat.FullyQualifiedFormat)
                            .Replace("global::", string.Empty, StringComparison.Ordinal))
                        .ToArray();
                elementSymbols = namedCollection.TypeArguments.ToArray();
            }
            else
            {
                typeArguments = GetCollectionTypeArguments(collectionSyntax);
                elementSymbols = [];
            }
            if (spec.TypeKind == ScriptStateTypeKind.Map)
            {
                if (typeArguments.Length != 2)
                    throw new InvalidOperationException("A map state requires key and value types.");
                string entries = string.Join(", ", spec.DefaultValue.EnumerateArray().Select(entry =>
                    $"{{ {RenderCollectionLeafDefault(entry.GetProperty("key"), typeArguments[0],
                        elementSymbols.Length > 0 ? elementSymbols[0] : null)}, " +
                    $"{RenderCollectionLeafDefault(entry.GetProperty("value"), typeArguments[1],
                        elementSymbols.Length > 1 ? elementSymbols[1] : null)} }}"));
                return $"new global::System.Collections.Generic.Dictionary<{typeArguments[0]}, {typeArguments[1]}> {{ {entries} }}";
            }
            string elementType = typeArguments.Length == 1 ? typeArguments[0] : throw new InvalidOperationException("A collection state requires one element type.");
            string values = string.Join(", ", spec.DefaultValue.EnumerateArray()
                .Select(item => RenderCollectionLeafDefault(
                    item,
                    elementType,
                    elementSymbols.Length == 1 ? elementSymbols[0] : null)));
            string implementation = spec.TypeKind == ScriptStateTypeKind.Set
                ? "global::System.Collections.Generic.HashSet"
                : "global::System.Collections.Generic.List";
            return $"new {implementation}<{elementType}> {{ {values} }}";
        }

        if (spec.TypeKind == ScriptStateTypeKind.Struct)
        {
            if (spec.DefaultValue.TryGetProperty("pitch", out JsonElement pitch) &&
                spec.DefaultValue.TryGetProperty("yaw", out JsonElement yaw) &&
                spec.DefaultValue.TryGetProperty("roll", out JsonElement roll))
            {
                return $"new {spec.TypeName}({pitch.GetRawText()}d, {yaw.GetRawText()}d, {roll.GetRawText()}d)";
            }
            if (spec.DefaultValue.TryGetProperty("rotation", out JsonElement rotation) &&
                spec.DefaultValue.TryGetProperty("translation", out JsonElement translation) &&
                spec.DefaultValue.TryGetProperty("scale3D", out JsonElement scale))
            {
                string quaternion =
                    $"new global::Finare.Unreal.UnrealQuaternion(" +
                    $"{rotation.GetProperty("x").GetRawText()}d, " +
                    $"{rotation.GetProperty("y").GetRawText()}d, " +
                    $"{rotation.GetProperty("z").GetRawText()}d, " +
                    $"{rotation.GetProperty("w").GetRawText()}d)";
                string vector(JsonElement value) =>
                    $"new global::Finare.Unreal.UnrealVector(" +
                    $"{value.GetProperty("x").GetRawText()}d, " +
                    $"{value.GetProperty("y").GetRawText()}d, " +
                    $"{value.GetProperty("z").GetRawText()}d)";
                return $"new {spec.TypeName}({quaternion}, {vector(translation)}, {vector(scale)})";
            }
            string x = spec.DefaultValue.GetProperty("x").GetRawText();
            string y = spec.DefaultValue.GetProperty("y").GetRawText();
            string z = spec.DefaultValue.GetProperty("z").GetRawText();
            return $"new {spec.TypeName}({x}d, {y}d, {z}d)";
        }

        string value = spec.DefaultValue.GetRawText();
        string type = spec.TypeName.Replace("global::", string.Empty, StringComparison.Ordinal).Trim();
        return type switch
        {
            "float" or "System.Single" => value + "f",
            "double" or "System.Double" => value + "d",
            "decimal" or "System.Decimal" => value + "m",
            "uint" or "System.UInt32" => value + "u",
            "long" or "System.Int64" => value + "L",
            "ulong" or "System.UInt64" => value + "UL",
            _ => value,
        };
    }

    private static string[] GetCollectionTypeArguments(TypeSyntax syntax)
    {
        GenericNameSyntax? generic = syntax.DescendantNodesAndSelf()
            .OfType<GenericNameSyntax>()
            .FirstOrDefault();
        if (generic is null)
        {
            return [];
        }
        return generic.TypeArgumentList.Arguments
            .Select(static argument => argument.ToString())
            .ToArray();
    }

    private static string RenderCollectionLeafDefault(
        JsonElement value,
        string typeName,
        ITypeSymbol? resolvedType)
    {
        if (resolvedType is INamedTypeSymbol named && value.ValueKind == JsonValueKind.Null)
            for (INamedTypeSymbol? current = named; current is not null; current = current.BaseType)
                if (current.ToDisplayString() == "Finare.Unreal.UnrealObject") return "null";
        string normalizedType = (resolvedType?.ToDisplayString(SymbolDisplayFormat.FullyQualifiedFormat) ?? typeName)
            .Replace("global::", string.Empty, StringComparison.Ordinal)
            .Trim();
        if (normalizedType is "string" or "System.String")
        {
            return value.ValueKind == JsonValueKind.String
                ? Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(value.GetString()!, quote: true)
                : throw new InvalidOperationException("A string collection default must be a JSON string.");
        }
        if (normalizedType is "bool" or "System.Boolean")
        {
            return value.ValueKind is JsonValueKind.True or JsonValueKind.False
                ? value.GetRawText()
                : throw new InvalidOperationException("A boolean collection default is invalid.");
        }
        if (normalizedType is "byte" or "System.Byte" or "int" or "System.Int32" or
            "long" or "System.Int64" or "float" or "System.Single" or
            "double" or "System.Double")
        {
            if (value.ValueKind != JsonValueKind.Number)
                throw new InvalidOperationException("A numeric collection default is invalid.");
            string suffix = normalizedType switch
            {
                "long" or "System.Int64" => "L",
                "float" or "System.Single" => "f",
                "double" or "System.Double" => "d",
                _ => string.Empty,
            };
            return value.GetRawText() + suffix;
        }
        if (normalizedType is "Finare.Unreal.UnrealName" or
            "Finare.Unreal.UnrealText")
        {
            if (value.ValueKind != JsonValueKind.String)
                throw new InvalidOperationException("A name/text collection default must be a JSON string.");
            string escaped = Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(
                value.GetString()!, quote: true);
            return $"new {typeName}({escaped})";
        }
        if (normalizedType is "Finare.Unreal.UnrealSoftObjectHandle" or
            "Finare.Unreal.UnrealSoftClassHandle")
        {
            if (value.ValueKind != JsonValueKind.String)
                throw new InvalidOperationException("A soft reference collection default must be a JSON string.");
            string path = value.GetString()!;
            return path.Length == 0
                ? "default"
                : $"new {typeName}(" +
                    Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(path, quote: true) + ")";
        }
        if (normalizedType is "Finare.Unreal.UnrealObjectHandle" or
            "Finare.Unreal.UnrealClassHandle")
        {
            return value.ValueKind == JsonValueKind.Null
                ? "default"
                : throw new InvalidOperationException("An object collection default must be null.");
        }
        if (normalizedType == "Finare.Unreal.UnrealVector" &&
            value.ValueKind == JsonValueKind.Object)
        {
            return $"new {typeName}({RenderDouble(value, "x")}, {RenderDouble(value, "y")}, {RenderDouble(value, "z")})";
        }
        if (normalizedType == "Finare.Unreal.UnrealRotator" &&
            value.ValueKind == JsonValueKind.Object)
        {
            return $"new {typeName}({RenderDouble(value, "pitch")}, {RenderDouble(value, "yaw")}, {RenderDouble(value, "roll")})";
        }
        if (normalizedType == "Finare.Unreal.UnrealTransform" &&
            value.ValueKind == JsonValueKind.Object)
        {
            JsonElement rotation = value.GetProperty("rotation");
            JsonElement translation = value.GetProperty("translation");
            JsonElement scale = value.GetProperty("scale3D");
            string quaternion =
                $"new global::Finare.Unreal.UnrealQuaternion({RenderDouble(rotation, "x")}, " +
                $"{RenderDouble(rotation, "y")}, {RenderDouble(rotation, "z")}, {RenderDouble(rotation, "w")})";
            string vector(JsonElement vectorValue) =>
                $"new global::Finare.Unreal.UnrealVector({RenderDouble(vectorValue, "x")}, " +
                $"{RenderDouble(vectorValue, "y")}, {RenderDouble(vectorValue, "z")})";
            return $"new {typeName}({quaternion}, {vector(translation)}, {vector(scale)})";
        }
        if (value.ValueKind == JsonValueKind.String)
        {
            string enumValue = value.GetString()!;
            if (long.TryParse(enumValue,
                    System.Globalization.NumberStyles.Integer,
                    System.Globalization.CultureInfo.InvariantCulture,
                    out long numericValue))
            {
                return $"new {typeName}({numericValue.ToString(System.Globalization.CultureInfo.InvariantCulture)}L)";
            }
            if (Microsoft.CodeAnalysis.CSharp.SyntaxFacts.IsValidIdentifier(enumValue))
                return $"{typeName}.{enumValue}";
        }
        throw new InvalidOperationException(
            $"Collection default for '{typeName}' is not a supported scalar literal.");
    }

    private static string RenderDouble(JsonElement value, string propertyName)
    {
        JsonElement component = value.GetProperty(propertyName);
        if (component.ValueKind != JsonValueKind.Number || !component.TryGetDouble(out double number) ||
            !double.IsFinite(number))
            throw new InvalidOperationException($"Collection struct component '{propertyName}' is invalid.");
        return number.ToString("R", System.Globalization.CultureInfo.InvariantCulture) + "d";
    }

    private static SyntaxList<AttributeListSyntax> RemoveExposureAttributes(
        SyntaxList<AttributeListSyntax> lists)
    {
        var result = new List<AttributeListSyntax>();
        foreach (AttributeListSyntax list in lists)
        {
            AttributeSyntax[] retained = list.Attributes
                .Where(static attribute => !IsExposeAttribute(attribute.Name.ToString()))
                .ToArray();
            if (retained.Length > 0)
            {
                result.Add(list.WithAttributes(SyntaxFactory.SeparatedList(retained)));
            }
        }

        return SyntaxFactory.List(result);
    }

    private static AttributeListSyntax? CreateExposureAttribute(ScriptExposure exposure)
    {
        string text = RenderExposureAttribute(exposure);
        if (text.Length == 0)
        {
            return null;
        }

        PropertyDeclarationSyntax property = SyntaxFactory.ParseMemberDeclaration(
            $"{text}public int __State {{ get; set; }}") as PropertyDeclarationSyntax ??
            throw new InvalidOperationException("A rendered exposure attribute did not parse.");
        return property.AttributeLists.Single();
    }

    private static string RenderExposureAttribute(ScriptExposure exposure)
    {
        var arguments = new List<string>();
        if (exposure.InstanceEditable)
        {
            arguments.Add("InstanceEditable = true");
        }

        if (exposure.SaveGame)
        {
            arguments.Add("SaveGame = true");
        }

        if (exposure.Replicated)
        {
            arguments.Add("Replicated = true");
        }

        if (exposure.ReplicationCondition != global::Finare.ReplicationCondition.None)
            arguments.Add($"ReplicationCondition = global::Finare.ReplicationCondition.{exposure.ReplicationCondition}");

        if (exposure.Category is not null)
        {
            arguments.Add("Category = " + Microsoft.CodeAnalysis.CSharp.SymbolDisplay.FormatLiteral(
                exposure.Category,
                quote: true));
        }

        return arguments.Count == 0
            ? string.Empty
            : $"[Finare.Expose({string.Join(", ", arguments)})] ";
    }

    private static bool IsExposeAttribute(string name) =>
        name is "Expose" or "ExposeAttribute" or "Finare.Expose" or
        "Finare.ExposeAttribute" or "global::Finare.Expose" or
        "global::Finare.ExposeAttribute";

    private static CSharpSourceDocument CreatePatchedSource(
        CSharpSourceDocument source,
        SyntaxNode patchedRoot,
        IdentitySidecarDocument? effectiveSidecar,
        IReadOnlyList<UpdatePlan> updates,
        IReadOnlyList<FunctionUpdatePlan> functionUpdates)
    {
        string patchedText = patchedRoot.ToFullString();
        if (effectiveSidecar is null)
        {
            return new CSharpSourceDocument(source.LogicalPath, patchedText);
        }

        CSharpIdentityPin[] statePins = updates.Select(update =>
        {
            PropertyDeclarationSyntax property = GetAnnotatedNode<PropertyDeclarationSyntax>(
                patchedRoot,
                StateAnnotationKind,
                update.State.Id);
            return new CSharpIdentityPin(
                update.State.Id,
                "state",
                RoslynSourceSpan.FromNode(property, source.LogicalPath));
        }).ToArray();
        CSharpIdentityPin[] functionPins = functionUpdates
            .Where(update => effectiveSidecar.Entries.Any(entry =>
                entry.Id == update.Location.Function.Id &&
                entry.Kind == "function"))
            .Select(update =>
        {
            MethodDeclarationSyntax method = GetAnnotatedNode<MethodDeclarationSyntax>(
                patchedRoot,
                FunctionAnnotationKind,
                update.Location.Function.Id);
            return new CSharpIdentityPin(
                update.Location.Function.Id,
                "function",
                RoslynSourceSpan.FromNode(method, source.LogicalPath));
        }).ToArray();
        return new CSharpSourceDocument(
            source.LogicalPath,
            patchedText,
            effectiveSidecar,
            statePins.Concat(functionPins));
    }

}
