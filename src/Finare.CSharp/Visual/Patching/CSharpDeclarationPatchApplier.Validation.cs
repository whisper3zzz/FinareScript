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
    private static UnifiedDiagnostic? ValidatePostconditions(
        DeclarationPatchDocument patch,
        ScriptAssetDocument before,
        ScriptAssetDocument after,
        HirCompilationUnit afterHir,
        IReadOnlyDictionary<SemanticId, StateLocation> beforeStates,
        IReadOnlyDictionary<SemanticId, FunctionLocation> beforeFunctions,
        IReadOnlySet<SemanticId> persistentFunctionIds)
    {
        var beforeAssets = before.Assets.ToDictionary(static asset => asset.Id);
        var afterAssets = after.Assets.ToDictionary(static asset => asset.Id);
        var afterStates = after.Assets
            .SelectMany(static asset => asset.States)
            .GroupBy(static state => state.Id)
            .ToDictionary(static group => group.Key, static group => group.ToArray());
        foreach (DeclarationPatchOperation operation in patch.Operations)
        {
            switch (operation)
            {
                case AddScriptAssetPatchOperation addAsset:
                    string qualifiedName = string.IsNullOrEmpty(addAsset.Asset.Namespace)
                        ? addAsset.Asset.Name
                        : $"{addAsset.Asset.Namespace}.{addAsset.Asset.Name}";
                    if (after.Assets.Count(asset =>
                            asset.QualifiedName == qualifiedName &&
                            asset.AssetPath == addAsset.Asset.AssetPath) != 1)
                    {
                        return PostconditionFailed(
                            SemanticId.FromKey(qualifiedName),
                            "added Script Asset contract");
                    }
                    break;
                case UpdateScriptAssetPatchOperation updateAsset:
                    if (!afterAssets.TryGetValue(
                            updateAsset.TargetAssetId,
                            out ScriptAssetDeclaration? updatedAsset) ||
                        updatedAsset.AssetPath != updateAsset.ReplacementAssetPath)
                    {
                        return PostconditionFailed(
                            updateAsset.TargetAssetId,
                            "updated Script Asset path and identity");
                    }
                    break;
                case UpdateScriptClassBasePatchOperation updateClassBase:
                    if (!afterAssets.TryGetValue(
                            updateClassBase.TargetAssetId,
                            out ScriptAssetDeclaration? updatedClassBaseAsset) ||
                        updatedClassBaseAsset.ClassBinding is null ||
                        updatedClassBaseAsset.ClassBinding !=
                        (updateClassBase.ExpectedClassBinding with
                        {
                            BaseClassPath = updateClassBase.ReplacementBaseClassPath,
                        }))
                    {
                        return PostconditionFailed(
                            updateClassBase.TargetAssetId,
                            "updated Script Class BaseClassPath and identity");
                    }
                    break;
                case RemoveScriptAssetPatchOperation removeAsset:
                    if (afterAssets.ContainsKey(removeAsset.TargetAssetId) ||
                        !beforeAssets.ContainsKey(removeAsset.TargetAssetId))
                    {
                        return PostconditionFailed(removeAsset.TargetAssetId, "Script Asset removal");
                    }
                    break;
                case AddScriptStatePatchOperation add:
                    if (!afterAssets.TryGetValue(add.TargetAssetId, out ScriptAssetDeclaration? asset) ||
                        asset.States.Count(state => Matches(state, add.State)) != 1)
                    {
                        return PostconditionFailed(add.TargetAssetId, "added state contract");
                    }

                    break;
                case UpdateScriptStatePatchOperation update:
                {
                    if (!beforeStates.TryGetValue(update.TargetStateId, out StateLocation? beforeStateLocation))
                    {
                        return PostconditionFailed(update.TargetStateId, "updated state contract and identity");
                    }

                    ScriptAssetDeclaration? afterStateOwner = afterAssets.GetValueOrDefault(
                        beforeStateLocation.Asset.Id);
                    if (afterStateOwner is null ||
                        !afterStateOwner.States.Any(state =>
                            state.Id == update.TargetStateId && Matches(state, update.Replacement)))
                    {
                        return PostconditionFailed(update.TargetStateId, "updated state contract and identity");
                    }

                    break;
                }
                case RemoveScriptStatePatchOperation remove:
                    if (afterStates.ContainsKey(remove.TargetStateId) ||
                        beforeAssets.Values.All(asset => asset.States.All(state => state.Id != remove.TargetStateId)))
                    {
                        return PostconditionFailed(remove.TargetStateId, "state removal");
                    }

                    break;
                case AddScriptFunctionPatchOperation addFunction:
                    if (!afterAssets.TryGetValue(
                            addFunction.TargetAssetId,
                            out ScriptAssetDeclaration? functionAsset) ||
                        functionAsset.Functions.Count(function =>
                            Matches(function, addFunction.Function)) != 1)
                    {
                        return PostconditionFailed(
                            addFunction.TargetAssetId,
                            "added visual function contract");
                    }
                    break;
                case UpdateScriptFunctionPatchOperation updateFunction:
                {
                    if (!beforeFunctions.TryGetValue(
                            updateFunction.TargetFunctionId,
                            out FunctionLocation? beforeFunctionLocation))
                    {
                        return PostconditionFailed(
                            updateFunction.TargetFunctionId,
                            "updated visual function contract");
                    }

                    ScriptAssetDeclaration? afterFunctionOwner = afterAssets.GetValueOrDefault(
                        beforeFunctionLocation.Asset.Id);
                    if (afterFunctionOwner is null ||
                        !afterFunctionOwner.Functions.Any(function =>
                            (!persistentFunctionIds.Contains(updateFunction.TargetFunctionId) ||
                                function.Id == updateFunction.TargetFunctionId) &&
                            Matches(function, updateFunction.Replacement)))
                    {
                        return PostconditionFailed(
                            updateFunction.TargetFunctionId,
                            "updated visual function contract");
                    }
                    break;
                }
                case RemoveScriptFunctionPatchOperation removeFunction:
                    if (after.Assets.SelectMany(static asset => asset.Functions)
                            .Any(function => function.Id == removeFunction.TargetFunctionId) ||
                        !before.Assets.SelectMany(static asset => asset.Functions)
                            .Any(function => function.Id == removeFunction.TargetFunctionId))
                    {
                        return PostconditionFailed(
                            removeFunction.TargetFunctionId,
                            "visual function removal");
                    }
                    break;
                case AddUnrealLifecycleHookPatchOperation addLifecycle:
                    if (!afterAssets.TryGetValue(
                            addLifecycle.TargetAssetId,
                            out ScriptAssetDeclaration? lifecycleAsset) ||
                        (lifecycleAsset.LifecycleHooks ?? []).Count(hook =>
                            MatchesLifecycle(hook, addLifecycle.Hook)) != 1)
                    {
                        return PostconditionFailed(
                            addLifecycle.TargetAssetId,
                            $"{addLifecycle.Hook} lifecycle hook");
                    }
                    break;
                case AddUnrealEventHandlerPatchOperation addEvent:
                    HirMethodDeclaration[] matchingHandlers = afterHir.Types
                        .SelectMany(static type => type.Methods)
                        .Where(method => method.Name == addEvent.Handler.Name &&
                            method.Parameters.Select(static parameter => parameter.TypeName)
                                .SequenceEqual(addEvent.Handler.Parameters.Select(
                                    static parameter => parameter.TypeName)) &&
                            method.Attributes?.Any(attribute =>
                                attribute.Name == "UnrealEvent" &&
                                attribute.Arguments.Count >= 2 &&
                                attribute.Arguments[0] == addEvent.Handler.SourceTypeName &&
                                attribute.Arguments[1] == addEvent.Handler.EventPath) == true)
                        .ToArray();
                    if (matchingHandlers.Length != 1)
                    {
                        return PostconditionFailed(
                            addEvent.TargetAssetId,
                            "visual Unreal Event Entry contract");
                    }
                    break;
            }
        }

        return null;
    }

    private static bool Matches(
        ScriptStateDeclaration state,
        ScriptStatePatchPrecondition expected) =>
        string.Equals(state.Name, expected.Name, StringComparison.Ordinal) &&
        string.Equals(state.TypeMetadataName, expected.TypeMetadataName, StringComparison.Ordinal) &&
        state.TypeKind == expected.TypeKind &&
        JsonElement.DeepEquals(state.DefaultValue, expected.DefaultValue) &&
        state.Exposure == expected.Exposure;

    private static bool Matches(ScriptStateDeclaration state, ScriptStatePatchSpec expected) =>
        string.Equals(state.Name, expected.Name, StringComparison.Ordinal) &&
        MatchesSourceType(state, expected.TypeName) &&
        state.TypeKind == expected.TypeKind &&
        JsonElement.DeepEquals(state.DefaultValue, expected.DefaultValue) &&
        state.Exposure == expected.Exposure;

    private static bool Matches(
        ScriptAssetDeclaration asset,
        ScriptAssetPatchPrecondition expected) =>
        asset.QualifiedName == expected.QualifiedName && asset.AssetPath == expected.AssetPath;

    private static bool Matches(
        ScriptFunctionDeclaration function,
        ScriptFunctionPatchPrecondition expected) =>
        function.Name == expected.Name &&
        function.ReturnTypeMetadataName == expected.ReturnTypeMetadataName &&
        function.IsStatic == expected.IsStatic &&
        function.Parameters.Count == expected.Parameters.Count &&
        function.Parameters.Zip(expected.Parameters).All(pair =>
            pair.First.Name == pair.Second.Name &&
            pair.First.TypeMetadataName == pair.Second.TypeMetadataName);

    private static bool Matches(
        ScriptFunctionDeclaration function,
        ScriptFunctionPatchSpec expected) =>
        function.Name == expected.Name &&
        MatchesSourceType(function.ReturnTypeMetadataName, expected.ReturnTypeName) &&
        function.IsStatic == expected.IsStatic &&
        function.Parameters.Count == expected.Parameters.Count &&
        function.Parameters.Zip(expected.Parameters).All(pair =>
            pair.First.Name == pair.Second.Name &&
            MatchesSourceType(pair.First.TypeMetadataName, pair.Second.TypeName));

    private static bool MatchesLifecycle(ScriptFunctionDeclaration function, string hook) =>
        hook switch
        {
            "beginPlay" => function.Name == "OnBeginPlay" &&
                function.ReturnTypeMetadataName == "System.Void" &&
                function.Parameters.Count == 0,
            "tick" => function.Name == "OnTick" &&
                function.ReturnTypeMetadataName == "System.Void" &&
                function.Parameters.Count == 1 &&
                function.Parameters[0].TypeMetadataName == "System.Single",
            "endPlay" => function.Name == "OnEndPlay" &&
                function.ReturnTypeMetadataName == "System.Void" &&
                function.Parameters.Count == 0,
            _ => false,
        };

    private static bool MatchesLifecycle(
        ScriptLifecycleHookDeclaration hook,
        string expected) => expected switch
        {
            "beginPlay" => hook.Kind == ScriptLifecycleHookKind.BeginPlay &&
                hook.ManagedName == "OnBeginPlay",
            "tick" => hook.Kind == ScriptLifecycleHookKind.Tick &&
                hook.ManagedName == "OnTick",
            "endPlay" => hook.Kind == ScriptLifecycleHookKind.EndPlay &&
                hook.ManagedName == "OnEndPlay",
            _ => false,
        };

    private static bool MatchesSourceType(ScriptStateDeclaration state, string sourceTypeName)
    {
        string sourceName = sourceTypeName.Replace("global::", string.Empty, StringComparison.Ordinal).Trim();
        IReadOnlyDictionary<string, string> aliases = new Dictionary<string, string>(StringComparer.Ordinal)
        {
            ["bool"] = "System.Boolean",
            ["byte"] = "System.Byte",
            ["sbyte"] = "System.SByte",
            ["short"] = "System.Int16",
            ["ushort"] = "System.UInt16",
            ["int"] = "System.Int32",
            ["uint"] = "System.UInt32",
            ["long"] = "System.Int64",
            ["ulong"] = "System.UInt64",
            ["float"] = "System.Single",
            ["double"] = "System.Double",
            ["decimal"] = "System.Decimal",
            ["string"] = "System.String",
        };
        string metadataName = aliases.GetValueOrDefault(sourceName, sourceName);
        return string.Equals(state.TypeMetadataName, metadataName, StringComparison.Ordinal) ||
            string.Equals(state.TypeDisplayName, sourceName, StringComparison.Ordinal) ||
            (!sourceName.Contains('.', StringComparison.Ordinal) &&
                state.TypeMetadataName.EndsWith('.' + sourceName, StringComparison.Ordinal)) ||
            IsAliasedCollectionType(state, sourceName);
    }

    private static bool IsAliasedCollectionType(
        ScriptStateDeclaration state,
        string sourceName) =>
        !sourceName.Contains('.', StringComparison.Ordinal) &&
        sourceName.IndexOf('<') < 0 &&
        state.TypeKind is ScriptStateTypeKind.Array or ScriptStateTypeKind.Set or ScriptStateTypeKind.Map &&
        state.UnrealType?.Kind switch
        {
            ScriptFunctionValueTypeKind.Array => state.TypeMetadataName.StartsWith(
                "System.Collections.Generic.IReadOnlyList<", StringComparison.Ordinal),
            ScriptFunctionValueTypeKind.Set => state.TypeMetadataName.StartsWith(
                "System.Collections.Generic.IReadOnlySet<", StringComparison.Ordinal),
            ScriptFunctionValueTypeKind.Map => state.TypeMetadataName.StartsWith(
                "System.Collections.Generic.IReadOnlyDictionary<", StringComparison.Ordinal),
            _ => false,
        };

    private static bool MatchesSourceType(string metadataTypeName, string sourceTypeName)
    {
        string sourceName = sourceTypeName.Replace("global::", string.Empty, StringComparison.Ordinal).Trim();
        IReadOnlyDictionary<string, string> aliases = new Dictionary<string, string>(StringComparer.Ordinal)
        {
            ["void"] = "System.Void",
            ["bool"] = "System.Boolean",
            ["byte"] = "System.Byte",
            ["sbyte"] = "System.SByte",
            ["short"] = "System.Int16",
            ["ushort"] = "System.UInt16",
            ["int"] = "System.Int32",
            ["uint"] = "System.UInt32",
            ["long"] = "System.Int64",
            ["ulong"] = "System.UInt64",
            ["float"] = "System.Single",
            ["double"] = "System.Double",
            ["decimal"] = "System.Decimal",
            ["string"] = "System.String",
        };
        string metadataName = aliases.GetValueOrDefault(sourceName, sourceName);
        return metadataTypeName == metadataName ||
            (!sourceName.Contains('.', StringComparison.Ordinal) &&
                metadataTypeName.EndsWith('.' + sourceName, StringComparison.Ordinal));
    }

    private static bool TryValidateAssetSpec(
        ScriptAssetPatchSpec spec,
        SourceSpan span,
        out UnifiedDiagnostic? failure)
    {
        if (!SyntaxFacts.IsValidIdentifier(spec.Name) ||
            SyntaxFacts.GetKeywordKind(spec.Name) != SyntaxKind.None)
        {
            failure = InvalidReplacement(
                $"'{spec.Name}' is not a valid C# Script Asset type name.",
                span);
            return false;
        }
        if (spec.Namespace.Length > 0 && spec.Namespace.Split('.').Any(segment =>
                !SyntaxFacts.IsValidIdentifier(segment) ||
                SyntaxFacts.GetKeywordKind(segment) != SyntaxKind.None))
        {
            failure = InvalidReplacement(
                $"'{spec.Namespace}' is not a valid C# namespace.",
                span);
            return false;
        }
        if (spec.BaseTypeName is not null &&
            SyntaxFactory.ParseTypeName(spec.BaseTypeName).ContainsDiagnostics)
        {
            failure = InvalidReplacement(
                $"'{spec.BaseTypeName}' is not valid C# base-type syntax.",
                span);
            return false;
        }
        if (spec.IncludeActorLifecycle && spec.BaseTypeName is not null &&
            !spec.BaseTypeName.EndsWith("UnrealActorScript", StringComparison.Ordinal) &&
            !spec.BaseTypeName.EndsWith("UnrealActorComponentScript", StringComparison.Ordinal))
        {
            failure = InvalidReplacement(
                "Lifecycle hooks require UnrealActorScript or UnrealActorComponentScript as the Script Asset base type.",
                span);
            return false;
        }
        failure = null;
        return true;
    }

    private static bool TryValidateFunctionSpec(
        ScriptFunctionPatchSpec spec,
        SourceSpan span,
        out UnifiedDiagnostic? failure)
    {
        if (!SyntaxFacts.IsValidIdentifier(spec.Name) ||
            SyntaxFacts.GetKeywordKind(spec.Name) != SyntaxKind.None)
        {
            failure = InvalidReplacement(
                $"'{spec.Name}' is not a valid C# function name.",
                span);
            return false;
        }
        TypeSyntax returnType = SyntaxFactory.ParseTypeName(spec.ReturnTypeName);
        if (returnType.ContainsDiagnostics || !CanCreateDefaultFunctionBody(spec.ReturnTypeName))
        {
            failure = InvalidReplacement(
                $"'{spec.ReturnTypeName}' is not a supported authoring return type. " +
                "Use void, bool, an integer scalar, float, double, decimal, or string.",
                span);
            return false;
        }
        if (spec.Parameters.Count > 16)
        {
            failure = InvalidReplacement(
                "A visually authored function supports at most 16 parameters.",
                span);
            return false;
        }
        foreach (ScriptFunctionParameterPatchSpec parameter in spec.Parameters)
        {
            if (!SyntaxFacts.IsValidIdentifier(parameter.Name) ||
                SyntaxFacts.GetKeywordKind(parameter.Name) != SyntaxKind.None ||
                SyntaxFactory.ParseTypeName(parameter.TypeName).ContainsDiagnostics)
            {
                failure = InvalidReplacement(
                    $"Function parameter '{parameter.TypeName} {parameter.Name}' is not valid C# syntax.",
                    span);
                return false;
            }
        }
        failure = null;
        return true;
    }

    private static bool CanCreateDefaultFunctionBody(string returnTypeName)
    {
        string type = returnTypeName.Replace("global::", string.Empty, StringComparison.Ordinal).Trim();
        return type is "void" or "bool" or "System.Boolean" or
            "byte" or "System.Byte" or "sbyte" or "System.SByte" or
            "short" or "System.Int16" or "ushort" or "System.UInt16" or
            "int" or "System.Int32" or "uint" or "System.UInt32" or
            "long" or "System.Int64" or "ulong" or "System.UInt64" or
            "float" or "System.Single" or "double" or "System.Double" or
            "decimal" or "System.Decimal" or "string" or "System.String";
    }

    private static bool TryValidateSpec(
        ScriptStatePatchSpec spec,
        SourceSpan span,
        out UnifiedDiagnostic? failure)
    {
        if (!SyntaxFacts.IsValidIdentifier(spec.Name))
        {
            failure = InvalidReplacement($"'{spec.Name}' is not a valid C# identifier.", span);
            return false;
        }

        TypeSyntax type = SyntaxFactory.ParseTypeName(spec.TypeName);
        if (type.ContainsDiagnostics)
        {
            failure = InvalidReplacement($"'{spec.TypeName}' is not valid C# type syntax.", span);
            return false;
        }

        if (spec.TypeKind == ScriptStateTypeKind.Enum &&
            !SyntaxFacts.IsValidIdentifier(spec.DefaultValue.GetString()!) &&
            !long.TryParse(
                spec.DefaultValue.GetString(),
                System.Globalization.NumberStyles.Integer,
                System.Globalization.CultureInfo.InvariantCulture,
                out _))
        {
            failure = InvalidReplacement("The enum default is not a valid member name or integral Unreal value.", span);
            return false;
        }

        failure = null;
        return true;
    }

    private static bool TryValidateEventHandler(
        UnrealEventHandlerPatchSpec spec,
        SourceSpan span,
        out UnifiedDiagnostic? failure)
    {
        if (!SyntaxFacts.IsValidIdentifier(spec.Name) ||
            SyntaxFacts.GetKeywordKind(spec.Name) != SyntaxKind.None)
        {
            failure = InvalidReplacement(
                $"'{spec.Name}' is not a valid C# event-handler identifier.",
                span);
            return false;
        }
        if (SyntaxFactory.ParseTypeName(spec.SourceTypeName).ContainsDiagnostics)
        {
            failure = InvalidReplacement(
                $"'{spec.SourceTypeName}' is not valid C# wrapper type syntax.",
                span);
            return false;
        }
        if (!spec.EventPath.StartsWith("/Script/", StringComparison.Ordinal) ||
            !spec.EventPath.Contains(':', StringComparison.Ordinal))
        {
            failure = InvalidReplacement(
                $"'{spec.EventPath}' is not a canonical reflected UE event path.",
                span);
            return false;
        }
        if (spec.SourceMember is not null &&
            (!SyntaxFacts.IsValidIdentifier(spec.SourceMember) ||
                SyntaxFacts.GetKeywordKind(spec.SourceMember) != SyntaxKind.None))
        {
            failure = InvalidReplacement(
                $"'{spec.SourceMember}' is not a valid C# event-source member name.",
                span);
            return false;
        }
        foreach (UnrealEventHandlerParameterPatchSpec parameter in spec.Parameters)
        {
            if (!SyntaxFacts.IsValidIdentifier(parameter.Name) ||
                SyntaxFacts.GetKeywordKind(parameter.Name) != SyntaxKind.None ||
                SyntaxFactory.ParseTypeName(parameter.TypeName).ContainsDiagnostics)
            {
                failure = InvalidReplacement(
                    $"Event parameter '{parameter.TypeName} {parameter.Name}' is not valid C# syntax.",
                    span);
                return false;
            }
        }
        failure = null;
        return true;
    }

    private static UnifiedDiagnostic? ValidateFinalContracts(
        ScriptAssetDocument document,
        IReadOnlyList<AssetAddPlan> assetAdds,
        IReadOnlyList<AssetUpdatePlan> assetUpdates,
        IReadOnlyList<ClassBaseUpdatePlan> classBaseUpdates,
        IReadOnlyList<AssetRemovePlan> assetRemoves,
        IReadOnlyList<AddPlan> adds,
        IReadOnlyList<EventAddPlan> eventAdds,
        IReadOnlyList<UpdatePlan> updates,
        IReadOnlyList<RemovePlan> removes,
        IReadOnlyList<FunctionAddPlan> functionAdds,
        IReadOnlyList<FunctionUpdatePlan> functionUpdates,
        IReadOnlyList<FunctionRemovePlan> functionRemoves,
        IReadOnlyList<LifecycleAddPlan> lifecycleAdds)
    {
        IReadOnlySet<SemanticId> removedAssetIds = assetRemoves
            .Select(static remove => remove.Asset.Id)
            .ToHashSet();
        SemanticId? conflictingRemovedAsset = adds.Select(static add => add.Asset.Id)
            .Concat(updates.Select(static update => update.Asset.Id))
            .Concat(classBaseUpdates.Select(static update => update.Asset.Id))
            .Concat(removes.Select(static remove => remove.Asset.Id))
            .Concat(eventAdds.Select(static add => add.Asset.Id))
            .Concat(functionAdds.Select(static add => add.Asset.Id))
            .Concat(functionUpdates.Select(static update => update.Location.Asset.Id))
            .Concat(functionRemoves.Select(static remove => remove.Location.Asset.Id))
            .Concat(lifecycleAdds.Select(static add => add.Asset.Id))
            .FirstOrDefault(removedAssetIds.Contains);
        if (conflictingRemovedAsset is { IsEmpty: false })
        {
            return InvalidReplacement(
                "A Script Asset cannot be removed and edited in the same declaration transaction.",
                document.Assets.Single(asset => asset.Id == conflictingRemovedAsset.Value).Span);
        }

        IReadOnlyDictionary<SemanticId, AssetUpdatePlan> assetUpdatesById = assetUpdates
            .ToDictionary(static update => update.Asset.Id);
        string[] finalAssetPaths = document.Assets
            .Where(asset => !removedAssetIds.Contains(asset.Id))
            .Select(asset => assetUpdatesById.TryGetValue(asset.Id, out AssetUpdatePlan? update)
                ? update.ReplacementAssetPath
                : asset.AssetPath)
            .Concat(assetAdds.Select(static add => add.Asset.AssetPath))
            .ToArray();
        string? duplicateAssetPath = finalAssetPaths
            .GroupBy(static path => path, StringComparer.Ordinal)
            .FirstOrDefault(static group => group.Count() > 1)
            ?.Key;
        if (duplicateAssetPath is not null)
        {
            return InvalidReplacement(
                $"The declaration transaction would contain duplicate Script Asset path " +
                $"'{duplicateAssetPath}'.",
                SourceSpan.Unknown("<declaration-patch>"));
        }
        string[] finalQualifiedNames = document.Assets
            .Where(asset => !removedAssetIds.Contains(asset.Id))
            .Select(static asset => asset.QualifiedName)
            .Concat(assetAdds.Select(add => string.IsNullOrEmpty(add.Asset.Namespace)
                ? add.Asset.Name
                : $"{add.Asset.Namespace}.{add.Asset.Name}"))
            .ToArray();
        string? duplicateQualifiedName = finalQualifiedNames
            .GroupBy(static name => name, StringComparer.Ordinal)
            .FirstOrDefault(static group => group.Count() > 1)
            ?.Key;
        if (duplicateQualifiedName is not null)
        {
            return InvalidReplacement(
                $"The declaration transaction would contain duplicate C# type " +
                $"'{duplicateQualifiedName}'.",
                SourceSpan.Unknown("<declaration-patch>"));
        }

        IReadOnlyDictionary<SemanticId, UpdatePlan> updatesById = updates.ToDictionary(
            static update => update.State.Id);
        IReadOnlySet<SemanticId> removedIds = removes
            .Select(static remove => remove.State.Id)
            .ToHashSet();
        IReadOnlyDictionary<SemanticId, FunctionUpdatePlan> functionUpdatesById = functionUpdates
            .ToDictionary(static update => update.Location.Function.Id);
        IReadOnlySet<SemanticId> removedFunctionIds = functionRemoves
            .Select(static remove => remove.Location.Function.Id)
            .ToHashSet();
        foreach (ScriptAssetDeclaration asset in document.Assets.Where(
                     asset => !removedAssetIds.Contains(asset.Id)))
        {
            string[] finalNames = asset.States
                .Where(state => !removedIds.Contains(state.Id))
                .Select(state => updatesById.TryGetValue(state.Id, out UpdatePlan? update)
                    ? update.Replacement.Name
                    : state.Name)
                .Concat(adds.Where(add => add.Asset.Id == asset.Id).Select(static add => add.State.Name))
                .ToArray();
            string? duplicateName = finalNames
                .GroupBy(static name => name, StringComparer.Ordinal)
                .FirstOrDefault(static group => group.Count() > 1)
                ?.Key;
            if (duplicateName is not null)
            {
                return InvalidReplacement(
                    $"Script asset '{asset.QualifiedName}' would contain duplicate state " +
                    $"name '{duplicateName}'.",
                    asset.Span);
            }
            string? duplicateFunction = asset.Functions
                .Where(function => !removedFunctionIds.Contains(function.Id))
                .Select(function => functionUpdatesById.TryGetValue(
                        function.Id,
                        out FunctionUpdatePlan? update)
                    ? update.Replacement.Name
                    : function.Name)
                .Concat((asset.LifecycleHooks ?? [])
                    .Select(static hook => hook.ManagedName))
                .Concat(functionAdds
                    .Where(add => add.Asset.Id == asset.Id)
                    .Select(static add => add.Function.Name))
                .Concat(eventAdds
                    .Where(add => add.Asset.Id == asset.Id)
                    .Select(static add => add.Handler.Name))
                .Concat(lifecycleAdds
                    .Where(add => add.Asset.Id == asset.Id)
                    .Select(static add => LifecycleMethodName(add.Hook)))
                .GroupBy(static name => name, StringComparer.Ordinal)
                .FirstOrDefault(static group => group.Count() > 1)
                ?.Key;
            if (duplicateFunction is not null)
            {
                return InvalidReplacement(
                    $"Script asset '{asset.QualifiedName}' would contain duplicate visual " +
                    $"function name '{duplicateFunction}'.",
                    asset.Span);
            }
        }

        return null;
    }

    private static string LifecycleMethodName(string hook) => hook switch
    {
        "beginPlay" => "OnBeginPlay",
        "tick" => "OnTick",
        "endPlay" => "OnEndPlay",
        _ => throw new InvalidOperationException($"Unsupported lifecycle hook '{hook}'."),
    };

    private static bool TryResolveStateLocations(
        IReadOnlyList<StateLocation> locations,
        IReadOnlyDictionary<string, RewriteContext> contexts,
        out IReadOnlyDictionary<SemanticId, StateLocation> resolved,
        out UnifiedDiagnostic? failure)
    {
        var result = new Dictionary<SemanticId, StateLocation>();
        foreach (IGrouping<SemanticId, StateLocation> group in locations.GroupBy(
                     static location => location.State.Id))
        {
            StateLocation[] candidates = group.ToArray();
            string spanKey = SpanKey(candidates[0].State.Span);
            if (candidates.Any(candidate =>
                    !string.Equals(SpanKey(candidate.State.Span), spanKey, StringComparison.Ordinal)))
            {
                failure = InvalidReplacement(
                    $"State identity '{group.Key}' resolves to multiple source declarations; the declaration owner is ambiguous.",
                    candidates[0].State.Span);
                resolved = result;
                return false;
            }

            if (!contexts.TryGetValue(candidates[0].State.Span.FilePath, out RewriteContext? context))
            {
                failure = MissingSyntax(group.Key, candidates[0].State.Span, "script state property source");
                resolved = result;
                return false;
            }

            PropertyDeclarationSyntax[] syntax = context.Root.DescendantNodes()
                .OfType<PropertyDeclarationSyntax>()
                .Where(property => RoslynSourceSpan.FromNode(
                    property,
                    candidates[0].State.Span.FilePath) == candidates[0].State.Span)
                .ToArray();
            if (syntax.Length != 1)
            {
                failure = MissingSyntax(group.Key, candidates[0].State.Span, "script state property");
                resolved = result;
                return false;
            }

            IPropertySymbol? symbol = context.SemanticModel.GetDeclaredSymbol(syntax[0]);
            INamedTypeSymbol? containingType = symbol?.ContainingType;
            if (containingType is null)
            {
                failure = InvalidReplacement(
                    $"State identity '{group.Key}' has no Roslyn declaration owner.",
                    candidates[0].State.Span);
                resolved = result;
                return false;
            }

            string ownerName = GetMetadataName(containingType);
            StateLocation[] ownerLocations = candidates
                .Where(candidate => string.Equals(
                    candidate.Asset.QualifiedName,
                    ownerName,
                    StringComparison.Ordinal))
                .ToArray();
            if (ownerLocations.Length != 1)
            {
                failure = InvalidReplacement(
                    $"State identity '{group.Key}' source owner '{ownerName}' does not map to exactly one Script Asset projection.",
                    candidates[0].State.Span);
                resolved = result;
                return false;
            }

            result.Add(group.Key, ownerLocations[0]);
        }

        resolved = result;
        failure = null;
        return true;
    }

    private static bool TryResolveFunctionLocations(
        IReadOnlyList<FunctionLocation> locations,
        IReadOnlyDictionary<string, RewriteContext> contexts,
        out IReadOnlyDictionary<SemanticId, FunctionLocation> resolved,
        out UnifiedDiagnostic? failure)
    {
        var result = new Dictionary<SemanticId, FunctionLocation>();
        foreach (IGrouping<SemanticId, FunctionLocation> group in locations.GroupBy(
                     static location => location.Function.Id))
        {
            FunctionLocation[] candidates = group.ToArray();
            string spanKey = SpanKey(candidates[0].Method.Span);
            if (candidates.Any(candidate =>
                    !string.Equals(SpanKey(candidate.Method.Span), spanKey, StringComparison.Ordinal)))
            {
                failure = InvalidReplacement(
                    $"Function identity '{group.Key}' resolves to multiple source declarations; the declaration owner is ambiguous.",
                    candidates[0].Method.Span);
                resolved = result;
                return false;
            }

            if (!contexts.TryGetValue(candidates[0].Method.Span.FilePath, out RewriteContext? context))
            {
                failure = MissingSyntax(group.Key, candidates[0].Method.Span, "script function source");
                resolved = result;
                return false;
            }

            MethodDeclarationSyntax[] syntax = context.Root.DescendantNodes()
                .OfType<MethodDeclarationSyntax>()
                .Where(method => RoslynSourceSpan.FromNode(
                    method,
                    candidates[0].Method.Span.FilePath) == candidates[0].Method.Span)
                .ToArray();
            if (syntax.Length != 1)
            {
                failure = MissingSyntax(group.Key, candidates[0].Method.Span, "script function method");
                resolved = result;
                return false;
            }

            IMethodSymbol? symbol = context.SemanticModel.GetDeclaredSymbol(syntax[0]);
            INamedTypeSymbol? containingType = symbol?.ContainingType;
            if (containingType is null)
            {
                failure = InvalidReplacement(
                    $"Function identity '{group.Key}' has no Roslyn declaration owner.",
                    candidates[0].Method.Span);
                resolved = result;
                return false;
            }

            string ownerName = GetMetadataName(containingType);
            FunctionLocation[] ownerLocations = candidates
                .Where(candidate => string.Equals(
                    candidate.Asset.QualifiedName,
                    ownerName,
                    StringComparison.Ordinal))
                .ToArray();
            if (ownerLocations.Length != 1)
            {
                failure = InvalidReplacement(
                    $"Function identity '{group.Key}' source owner '{ownerName}' does not map to exactly one Script Asset projection.",
                    candidates[0].Method.Span);
                resolved = result;
                return false;
            }

            result.Add(group.Key, ownerLocations[0]);
        }

        resolved = result;
        failure = null;
        return true;
    }

    private static string GetMetadataName(INamedTypeSymbol type) =>
        type.ToDisplayString(new SymbolDisplayFormat(
            globalNamespaceStyle: SymbolDisplayGlobalNamespaceStyle.Omitted,
            typeQualificationStyle: SymbolDisplayTypeQualificationStyle.NameAndContainingTypesAndNamespaces,
            genericsOptions: SymbolDisplayGenericsOptions.IncludeTypeParameters,
            miscellaneousOptions: SymbolDisplayMiscellaneousOptions.EscapeKeywordIdentifiers |
                SymbolDisplayMiscellaneousOptions.IncludeNullableReferenceTypeModifier));

    private static string SpanKey(SourceSpan span) =>
        $"{span.FilePath}\u0000{span.Start.Line:D8}:{span.Start.Column:D8}\u0000" +
        $"{span.End.Line:D8}:{span.End.Column:D8}";

    private static CSharpSourceDocument GetSource(CSharpCompilationRequest request, string path) =>
        request.Sources.Single(source => string.Equals(source.LogicalPath, path, StringComparison.Ordinal));

    private static SyntaxAnnotation AssetAnnotation(SemanticId id) =>
        new(AssetAnnotationKind, id.Value);

    private static SyntaxAnnotation StateAnnotation(SemanticId id) =>
        new(StateAnnotationKind, id.Value);

    private static SyntaxAnnotation ConstructorAssignmentAnnotation(SemanticId id) =>
        new(ConstructorAssignmentAnnotationKind, id.Value);

    private static SyntaxAnnotation FunctionAnnotation(SemanticId id) =>
        new(FunctionAnnotationKind, id.Value);

    private static SyntaxAnnotation ClassBaseAnnotation(SemanticId id) =>
        new(ClassBaseAnnotationKind, id.Value);

    private static TNode GetAnnotatedNode<TNode>(
        SyntaxNode root,
        string annotationKind,
        SemanticId id)
        where TNode : SyntaxNode => root
        .GetAnnotatedNodes(annotationKind)
        .OfType<TNode>()
        .Single(node => node.GetAnnotations(annotationKind)
            .Any(annotation => string.Equals(annotation.Data, id.Value, StringComparison.Ordinal)));

    private static CSharpPatchResult TargetNotFound(SemanticId id, string target) => Failure(
        new UnifiedDiagnostic(
            DeclarationPatchDiagnosticCodes.TargetNotFound,
            UnifiedDiagnosticSeverity.Error,
            $"Declaration patch target {target} '{id}' was not found.",
            SourceSpan.Unknown("<declaration-patch>"),
            id));

    private static CSharpPatchResult PreconditionFailed(ScriptStateDeclaration state) => Failure(
        new UnifiedDiagnostic(
            DeclarationPatchDiagnosticCodes.StatePreconditionFailed,
            UnifiedDiagnosticSeverity.Error,
            $"Script state '{state.Name}' no longer matches the patch precondition.",
            state.Span,
            state.Id));

    private static CSharpPatchResult PreconditionFailed(ScriptAssetDeclaration asset) => Failure(
        new UnifiedDiagnostic(
            DeclarationPatchDiagnosticCodes.DeclarationPreconditionFailed,
            UnifiedDiagnosticSeverity.Error,
            $"Script Asset '{asset.QualifiedName}' no longer matches the patch precondition.",
            asset.Span,
            asset.Id));

    private static CSharpPatchResult PreconditionFailed(FunctionLocation location) => Failure(
        new UnifiedDiagnostic(
            DeclarationPatchDiagnosticCodes.DeclarationPreconditionFailed,
            UnifiedDiagnosticSeverity.Error,
            $"Script function '{location.Function.QualifiedName}' no longer matches the patch precondition.",
            location.Method.Span,
            location.Function.Id));

    private static UnifiedDiagnostic MissingSyntax(SemanticId id, SourceSpan span, string target) => new(
        DeclarationPatchDiagnosticCodes.TargetNotFound,
        UnifiedDiagnosticSeverity.Error,
        $"The source syntax for {target} '{id}' was not found exactly once.",
        span,
        id);

    private static UnifiedDiagnostic InvalidReplacement(string message, SourceSpan span) => new(
        DeclarationPatchDiagnosticCodes.InvalidReplacement,
        UnifiedDiagnosticSeverity.Error,
        message,
        span);

    private static UnifiedDiagnostic PostconditionFailed(SemanticId id, string contract) => new(
        DeclarationPatchDiagnosticCodes.PostconditionFailed,
        UnifiedDiagnosticSeverity.Error,
        $"Patched analysis did not contain the expected {contract}.",
        SourceSpan.Unknown("<declaration-patch>"),
        id);

    private static CSharpPatchResult Failure(params UnifiedDiagnostic[] diagnostics) =>
        new(null, null, diagnostics);

    private static CSharpPatchResult Failure(IReadOnlyList<UnifiedDiagnostic> diagnostics) =>
        new(null, null, diagnostics);

    private sealed record StateLocation(
        ScriptAssetDeclaration Asset,
        ScriptStateDeclaration State);

    private sealed record FunctionLocation(
        ScriptAssetDeclaration Asset,
        ScriptFunctionDeclaration Function,
        HirMethodDeclaration Method)
    {
        public bool IsUnrealEvent => Method.Attributes?.Any(
            static attribute => attribute.Name == "UnrealEvent") == true;

        public bool IsLifecycleHook =>
            Function.Name == "OnBeginPlay" && Function.Parameters.Count == 0 ||
            Function.Name == "OnTick" && Function.Parameters.Count == 1 &&
                Function.Parameters[0].TypeMetadataName == "System.Single" ||
            Function.Name == "OnEndPlay" && Function.Parameters.Count == 0;
    }

    private abstract record StateMutationPlan(
        ScriptAssetDeclaration Asset,
        ScriptStateDeclaration State);

    private sealed record AddPlan(
        ScriptAssetDeclaration Asset,
        ScriptStatePatchSpec State);

    private sealed record AssetAddPlan(
        CSharpSourceDocument Source,
        ScriptAssetPatchSpec Asset);

    private sealed record AssetUpdatePlan(
        ScriptAssetDeclaration Asset,
        string ReplacementAssetPath);

    private sealed record ClassBaseUpdatePlan(
        ScriptAssetDeclaration Asset,
        string? ReplacementBaseClassPath,
        RewriteContext Context,
        AttributeSyntax Attribute);

    private sealed record AssetRemovePlan(ScriptAssetDeclaration Asset);

    private sealed record EventAddPlan(
        ScriptAssetDeclaration Asset,
        UnrealEventHandlerPatchSpec Handler);

    private sealed record FunctionAddPlan(
        ScriptAssetDeclaration Asset,
        ScriptFunctionPatchSpec Function);

    private abstract record FunctionMutationPlan(FunctionLocation Location);

    private sealed record FunctionUpdatePlan(
        FunctionLocation Location,
        ScriptFunctionPatchSpec Replacement) : FunctionMutationPlan(Location);

    private sealed record FunctionRemovePlan(
        FunctionLocation Location) : FunctionMutationPlan(Location);

    private sealed record LifecycleAddPlan(
        ScriptAssetDeclaration Asset,
        string Hook);

    private sealed record UpdatePlan(
        ScriptAssetDeclaration Asset,
        ScriptStateDeclaration State,
        ScriptStatePatchSpec Replacement) : StateMutationPlan(Asset, State);

    private sealed record ConstructorDefaultLocation(
        UpdatePlan Update,
        RewriteContext Context,
        AssignmentExpressionSyntax Assignment);

    private sealed record RemovePlan(
        ScriptAssetDeclaration Asset,
        ScriptStateDeclaration State) : StateMutationPlan(Asset, State);

    private sealed class RewriteContext(
        SyntaxTree tree,
        SyntaxNode root,
        SemanticModel semanticModel)
    {
        public SyntaxTree Tree { get; } = tree;

        public SyntaxNode Root { get; set; } = root;

        public SemanticModel SemanticModel { get; } = semanticModel;
    }
}
