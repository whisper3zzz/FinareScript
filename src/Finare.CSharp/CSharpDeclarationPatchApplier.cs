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
    private const string AssetAnnotationKind = "Finare.DeclarationPatch.Asset";
    private const string StateAnnotationKind = "Finare.DeclarationPatch.State";
    private const string FunctionAnnotationKind = "Finare.DeclarationPatch.Function";
    private const string ClassBaseAnnotationKind = "Finare.DeclarationPatch.ClassBase";
    private const string ConstructorAssignmentAnnotationKind =
        "Finare.DeclarationPatch.ConstructorAssignment";
    private readonly CSharpSemanticPipeline pipeline = new();
    private readonly CSharpCompilationHost compilationHost = new();

    public CSharpPatchResult Apply(
        CSharpCompilationRequest request,
        DeclarationPatchDocument patch)
    {
        ArgumentNullException.ThrowIfNull(request);
        ArgumentNullException.ThrowIfNull(patch);
        patch = DeclarationPatchJson.NormalizeAndValidate(patch);

        CSharpAnalysisResult original = pipeline.Analyze(request);
        if (!original.Succeeded || original.ScriptAssets is null)
        {
            return Failure(original.Diagnostics);
        }

        if (original.ScriptAssets.SourceCompilationId != patch.SourceCompilationId)
        {
            return Failure(new UnifiedDiagnostic(
                DeclarationPatchDiagnosticCodes.SourceConflict,
                UnifiedDiagnosticSeverity.Error,
                "The declaration patch was authored for a different source compilation.",
                SourceSpan.Unknown("<declaration-patch>")));
        }

        if (original.ScriptAssets.SemanticConfigurationId != patch.SemanticConfigurationId)
        {
            return Failure(new UnifiedDiagnostic(
                DeclarationPatchDiagnosticCodes.ConfigurationConflict,
                UnifiedDiagnosticSeverity.Error,
                "The declaration patch was authored for a different semantic configuration.",
                SourceSpan.Unknown("<declaration-patch>")));
        }

        SyntaxTree[] syntaxTrees = request.Sources
            .Select(source => CSharpSyntaxTree.ParseText(
                source.Source,
                request.Settings.ParseOptions,
                source.LogicalPath))
            .ToArray();
        CSharpCompilation compilation = compilationHost.Create(request, syntaxTrees);
        var contexts = syntaxTrees.ToDictionary(
            static tree => tree.FilePath,
            tree => new RewriteContext(
                tree,
                tree.GetRoot(),
                compilation.GetSemanticModel(tree, ignoreAccessibility: false)),
            StringComparer.Ordinal);

        var assets = original.ScriptAssets.Assets.ToDictionary(static asset => asset.Id);
        var methods = original.Hir!.Types
            .SelectMany(static type => type.Methods)
            .ToDictionary(static method => method.Id);
        StateLocation[] stateLocations = original.ScriptAssets.Assets
            .SelectMany(asset => asset.States.Select(state => new StateLocation(asset, state)))
            .ToArray();
        if (!TryResolveStateLocations(stateLocations, contexts, out var states, out UnifiedDiagnostic? stateOwnerFailure))
        {
            return Failure(stateOwnerFailure!);
        }

        FunctionLocation[] functionLocations = original.ScriptAssets.Assets
            .SelectMany(asset => asset.Functions.Select(function => new FunctionLocation(
                asset,
                function,
                methods[function.Id])))
            .ToArray();
        if (!TryResolveFunctionLocations(functionLocations, contexts, out var functions, out UnifiedDiagnostic? functionOwnerFailure))
        {
            return Failure(functionOwnerFailure!);
        }
        var assetAdds = new List<AssetAddPlan>();
        var assetUpdates = new List<AssetUpdatePlan>();
        var classBaseUpdates = new List<ClassBaseUpdatePlan>();
        var assetRemoves = new List<AssetRemovePlan>();
        var adds = new List<AddPlan>();
        var eventAdds = new List<EventAddPlan>();
        var updates = new List<UpdatePlan>();
        var removes = new List<RemovePlan>();
        var functionAdds = new List<FunctionAddPlan>();
        var functionUpdates = new List<FunctionUpdatePlan>();
        var functionRemoves = new List<FunctionRemovePlan>();
        var lifecycleAdds = new List<LifecycleAddPlan>();
        foreach (DeclarationPatchOperation operation in patch.Operations)
        {
            switch (operation)
            {
                case AddScriptAssetPatchOperation addAsset:
                    CSharpSourceDocument? targetSource = request.Sources.SingleOrDefault(source =>
                        string.Equals(
                            source.LogicalPath,
                            addAsset.TargetSourcePath,
                            StringComparison.Ordinal));
                    if (targetSource is null)
                    {
                        return Failure(InvalidReplacement(
                            $"Target C# source '{addAsset.TargetSourcePath}' was not found in the workspace.",
                            SourceSpan.Unknown(addAsset.TargetSourcePath)));
                    }
                    if (!TryValidateAssetSpec(
                            addAsset.Asset,
                            SourceSpan.Unknown(addAsset.TargetSourcePath),
                            out UnifiedDiagnostic? assetAddFailure))
                    {
                        return Failure(assetAddFailure!);
                    }
                    assetAdds.Add(new AssetAddPlan(targetSource, addAsset.Asset));
                    break;
                case UpdateScriptAssetPatchOperation updateAsset:
                    if (!assets.TryGetValue(
                            updateAsset.TargetAssetId,
                            out ScriptAssetDeclaration? updatedAsset))
                    {
                        return TargetNotFound(updateAsset.TargetAssetId, "script asset");
                    }
                    if (!Matches(updatedAsset, updateAsset.Expected))
                    {
                        return PreconditionFailed(updatedAsset);
                    }
                    assetUpdates.Add(new AssetUpdatePlan(
                        updatedAsset,
                        updateAsset.ReplacementAssetPath));
                    break;
                case UpdateScriptClassBasePatchOperation updateClassBase:
                    if (!assets.TryGetValue(
                            updateClassBase.TargetAssetId,
                            out ScriptAssetDeclaration? classBaseAsset))
                    {
                        return TargetNotFound(updateClassBase.TargetAssetId, "script asset");
                    }
                    if (!Matches(classBaseAsset, updateClassBase.Expected))
                    {
                        return PreconditionFailed(classBaseAsset);
                    }
                    if (classBaseAsset.ClassBinding is null ||
                        classBaseAsset.ClassBinding != updateClassBase.ExpectedClassBinding)
                    {
                        return Failure(new UnifiedDiagnostic(
                            DeclarationPatchDiagnosticCodes.DeclarationPreconditionFailed,
                            UnifiedDiagnosticSeverity.Error,
                            $"Script Asset '{classBaseAsset.QualifiedName}' no longer matches the " +
                            "expected class binding.",
                            classBaseAsset.Span,
                            classBaseAsset.Id));
                    }
                    if (!TryResolveClassBaseLocation(
                            classBaseAsset,
                            contexts,
                            out ClassBaseUpdatePlan? classBasePlan,
                            out UnifiedDiagnostic? classBaseFailure))
                    {
                        return Failure(classBaseFailure!);
                    }
                    classBaseUpdates.Add(classBasePlan! with
                    {
                        ReplacementBaseClassPath = updateClassBase.ReplacementBaseClassPath,
                    });
                    break;
                case RemoveScriptAssetPatchOperation removeAsset:
                    if (!assets.TryGetValue(
                            removeAsset.TargetAssetId,
                            out ScriptAssetDeclaration? removedAsset))
                    {
                        return TargetNotFound(removeAsset.TargetAssetId, "script asset");
                    }
                    if (!Matches(removedAsset, removeAsset.Expected))
                    {
                        return PreconditionFailed(removedAsset);
                    }
                    assetRemoves.Add(new AssetRemovePlan(removedAsset));
                    break;
                case AddScriptStatePatchOperation add:
                    if (!assets.TryGetValue(add.TargetAssetId, out ScriptAssetDeclaration? stateAsset))
                    {
                        return TargetNotFound(add.TargetAssetId, "script asset");
                    }

                    if (!TryValidateSpec(add.State, stateAsset.Span, out UnifiedDiagnostic? addFailure))
                    {
                        return Failure(addFailure!);
                    }

                    adds.Add(new AddPlan(stateAsset, add.State));
                    break;
                case UpdateScriptStatePatchOperation update:
                    if (!states.TryGetValue(update.TargetStateId, out StateLocation? updateLocation))
                    {
                        return TargetNotFound(update.TargetStateId, "script state");
                    }

                    if (!Matches(updateLocation.State, update.Expected))
                    {
                        return PreconditionFailed(updateLocation.State);
                    }

                    if (!TryValidateSpec(
                            update.Replacement,
                            updateLocation.State.Span,
                            out UnifiedDiagnostic? updateFailure))
                    {
                        return Failure(updateFailure!);
                    }

                    if (!string.Equals(
                            update.Expected.Name,
                            update.Replacement.Name,
                            StringComparison.Ordinal) &&
                        GetSource(request, updateLocation.State.Span.FilePath).IdentitySidecar is null)
                    {
                        return Failure(new UnifiedDiagnostic(
                            DeclarationPatchDiagnosticCodes.PersistentIdentityRequired,
                            UnifiedDiagnosticSeverity.Error,
                            $"Renaming script state '{update.Expected.Name}' requires a .usids sidecar.",
                            updateLocation.State.Span,
                            update.TargetStateId));
                    }

                    updates.Add(new UpdatePlan(
                        updateLocation.Asset,
                        updateLocation.State,
                        update.Replacement));
                    break;
                case RemoveScriptStatePatchOperation remove:
                    if (!states.TryGetValue(remove.TargetStateId, out StateLocation? removeLocation))
                    {
                        return TargetNotFound(remove.TargetStateId, "script state");
                    }

                    if (!Matches(removeLocation.State, remove.Expected))
                    {
                        return PreconditionFailed(removeLocation.State);
                    }

                    removes.Add(new RemovePlan(removeLocation.Asset, removeLocation.State));
                    break;
                case AddScriptFunctionPatchOperation addFunction:
                    if (!assets.TryGetValue(
                            addFunction.TargetAssetId,
                            out ScriptAssetDeclaration? functionAsset))
                    {
                        return TargetNotFound(addFunction.TargetAssetId, "script asset");
                    }
                    if (!TryValidateFunctionSpec(
                            addFunction.Function,
                            functionAsset.Span,
                            out UnifiedDiagnostic? functionAddFailure))
                    {
                        return Failure(functionAddFailure!);
                    }
                    functionAdds.Add(new FunctionAddPlan(functionAsset, addFunction.Function));
                    break;
                case UpdateScriptFunctionPatchOperation updateFunction:
                    if (!functions.TryGetValue(
                            updateFunction.TargetFunctionId,
                            out FunctionLocation? updatedFunction))
                    {
                        return TargetNotFound(updateFunction.TargetFunctionId, "script function");
                    }
                    if (!Matches(updatedFunction.Function, updateFunction.Expected))
                    {
                        return PreconditionFailed(updatedFunction);
                    }
                    if (updatedFunction.IsUnrealEvent || updatedFunction.IsLifecycleHook)
                    {
                        return Failure(InvalidReplacement(
                            "Reflected Event Entries and lifecycle hooks have generated signatures; " +
                            "remove and recreate the declaration instead of editing its contract.",
                            updatedFunction.Method.Span));
                    }
                    if (updateFunction.Expected.Parameters.Count !=
                        updateFunction.Replacement.Parameters.Count)
                    {
                        return Failure(InvalidReplacement(
                            "Editing an existing function cannot change its parameter count; " +
                            "remove and recreate the function for that structural change.",
                            updatedFunction.Method.Span));
                    }
                    if (!TryValidateFunctionSpec(
                            updateFunction.Replacement,
                            updatedFunction.Method.Span,
                            out UnifiedDiagnostic? functionUpdateFailure))
                    {
                        return Failure(functionUpdateFailure!);
                    }
                    functionUpdates.Add(new FunctionUpdatePlan(
                        updatedFunction,
                        updateFunction.Replacement));
                    break;
                case RemoveScriptFunctionPatchOperation removeFunction:
                    if (!functions.TryGetValue(
                            removeFunction.TargetFunctionId,
                            out FunctionLocation? removedFunction))
                    {
                        return TargetNotFound(removeFunction.TargetFunctionId, "script function");
                    }
                    if (!Matches(removedFunction.Function, removeFunction.Expected))
                    {
                        return PreconditionFailed(removedFunction);
                    }
                    functionRemoves.Add(new FunctionRemovePlan(removedFunction));
                    break;
                case AddUnrealLifecycleHookPatchOperation addLifecycle:
                    if (!assets.TryGetValue(
                            addLifecycle.TargetAssetId,
                            out ScriptAssetDeclaration? lifecycleAsset))
                    {
                        return TargetNotFound(addLifecycle.TargetAssetId, "script asset");
                    }
                    if ((lifecycleAsset.LifecycleHooks ?? []).Any(hook =>
                            MatchesLifecycle(hook, addLifecycle.Hook)))
                    {
                        return Failure(InvalidReplacement(
                            $"Script asset '{lifecycleAsset.QualifiedName}' already declares the " +
                            $"'{addLifecycle.Hook}' lifecycle hook.",
                            lifecycleAsset.Span));
                    }
                    lifecycleAdds.Add(new LifecycleAddPlan(lifecycleAsset, addLifecycle.Hook));
                    break;
                case AddUnrealEventHandlerPatchOperation addEvent:
                    if (!assets.TryGetValue(
                            addEvent.TargetAssetId,
                            out ScriptAssetDeclaration? eventAsset))
                    {
                        return TargetNotFound(addEvent.TargetAssetId, "script asset");
                    }
                    if (!TryValidateEventHandler(
                            addEvent.Handler,
                            eventAsset.Span,
                            out UnifiedDiagnostic? eventFailure))
                    {
                        return Failure(eventFailure!);
                    }
                    eventAdds.Add(new EventAddPlan(eventAsset, addEvent.Handler));
                    break;
                default:
                    throw new InvalidOperationException(
                        $"Validated declaration operation '{operation.GetType().Name}' was not handled.");
            }
        }

        UnifiedDiagnostic? finalContractFailure = ValidateFinalContracts(
            original.ScriptAssets,
            assetAdds,
            assetUpdates,
            classBaseUpdates,
            assetRemoves,
            adds,
            eventAdds,
            updates,
            removes,
            functionAdds,
            functionUpdates,
            functionRemoves,
            lifecycleAdds);
        if (finalContractFailure is not null)
        {
            return Failure(finalContractFailure);
        }

        if (!TryAnnotateTargets(
                contexts,
                assetUpdates,
                classBaseUpdates,
                assetRemoves,
                adds,
                eventAdds,
                updates,
                removes,
                functionAdds,
                functionUpdates,
                functionRemoves,
                lifecycleAdds,
                out UnifiedDiagnostic? annotationFailure))
        {
            return Failure(annotationFailure!);
        }

        var constructorDefaultUpdates = new HashSet<SemanticId>();
        IReadOnlyList<ConstructorDefaultLocation> constructorDefaultLocations =
            PrepareConstructorDefaultChanges(contexts, updates);
        RenameReferences(contexts, updates, functionUpdates);
        ApplyConstructorDefaultChanges(constructorDefaultLocations, constructorDefaultUpdates);
        ApplyClassBaseChanges(classBaseUpdates);
        ApplyPropertyChanges(contexts, updates, constructorDefaultUpdates, removes);
        ApplyAssetChanges(contexts, assetUpdates, assetRemoves);
        ApplyFunctionChanges(contexts, functionUpdates, functionRemoves);
        ApplyAdditions(contexts, adds);
        ApplyFunctionAdditions(contexts, functionAdds);
        ApplyLifecycleAdditions(contexts, lifecycleAdds);
        ApplyEventAdditions(contexts, eventAdds);
        if (!TryApplyAssetAdditions(
                contexts,
                assetAdds,
                out UnifiedDiagnostic? assetAdditionFailure))
        {
            return Failure(assetAdditionFailure!);
        }

        IReadOnlyDictionary<string, IdentitySidecarDocument> effectiveSidecars = original.IdentitySidecars
            .ToDictionary(static sidecar => sidecar.SourcePath, StringComparer.Ordinal);
        CSharpSourceDocument[] patchedSources = request.Sources
            .Select(source => CreatePatchedSource(
                source,
                contexts[source.LogicalPath].Root,
                effectiveSidecars.GetValueOrDefault(source.LogicalPath),
                updates.Where(update => update.State.Span.FilePath == source.LogicalPath).ToArray(),
                functionUpdates.Where(update =>
                    update.Location.Method.Span.FilePath == source.LogicalPath).ToArray()))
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
        if (!patchedAnalysis.Succeeded || patchedAnalysis.ScriptAssets is null)
        {
            return Failure(patchedAnalysis.Diagnostics);
        }

        UnifiedDiagnostic? postconditionFailure = ValidatePostconditions(
            patch,
            original.ScriptAssets,
            patchedAnalysis.ScriptAssets,
            patchedAnalysis.Hir!,
            states,
            functions,
            functionUpdates
                .Where(update => request.Sources.Any(source =>
                    source.IdentitySidecar?.Entries.Any(entry =>
                        entry.Id == update.Location.Function.Id &&
                        entry.Kind == "function") == true))
                .Select(update => update.Location.Function.Id)
                .ToHashSet());
        if (postconditionFailure is not null)
        {
            return Failure(postconditionFailure);
        }

        IdentitySidecarDocument[] persistedSidecars = patchedAnalysis.IdentitySidecars.ToArray();
        var persistedSources = patchedRequest.Sources
            .Select(source => new CSharpSourceDocument(
                source.LogicalPath,
                source.Source,
                persistedSidecars.SingleOrDefault(sidecar =>
                    string.Equals(sidecar.SourcePath, source.LogicalPath, StringComparison.Ordinal))))
            .ToArray();
        var persistedRequest = new CSharpCompilationRequest(
            patchedRequest.AssemblyName,
            persistedSources,
            patchedRequest.ReferencePaths,
            patchedRequest.EffectCatalog,
            patchedRequest.Settings,
            patchedRequest.RuntimeReferencePaths,
            patchedRequest.IncludeDefaultReferences, patchedRequest.SourceGeneratorPaths);
        return new CSharpPatchResult(persistedRequest, patchedAnalysis, patchedAnalysis.Diagnostics);
    }

    private static bool TryResolveClassBaseLocation(
        ScriptAssetDeclaration asset,
        IReadOnlyDictionary<string, RewriteContext> contexts,
        out ClassBaseUpdatePlan? plan,
        out UnifiedDiagnostic? failure)
    {
        plan = null;
        failure = null;
        if (!contexts.TryGetValue(asset.Span.FilePath, out RewriteContext? assetContext))
        {
            failure = InvalidReplacement(
                $"The Script Asset '{asset.QualifiedName}' is not backed by a source in the " +
                "current workspace.",
                asset.Span);
            return false;
        }

        TypeDeclarationSyntax[] typeMatches = assetContext.Tree.GetRoot()
            .DescendantNodes()
            .OfType<TypeDeclarationSyntax>()
            .Where(type => RoslynSourceSpan.FromNode(type, asset.Span.FilePath) == asset.Span)
            .ToArray();
        if (typeMatches.Length != 1)
        {
            failure = MissingSyntax(asset.Id, asset.Span, "Script Asset type");
            return false;
        }

        INamedTypeSymbol? typeSymbol = assetContext.SemanticModel.GetDeclaredSymbol(typeMatches[0]);
        if (typeSymbol is null)
        {
            failure = InvalidReplacement(
                $"Roslyn could not resolve the Script Asset type '{asset.QualifiedName}'.",
                asset.Span);
            return false;
        }

        AttributeData[] attributes = typeSymbol.GetAttributes()
            .Where(IsUnrealScriptClassAttribute)
            .ToArray();
        if (attributes.Length != 1 ||
            attributes[0].ApplicationSyntaxReference?.GetSyntax() is not AttributeSyntax attribute)
        {
            failure = InvalidReplacement(
                $"Script Asset '{asset.QualifiedName}' must declare its own " +
                "UnrealScriptClassAttribute in the current source workspace.",
                asset.Span);
            return false;
        }

        string attributePath = attribute.SyntaxTree.FilePath;
        if (!contexts.TryGetValue(attributePath, out RewriteContext? attributeContext))
        {
            failure = InvalidReplacement(
                $"The class binding attribute for '{asset.QualifiedName}' is outside the " +
                "current source workspace.",
                SourceSpan.Unknown(attributePath));
            return false;
        }

        plan = new ClassBaseUpdatePlan(asset, null, attributeContext, attribute);
        return true;
    }

    private static bool IsUnrealScriptClassAttribute(AttributeData attribute) =>
        string.Equals(
            attribute.AttributeClass?.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat),
            "Finare.Unreal.UnrealScriptClassAttribute",
            StringComparison.Ordinal);

    private static bool TryAnnotateTargets(
        IReadOnlyDictionary<string, RewriteContext> contexts,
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
        IReadOnlyList<LifecycleAddPlan> lifecycleAdds,
        out UnifiedDiagnostic? failure)
    {
        failure = null;
        foreach (IGrouping<string, ScriptAssetDeclaration> sourceAssets in assetUpdates
                     .Select(static update => update.Asset)
                     .Concat(assetRemoves.Select(static remove => remove.Asset))
                     .Concat(adds.Select(static add => add.Asset))
                     .Concat(eventAdds.Select(static add => add.Asset))
                     .Concat(functionAdds.Select(static add => add.Asset))
                     .Concat(functionUpdates.Select(static update => update.Location.Asset))
                     .Concat(functionRemoves.Select(static remove => remove.Location.Asset))
                     .Concat(lifecycleAdds.Select(static add => add.Asset))
                     .DistinctBy(static asset => asset.Id)
                     .GroupBy(static asset => asset.Span.FilePath, StringComparer.Ordinal))
        {
            RewriteContext context = contexts[sourceAssets.Key];
            foreach (ScriptAssetDeclaration asset in sourceAssets)
            {
                TypeDeclarationSyntax[] matches = context.Root.DescendantNodes()
                    .OfType<TypeDeclarationSyntax>()
                    .Where(type => RoslynSourceSpan.FromNode(type, sourceAssets.Key) == asset.Span)
                    .ToArray();
                if (matches.Length != 1)
                {
                    failure = MissingSyntax(asset.Id, asset.Span, "script asset type");
                    return false;
                }

                context.Root = context.Root.ReplaceNode(
                    matches[0],
                    matches[0].WithAdditionalAnnotations(AssetAnnotation(asset.Id)));
            }
        }

        foreach (ClassBaseUpdatePlan update in classBaseUpdates)
        {
            RewriteContext context = update.Context;
            AttributeSyntax attribute = context.Root.DescendantNodes()
                .OfType<AttributeSyntax>()
                .SingleOrDefault(candidate => candidate.Span == update.Attribute.Span)
                ?? throw new InvalidOperationException(
                    $"The source syntax for the class binding of '{update.Asset.QualifiedName}' " +
                    "was not found.");
            context.Root = context.Root.ReplaceNode(
                attribute,
                attribute.WithAdditionalAnnotations(ClassBaseAnnotation(update.Asset.Id)));
        }

        foreach (StateMutationPlan mutation in updates.Cast<StateMutationPlan>().Concat(removes))
        {
            RewriteContext context = contexts[mutation.State.Span.FilePath];
            PropertyDeclarationSyntax[] matches = context.Root.DescendantNodes()
                .OfType<PropertyDeclarationSyntax>()
                .Where(property =>
                    RoslynSourceSpan.FromNode(property, mutation.State.Span.FilePath) == mutation.State.Span)
                .ToArray();
            if (matches.Length != 1)
            {
                failure = MissingSyntax(mutation.State.Id, mutation.State.Span, "script state property");
                return false;
            }

            context.Root = context.Root.ReplaceNode(
                matches[0],
                matches[0].WithAdditionalAnnotations(StateAnnotation(mutation.State.Id)));
        }

        foreach (FunctionMutationPlan mutation in functionUpdates
                     .Cast<FunctionMutationPlan>()
                     .Concat(functionRemoves))
        {
            FunctionLocation location = mutation.Location;
            RewriteContext context = contexts[location.Method.Span.FilePath];
            MethodDeclarationSyntax[] matches = context.Root.DescendantNodes()
                .OfType<MethodDeclarationSyntax>()
                .Where(method => RoslynSourceSpan.FromNode(
                    method,
                    location.Method.Span.FilePath) == location.Method.Span)
                .ToArray();
            if (matches.Length != 1)
            {
                failure = MissingSyntax(
                    location.Function.Id,
                    location.Method.Span,
                    "script function method");
                return false;
            }
            context.Root = context.Root.ReplaceNode(
                matches[0],
                matches[0].WithAdditionalAnnotations(
                    FunctionAnnotation(location.Function.Id)));
        }

        return true;
    }

    private static void RenameReferences(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<UpdatePlan> updates,
        IReadOnlyList<FunctionUpdatePlan> functionUpdates)
    {
        UpdatePlan[] renames = updates
            .Where(static update => !string.Equals(
                update.State.Name,
                update.Replacement.Name,
                StringComparison.Ordinal))
            .ToArray();
        var symbols = new Dictionary<ISymbol, string>(SymbolEqualityComparer.Default);
        foreach (UpdatePlan update in renames)
        {
            RewriteContext declarationContext = contexts[update.State.Span.FilePath];
            PropertyDeclarationSyntax declaration = declarationContext.Tree.GetRoot()
                .DescendantNodes()
                .OfType<PropertyDeclarationSyntax>()
                .Single(property =>
                    RoslynSourceSpan.FromNode(property, update.State.Span.FilePath) == update.State.Span);
            IPropertySymbol symbol = declarationContext.SemanticModel.GetDeclaredSymbol(declaration) ??
                throw new InvalidOperationException("Roslyn did not bind a script-state property.");
            symbols.Add(symbol, update.Replacement.Name);
        }

        foreach (FunctionUpdatePlan update in functionUpdates)
        {
            RewriteContext declarationContext = contexts[update.Location.Method.Span.FilePath];
            MethodDeclarationSyntax declaration = declarationContext.Tree.GetRoot()
                .DescendantNodes()
                .OfType<MethodDeclarationSyntax>()
                .Single(method => RoslynSourceSpan.FromNode(
                    method,
                    update.Location.Method.Span.FilePath) == update.Location.Method.Span);
            IMethodSymbol symbol = declarationContext.SemanticModel.GetDeclaredSymbol(declaration) ??
                throw new InvalidOperationException("Roslyn did not bind a script function method.");
            if (symbol.Name != update.Replacement.Name)
            {
                symbols.Add(symbol, update.Replacement.Name);
            }
            for (int index = 0; index < symbol.Parameters.Length; index++)
            {
                string replacementName = update.Replacement.Parameters[index].Name;
                if (symbol.Parameters[index].Name != replacementName)
                {
                    symbols.Add(symbol.Parameters[index], replacementName);
                }
            }
        }

        if (symbols.Count == 0)
        {
            return;
        }

        foreach (RewriteContext context in contexts.Values)
        {
            Dictionary<TextSpan, string> replacements = context.Tree.GetRoot()
                .DescendantNodes()
                .OfType<IdentifierNameSyntax>()
                .Select(identifier => new
                {
                    Identifier = identifier,
                    Symbol = context.SemanticModel.GetSymbolInfo(identifier).Symbol,
                })
                .Where(binding => binding.Symbol is not null && symbols.ContainsKey(binding.Symbol))
                .ToDictionary(
                    static binding => binding.Identifier.Span,
                    binding => symbols[binding.Symbol!]);
            if (replacements.Count == 0)
            {
                continue;
            }

            IdentifierNameSyntax[] currentNodes = context.Root.DescendantNodes()
                .OfType<IdentifierNameSyntax>()
                .Where(identifier => replacements.ContainsKey(identifier.Span))
                .ToArray();
            context.Root = context.Root.ReplaceNodes(
                currentNodes,
                (original, _) => original.WithIdentifier(
                    SyntaxFactory.Identifier(
                        original.Identifier.LeadingTrivia,
                        replacements[original.Span],
                        original.Identifier.TrailingTrivia)));
        }
    }

    private static void ApplyPropertyChanges(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<UpdatePlan> updates,
        IReadOnlySet<SemanticId> constructorDefaultUpdates,
        IReadOnlyList<RemovePlan> removes)
    {
        foreach (UpdatePlan update in updates)
        {
            RewriteContext context = contexts[update.State.Span.FilePath];
            PropertyDeclarationSyntax property = GetAnnotatedNode<PropertyDeclarationSyntax>(
                context.Root,
                StateAnnotationKind,
                update.State.Id);
            PropertyDeclarationSyntax replacement = RewriteProperty(
                    property,
                    update.Replacement,
                    context.SemanticModel,
                    !constructorDefaultUpdates.Contains(update.State.Id))
                .WithAdditionalAnnotations(StateAnnotation(update.State.Id));
            context.Root = context.Root.ReplaceNode(property, replacement);
        }

        foreach (RemovePlan remove in removes)
        {
            RewriteContext context = contexts[remove.State.Span.FilePath];
            PropertyDeclarationSyntax property = GetAnnotatedNode<PropertyDeclarationSyntax>(
                context.Root,
                StateAnnotationKind,
                remove.State.Id);
            context.Root = context.Root.RemoveNode(property, SyntaxRemoveOptions.KeepExteriorTrivia) ??
                throw new InvalidOperationException("Removing a script-state property removed the source root.");
        }
    }

    private static IReadOnlyList<ConstructorDefaultLocation> PrepareConstructorDefaultChanges(
        IReadOnlyDictionary<string, RewriteContext> contexts,
        IReadOnlyList<UpdatePlan> updates)
    {
        // Resolve every final assignment against the original semantic trees before
        // replacing any RHS.  A longer replacement in one constructor otherwise
        // moves the absolute Span of subsequent assignments in the mutable root.
        var locations = new List<ConstructorDefaultLocation>();
        foreach (UpdatePlan update in updates)
        {
            RewriteContext propertyContext = contexts[update.State.Span.FilePath];
            PropertyDeclarationSyntax property = propertyContext.Tree.GetRoot()
                .DescendantNodes()
                .OfType<PropertyDeclarationSyntax>()
                .Single(candidate => RoslynSourceSpan.FromNode(
                    candidate,
                    update.State.Span.FilePath) == update.State.Span);
            IPropertySymbol? propertySymbol = propertyContext.SemanticModel.GetDeclaredSymbol(property);
            if (propertySymbol is null)
            {
                continue;
            }

            IMethodSymbol[] constructors = propertySymbol.ContainingType.InstanceConstructors
                .Where(static constructor =>
                    !constructor.IsImplicitlyDeclared &&
                    constructor.Parameters.Length == 0)
                .ToArray();
            if (constructors.Length == 0)
            {
                continue;
            }

            IMethodSymbol constructor = constructors.Single();
            ConstructorDeclarationSyntax? sourceConstructor = constructor.DeclaringSyntaxReferences
                .Select(static reference => reference.GetSyntax())
                .OfType<ConstructorDeclarationSyntax>()
                .SingleOrDefault();
            if (sourceConstructor is null ||
                !contexts.TryGetValue(sourceConstructor.SyntaxTree.FilePath, out RewriteContext? constructorContext))
            {
                continue;
            }

            AssignmentExpressionSyntax[] assignments = sourceConstructor
                .DescendantNodes()
                .OfType<AssignmentExpressionSyntax>()
                .Where(assignment =>
                    TargetsCurrentInstanceProperty(
                        assignment.Left,
                        propertySymbol,
                        constructorContext.SemanticModel) &&
                    assignment.IsKind(SyntaxKind.SimpleAssignmentExpression) &&
                    ((assignment.Parent is ExpressionStatementSyntax statement &&
                        statement.Parent == sourceConstructor.Body) ||
                        sourceConstructor.ExpressionBody?.Expression == assignment))
                .ToArray();
            if (assignments.Length == 0)
            {
                continue;
            }

            AssignmentExpressionSyntax currentAssignment = constructorContext.Root
                .DescendantNodes()
                .OfType<AssignmentExpressionSyntax>()
                .Single(candidate => candidate.Span == assignments[^1].Span);
            locations.Add(new ConstructorDefaultLocation(
                update,
                constructorContext,
                currentAssignment));
        }

        // Attach stable annotations in one pass per syntax tree.  Each assignment
        // is still the node from the original tree, so no earlier replacement can
        // invalidate the locator used for a later update.
        foreach (IGrouping<RewriteContext, ConstructorDefaultLocation> group in locations.GroupBy(
                     static location => location.Context))
        {
            Dictionary<AssignmentExpressionSyntax, ConstructorDefaultLocation> byAssignment =
                group.ToDictionary(static location => location.Assignment);
            group.First().Context.Root = group.First().Context.Root.ReplaceNodes(
                byAssignment.Keys,
                (original, rewritten) => rewritten.WithAdditionalAnnotations(
                    ConstructorAssignmentAnnotation(byAssignment[(AssignmentExpressionSyntax)original]
                        .Update.State.Id)));
        }

        return locations;
    }

    private static void ApplyConstructorDefaultChanges(
        IReadOnlyList<ConstructorDefaultLocation> locations,
        ISet<SemanticId> constructorDefaultUpdates)
    {
        foreach (ConstructorDefaultLocation location in locations)
        {
            AssignmentExpressionSyntax currentAssignment = GetAnnotatedNode<AssignmentExpressionSyntax>(
                location.Context.Root,
                ConstructorAssignmentAnnotationKind,
                location.Update.State.Id);
            ExpressionSyntax replacement = SyntaxFactory.ParseExpression(
                    RenderDefault(
                        location.Update.Replacement,
                        location.Context.SemanticModel,
                        location.Assignment.Right.SpanStart))
                .WithTriviaFrom(currentAssignment.Right);
            location.Context.Root = location.Context.Root.ReplaceNode(
                currentAssignment,
                currentAssignment.WithRight(replacement));
            constructorDefaultUpdates.Add(location.Update.State.Id);
        }
    }

}
