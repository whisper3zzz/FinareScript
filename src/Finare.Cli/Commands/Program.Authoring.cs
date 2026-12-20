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
    private static int RunProductGuidance(IReadOnlyList<string> args)
    {
        if (args.Count < 2 || args.Count > 5 ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            PrintUsage();
            return 64;
        }

        string topic = args[1];
        string? sdkRoot = null;
        bool writeJson = false;
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--json" && !writeJson)
            {
                writeJson = true;
                continue;
            }
            if (option == "--sdk-root" && sdkRoot is null && index < args.Count &&
                !args[index].StartsWith("--", StringComparison.Ordinal))
            {
                sdkRoot = args[index++];
                continue;
            }
            PrintUsage();
            return 64;
        }

        ProductGuidanceDocument document = ProductGuidanceCatalog.Resolve(topic, sdkRoot);
        Console.WriteLine(writeJson
            ? ProductGuidanceCatalog.Serialize(document)
            : document.Path);
        return 0;
    }

    private static int RunSemanticDiff(IReadOnlyList<string> args)
    {
        if (!TryParseSemanticDiffArguments(args, out SemanticDiffOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without semantic diff options.");
        foreach (string input in new[] { options.BaselinePath, options.TargetPath })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine($"Semantic graph input does not exist: {input}");
                return 66;
            }
        }

        string outputPath = Path.GetFullPath(options.OutputPath);
        EnsureDifferentPath(
            options.BaselinePath,
            outputPath,
            "Semantic diff output cannot overwrite the baseline graph.");
        EnsureDifferentPath(
            options.TargetPath,
            outputPath,
            "Semantic diff output cannot overwrite the target graph.");
        SemanticGraphDiffDocument diff = new SemanticGraphDiffer().Compare(
            GraphJson.Deserialize(File.ReadAllText(options.BaselinePath)),
            GraphJson.Deserialize(File.ReadAllText(options.TargetPath)));
        WriteAtomically(outputPath, SemanticGraphReviewJson.SerializeDiff(diff) + "\n");
        Console.WriteLine(outputPath);
        Console.WriteLine(
            $"semantic changes={diff.Summary.ChangeCount}; " +
            $"functions +{diff.Summary.AddedFunctions} " +
            $"-{diff.Summary.RemovedFunctions} ~{diff.Summary.ModifiedFunctions}");
        return options.FailOnChange && diff.Summary.ChangeCount > 0 ? 3 : 0;
    }

    private static int RunSemanticMerge(IReadOnlyList<string> args)
    {
        if (!TryParseSemanticMergeArguments(args, out SemanticMergeOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without semantic merge options.");
        foreach (string input in new[]
                 {
                     options.BaselinePath,
                     options.OursPath,
                     options.TheirsPath,
                 })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine($"Semantic graph input does not exist: {input}");
                return 66;
            }
        }

        string reportPath = Path.GetFullPath(options.ReportPath);
        string outputPath = Path.GetFullPath(options.OutputPath);
        foreach (string input in new[]
                 {
                     options.BaselinePath,
                     options.OursPath,
                     options.TheirsPath,
                 })
        {
            EnsureDifferentPath(
                input,
                reportPath,
                "Semantic merge report cannot overwrite an input graph.");
            EnsureDifferentPath(
                input,
                outputPath,
                "Semantic merge output cannot overwrite an input graph.");
        }
        EnsureDifferentPath(
            reportPath,
            outputPath,
            "Semantic merge report and graph output require different paths.");

        SemanticGraphMergeResult result = new SemanticGraphMerger().Merge(
            GraphJson.Deserialize(File.ReadAllText(options.BaselinePath)),
            GraphJson.Deserialize(File.ReadAllText(options.OursPath)),
            GraphJson.Deserialize(File.ReadAllText(options.TheirsPath)));
        string report = SemanticGraphReviewJson.SerializeMerge(result.Document) + "\n";
        if (!result.Succeeded || result.MergedGraph is null)
        {
            WriteAtomically(reportPath, report);
            Console.WriteLine(reportPath);
            Console.Error.WriteLine(
                $"Semantic merge has {result.Document.Summary.ConflictCount} conflict(s); " +
                "no merged graph was written.");
            return 3;
        }

        WriteTransactionally(
        [
            new OutputFile(reportPath, report),
            new OutputFile(outputPath, GraphJson.Serialize(result.MergedGraph) + "\n"),
        ]);
        Console.WriteLine(reportPath);
        Console.WriteLine(outputPath);
        Console.WriteLine(
            $"semantic merge clean; ours={result.Document.Summary.OursResolutions}; " +
            $"theirs={result.Document.Summary.TheirsResolutions}; " +
            $"identical={result.Document.Summary.IdenticalResolutions}; " +
            $"removed={result.Document.Summary.RemovedFunctions}");
        return 0;
    }

    private static bool TryParseSemanticDiffArguments(
        IReadOnlyList<string> args,
        out SemanticDiffOptions? options)
    {
        options = null;
        if (args.Count < 5 || args[0] != "semantic-diff" ||
            args[1].StartsWith("--", StringComparison.Ordinal) ||
            args[2].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string? output = null;
        bool failOnChange = false;
        for (int index = 3; index < args.Count; index++)
        {
            if (args[index] == "--fail-on-change")
            {
                failOnChange = true;
                continue;
            }
            if (args[index] == "--out" && index + 1 < args.Count)
            {
                output = args[++index];
                continue;
            }
            return false;
        }

        if (string.IsNullOrWhiteSpace(output))
        {
            return false;
        }
        options = new SemanticDiffOptions(args[1], args[2], output, failOnChange);
        return true;
    }

    private static int RunAiProposalPack(IReadOnlyList<string> args)
    {
        if (!TryParseAiProposalPackArguments(args, out AiProposalPackOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without AI proposal options.");
        string planPath = Path.GetFullPath(options.PlanPath);
        if (!File.Exists(planPath))
        {
            Console.Error.WriteLine($"Semantic patch plan does not exist: {planPath}");
            return 66;
        }
        string outputPath = Path.GetFullPath(options.OutputPath);
        EnsureDifferentPath(planPath, outputPath, "AI proposal output");
        SemanticPatchPlanDocument plan = SemanticPatchPlanJson.Deserialize(
            File.ReadAllText(planPath));
        AiSemanticPatchProposalDocument proposal = AiSemanticPatchProposalDocument.Create(
            AiSemanticPatchProposalDraft.Create(
                options.Title,
                options.Intent,
                new AiSemanticPatchProposalProducer(
                    options.Producer,
                    options.ProducerVersion,
                    options.Model),
                plan));
        WriteAtomically(outputPath, AiSemanticPatchProposalJson.Serialize(proposal) + "\n");
        Console.WriteLine(outputPath);
        Console.WriteLine(proposal.ProposalId);
        Console.WriteLine($"typedSteps={proposal.Plan.Steps.Count}");
        return 0;
    }

    private static bool TryParseAiProposalPackArguments(
        IReadOnlyList<string> args,
        out AiProposalPackOptions? options)
    {
        options = null;
        if (args.Count < 12 || args[0] != "ai-proposal-pack" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string? title = null;
        string? intent = null;
        string? producer = null;
        string? producerVersion = null;
        string? model = null;
        string? output = null;
        for (int index = 2; index < args.Count; index++)
        {
            string option = args[index];
            if (index + 1 >= args.Count)
            {
                return false;
            }
            string value = args[++index];
            switch (option)
            {
                case "--title" when title is null:
                    title = value;
                    break;
                case "--intent" when intent is null:
                    intent = value;
                    break;
                case "--producer" when producer is null:
                    producer = value;
                    break;
                case "--producer-version" when producerVersion is null:
                    producerVersion = value;
                    break;
                case "--model" when model is null:
                    model = value;
                    break;
                case "--out" when output is null:
                    output = value;
                    break;
                default:
                    return false;
            }
        }

        if (string.IsNullOrWhiteSpace(title) || string.IsNullOrWhiteSpace(intent) ||
            string.IsNullOrWhiteSpace(producer) || string.IsNullOrWhiteSpace(producerVersion) ||
            string.IsNullOrWhiteSpace(output))
        {
            return false;
        }
        options = new AiProposalPackOptions(
            args[1], title, intent, producer, producerVersion, model, output);
        return true;
    }

    private static bool TryParseSemanticMergeArguments(
        IReadOnlyList<string> args,
        out SemanticMergeOptions? options)
    {
        options = null;
        if (args.Count < 8 || args[0] != "semantic-merge" ||
            args.Skip(1).Take(3).Any(static value => value.StartsWith("--", StringComparison.Ordinal)))
        {
            return false;
        }

        string? report = null;
        string? output = null;
        for (int index = 4; index < args.Count; index++)
        {
            if (args[index] == "--report" && index + 1 < args.Count)
            {
                report = args[++index];
                continue;
            }
            if (args[index] == "--out" && index + 1 < args.Count)
            {
                output = args[++index];
                continue;
            }
            return false;
        }

        if (string.IsNullOrWhiteSpace(report) || string.IsNullOrWhiteSpace(output))
        {
            return false;
        }
        options = new SemanticMergeOptions(args[1], args[2], args[3], report, output);
        return true;
    }

    private static int RunRoundTripVerification(IReadOnlyList<string> args)
    {
        if (!TryParseRoundTripArguments(args, out RoundTripOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without round-trip options.");
        var inputPaths = new List<string>
        {
            options.VisualSourcePath,
            options.CodeSourcePath,
            options.RequirementPath,
        };
        inputPaths.AddRange(options.ReferencePaths);
        if (options.VisualIdentityPath is not null)
        {
            inputPaths.Add(options.VisualIdentityPath);
        }
        if (options.CodeIdentityPath is not null)
        {
            inputPaths.Add(options.CodeIdentityPath);
        }
        foreach (string path in inputPaths)
        {
            if (!File.Exists(path))
            {
                Console.Error.WriteLine($"Round-trip input does not exist: {path}");
                return 66;
            }
        }

        IdentitySidecarDocument? visualIdentity = options.VisualIdentityPath is null
            ? null
            : LoadIdentitySidecar(options.VisualIdentityPath);
        IdentitySidecarDocument? codeIdentity = options.CodeIdentityPath is null
            ? null
            : LoadIdentitySidecar(options.CodeIdentityPath);
        string logicalPath = visualIdentity?.SourcePath ?? codeIdentity?.SourcePath ??
            Path.GetFileName(options.VisualSourcePath);
        if (visualIdentity is not null && codeIdentity is not null &&
            !string.Equals(
                visualIdentity.SourcePath,
                codeIdentity.SourcePath,
                StringComparison.Ordinal))
        {
            throw new ArgumentException(
                "Visual and C# identity sidecars must describe the same logical source path.");
        }

        string[] references = options.ReferencePaths
            .Select(Path.GetFullPath)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();
        var visualRequest = new CSharpCompilationRequest(
            options.AssemblyName,
            [new CSharpSourceDocument(
                logicalPath,
                File.ReadAllText(options.VisualSourcePath),
                visualIdentity)],
            references);
        var codeRequest = new CSharpCompilationRequest(
            options.AssemblyName,
            [new CSharpSourceDocument(
                logicalPath,
                File.ReadAllText(options.CodeSourcePath),
                codeIdentity)],
            references);
        RoundTripRequirementDocument requirements = RoundTripRequirementJson.Deserialize(
            File.ReadAllText(options.RequirementPath));
        try
        {
            RoundTripEquivalenceReport report = new RoundTripEquivalenceVerifier().Verify(
                visualRequest,
                codeRequest,
                requirements.ToRequirements());
            string fullReportPath = Path.GetFullPath(options.ReportPath);
            WriteAtomically(
                fullReportPath,
                RoundTripEquivalenceJson.Serialize(report) + "\n");
            Console.WriteLine(fullReportPath);
            Console.WriteLine(
                $"Round-trip equivalence: {(report.Passed ? "PASS" : "FAIL")} " +
                $"(methods={report.Methods.Count}, assets={report.AssetEquivalent})");
            return report.Passed ? 0 : 3;
        }
        catch (ExecutionCompilationException exception)
        {
            foreach (UnifiedDiagnostic diagnostic in exception.Diagnostics)
            {
                Console.Error.WriteLine(FormatDiagnostic(diagnostic));
            }
            Console.Error.WriteLine(exception.Message);
            return 2;
        }
    }

    private static int RunProjectApply(IReadOnlyList<string> args, bool isPlan)
    {
        if (!TryParseProjectPatchArguments(args, isPlan, out ProjectPatchOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without project patch options.");
        if (!File.Exists(options.ProjectPath))
        {
            Console.Error.WriteLine($"C# project does not exist: {options.ProjectPath}");
            return 66;
        }
        if (!File.Exists(options.EditDocumentPath))
        {
            Console.Error.WriteLine(
                $"{(isPlan ? "Patch plan" : "Patch")} does not exist: " +
                options.EditDocumentPath);
            return 66;
        }

        CSharpCompilationRequest request;
        try
        {
            request = LoadAnalysisRequest(new AnalyzeOptions(
                [options.ProjectPath],
                null,
                options.EffectCatalogPath,
                options.AssemblyName,
                options.ReferencePaths,
                options.IdentityPaths,
                options.Configuration,
                options.TargetFramework,
                options.Restore,
                options.Build));
        }
        catch (CSharpProjectLoadException exception)
        {
            Console.Error.WriteLine($"error USCS3001: {exception.Message}");
            return 2;
        }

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
        if (!result.Succeeded || result.PatchedRequest is null || result.Analysis is null)
        {
            Console.Error.WriteLine(
                $"Project {(isPlan ? "patch plan" : "patch")} failed; no source was written.");
            return 3;
        }

        string fullOutputDirectory = Path.GetFullPath(options.OutputDirectory);
        var originalSources = request.Sources.ToDictionary(
            static source => source.LogicalPath,
            StringComparer.Ordinal);
        CSharpSourceDocument[] changedSources = result.PatchedRequest.Sources
            .Where(source => !originalSources.TryGetValue(
                    source.LogicalPath,
                    out CSharpSourceDocument? original) ||
                !string.Equals(source.Source, original.Source, StringComparison.Ordinal))
            .OrderBy(static source => source.LogicalPath, StringComparer.Ordinal)
            .ToArray();
        if (changedSources.Length == 0)
        {
            throw new InvalidOperationException("A successful project patch changed no source documents.");
        }

        Dictionary<string, IdentitySidecarDocument> updatedIdentities = result.Analysis.IdentitySidecars
            .ToDictionary(static sidecar => sidecar.SourcePath, StringComparer.Ordinal);
        var outputs = new List<OutputFile>();
        foreach (CSharpSourceDocument source in changedSources)
        {
            string sourceOutputPath = ResolveOutputPath(fullOutputDirectory, source.LogicalPath);
            outputs.Add(new OutputFile(sourceOutputPath, source.Source));
            if (updatedIdentities.TryGetValue(
                    source.LogicalPath,
                    out IdentitySidecarDocument? identity))
            {
                outputs.Add(new OutputFile(
                    sourceOutputPath + ".usids",
                    IdentitySidecarJson.Serialize(identity) + "\n"));
            }
        }
        WriteTransactionally(outputs);
        foreach (OutputFile output in outputs)
        {
            Console.WriteLine(Path.GetFullPath(output.Path));
        }
        return 0;
    }

    private static int RunLayout(IReadOnlyList<string> args, bool synchronize)
    {
        if (!TryParseLayoutArguments(args, synchronize, out LayoutOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException("Argument parsing succeeded without layout options.");
        if (!File.Exists(options.GraphPath))
        {
            Console.Error.WriteLine($"Graph document does not exist: {options.GraphPath}");
            return 66;
        }

        if (options.LayoutPath is not null && !File.Exists(options.LayoutPath))
        {
            Console.Error.WriteLine($"Graph layout sidecar does not exist: {options.LayoutPath}");
            return 66;
        }

        string fullGraphPath = Path.GetFullPath(options.GraphPath);
        string fullOutputPath = Path.GetFullPath(options.OutputPath);
        EnsureDifferentPath(
            fullGraphPath,
            fullOutputPath,
            "Graph layout output cannot overwrite the semantic graph document.");
        GraphDocument graph = GraphJson.Deserialize(File.ReadAllText(fullGraphPath));
        var layoutSynchronizer = new GraphLayoutSynchronizer();
        GraphLayoutDocument result;
        if (options.LayoutPath is null)
        {
            result = layoutSynchronizer.Create(graph);
        }
        else
        {
            string fullLayoutPath = Path.GetFullPath(options.LayoutPath);
            EnsureDifferentPath(
                fullLayoutPath,
                fullOutputPath,
                "In-place graph layout synchronization is not supported; choose a different --out path.");
            result = layoutSynchronizer.Synchronize(
                graph,
                GraphLayoutJson.Deserialize(File.ReadAllText(fullLayoutPath)));
        }

        WriteAtomically(fullOutputPath, GraphLayoutJson.Serialize(result) + "\n");
        Console.WriteLine(fullOutputPath);
        return 0;
    }

    private static bool TryParseRoundTripArguments(
        IReadOnlyList<string> args,
        out RoundTripOptions? options)
    {
        options = null;
        if (args.Count < 7 || args[0] != "verify-roundtrip" ||
            args[1].StartsWith("--", StringComparison.Ordinal) ||
            args[2].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string visualSourcePath = args[1];
        string codeSourcePath = args[2];
        string? requirementPath = null;
        string? reportPath = null;
        string? visualIdentityPath = null;
        string? codeIdentityPath = null;
        string? assemblyName = null;
        var referencePaths = new List<string>();
        int index = 3;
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
                case "--requirements" when requirementPath is null:
                    requirementPath = value;
                    break;
                case "--report" when reportPath is null:
                    reportPath = value;
                    break;
                case "--visual-identity" when visualIdentityPath is null:
                    visualIdentityPath = value;
                    break;
                case "--code-identity" when codeIdentityPath is null:
                    codeIdentityPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                default:
                    return false;
            }
        }

        if (requirementPath is null || reportPath is null ||
            (visualIdentityPath is null) != (codeIdentityPath is null))
        {
            return false;
        }

        options = new RoundTripOptions(
            visualSourcePath,
            codeSourcePath,
            requirementPath,
            reportPath,
            visualIdentityPath,
            codeIdentityPath,
            assemblyName ?? "Finare.RoundTrip",
            referencePaths);
        return true;
    }

    private static bool TryParseProjectPatchArguments(
        IReadOnlyList<string> args,
        bool isPlan,
        out ProjectPatchOptions? options)
    {
        options = null;
        string command = isPlan ? "apply-project-plan" : "apply-project-patch";
        string editOption = isPlan ? "--plan" : "--patch";
        if (args.Count < 6 || args[0] != command ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string projectPath = args[1];
        string? editDocumentPath = null;
        string? outputDirectory = null;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string configuration = "Debug";
        string? targetFramework = null;
        bool restore = true;
        bool build = true;
        var referencePaths = new List<string>();
        var identityPaths = new List<string>();
        int index = 2;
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
            if (option == editOption && editDocumentPath is null)
            {
                editDocumentPath = value;
                continue;
            }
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

        if (editDocumentPath is null || outputDirectory is null)
        {
            return false;
        }
        options = new ProjectPatchOptions(
            projectPath,
            editDocumentPath,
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

    private static bool TryParseLayoutArguments(
        IReadOnlyList<string> args,
        bool synchronize,
        out LayoutOptions? options)
    {
        options = null;
        string command = synchronize ? "layout-sync" : "layout-init";
        if (args.Count < 4 || args[0] != command || args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string graphPath = args[1];
        string? layoutPath = null;
        string? outputPath = null;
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
                case "--layout" when synchronize && layoutPath is null:
                    layoutPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (outputPath is null || synchronize && layoutPath is null)
        {
            return false;
        }

        options = new LayoutOptions(graphPath, layoutPath, outputPath);
        return true;
    }

    private static int RunScriptClassReferencePlan(IReadOnlyList<string> args)
    {
        if (!TryParseScriptClassReferencePlanArguments(
                args,
                out ScriptClassReferencePlanOptions? options) ||
            options is null)
        {
            PrintUsage();
            return 64;
        }

        CSharpProjectLoadResult project = new CSharpProjectLoader().Load(
            options.ProjectPath,
            options: new CSharpProjectLoadOptions(
                options.Configuration,
                options.TargetFramework,
                options.Restore,
                options.Build,
                DotNetPath: options.DotNetPath));
        CSharpTypeReferencePlan plan = new CSharpTypeReferencePlanner().Plan(
            project,
            options.ManagedTypeName,
            options.ReplacementTypeName);
        string json = JsonSerializer.Serialize(
            plan,
            UnifiedJson.CreateOptions(writeIndented: true)) + "\n";
        WriteAtomically(options.OutputPath, json);
        Console.WriteLine(Path.GetFullPath(options.OutputPath));
        return 0;
    }

    private static bool TryParseScriptClassReferencePlanArguments(
        IReadOnlyList<string> args,
        out ScriptClassReferencePlanOptions? options)
    {
        options = null;
        if (args.Count < 2 || args[0] != "script-class-reference-plan")
        {
            return false;
        }
        string projectPath = args[1];
        string? managedTypeName = null;
        string? replacementTypeName = null;
        string? outputPath = null;
        string configuration = "Debug";
        string? targetFramework = null;
        string? dotNetPath = null;
        bool restore = false;
        bool build = false;
        for (int index = 2; index < args.Count; index++)
        {
            string option = args[index];
            if (option == "--restore")
            {
                restore = true;
                continue;
            }
            if (option == "--build")
            {
                build = true;
                continue;
            }
            if (++index >= args.Count)
            {
                return false;
            }
            string value = args[index];
            switch (option)
            {
                case "--type" when managedTypeName is null:
                    managedTypeName = value;
                    break;
                case "--new-name" when replacementTypeName is null:
                    replacementTypeName = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--configuration":
                    configuration = value;
                    break;
                case "--framework" when targetFramework is null:
                    targetFramework = value;
                    break;
                case "--dotnet" when dotNetPath is null:
                    dotNetPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (string.IsNullOrWhiteSpace(projectPath) ||
            string.IsNullOrWhiteSpace(managedTypeName) ||
            string.IsNullOrWhiteSpace(outputPath) ||
            string.IsNullOrWhiteSpace(configuration))
        {
            return false;
        }
        options = new ScriptClassReferencePlanOptions(
            projectPath,
            managedTypeName,
            replacementTypeName,
            outputPath,
            configuration,
            targetFramework,
            restore,
            build,
            dotNetPath);
        return true;
    }

}
