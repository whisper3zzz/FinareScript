using System.Diagnostics;
using System.Text.Json;
using Finare.Authoring;
using Finare.CSharp;
using Finare.Core;
using Finare.Graph;
using Finare.Runtime;
using Finare.Semantics;
using Finare.Unreal;

namespace Finare.Cli;

internal static partial class Program
{
    private static int RunAnalyze(IReadOnlyList<string> args)
    {
        if (!TryParseCompilationArguments(args, out AnalyzeOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException("Argument parsing succeeded without options.");
        foreach (string inputPath in options.InputPaths)
        {
            if (!File.Exists(inputPath))
            {
                Console.Error.WriteLine($"Input file does not exist: {inputPath}");
                return 66;
            }
        }

        CSharpCompilationRequest request;
        try
        {
            request = LoadAnalysisRequest(options);
        }
        catch (CSharpProjectLoadException exception)
        {
            Console.Error.WriteLine($"error USCS3001: {exception.Message}");
            return 2;
        }
        CSharpAnalysisResult result = new CSharpSemanticPipeline().Analyze(request);
        foreach (UnifiedDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        string? fullOutputDirectory = options.OutputDirectory is null
            ? null
            : Path.GetFullPath(options.OutputDirectory);
        string? baseName = fullOutputDirectory is null ? null : GetOutputBaseName(options);
        if (fullOutputDirectory is not null)
        {
            Directory.CreateDirectory(fullOutputDirectory);
            string profilePath = Path.Combine(fullOutputDirectory, $"{baseName}.profile.json");
            WriteAtomically(profilePath, VisualProfileJson.Serialize(result.Profile) + "\n");
            Console.WriteLine(profilePath);
        }

        if (!result.Succeeded || result.Hir is null || result.Semantics is null ||
            result.ScriptAssets is null)
        {
            Console.Error.WriteLine(
                "Analysis failed; the profile report was emitted when --out was supplied, but " +
                "declaration, HIR, semantics, and graph artifacts were not emitted.");
            return 2;
        }

        GraphDocument graph = new HirGraphProjector().Project(
            result.Hir,
            result.Semantics,
            result.DeclarationReferences);
        string hirJson = HirJson.Serialize(HirDocument.Create(result.Hir));
        string semanticJson = SemanticJson.Serialize(result.Semantics);
        string graphJson = GraphJson.Serialize(graph);
        string assetJson = ScriptAssetJson.Serialize(result.ScriptAssets);
        string authoringSurfaceJson = AuthoringSurfaceJson.Serialize(
            new AuthoringSurfaceProjector().Project(
                result.ScriptAssets,
                graph,
                result.DeclarationOwners));
        if (options.OutputDirectory is null)
        {
            Console.WriteLine(graphJson);
            return 0;
        }

        fullOutputDirectory ??= Path.GetFullPath(options.OutputDirectory);
        baseName ??= GetOutputBaseName(options);
        string hirPath = Path.Combine(fullOutputDirectory, $"{baseName}.hir.json");
        string semanticPath = Path.Combine(fullOutputDirectory, $"{baseName}.semantics.json");
        string graphPath = Path.Combine(fullOutputDirectory, $"{baseName}.graph.json");
        string assetPath = Path.Combine(fullOutputDirectory, $"{baseName}.asset.json");
        string authoringSurfacePath = Path.Combine(
            fullOutputDirectory,
            $"{baseName}.surface.json");
        File.WriteAllText(hirPath, hirJson + "\n");
        File.WriteAllText(semanticPath, semanticJson + "\n");
        File.WriteAllText(graphPath, graphJson + "\n");
        File.WriteAllText(assetPath, assetJson + "\n");
        File.WriteAllText(authoringSurfacePath, authoringSurfaceJson + "\n");
        Console.WriteLine(hirPath);
        Console.WriteLine(semanticPath);
        Console.WriteLine(graphPath);
        Console.WriteLine(assetPath);
        Console.WriteLine(authoringSurfacePath);
        foreach (IdentitySidecarDocument sidecar in result.IdentitySidecars)
        {
            string identityPath = Path.Combine(
                fullOutputDirectory,
                GetIdentityArtifactName(sidecar.SourcePath));
            WriteAtomically(identityPath, IdentitySidecarJson.Serialize(sidecar) + "\n");
            Console.WriteLine(identityPath);
        }

        return 0;
    }

    private static int RunIdentityInit(IReadOnlyList<string> args)
    {
        if (!TryParseIdentityArguments(args, out IdentityOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException("Argument parsing succeeded without identity options.");
        if (!File.Exists(options.InputPath))
        {
            Console.Error.WriteLine($"Input file does not exist: {options.InputPath}");
            return 66;
        }

        string fullInputPath = Path.GetFullPath(options.InputPath);
        if (options.ProjectPath is not null)
        {
            return RunProjectIdentityInit(options, fullInputPath);
        }

        string logicalPath = GetLogicalInputPath(fullInputPath);
        MethodEffectCatalog effectCatalog = LoadEffectCatalog(options.EffectCatalogPath);
        var request = new CSharpCompilationRequest(
            options.AssemblyName ?? "Finare.Analysis",
            [new CSharpSourceDocument(
                logicalPath,
                File.ReadAllText(fullInputPath),
                IdentitySidecarDocument.CreateEmpty(logicalPath))],
            options.ReferencePaths,
            effectCatalog);
        CSharpAnalysisResult result = new CSharpSemanticPipeline().Analyze(request);
        foreach (UnifiedDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        if (!result.Succeeded || result.IdentitySidecars.Count != 1)
        {
            Console.Error.WriteLine("Identity initialization failed; no sidecar was written.");
            return 2;
        }

        string fullOutputPath = Path.GetFullPath(options.OutputPath);
        EnsureDifferentPath(fullInputPath, fullOutputPath, "Identity output cannot overwrite the input source.");
        WriteAtomically(
            fullOutputPath,
            IdentitySidecarJson.Serialize(result.IdentitySidecars[0]) + "\n");
        Console.WriteLine(fullOutputPath);
        return 0;
    }

    private static int RunProjectIdentityInit(IdentityOptions options, string fullInputPath)
    {
        string projectPath = Path.GetFullPath(options.ProjectPath!);
        MethodEffectCatalog effectCatalog = LoadEffectCatalog(options.EffectCatalogPath);
        CSharpProjectLoadResult project = new CSharpProjectLoader().Load(
            projectPath,
            effectCatalog,
            new CSharpProjectLoadOptions(
                options.Configuration,
                options.TargetFramework,
                options.Restore,
                options.Build,
                DotNetPath: options.DotNetPath));

        CSharpProjectSource[] matches = project.Sources
            .Where(source => string.Equals(
                Path.GetFullPath(source.Path),
                fullInputPath,
                StringComparison.OrdinalIgnoreCase))
            .ToArray();
        if (matches.Length != 1)
        {
            throw new ArgumentException(
                $"Identity input '{fullInputPath}' must match exactly one Compile source in '{projectPath}' " +
                $"(found {matches.Length}).");
        }

        CSharpProjectSource selectedSource = matches[0];
        string fullOutputPath = Path.GetFullPath(options.OutputPath);
        ValidateProjectIdentityOutputPath(fullOutputPath, projectPath, project.Sources, selectedSource);
        CSharpSourceDocument[] sources = AttachIdentitySidecarsForInit(project, selectedSource);
        string[] explicitReferences = options.ReferencePaths
            .Select(Path.GetFullPath)
            .ToArray();
        string[] compileReferences = project.Request.ReferencePaths
            .Concat(explicitReferences)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();
        string[] runtimeReferences = project.Request.RuntimeReferencePaths
            .Concat(explicitReferences)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();
        var request = new CSharpCompilationRequest(
            options.AssemblyName ?? project.Request.AssemblyName,
            sources,
            compileReferences,
            effectCatalog,
            project.Request.Settings,
            runtimeReferences,
            project.Request.IncludeDefaultReferences, project.Request.SourceGeneratorPaths);
        CSharpAnalysisResult result = new CSharpSemanticPipeline().Analyze(request);
        foreach (UnifiedDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        IdentitySidecarDocument? selectedIdentity = result.IdentitySidecars
            .SingleOrDefault(sidecar => string.Equals(
                sidecar.SourcePath,
                selectedSource.LogicalPath,
                StringComparison.Ordinal));
        if (!result.Succeeded || selectedIdentity is null)
        {
            Console.Error.WriteLine("Identity initialization failed; no sidecar was written.");
            return 2;
        }

        WriteAtomically(
            fullOutputPath,
            IdentitySidecarJson.Serialize(selectedIdentity) + "\n");
        Console.WriteLine(fullOutputPath);
        return 0;
    }

    private static void ValidateProjectIdentityOutputPath(
        string outputPath,
        string projectPath,
        IReadOnlyList<CSharpProjectSource> projectSources,
        CSharpProjectSource selectedSource)
    {
        if (string.Equals(outputPath, projectPath, StringComparison.OrdinalIgnoreCase))
        {
            throw new ArgumentException("Identity output cannot overwrite the project file.");
        }

        string selectedSidecarPath = Path.GetFullPath(selectedSource.Path + ".usids");
        foreach (CSharpProjectSource source in projectSources)
        {
            string sourcePath = Path.GetFullPath(source.Path);
            string sidecarPath = Path.GetFullPath(sourcePath + ".usids");
            if (string.Equals(outputPath, sourcePath, StringComparison.OrdinalIgnoreCase))
            {
                throw new ArgumentException(
                    $"Identity output cannot overwrite project source '{sourcePath}'.");
            }
            if (string.Equals(outputPath, sidecarPath, StringComparison.OrdinalIgnoreCase) &&
                !string.Equals(outputPath, selectedSidecarPath, StringComparison.OrdinalIgnoreCase))
            {
                throw new ArgumentException(
                    $"Identity output cannot overwrite another project source sidecar '{sidecarPath}'.");
            }
        }
    }

    private static CSharpSourceDocument[] AttachIdentitySidecarsForInit(
        CSharpProjectLoadResult project,
        CSharpProjectSource selectedSource)
    {
        Dictionary<string, CSharpProjectSource> sourcesByLogicalPath = project.Sources
            .ToDictionary(source => source.LogicalPath, StringComparer.Ordinal);
        var attached = new List<CSharpSourceDocument>(project.Request.Sources.Count);
        foreach (CSharpSourceDocument source in project.Request.Sources)
        {
            if (!sourcesByLogicalPath.TryGetValue(source.LogicalPath, out CSharpProjectSource? projectSource))
            {
                throw new ArgumentException(
                    $"Project source '{source.LogicalPath}' was not present in the physical source map.");
            }

            if (string.Equals(
                    Path.GetFullPath(projectSource.Path),
                    Path.GetFullPath(selectedSource.Path),
                    StringComparison.OrdinalIgnoreCase))
            {
                attached.Add(new CSharpSourceDocument(
                    source.LogicalPath,
                    source.Source,
                    IdentitySidecarDocument.CreateEmpty(source.LogicalPath),
                    source.IdentityPins));
                continue;
            }

            string adjacentPath = projectSource.Path + ".usids";
            if (!File.Exists(adjacentPath))
            {
                attached.Add(new CSharpSourceDocument(
                    source.LogicalPath,
                    source.Source,
                    identityPins: source.IdentityPins));
                continue;
            }

            IdentitySidecarDocument sidecar = LoadIdentitySidecar(adjacentPath);
            if (!IdentityBelongsToProjectSource(
                    new ProjectIdentityInput(Path.GetFullPath(adjacentPath), sidecar),
                    projectSource.Path))
            {
                throw new ArgumentException(
                    $"Identity sidecar '{adjacentPath}' does not belong to project source '{projectSource.Path}'.");
            }

            attached.Add(new CSharpSourceDocument(
                sidecar.SourcePath,
                source.Source,
                sidecar,
                source.IdentityPins));
        }

        return attached.ToArray();
    }

    private static int RunApply(IReadOnlyList<string> args, bool isPlan)
    {
        if (!TryParsePatchArguments(args, isPlan, out PatchOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException("Argument parsing succeeded without patch options.");
        if (!File.Exists(options.InputPath))
        {
            Console.Error.WriteLine($"Input file does not exist: {options.InputPath}");
            return 66;
        }

        if (!File.Exists(options.EditDocumentPath))
        {
            Console.Error.WriteLine(
                $"{(isPlan ? "Patch plan" : "Patch")} file does not exist: " +
                options.EditDocumentPath);
            return 66;
        }

        string fullInputPath = Path.GetFullPath(options.InputPath);
        string fullOutputPath = Path.GetFullPath(options.OutputPath);
        StringComparison pathComparison = OperatingSystem.IsWindows() || OperatingSystem.IsMacOS()
            ? StringComparison.OrdinalIgnoreCase
            : StringComparison.Ordinal;
        if (string.Equals(fullInputPath, fullOutputPath, pathComparison))
        {
            throw new ArgumentException(
                "In-place source patching is not supported yet; choose a different --out path.");
        }

        EnsureDifferentPath(
            Path.GetFullPath(options.EditDocumentPath),
            fullOutputPath,
            "Source output cannot overwrite the input edit document.");

        MethodEffectCatalog effectCatalog = LoadEffectCatalog(options.EffectCatalogPath);
        IdentitySidecarDocument? identitySidecar = options.IdentityPath is null
            ? null
            : LoadIdentitySidecar(options.IdentityPath);
        var request = new CSharpCompilationRequest(
            options.AssemblyName,
            [new CSharpSourceDocument(
                GetLogicalInputPath(fullInputPath),
                File.ReadAllText(fullInputPath),
                identitySidecar)],
            options.ReferencePaths,
            effectCatalog);
        string editJson = File.ReadAllText(options.EditDocumentPath);
        CSharpPatchResult result = isPlan
            ? new CSharpPatchPlanApplier().Apply(
                request,
                SemanticPatchPlanJson.Deserialize(editJson))
            : new CSharpSourcePatchApplier().Apply(
                request,
                SemanticPatchJson.Deserialize(editJson));
        foreach (UnifiedDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        if (!result.Succeeded || result.PatchedRequest is null)
        {
            Console.Error.WriteLine(
                $"{(isPlan ? "Patch plan" : "Patch")} failed; no source file was written.");
            return 3;
        }

        string patchedSource = AssertSinglePatchedSource(result.PatchedRequest);
        var outputs = new List<OutputFile>
        {
            new(fullOutputPath, patchedSource),
        };
        if (identitySidecar is not null)
        {
            string fullIdentityInputPath = Path.GetFullPath(options.IdentityPath!);
            string fullIdentityOutputPath = Path.GetFullPath(options.IdentityOutputPath!);
            EnsureDifferentPath(
                fullIdentityInputPath,
                fullIdentityOutputPath,
                "Identity output cannot overwrite the input sidecar.");
            EnsureDifferentPath(
                fullIdentityInputPath,
                fullOutputPath,
                "Source output cannot overwrite the input identity sidecar.");
            EnsureDifferentPath(
                fullInputPath,
                fullIdentityOutputPath,
                "Identity output cannot overwrite the input source.");
            EnsureDifferentPath(
                Path.GetFullPath(options.EditDocumentPath),
                fullIdentityOutputPath,
                "Identity output cannot overwrite the input edit document.");
            IdentitySidecarDocument updatedSidecar = AssertSingleIdentitySidecar(result.Analysis) with
            {
                SourcePath = GetLogicalInputPath(fullOutputPath),
            };
            outputs.Add(new OutputFile(
                fullIdentityOutputPath,
                IdentitySidecarJson.Serialize(updatedSidecar) + "\n"));
        }

        WriteTransactionally(outputs);
        Console.WriteLine(fullOutputPath);
        if (options.IdentityOutputPath is not null)
        {
            Console.WriteLine(Path.GetFullPath(options.IdentityOutputPath));
        }

        return 0;
    }

    private static int RunDeclarationApply(IReadOnlyList<string> args)
    {
        if (!TryParseDeclarationPatchArguments(args, out DeclarationPatchOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without declaration patch options.");
        if (!File.Exists(options.InputPath))
        {
            Console.Error.WriteLine($"Input file does not exist: {options.InputPath}");
            return 66;
        }

        if (!File.Exists(options.PatchPath))
        {
            Console.Error.WriteLine($"Declaration patch file does not exist: {options.PatchPath}");
            return 66;
        }

        string fullInputPath = Path.GetFullPath(options.InputPath);
        string fullPatchPath = Path.GetFullPath(options.PatchPath);
        string fullOutputPath = Path.GetFullPath(options.OutputPath);
        string fullAssetOutputPath = Path.GetFullPath(options.AssetOutputPath);
        var inputPaths = new List<string> { fullInputPath, fullPatchPath };
        if (options.IdentityPath is not null)
        {
            inputPaths.Add(Path.GetFullPath(options.IdentityPath));
        }

        var outputPaths = new List<string> { fullOutputPath, fullAssetOutputPath };
        if (options.IdentityOutputPath is not null)
        {
            outputPaths.Add(Path.GetFullPath(options.IdentityOutputPath));
        }

        foreach (string inputPath in inputPaths)
        {
            foreach (string outputPath in outputPaths)
            {
                EnsureDifferentPath(
                    inputPath,
                    outputPath,
                    "Declaration patch outputs cannot overwrite source, patch, or identity inputs.");
            }
        }

        IdentitySidecarDocument? identitySidecar = options.IdentityPath is null
            ? null
            : LoadIdentitySidecar(options.IdentityPath);
        MethodEffectCatalog effectCatalog = LoadEffectCatalog(options.EffectCatalogPath);
        var request = new CSharpCompilationRequest(
            options.AssemblyName,
            [new CSharpSourceDocument(
                GetLogicalInputPath(fullInputPath),
                File.ReadAllText(fullInputPath),
                identitySidecar)],
            options.ReferencePaths,
            effectCatalog);
        DeclarationPatchDocument patch = DeclarationPatchJson.Deserialize(File.ReadAllText(fullPatchPath));
        CSharpPatchResult result = new CSharpDeclarationPatchApplier().Apply(request, patch);
        foreach (UnifiedDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        if (!result.Succeeded || result.PatchedRequest is null || result.Analysis?.ScriptAssets is null)
        {
            Console.Error.WriteLine(
                "Declaration patch failed; source, identity, and asset outputs were not written.");
            return 3;
        }

        string patchedSource = AssertSinglePatchedSource(result.PatchedRequest);
        string outputLogicalPath = GetLogicalInputPath(fullOutputPath);
        IdentitySidecarDocument? updatedSidecar = identitySidecar is null
            ? null
            : AssertSingleIdentitySidecar(result.Analysis) with { SourcePath = outputLogicalPath };
        var outputRequest = new CSharpCompilationRequest(
            options.AssemblyName,
            [new CSharpSourceDocument(outputLogicalPath, patchedSource, updatedSidecar)],
            options.ReferencePaths,
            effectCatalog);
        CSharpAnalysisResult outputAnalysis = new CSharpSemanticPipeline().Analyze(outputRequest);
        foreach (UnifiedDiagnostic diagnostic in outputAnalysis.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        if (!outputAnalysis.Succeeded || outputAnalysis.ScriptAssets is null)
        {
            Console.Error.WriteLine(
                "Declaration patch output validation failed; no output files were written.");
            return 3;
        }

        var outputs = new List<OutputFile>
        {
            new(fullOutputPath, patchedSource),
            new(fullAssetOutputPath, ScriptAssetJson.Serialize(outputAnalysis.ScriptAssets) + "\n"),
        };
        if (updatedSidecar is not null)
        {
            IdentitySidecarDocument outputSidecar = AssertSingleIdentitySidecar(outputAnalysis);
            outputs.Add(new OutputFile(
                Path.GetFullPath(options.IdentityOutputPath!),
                IdentitySidecarJson.Serialize(outputSidecar) + "\n"));
        }

        WriteTransactionally(outputs);
        foreach (OutputFile output in outputs)
        {
            Console.WriteLine(Path.GetFullPath(output.Path));
        }

        return 0;
    }

    private static bool TryParseCompilationArguments(
        IReadOnlyList<string> args,
        out AnalyzeOptions? options)
    {
        options = null;
        if (args.Count < 2 ||
            args[0] is not ("analyze" or "analyze-files" or "emit" or "emit-files"))
        {
            return false;
        }

        string command = args[0];
        var inputPaths = new List<string>();
        int index = 1;
        while (index < args.Count && !args[index].StartsWith("--", StringComparison.Ordinal))
        {
            inputPaths.Add(args[index++]);
        }

        if (inputPaths.Count == 0 ||
            command is "analyze" or "emit" && inputPaths.Count != 1)
        {
            return false;
        }

        string? outputDirectory = null;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string configuration = "Debug";
        string? targetFramework = null;
        bool restore = true;
        bool build = true;
        var referencePaths = new List<string>();
        var identityPaths = new List<string>();
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--no-restore" && restore)
            {
                restore = false;
                continue;
            }
            if (option == "--no-build" && build)
            {
                build = false;
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--out" when outputDirectory is null:
                    outputDirectory = value;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--configuration" when configuration == "Debug":
                    configuration = value;
                    break;
                case "--framework" when targetFramework is null:
                    targetFramework = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                case "--identity":
                    identityPaths.Add(value);
                    break;
                default:
                    return false;
            }
        }

        options = new AnalyzeOptions(
            inputPaths,
            outputDirectory,
            effectCatalogPath,
            assemblyName,
            referencePaths,
            identityPaths,
            configuration,
            targetFramework,
            restore,
            build);
        return true;
    }

    private static bool TryParseIdentityArguments(IReadOnlyList<string> args, out IdentityOptions? options)
    {
        options = null;
        if (args.Count < 4 || args[0] != "identity-init" || args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? outputPath = null;
        string? projectPath = null;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string configuration = "Debug";
        bool configurationSpecified = false;
        string? targetFramework = null;
        string? dotNetPath = null;
        var referencePaths = new List<string>();
        bool restore = true;
        bool build = true;
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option is "--no-restore" or "--no-build")
            {
                if (option == "--no-restore")
                {
                    restore = false;
                }
                else
                {
                    build = false;
                }
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--project" when projectPath is null:
                    projectPath = value;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--configuration" when !configurationSpecified:
                    configuration = value;
                    configurationSpecified = true;
                    break;
                case "--framework" when targetFramework is null:
                    targetFramework = value;
                    break;
                case "--dotnet" when dotNetPath is null:
                    dotNetPath = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                default:
                    return false;
            }
        }

        if (outputPath is null)
        {
            return false;
        }

        if (projectPath is null &&
            (targetFramework is not null ||
             dotNetPath is not null ||
             configurationSpecified ||
             !restore ||
             !build))
        {
            return false;
        }

        options = new IdentityOptions(
            inputPath,
            outputPath,
            projectPath,
            effectCatalogPath,
            assemblyName,
            referencePaths,
            configuration,
            targetFramework,
            dotNetPath,
            restore,
            build);
        return true;
    }

    private static bool TryParsePatchArguments(
        IReadOnlyList<string> args,
        bool isPlan,
        out PatchOptions? options)
    {
        options = null;
        string command = isPlan ? "apply-plan" : "apply-patch";
        string editOption = isPlan ? "--plan" : "--patch";
        if (args.Count < 6 || args[0] != command || args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? editDocumentPath = null;
        string? outputPath = null;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string? identityPath = null;
        string? identityOutputPath = null;
        var referencePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            if (option == editOption && editDocumentPath is null)
            {
                editDocumentPath = value;
                continue;
            }

            switch (option)
            {
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                case "--identity" when identityPath is null:
                    identityPath = value;
                    break;
                case "--out-identity" when identityOutputPath is null:
                    identityOutputPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (editDocumentPath is null || outputPath is null ||
            (identityPath is null) != (identityOutputPath is null))
        {
            return false;
        }

        options = new PatchOptions(
            inputPath,
            editDocumentPath,
            outputPath,
            effectCatalogPath,
            assemblyName ?? "Finare.Analysis",
            referencePaths,
            identityPath,
            identityOutputPath);
        return true;
    }

    private static bool TryParseDeclarationPatchArguments(
        IReadOnlyList<string> args,
        out DeclarationPatchOptions? options)
    {
        options = null;
        if (args.Count < 8 || args[0] != "apply-declaration-patch" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? patchPath = null;
        string? outputPath = null;
        string? assetOutputPath = null;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string? identityPath = null;
        string? identityOutputPath = null;
        var referencePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--declaration-patch" when patchPath is null:
                    patchPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--out-asset" when assetOutputPath is null:
                    assetOutputPath = value;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                case "--identity" when identityPath is null:
                    identityPath = value;
                    break;
                case "--out-identity" when identityOutputPath is null:
                    identityOutputPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (patchPath is null || outputPath is null || assetOutputPath is null ||
            (identityPath is null) != (identityOutputPath is null))
        {
            return false;
        }

        options = new DeclarationPatchOptions(
            inputPath,
            patchPath,
            outputPath,
            assetOutputPath,
            effectCatalogPath,
            assemblyName ?? "Finare.Analysis",
            referencePaths,
            identityPath,
            identityOutputPath);
        return true;
    }

}
