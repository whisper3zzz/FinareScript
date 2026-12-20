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
    public static int Main(string[] args)
    {
        try
        {
            return Run(args);
        }
        catch (FileNotFoundException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 66;
        }
        catch (Exception exception) when (exception is
            JsonException or ArgumentException or InvalidDataException)
        {
            Console.Error.WriteLine(exception.Message);
            return 65;
        }
        catch (IOException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 74;
        }
    }

    private static int Run(IReadOnlyList<string> args)
    {
        if (args.Count > 0 && args[0] == "identity-init")
        {
            return RunIdentityInit(args);
        }

        if (args.Count > 0 && args[0] == "script-class-reference-plan")
        {
            return RunScriptClassReferencePlan(args);
        }

        if (args.Count > 0 && args[0] == "script-class-identity-plan")
        {
            return ScriptClassIdentityPlanCommand.Run(args);
        }

        if (args.Count > 0 && args[0] == "layout-init")
        {
            return RunLayout(args, synchronize: false);
        }

        if (args.Count > 0 && args[0] == "layout-sync")
        {
            return RunLayout(args, synchronize: true);
        }

        if (args.Count > 0 && args[0] == "semantic-diff")
        {
            return RunSemanticDiff(args);
        }

        if (args.Count > 0 && args[0] == "semantic-merge")
        {
            return RunSemanticMerge(args);
        }

        if (args.Count > 0 && args[0] == "ai-proposal-pack")
        {
            return RunAiProposalPack(args);
        }

        if (args.Count > 0 && args[0] == "apply-patch")
        {
            return RunApply(args, isPlan: false);
        }

        if (args.Count > 0 && args[0] == "apply-plan")
        {
            return RunApply(args, isPlan: true);
        }

        if (args.Count > 0 && args[0] is "apply-project-patch" or "apply-project-plan")
        {
            return RunProjectApply(args, isPlan: args[0] == "apply-project-plan");
        }

        if (args.Count > 0 && args[0] == "apply-declaration-patch")
        {
            return RunDeclarationApply(args);
        }

        if (args.Count > 0 && args[0] == "execute")
        {
            return RunExecute(args);
        }

        if (args.Count > 0 && args[0] == "chunk-pack")
        {
            return RunChunkPack(args);
        }

        if (args.Count > 0 && args[0] == "chunk-inspect")
        {
            return RunChunkInspect(args);
        }

        if (args.Count > 0 && args[0] == "chunk-profile")
        {
            return RunChunkProfile(args);
        }

        if (args.Count > 0 && args[0] == "chunk-first-tick-profile")
        {
            return RunChunkFirstTickProfile(args);
        }

        if (args.Count > 0 && args[0] is "upgrade-plan" or "upgrade-apply")
        {
            return RunUpgrade(args, isPlan: args[0] == "upgrade-plan");
        }

        if (args.Count > 0 && args[0] == "diagnostics-bundle")
        {
            return RunDiagnosticsBundle(args);
        }

        if (args.Count > 0 && args[0] == "adopt")
        {
            return RunUnrealProjectAdoption(args);
        }

        if (args.Count > 0 && args[0] == "doctor")
        {
            return RunUnrealProjectDoctor(args);
        }

        if (args.Count > 0 && args[0] == "guide")
        {
            return RunProductGuidance(args);
        }

        if (args.Count > 0 && args[0] == "debug-serve")
        {
            return RunDebugServe(args);
        }

        if (args.Count > 0 && args[0] == "debug-frame-serve")
        {
            return RunDebugFrameServe(args);
        }

        if (args.Count > 0 && args[0] == "ue-bindings")
        {
            return RunUnrealBindings(args);
        }

        if (args.Count > 0 && args[0] == "ue-reflection-hints")
        {
            return RunUnrealReflectionHints(args);
        }

        if (args.Count > 0 && args[0] == "ue-data-plane")
        {
            return RunUnrealDataPlane(args);
        }

        if (args.Count > 0 && args[0] == "ue-data-plane-extension")
        {
            return RunUnrealDataPlaneExtension(args);
        }

        if (args.Count > 0 && args[0] == "ue-profile-diagnose")
        {
            return RunUnrealProfileDiagnosis(args);
        }

        if (args.Count > 0 && args[0] == "ue-workload-compare")
        {
            return RunUnrealWorkloadComparison(args);
        }

        if (args.Count > 0 && args[0] == "ue-workload-budget")
        {
            return RunUnrealWorkloadBudget(args);
        }

        if (args.Count > 0 && args[0] == "ue-usability-budget")
        {
            return RunUnrealUsabilityBudget(args);
        }

        if (args.Count > 0 && args[0] == "ue-workload-assemble")
        {
            return RunUnrealWorkloadAssembly(args);
        }

        if (args.Count > 0 && args[0] == "ue-workload-capture")
        {
            return RunUnrealWorkloadCapture(args);
        }

        if (args.Count > 0 && args[0] == "verify-roundtrip")
        {
            return RunRoundTripVerification(args);
        }

        if (args.Count > 0 && args[0] is "emit" or "emit-files")
        {
            return RunEmit(args);
        }

        return RunAnalyze(args);
    }

    private static CSharpSourceDocument[] LoadSources(
        IReadOnlyList<string> inputPaths,
        IReadOnlyList<string> identityPaths)
    {
        var identities = new Dictionary<string, IdentitySidecarDocument>(StringComparer.Ordinal);
        foreach (string identityPath in identityPaths)
        {
            IdentitySidecarDocument sidecar = LoadIdentitySidecar(identityPath);
            if (!identities.TryAdd(sidecar.SourcePath, sidecar))
            {
                throw new ArgumentException(
                    $"More than one identity sidecar was supplied for '{sidecar.SourcePath}'.");
            }
        }

        CSharpSourceDocument[] sources = inputPaths
            .Select(Path.GetFullPath)
            .Select(fullPath =>
            {
                string logicalPath = GetLogicalInputPath(fullPath);
                identities.Remove(logicalPath, out IdentitySidecarDocument? sidecar);
                return new CSharpSourceDocument(
                    logicalPath,
                    File.ReadAllText(fullPath),
                    sidecar);
            })
            .ToArray();
        if (identities.Count > 0)
        {
            throw new ArgumentException(
                $"Identity sidecar '{identities.Values.First().SourcePath}' does not match any input source.");
        }

        return sources;
    }

    private static CSharpCompilationRequest LoadAnalysisRequest(AnalyzeOptions options)
    {
        MethodEffectCatalog effectCatalog = LoadEffectCatalog(options.EffectCatalogPath);
        bool projectInput = options.InputPaths.Count == 1 &&
            string.Equals(
                Path.GetExtension(options.InputPaths[0]),
                ".csproj",
                StringComparison.OrdinalIgnoreCase);
        if (!projectInput && options.InputPaths.Any(path =>
                string.Equals(
                    Path.GetExtension(path),
                    ".csproj",
                    StringComparison.OrdinalIgnoreCase)))
        {
            throw new CSharpProjectLoadException(
                "A .csproj must be the command's only input; MSBuild owns its complete Compile item set.");
        }
        if (!projectInput)
        {
            if (options.Configuration != "Debug" || options.TargetFramework is not null ||
                !options.Restore || !options.Build)
            {
                throw new CSharpProjectLoadException(
                    "--configuration, --framework, --no-restore, and --no-build require a .csproj input.");
            }
            CSharpSourceDocument[] sources = LoadSources(options.InputPaths, options.IdentityPaths);
            return new CSharpCompilationRequest(
                options.AssemblyName ?? "Finare.Analysis",
                sources,
                options.ReferencePaths,
                effectCatalog);
        }

        CSharpProjectLoadResult loaded = new CSharpProjectLoader().Load(
            options.InputPaths[0],
            effectCatalog,
            new CSharpProjectLoadOptions(
                options.Configuration,
                options.TargetFramework,
                options.Restore,
                options.Build));
        CSharpSourceDocument[] projectSources = AttachIdentitySidecars(
            loaded.Request.Sources,
            loaded.Sources,
            options.IdentityPaths);
        string[] compileReferences = loaded.Request.ReferencePaths
            .Concat(options.ReferencePaths.Select(Path.GetFullPath))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();
        string[] runtimeReferences = loaded.Request.RuntimeReferencePaths
            .Concat(options.ReferencePaths.Select(Path.GetFullPath))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();
        return new CSharpCompilationRequest(
            options.AssemblyName ?? loaded.Request.AssemblyName,
            projectSources,
            compileReferences,
            effectCatalog,
            loaded.Request.Settings,
            runtimeReferences,
            loaded.Request.IncludeDefaultReferences, loaded.Request.SourceGeneratorPaths);
    }

    internal static CSharpSourceDocument[] AttachIdentitySidecars(
        IReadOnlyList<CSharpSourceDocument> sources,
        IReadOnlyList<CSharpProjectSource> projectSources,
        IReadOnlyList<string> identityPaths)
    {
        // Ordinary builds and authoring must consume the same persistent IDs.
        // Explicit paths still support existing portable/non-adjacent sidecars.
        identityPaths = identityPaths.Select(Path.GetFullPath)
            .Concat(projectSources.Select(source => source.Path + ".usids").Where(File.Exists))
            .Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        var identities = new List<ProjectIdentityInput>(identityPaths.Count);
        var identitySourcePaths = new HashSet<string>(StringComparer.Ordinal);
        foreach (string identityPath in identityPaths)
        {
            IdentitySidecarDocument sidecar = LoadIdentitySidecar(identityPath);
            if (!identitySourcePaths.Add(sidecar.SourcePath))
            {
                throw new ArgumentException(
                    $"More than one identity sidecar was supplied for '{sidecar.SourcePath}'.");
            }

            identities.Add(new ProjectIdentityInput(Path.GetFullPath(identityPath), sidecar));
        }

        Dictionary<string, CSharpProjectSource> physicalSources = projectSources
            .ToDictionary(static source => source.LogicalPath, StringComparer.Ordinal);
        var assigned = new Dictionary<string, ProjectIdentityInput>(StringComparer.Ordinal);
        foreach (ProjectIdentityInput identity in identities)
        {
            CSharpSourceDocument[] exactMatches = sources
                .Where(source => string.Equals(
                    source.LogicalPath,
                    identity.Sidecar.SourcePath,
                    StringComparison.Ordinal))
                .ToArray();
            CSharpSourceDocument[] matches = exactMatches.Length > 0
                ? exactMatches
                : sources
                    .Where(source =>
                        physicalSources.TryGetValue(
                            source.LogicalPath,
                            out CSharpProjectSource? projectSource) &&
                        IdentityBelongsToProjectSource(identity, projectSource.Path))
                    .ToArray();
            if (matches.Length != 1)
            {
                string reason = matches.Length == 0 ? "does not match" : "ambiguously matches";
                throw new ArgumentException(
                    $"Identity sidecar '{identity.Sidecar.SourcePath}' {reason} a project source.");
            }
            if (!assigned.TryAdd(matches[0].LogicalPath, identity))
            {
                throw new ArgumentException(
                    $"More than one identity sidecar matched project source '{matches[0].LogicalPath}'.");
            }
        }

        CSharpSourceDocument[] attached = sources
            .Select(source =>
            {
                assigned.TryGetValue(source.LogicalPath, out ProjectIdentityInput? identity);
                return new CSharpSourceDocument(
                    identity?.Sidecar.SourcePath ?? source.LogicalPath,
                    source.Source,
                    identity?.Sidecar,
                    source.IdentityPins);
            })
            .ToArray();

        return attached;
    }

    private static bool IdentityBelongsToProjectSource(
        ProjectIdentityInput identity,
        string physicalSourcePath)
    {
        string fullSourcePath = Path.GetFullPath(physicalSourcePath);
        if (identity.Path.EndsWith(".usids", StringComparison.OrdinalIgnoreCase))
        {
            string adjacentSourcePath = Path.GetFullPath(
                identity.Path[..^".usids".Length]);
            if (string.Equals(
                adjacentSourcePath,
                fullSourcePath,
                StringComparison.OrdinalIgnoreCase))
            {
                return true;
            }
        }

        string sidecarSourcePath = identity.Sidecar.SourcePath.Replace('\\', '/');
        if (Path.IsPathRooted(identity.Sidecar.SourcePath))
        {
            return string.Equals(
                Path.GetFullPath(identity.Sidecar.SourcePath),
                fullSourcePath,
                StringComparison.OrdinalIgnoreCase);
        }

        string normalizedSourcePath = fullSourcePath.Replace('\\', '/');
        string normalizedSuffix = "/" + sidecarSourcePath.TrimStart('/');
        return normalizedSourcePath.EndsWith(normalizedSuffix, StringComparison.OrdinalIgnoreCase);
    }

    private static IdentitySidecarDocument LoadIdentitySidecar(string path)
    {
        if (!File.Exists(path))
        {
            throw new FileNotFoundException("Identity sidecar does not exist.", path);
        }

        return IdentitySidecarJson.Deserialize(File.ReadAllText(path));
    }

    private static MethodEffectCatalog LoadEffectCatalog(string? path)
    {
        MethodEffectCatalog catalog = MethodEffectCatalog.CreateDefault();
        if (path is null)
        {
            return catalog;
        }

        if (!File.Exists(path))
        {
            throw new FileNotFoundException("Effect catalog does not exist.", path);
        }

        MethodEffectCatalogDocument document = MethodEffectCatalog.ReadDocument(File.ReadAllText(path));
        return catalog.WithOverrides(document.Rules);
    }

    private static string FormatDiagnostic(UnifiedDiagnostic diagnostic) =>
        $"{diagnostic.Span.FilePath}({diagnostic.Span.Start.Line},{diagnostic.Span.Start.Column}): " +
        $"{diagnostic.Severity.ToString().ToLowerInvariant()} {diagnostic.Code}: {diagnostic.Message}";

    private static string GetLogicalInputPath(string fullInputPath)
    {
        string relativePath = Path.GetRelativePath(Environment.CurrentDirectory, fullInputPath);
        bool escapesWorkingDirectory = relativePath == ".." ||
            relativePath.StartsWith($"..{Path.DirectorySeparatorChar}", StringComparison.Ordinal);
        string path = escapesWorkingDirectory ? fullInputPath : relativePath;
        return path.Replace(Path.DirectorySeparatorChar, '/');
    }

    private static string GetOutputBaseName(AnalyzeOptions options)
    {
        if (options.InputPaths.Count == 1)
        {
            return Path.GetFileNameWithoutExtension(options.InputPaths[0]);
        }

        char[] invalidCharacters = Path.GetInvalidFileNameChars();
        return new string((options.AssemblyName ?? "Finare.Analysis")
            .Select(character => invalidCharacters.Contains(character) ? '_' : character)
            .ToArray());
    }

    private static string GetIdentityArtifactName(string sourcePath)
    {
        char[] invalidCharacters = Path.GetInvalidFileNameChars();
        return new string(sourcePath
            .Select(character => character is '/' or '\\' || invalidCharacters.Contains(character)
                ? '_'
                : character)
            .ToArray()) + ".usids";
    }

    private static string AssertSinglePatchedSource(CSharpCompilationRequest request)
    {
        if (request.Sources.Count != 1)
        {
            throw new InvalidOperationException("The apply-patch CLI currently requires one source document.");
        }

        return request.Sources[0].Source;
    }

    private static IdentitySidecarDocument AssertSingleIdentitySidecar(CSharpAnalysisResult? analysis)
    {
        if (analysis?.IdentitySidecars.Count != 1)
        {
            throw new InvalidOperationException("A sidecar-enabled patch must produce one updated identity sidecar.");
        }

        return analysis.IdentitySidecars[0];
    }

    private static void EnsureDifferentPath(string first, string second, string message)
    {
        StringComparison pathComparison = OperatingSystem.IsWindows() || OperatingSystem.IsMacOS()
            ? StringComparison.OrdinalIgnoreCase
            : StringComparison.Ordinal;
        if (string.Equals(first, second, pathComparison))
        {
            throw new ArgumentException(message);
        }
    }

    private static string ResolveOutputPath(string outputDirectory, string logicalPath)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(outputDirectory);
        ArgumentException.ThrowIfNullOrWhiteSpace(logicalPath);
        if (Path.IsPathRooted(logicalPath))
        {
            throw new ArgumentException(
                $"Project source logical path '{logicalPath}' must be relative.",
                nameof(logicalPath));
        }

        string fullRoot = Path.GetFullPath(outputDirectory);
        string candidate = Path.GetFullPath(Path.Combine(
            fullRoot,
            logicalPath.Replace('/', Path.DirectorySeparatorChar)));
        string rootPrefix = fullRoot.TrimEnd(
            Path.DirectorySeparatorChar,
            Path.AltDirectorySeparatorChar) + Path.DirectorySeparatorChar;
        StringComparison comparison = OperatingSystem.IsWindows() || OperatingSystem.IsMacOS()
            ? StringComparison.OrdinalIgnoreCase
            : StringComparison.Ordinal;
        if (!candidate.StartsWith(rootPrefix, comparison))
        {
            throw new ArgumentException(
                $"Project source logical path '{logicalPath}' escapes the output directory.",
                nameof(logicalPath));
        }
        return candidate;
    }

    internal static void WriteAtomically(string outputPath, string content)
        => WriteTransactionally([new OutputFile(outputPath, content)]);

    private static void WriteTransactionally(IReadOnlyList<OutputFile> outputs)
    {
        string[] fullPaths = outputs.Select(output => Path.GetFullPath(output.Path)).ToArray();
        if (fullPaths.Distinct(StringComparer.OrdinalIgnoreCase).Count() != fullPaths.Length)
        {
            throw new ArgumentException("Transactional output paths must be distinct.", nameof(outputs));
        }

        var pending = new List<PendingOutput>(outputs.Count);
        var movedTargets = new List<PendingOutput>(outputs.Count);
        bool committed = false;
        try
        {
            for (int index = 0; index < outputs.Count; index++)
            {
                string fullPath = fullPaths[index];
                string directory = Path.GetDirectoryName(fullPath) ?? Environment.CurrentDirectory;
                Directory.CreateDirectory(directory);
                string nonce = Guid.NewGuid().ToString("N");
                string temporaryPath = Path.Combine(directory, $".{Path.GetFileName(fullPath)}.{nonce}.tmp");
                string backupPath = Path.Combine(directory, $".{Path.GetFileName(fullPath)}.{nonce}.bak");
                File.WriteAllBytes(temporaryPath, outputs[index].Content);
                pending.Add(new PendingOutput(fullPath, temporaryPath, backupPath));
            }

            foreach (PendingOutput output in pending)
            {
                if (File.Exists(output.Path))
                {
                    File.Move(output.Path, output.BackupPath);
                }

                File.Move(output.TemporaryPath, output.Path);
                movedTargets.Add(output);
            }

            committed = true;
        }
        catch
        {
            foreach (PendingOutput output in movedTargets.AsEnumerable().Reverse())
            {
                TryDelete(output.Path);
            }

            foreach (PendingOutput output in pending.AsEnumerable().Reverse())
            {
                if (File.Exists(output.BackupPath))
                {
                    File.Move(output.BackupPath, output.Path, overwrite: true);
                }
            }

            throw;
        }
        finally
        {
            foreach (PendingOutput output in pending)
            {
                TryDelete(output.TemporaryPath);
                if (committed)
                {
                    TryDelete(output.BackupPath);
                }
            }
        }
    }

    private static void TryDelete(string path)
    {
        try
        {
            File.Delete(path);
        }
        catch (IOException)
        {
        }
        catch (UnauthorizedAccessException)
        {
        }
    }

    private static void PrintUsage() => Console.Error.WriteLine(
        "Usage:\n" +
        "  finare script-class-reference-plan <project.csproj> --type <Namespace.Type> [--new-name <Type>] --out <plan.json> [--configuration <name>] [--framework <tfm>] [--dotnet <path>] [--restore] [--build]\n" +
        "  finare script-class-identity-plan <project.csproj> --request <request.json> --out <plan.json> [--configuration <name>] [--framework <tfm>] [--dotnet <path>]\n" +
        "  finare analyze <input.cs|project.csproj> [options]\n" +
        "  finare analyze-files <input.cs> <additional.cs>... [options]\n" +
        "  finare emit <input.cs|project.csproj> --out <directory> [options]\n" +
        "  finare emit-files <input.cs> <additional.cs>... --out <directory> [options]\n" +
        "  finare chunk-pack --out <program.uschunk> --runtime-manifest <file> --assembly <file.dll> --declaration <file> --bindings <file> --dependencies <file> [sidecars]\n" +
        "  finare chunk-inspect <program.uschunk>\n" +
        "  finare chunk-profile <program.uschunk> --out <profile.json> [--trials <1-50>] [--reference <assembly>] [--no-jit-prepare]\n" +
        "  finare chunk-first-tick-profile <program.uschunk> --type <entry-type> --out <profile.json> [--frame-gap-ms <0-100>] [--reference <assembly>] [--disable-prewarm]\n" +
        "  finare upgrade-plan <file|directory> --out <report.json> [--policy <policy.json>] [--fail-on-blocked]\n" +
        "  finare upgrade-apply <file|directory> --out <directory> [--report <report.json>] [--policy <policy.json>]\n" +
        "  finare diagnostics-bundle <directory> --out <bundle.zip> [--policy <policy.json>]\n" +
        "  finare adopt <Game.uproject> [--preview|--apply] [--sdk-root <directory>] [--template <id>] [--script-name <name>] [--namespace <name>] [--report <plan.json>]\n" +
        "  finare adopt <Game.uproject> --rollback [--transaction <id>]\n" +
        "  finare doctor <Game.uproject> [--engine-root <directory>] [--report <doctor.json>]\n" +
        "  finare guide <index|first-project|recipes> [--sdk-root <directory>] [--json]\n" +
        "  finare identity-init <input.cs> --out <identity.usids> [--project <project.csproj> --configuration <Debug|Release> --framework <tfm> --no-restore --no-build --dotnet <path>] [options]\n" +
        "  finare layout-init <graph.json> --out <layout.usgraph>\n" +
        "  finare layout-sync <graph.json> --layout <layout.usgraph> --out <updated.usgraph>\n" +
        "  finare semantic-diff <baseline.graph.json> <target.graph.json> --out <diff.json> [--fail-on-change]\n" +
        "  finare semantic-merge <baseline.graph.json> <ours.graph.json> <theirs.graph.json> --report <merge.json> --out <merged.graph.json>\n" +
        "  finare ai-proposal-pack <plan.json> --title <text> --intent <text> --producer <id> --producer-version <version> [--model <id>] --out <proposal.json>\n" +
        "  finare apply-patch <input.cs> --patch <patch.json> --out <output.cs> [options]\n" +
        "  finare apply-plan <input.cs> --plan <plan.json> --out <output.cs> [options]\n" +
        "  finare apply-project-patch <project.csproj> --patch <patch.json> --out <directory> [options]\n" +
        "  finare apply-project-plan <project.csproj> --plan <plan.json> --out <directory> [options]\n" +
        "  finare apply-declaration-patch <input.cs> --declaration-patch <patch.json> " +
        "--out <output.cs> --out-asset <asset.json> [options]\n" +
        "  finare execute <input.cs> (--method <name> | --method-id <us_...>) [options]\n" +
        "  finare debug-serve <input.cs> [--root <directory>] [--project <project.csproj>] [--port <number>] [--api-browser <api-browser.json>] [options]\n" +
        "  finare debug-frame-serve <input.cs> [--port <number>] [--max-connections <count>] [options]\n" +
        "  finare ue-bindings <reflection.json> --out <bindings.cs> [--api-library | --project <managed.csproj> ...] [--configuration <name>] [--dotnet <path>] [--native-extensions <declarations.json>] [--native-out <thunks.cpp>] [--nodes-out <nodes.json>] [--browser-out <api-browser.json>] [--report <coverage.json>] [--fail-on-rejected] [--namespace <name>]\n" +
        "  finare ue-reflection-hints --project <managed.csproj> [--project <managed.csproj>...] --namespace <name> --out <type-hints.json> [--native-extensions <declarations.json>] [--configuration <name>] [--dotnet <path>]\n" +
        "  finare ue-data-plane <schema.json> --managed-out <layouts.g.cs> --native-out <layouts.gen.h>\n" +
        "  finare ue-data-plane-extension <schema.json> --managed-out <extension.g.cs> --native-out <extension.gen.h> --catalog-out <catalog.json>\n" +
        "  finare ue-profile-diagnose --baseline <profile.json> --current <profile.json> --evidence <evidence.json> --out <report.json>\n" +
        "  finare ue-workload-capture --manifest <suite.json> --measurement <raw.json> --out <capture.json>\n" +
        "  finare ue-workload-assemble --manifest <suite.json> --captures <directory> --engine <unifiedScript|puerts> --out <result.json>\n" +
        "  finare ue-workload-compare --manifest <suite.json> --unified <result.json> --puerts <result.json> --out <report.json>\n" +
        "  finare ue-workload-budget --manifest <suite.json> --comparison <report.json> --budgets <budgets.json> --out <budget-report.json>\n" +
        "  finare ue-usability-budget --packaged-first-play <report.json> --daily-reload <report.json> --automation-evidence <log> --budgets <budgets.json> --out <report.json> [--fail-on-regression]\n" +
        "  finare verify-roundtrip <visual.cs> <code.cs> --requirements <requirements.json> --report <report.json> [options]\n" +
        "Options:\n" +
        "  --out <path>            Artifact directory, initialized sidecar, or patched source output.\n" +
        "  --patch <patch.json>    Semantic patch document required by apply-patch.\n" +
        "  --plan <plan.json>      Ordered semantic patch plan required by apply-plan.\n" +
        "  --declaration-patch <file> Typed declaration patch required by apply-declaration-patch.\n" +
        "  --out-asset <file>      Revalidated Declaration IR output.\n" +
        "  --identity <file.usids> Use a persistent identity sidecar; may repeat for *-files commands.\n" +
        "  --out-identity <file>   Updated sidecar output required by sidecar-enabled apply-patch.\n" +
        "  --method <name>         Fully qualified exported method required by execute.\n" +
        "  --method-id <us_...>    Exact semantic method ID alternative for overloaded methods.\n" +
        "  --receiver <asset-id-or-type>  Select an instance Script Asset receiver for execute.\n" +
        "  --args <json-array>     Execute arguments; defaults to an empty array.\n" +
        "  --layout <file.usgraph> Existing visual layout required by layout-sync.\n" +
        "  --root <directory>      Optional static root served by debug-serve.\n" +
        "  --port <number>         Loopback server port; debug-serve defaults to 4173, frame server to 4174.\n" +
        "  --max-connections <n>   Remote debug frame connection cap; defaults to 32.\n" +
        "  --source <input.cs>     Add a debug compilation source; may repeat.\n" +
        "  --asset-out <path>      Transactional Declaration IR output for debug-serve.\n" +
        "  --surface-out <path>    Transactional Authoring Surface output for debug-serve.\n" +
        "  --managed-out <path>    Transactional managed assembly output for debug-serve.\n" +
        "  --chunk-out <path>      Publish the matching compiled chunk in the authoring transaction.\n" +
        "  --publish-initial       Publish initial authoring artifacts before accepting requests.\n" +
        "  --pdb-out <path>        Transactional portable PDB output for debug-serve.\n" +
        "  --history <path>        Persistent transactional Undo/Redo journal for debug-serve.\n" +
        "  --layout-out <path>     Transactional .usgraph layout synchronized by debug-serve.\n" +
        "  --namespace <name>      Namespace for generated Unreal managed bindings.\n" +
        "  --native-out <path>     Also emit ABI v3 generated fast-binding C++.\n" +
        "  --native-header <path>  Header included by generated native fast bindings.\n" +
        "  --native-namespace <name> C++ namespace for generated native fast bindings.\n" +
        "  --contract <path>       Select one product API surface for every generated artifact.\n" +
        "  --nodes-out <path>      Emit the visual API node catalog selected by --contract.\n" +
        "  --report <path>         Emit native/fallback/rejected UE API coverage JSON.\n" +
        "  --fail-on-rejected      Return data-error status when any UE member is rejected.\n" +
        "  --managed-out <path>    Emit schema-generated managed data-plane layouts.\n" +
        "  --requirements <file>   Visual/C# round-trip methods and execution cases.\n" +
        "  --visual-identity <file> Persistent IDs for the Visual-authored source.\n" +
        "  --code-identity <file>  Reconciled persistent IDs for the C#-edited source.\n" +
        "  --assembly <name>        Set the analysis assembly name.\n" +
        "  --effects <catalog.json> Apply effect catalog overrides.\n" +
        "  --reference <assembly>   Add a metadata reference; may be repeated.\n" +
        "  --pdb <file>             Add an optional portable-PDB debug section.\n" +
        "  --source-map <file>      Add an optional source-map debug section.\n" +
        "  --authoring-surface <file> Add an optional editor-only authoring section.\n" +
        "  --trials <1-50>        Chunk load profiling trials; defaults to 3.\n" +
        "  --no-jit-prepare       Skip RuntimeHelpers entry-method JIT preparation.\n" +
        "  --policy <file>          Override the bundled compatibility policy.\n" +
        "  --fail-on-blocked       Return data-error status for unreadable known versions.\n" +
        "  --configuration <name>   Select the MSBuild configuration; defaults to Debug.\n" +
        "  --framework <tfm>        Select one framework from a multi-target .csproj.\n" +
        "  --no-restore             Do not restore the .csproj before loading.\n" +
        "  --no-build               Do not build the .csproj before loading.\n" +
        "Analyze writes graph JSON to stdout when --out is omitted; emit and apply commands require --out.");

}
