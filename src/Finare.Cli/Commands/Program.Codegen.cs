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
    private static int RunDiagnosticsBundle(IReadOnlyList<string> args)
    {
        if (!TryParseDiagnosticsBundleArguments(
                args,
                out DiagnosticsBundleOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without diagnostics bundle options.");
        string inputDirectory = Path.GetFullPath(options.InputDirectory);
        if (!Directory.Exists(inputDirectory))
        {
            Console.Error.WriteLine(
                $"Diagnostics input directory does not exist: {inputDirectory}");
            return 66;
        }
        string policyPath = Path.GetFullPath(options.PolicyPath ?? Path.Combine(
            AppContext.BaseDirectory,
            "finare.diagnostics-policy.json"));
        if (!File.Exists(policyPath))
        {
            Console.Error.WriteLine($"Diagnostics policy does not exist: {policyPath}");
            return 66;
        }

        FinareDiagnosticsPolicy policy =
            FinareDiagnosticsPolicyJson.Deserialize(File.ReadAllText(policyPath));
        FinareDiagnosticsBundleResult result =
            new FinareDiagnosticsBundleBuilder().Build(inputDirectory, policy);
        string outputPath = Path.GetFullPath(options.OutputPath);
        WriteTransactionally([new OutputFile(outputPath, result.Archive)]);
        Console.WriteLine(outputPath);
        Console.WriteLine(result.Sha256);
        Console.WriteLine(
            $"reports={result.Manifest.ReportCount}; " +
            $"redactions={result.Manifest.Reports.Sum(static report => report.RedactionCount)}; " +
            $"privacy={result.Manifest.PrivacyMode}");
        return 0;
    }

    private static int RunUnrealProjectAdoption(IReadOnlyList<string> args)
    {
        if (!TryParseUnrealProjectAdoptionArguments(
                args,
                out UnrealProjectAdoptionCliOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without Unreal project adoption options.");
        if (options.Rollback)
        {
            UnrealProjectAdoptionApplyResult rollback =
                UnrealProjectAdoptionService.Rollback(
                    options.ProjectPath,
                    options.TransactionId);
            Console.WriteLine(
                $"adoption status={rollback.Status}; transaction={rollback.TransactionId}; " +
                $"restored={rollback.Summary.Update}");
            if (rollback.ReportPath is not null)
            {
                Console.WriteLine(rollback.ReportPath);
            }
            return 0;
        }

        UnrealProjectAdoptionPlan plan = UnrealProjectAdoptionService.CreatePlan(
            new UnrealProjectAdoptionOptions(
                options.ProjectPath,
                options.SdkRoot,
                options.TemplateId,
                options.ScriptName,
                options.ManagedNamespace));
        string serializedPlan = UnrealProjectAdoptionService.SerializePlan(plan.Document);
        if (options.ReportPath is not null)
        {
            UnrealProjectAdoptionService.WriteReport(options.ReportPath, serializedPlan);
            Console.WriteLine(Path.GetFullPath(options.ReportPath));
        }
        Console.WriteLine(
            $"adoption create={plan.Document.Summary.Create}; " +
            $"update={plan.Document.Summary.Update}; " +
            $"unchanged={plan.Document.Summary.Unchanged}; " +
            $"conflicts={plan.Document.Summary.Conflicts}");
        foreach (UnrealProjectAdoptionPlanEntry conflict in plan.Document.Files.Where(
                     static file => file.Action == "conflict"))
        {
            Console.Error.WriteLine($"conflict: {conflict.Path}: {conflict.Reason}");
        }
        if (options.Preview)
        {
            return plan.Document.Summary.Conflicts == 0 ? 0 : 3;
        }
        if (plan.Document.Summary.Conflicts != 0)
        {
            return 65;
        }

        UnrealProjectAdoptionApplyResult result = UnrealProjectAdoptionService.Apply(plan);
        Console.WriteLine($"adoption status={result.Status}; transaction={result.TransactionId ?? "none"}");
        if (result.ReportPath is not null)
        {
            Console.WriteLine(result.ReportPath);
        }
        return 0;
    }

    private static int RunUnrealProjectDoctor(IReadOnlyList<string> args)
    {
        if (!TryParseUnrealProjectDoctorArguments(
                args,
                out UnrealProjectDoctorCliOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without Unreal project doctor options.");
        UnrealProjectDoctorReport report = UnrealProjectAdoptionService.Diagnose(
            options.ProjectPath,
            options.EngineRoot);
        string reportPath = Path.GetFullPath(options.ReportPath ?? Path.Combine(
            Path.GetDirectoryName(Path.GetFullPath(options.ProjectPath)) ?? Environment.CurrentDirectory,
            "Saved",
            "Finare",
            "Adoption",
            "doctor-report.json"));
        UnrealProjectAdoptionService.WriteReport(
            reportPath,
            UnrealProjectAdoptionService.SerializeDoctor(report));
        Console.WriteLine(
            $"doctor passed={report.Summary.Passed}; warnings={report.Summary.Warnings}; " +
            $"failed={report.Summary.Failed}");
        foreach (UnrealProjectDoctorCheck check in report.Checks.Where(
                     static check => check.Status != "passed"))
        {
            Console.WriteLine($"{check.Status}: {check.Id}: {check.Message}");
        }
        Console.WriteLine(reportPath);
        return report.Summary.Failed == 0 ? 0 : 2;
    }

    private static int RunUpgrade(IReadOnlyList<string> args, bool isPlan)
    {
        if (!TryParseUpgradeArguments(args, isPlan, out UpgradeOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without compatibility upgrade options.");
        string inputPath = Path.GetFullPath(options.InputPath);
        if (!File.Exists(inputPath) && !Directory.Exists(inputPath))
        {
            Console.Error.WriteLine($"Upgrade input does not exist: {inputPath}");
            return 66;
        }

        string policyPath = Path.GetFullPath(options.PolicyPath ?? Path.Combine(
            AppContext.BaseDirectory,
            "finare.compatibility-policy.json"));
        if (!File.Exists(policyPath))
        {
            Console.Error.WriteLine($"Compatibility policy does not exist: {policyPath}");
            return 66;
        }

        FinareCompatibilityPolicy policy =
            FinareCompatibilityJson.DeserializePolicy(File.ReadAllText(policyPath));
        FinareUpgradePlan plan = FinareUpgradePlanner.CreatePlan(policy, inputPath);
        if (isPlan)
        {
            string outputPath = Path.GetFullPath(options.OutputPath);
            EnsureDifferentPath(
                inputPath,
                outputPath,
                "Upgrade plan output cannot overwrite its input.");
            WriteAtomically(outputPath, FinareCompatibilityJson.SerializePlan(plan));
            Console.WriteLine(outputPath);
            PrintUpgradeSummary(plan);
            return options.FailOnBlocked && plan.Summary.Blocked > 0 ? 65 : 0;
        }

        string outputDirectory = Path.GetFullPath(options.OutputPath);
        string reportPath = Path.GetFullPath(options.ReportPath ??
            Path.Combine(outputDirectory, "upgrade-report.json"));
        if (File.Exists(inputPath))
        {
            EnsureDifferentPath(
                inputPath,
                reportPath,
                "Upgrade report cannot overwrite its input.");
        }
        else
        {
            foreach (FinareUpgradePlanItem item in plan.Items)
            {
                EnsureDifferentPath(
                    Path.Combine(inputPath, item.Path.Replace('/', Path.DirectorySeparatorChar)),
                    reportPath,
                    "Upgrade report cannot overwrite a scanned input artifact.");
            }
        }
        var outputs = new List<OutputFile>
        {
            new(reportPath, FinareCompatibilityJson.SerializePlan(plan)),
        };
        FinareUpgradePlanItem[] nonRewritable = plan.Items
            .Where(static item => item.Disposition is
                FinareUpgradeDisposition.Regenerate or
                FinareUpgradeDisposition.Rebuild or
                FinareUpgradeDisposition.Blocked)
            .ToArray();
        if (nonRewritable.Length == 0)
        {
            bool inputIsFile = File.Exists(inputPath);
            foreach (FinareUpgradePlanItem item in plan.Items.Where(
                static item => item.Disposition == FinareUpgradeDisposition.Rewrite))
            {
                string sourcePath = inputIsFile
                    ? inputPath
                    : Path.Combine(inputPath, item.Path.Replace('/', Path.DirectorySeparatorChar));
                string targetPath = inputIsFile
                    ? Path.Combine(outputDirectory, Path.GetFileName(inputPath))
                    : ResolveOutputPath(outputDirectory, item.Path);
                EnsureDifferentPath(
                    sourcePath,
                    targetPath,
                    "Compatibility upgrades must be written to a separate path.");
                outputs.Add(new OutputFile(
                    targetPath,
                    FinareUpgradePlanner.Rewrite(
                        item.FamilyId,
                        File.ReadAllText(sourcePath))));
            }
        }

        WriteTransactionally(outputs);
        foreach (OutputFile output in outputs)
        {
            Console.WriteLine(Path.GetFullPath(output.Path));
        }
        PrintUpgradeSummary(plan);
        if (nonRewritable.Length > 0)
        {
            Console.Error.WriteLine(
                "Upgrade apply made no artifact changes because the plan contains " +
                "regenerate, rebuild, or blocked actions. Follow the report first.");
            return 65;
        }
        return 0;
    }

    private static void PrintUpgradeSummary(FinareUpgradePlan plan) => Console.WriteLine(
        $"scanned={plan.Summary.Scanned}; current={plan.Summary.Current}; " +
        $"rewrite={plan.Summary.Rewrite}; regenerate={plan.Summary.Regenerate}; " +
        $"rebuild={plan.Summary.Rebuild}; blocked={plan.Summary.Blocked}");

    private static int RunUnrealBindings(IReadOnlyList<string> args)
    {
        if (!TryParseUnrealBindingArguments(args, out UnrealBindingOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without Unreal binding options.");
        if (!File.Exists(options.ManifestPath))
        {
            Console.Error.WriteLine($"Unreal reflection manifest does not exist: {options.ManifestPath}");
            return 66;
        }

        string fullManifestPath = Path.GetFullPath(options.ManifestPath);
        string fullOutputPath = Path.GetFullPath(options.OutputPath);
        string? fullNativeOutputPath = options.NativeOutputPath is null
            ? null
            : Path.GetFullPath(options.NativeOutputPath);
        string? fullReportPath = options.ReportPath is null
            ? null
            : Path.GetFullPath(options.ReportPath);
        string? fullNodeCatalogOutputPath = options.NodeCatalogOutputPath is null
            ? null
            : Path.GetFullPath(options.NodeCatalogOutputPath);
        string? fullBrowserOutputPath = options.BrowserOutputPath is null
            ? null
            : Path.GetFullPath(options.BrowserOutputPath);
        string[] inputPaths = new[] { fullManifestPath }
            .Concat(options.ProjectPaths.Select(Path.GetFullPath))
            .Concat(options.NativeExtensionsPath is null ? [] : new[] { Path.GetFullPath(options.NativeExtensionsPath) }).ToArray();
        string[] outputPaths = new[]
        {
            fullOutputPath,
            fullNativeOutputPath,
            fullReportPath,
            fullNodeCatalogOutputPath,
            fullBrowserOutputPath,
        }.Where(static path => path is not null).Cast<string>().ToArray();
        if (outputPaths.Distinct(StringComparer.OrdinalIgnoreCase).Count() != outputPaths.Length)
        {
            throw new ArgumentException("Unreal binding generation output paths must be distinct.");
        }
        foreach (string inputPath in inputPaths)
        {
            foreach (string outputPath in outputPaths)
            {
                EnsureDifferentPath(
                    inputPath,
                    outputPath,
                    "Unreal binding generation cannot overwrite its reflection or project input.");
            }
        }

        UnrealReflectionManifest manifest = UnrealReflectionJson.Deserialize(
            File.ReadAllText(fullManifestPath));
        if (options.NativeExtensionsPath is not null)
            manifest = UnrealNativeExtensions.Apply(manifest, LoadNativeExtensions(options.NativeExtensionsPath));
        UnrealApiContractProjection? projection = null;
        string managedNamespace = options.Namespace;
        string nativeHeader = options.NativeHeader;
        string nativeNamespace = options.NativeNamespace;
        if (options.ApiLibrary)
        {
            projection = UnrealApiLibrary.Project(manifest, managedNamespace, nativeHeader, nativeNamespace);
            manifest = projection.Reflection;
        }
        else if (options.ProjectPaths.Count > 0)
        {
            UnrealApiContract seed = UnrealSourceBindingInput.CreateSeed(
                managedNamespace, nativeHeader, nativeNamespace);
            CSharpCompilationRequest source = UnrealSourceBindingInput.Load(
                options.ProjectPaths, options.Configuration, options.DotNetPath);
            UnrealApiSourceTypeHintSet typeHints = new UnrealApiSourceTypeHintScanner().Scan(
                seed.ContractName, source, seed);
            var rootTypes = new List<UnrealApiContractType>();
            IReadOnlyDictionary<string, string> typeNames = UnrealBindingGenerator.CreateManagedTypeNames(manifest.Types);
            var unsupportedStructFields = new UnrealBindingGenerator().Generate(manifest,
                new UnrealBindingGeneratorOptions(managedNamespace)).Diagnostics
                .Where(diagnostic => diagnostic.Code == "USUE2002")
                .Select(diagnostic => diagnostic.MemberPath).ToHashSet(StringComparer.Ordinal);
            var supportedStructs = new HashSet<string>(StringComparer.Ordinal);
            bool addedStruct;
            do
            {
                addedStruct = false;
                foreach (UnrealReflectedType type in manifest.Types.Where(type => type.Kind == UnrealReflectedTypeKind.Struct))
                    if (type.Properties.Any(property => property.Access.NativeAccess == UnrealNativeAccess.Public &&
                        UnrealNativeThunkGenerator.IsNativeValueType(property.Type, false, supportedStructs)))
                        addedStruct |= supportedStructs.Add(type.Path);
            } while (addedStruct);
            foreach (UnrealApiSourceTypeHint hint in typeHints.Hints)
            {
                UnrealReflectedType[] matches = manifest.Types
                    .Where(type => typeNames[type.Path].TrimStart('@') == hint.ManagedTypeName).ToArray();
                // Callback delegate declarations are emitted with their owning function signatures.
                if (matches.Length == 0 && typeNames.Values.Contains(hint.ManagedTypeName)) continue;
                if (matches.Length != 1)
                {
                    UnrealApiSourceSpan location = hint.Locations[0];
                    Console.Error.WriteLine($"{location.SourcePath}({location.StartLine}): " +
                        $"error USAPI3001: UE type '{hint.ManagedTypeName}' requires one reflected match; found {matches.Length}.");
                    return 65;
                }
                rootTypes.Add(new UnrealApiContractType(matches[0].Path,
                    matches[0].Kind == UnrealReflectedTypeKind.Struct
                        ? matches[0].Properties.Where(property => !unsupportedStructFields.Contains(property.Path) &&
                            property.Access.NativeAccess == UnrealNativeAccess.Public &&
                            UnrealNativeThunkGenerator.IsNativeValueType(property.Type, false, supportedStructs))
                            .Select(property => property.Name).ToArray() : []));
            }
            seed = seed with { Types = rootTypes };
            UnrealApiDependencyRequestSet requests = new UnrealApiSourceDependencyScanner().Scan(
                seed.ContractName, source, manifest, seed);
            UnrealApiDevelopmentSurfaceResult selection =
                new UnrealApiDevelopmentSurfacePlanner().Plan(manifest, requests, seed);
            if (!selection.Applied)
            {
                foreach (UnrealApiDevelopmentSurfaceDecision decision in selection.Decisions
                             .Where(decision => decision.Status is not ("selected" or "already-selected")))
                {
                    foreach (UnrealApiSourceSpan location in decision.Locations)
                    {
                        Console.Error.WriteLine($"{location.SourcePath}({location.StartLine}): " +
                            $"error {decision.Code}: {decision.Message} [{decision.SourceExpression}]");
                    }
                }
                return 65;
            }
            projection = UnrealApiContractProjector.Project(manifest, selection.EffectiveContract);
            manifest = projection.Reflection;
        }

        if (projection is null && (fullNodeCatalogOutputPath is not null || fullBrowserOutputPath is not null))
        {
            UnrealApiContract selection = UnrealSourceBindingInput.CreateSeed(
                managedNamespace, nativeHeader, nativeNamespace) with
            {
                Discovery = new UnrealApiContractDiscovery([], manifest.Types
                    .Select(type => new UnrealApiContractTypeRule(type.Path)).ToArray()),
            };
            projection = UnrealApiContractProjector.Project(manifest, selection);
        }

        UnrealBindingGenerationResult result = new UnrealBindingGenerator().Generate(
            manifest,
            new UnrealBindingGeneratorOptions(managedNamespace));
        foreach (UnrealBindingDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(
                $"warning {diagnostic.Code}: {diagnostic.Message} [{diagnostic.MemberPath}]");
        }

        UnrealNativeThunkGenerationResult? nativeResult = null;
        if (fullNativeOutputPath is not null || fullReportPath is not null ||
            fullBrowserOutputPath is not null || options.FailOnRejected)
        {
            nativeResult = new UnrealNativeThunkGenerator().Generate(
                projection?.NativeReflection ?? manifest,
                new UnrealNativeThunkGeneratorOptions(
                    nativeHeader,
                    nativeNamespace));
            foreach (UnrealNativeThunkDiagnostic diagnostic in nativeResult.Diagnostics)
            {
                Console.Error.WriteLine(
                    $"warning {diagnostic.Code}: {diagnostic.Message} [{diagnostic.MemberPath}]");
            }
        }
        UnrealBindingCoverageReport? coverage = null;
        if (fullReportPath is not null || fullBrowserOutputPath is not null ||
            options.FailOnRejected)
        {
            coverage = projection is null
                ? UnrealBindingCoverageReport.Create(manifest, result, nativeResult!)
                : UnrealBindingCoverageReport.Create(projection, result, nativeResult!);
        }
        if (options.FailOnRejected && coverage!.Summary.RejectedCount > 0)
        {
            Console.Error.WriteLine(
                $"Unreal binding generation rejected {coverage.Summary.RejectedCount} member(s). " +
                "See diagnostics or the coverage report for details.");
            return 65;
        }
        if (coverage is { Gate.Passed: false })
        {
            foreach (string diagnostic in coverage.Gate.Diagnostics)
            {
                Console.Error.WriteLine(diagnostic);
            }
            Console.Error.WriteLine("Unreal binding coverage regressed below the API Contract baseline.");
            return 65;
        }

        var outputs = new List<OutputFile>
        {
            new(fullOutputPath, result.Source),
        };
        if (fullNativeOutputPath is not null)
        {
            outputs.Add(new OutputFile(fullNativeOutputPath, nativeResult!.Source));
        }
        if (fullReportPath is not null)
        {
            outputs.Add(new OutputFile(fullReportPath, UnrealBindingCoverageJson.Serialize(coverage!)));
        }
        UnrealApiNodeCatalog? nodeCatalog =
            fullNodeCatalogOutputPath is not null || fullBrowserOutputPath is not null
                ? UnrealApiNodeCatalogGenerator.Generate(projection!)
                : null;
        if (fullNodeCatalogOutputPath is not null)
        {
            outputs.Add(new OutputFile(
                fullNodeCatalogOutputPath,
                UnrealApiNodeCatalogGenerator.Serialize(nodeCatalog!)));
        }
        if (fullBrowserOutputPath is not null)
        {
            UnrealApiBrowserDocument browser = UnrealApiBrowserGenerator.Generate(
                projection!,
                nodeCatalog!,
                coverage!);
            outputs.Add(new OutputFile(
                fullBrowserOutputPath,
                UnrealApiBrowserJson.Serialize(browser)));
        }
        WriteTransactionally(outputs);
        foreach (OutputFile output in outputs)
        {
            Console.WriteLine(Path.GetFullPath(output.Path));
        }
        return 0;
    }

    private static int RunUnrealReflectionHints(IReadOnlyList<string> args)
    {
        if (!TryParseUnrealReflectionHintArguments(args, out UnrealReflectionHintOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without Unreal reflection-hint options.");
        string outputPath = Path.GetFullPath(options.OutputPath);
        string[] projectPaths = options.ProjectPaths.Select(Path.GetFullPath)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .Order(StringComparer.Ordinal)
            .ToArray();
        foreach (string inputPath in projectPaths.Concat(options.NativeExtensionsPath is null
                     ? [] : new[] { Path.GetFullPath(options.NativeExtensionsPath) }))
        {
            if (!File.Exists(inputPath))
            {
                Console.Error.WriteLine($"Unreal reflection-hint input does not exist: {inputPath}");
                return 66;
            }
            EnsureDifferentPath(
                inputPath,
                outputPath,
                "Unreal reflection hints cannot overwrite an input artifact.");
        }

        UnrealApiContract contract = UnrealSourceBindingInput.CreateSeed(options.Namespace);
        CSharpCompilationRequest scanRequest = UnrealSourceBindingInput.Load(
            projectPaths, options.Configuration, options.DotNetPath);
        UnrealApiSourceTypeHintSet hints = new UnrealApiSourceTypeHintScanner().Scan(
            contract.ContractName,
            scanRequest,
            contract);
        if (options.NativeExtensionsPath is not null)
        {
            UnrealNativeExtensionManifest extensions = LoadNativeExtensions(options.NativeExtensionsPath);
            var nativeNames = extensions.Types.Where(type => type.Kind == UnrealReflectedTypeKind.NativeObject)
                .Select(type => type.Path[(type.Path.LastIndexOf('.') + 1)..]).ToHashSet(StringComparer.Ordinal);
            hints = hints with { Hints = hints.Hints.Where(hint => !nativeNames.Contains(hint.ManagedTypeName)).ToArray() };
        }
        WriteTransactionally(
            [new OutputFile(outputPath, UnrealApiSourceTypeHintJson.Serialize(hints))]);
        Console.WriteLine(outputPath);
        Console.WriteLine($"type-hints={hints.Hints.Count}; source={hints.SourceFingerprint}");
        return 0;
    }

    private static UnrealNativeExtensionManifest LoadNativeExtensions(string path) =>
        UnrealNativeExtensions.Normalize(JsonSerializer.Deserialize<UnrealNativeExtensionManifest>(
            File.ReadAllText(path), UnifiedJson.CreateOptions()) ?? throw new JsonException("Native declarations were empty."));

    private static int RunUnrealDataPlane(IReadOnlyList<string> args)
    {
        if (!TryParseUnrealDataPlaneArguments(
                args,
                out UnrealDataPlaneOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without Unreal data-plane options.");
        if (!File.Exists(options.SchemaPath))
        {
            Console.Error.WriteLine(
                $"Unreal data-plane schema does not exist: {options.SchemaPath}");
            return 66;
        }

        string fullSchemaPath = Path.GetFullPath(options.SchemaPath);
        string fullManagedOutputPath = Path.GetFullPath(options.ManagedOutputPath);
        string fullNativeOutputPath = Path.GetFullPath(options.NativeOutputPath);
        EnsureDifferentPath(
            fullSchemaPath,
            fullManagedOutputPath,
            "Unreal data-plane generation cannot overwrite its schema input.");
        EnsureDifferentPath(
            fullSchemaPath,
            fullNativeOutputPath,
            "Unreal data-plane generation cannot overwrite its schema input.");
        EnsureDifferentPath(
            fullManagedOutputPath,
            fullNativeOutputPath,
            "Unreal data-plane managed and native outputs must be distinct.");

        UnrealDataPlaneLayoutSchema schema = UnrealDataPlaneLayoutJson.Deserialize(
            File.ReadAllText(fullSchemaPath));
        UnrealDataPlaneLayoutGenerationResult result =
            new UnrealDataPlaneLayoutGenerator().Generate(schema);
        var outputs = new List<OutputFile>
        {
            new(fullManagedOutputPath, result.ManagedSource),
            new(fullNativeOutputPath, result.NativeSource),
        };
        WriteTransactionally(outputs);
        Console.WriteLine(fullManagedOutputPath);
        Console.WriteLine(fullNativeOutputPath);
        Console.WriteLine($"schema-fingerprint=0x{result.SchemaFingerprint:X16}");
        return 0;
    }

    private static int RunUnrealDataPlaneExtension(IReadOnlyList<string> args)
    {
        if (!TryParseUnrealDataPlaneExtensionArguments(
                args,
                out UnrealDataPlaneExtensionOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without Unreal data-plane extension options.");
        if (!File.Exists(options.SchemaPath))
        {
            Console.Error.WriteLine(
                $"Unreal data-plane extension schema does not exist: {options.SchemaPath}");
            return 66;
        }

        string fullSchemaPath = Path.GetFullPath(options.SchemaPath);
        string fullManagedOutputPath = Path.GetFullPath(options.ManagedOutputPath);
        string fullNativeOutputPath = Path.GetFullPath(options.NativeOutputPath);
        string fullCatalogOutputPath = Path.GetFullPath(options.CatalogOutputPath);
        string[] paths =
        [
            fullSchemaPath,
            fullManagedOutputPath,
            fullNativeOutputPath,
            fullCatalogOutputPath,
        ];
        if (paths.Distinct(StringComparer.OrdinalIgnoreCase).Count() != paths.Length)
        {
            throw new ArgumentException(
                "Unreal data-plane extension inputs and outputs must use distinct paths.");
        }

        UnrealDataPlaneExtensionSchema schema = UnrealDataPlaneExtensionJson.Deserialize(
            File.ReadAllText(fullSchemaPath));
        UnrealDataPlaneExtensionGenerationResult result =
            new UnrealDataPlaneExtensionGenerator().Generate(schema);
        WriteTransactionally(
        [
            new(fullManagedOutputPath, result.ManagedSource),
            new(fullNativeOutputPath, result.NativeSource),
            new(fullCatalogOutputPath, result.CatalogJson),
        ]);
        Console.WriteLine(fullManagedOutputPath);
        Console.WriteLine(fullNativeOutputPath);
        Console.WriteLine(fullCatalogOutputPath);
        Console.WriteLine($"extension-fingerprint=0x{result.SchemaFingerprint:X16}");
        return 0;
    }

    private static int RunEmit(IReadOnlyList<string> args)
    {
        if (!TryParseCompilationArguments(args, out AnalyzeOptions? options) ||
            string.IsNullOrWhiteSpace(options?.OutputDirectory))
        {
            PrintUsage();
            return 64;
        }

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
        CSharpProgramEmitResult result = new CSharpProgramEmitter().Emit(request);
        foreach (UnifiedDiagnostic diagnostic in result.Diagnostics)
        {
            Console.Error.WriteLine(FormatDiagnostic(diagnostic));
        }

        if (!result.Succeeded || result.Image is null || result.Image.Graph is null)
        {
            Console.Error.WriteLine(
                "Emission failed; PE, PDB, source-map, and declaration artifacts were not emitted.");
            return 2;
        }

        string outputDirectory = Path.GetFullPath(options.OutputDirectory);
        Directory.CreateDirectory(outputDirectory);
        string baseName = GetOutputBaseName(options);
        string assemblyPath = Path.Combine(outputDirectory, $"{baseName}.dll");
        string pdbPath = Path.Combine(outputDirectory, $"{baseName}.pdb");
        string sourceMapPath = Path.Combine(outputDirectory, $"{baseName}.sourcemap.json");
        string assetPath = Path.Combine(outputDirectory, $"{baseName}.asset.json");
        string surfacePath = Path.Combine(outputDirectory, $"{baseName}.surface.json");
        string chunkPath = Path.Combine(outputDirectory, $"{baseName}.uschunk");
        string authoringSurfaceJson = AuthoringSurfaceJson.Serialize(
            new AuthoringSurfaceProjector().Project(
                result.Image.ScriptAssets,
                result.Image.Graph,
                result.Image.DeclarationOwners));
        CSharpProgramChunkEmitResult chunk = new CSharpProgramChunkCompiler().Compile(
            result.Image,
            new CSharpProgramChunkOptions(
                RuntimeReferencePaths: request.RuntimeReferencePaths,
                IncludePortablePdb: !string.Equals(
                    options.Configuration,
                    "Release",
                    StringComparison.OrdinalIgnoreCase)));
        var outputs = new List<OutputFile>
        {
            new OutputFile(assemblyPath, result.Image.PortableExecutable),
            new OutputFile(pdbPath, result.Image.PortablePdb),
            new OutputFile(
                sourceMapPath,
                CSharpProgramSourceMapJson.Serialize(result.Image.SourceMap) + "\n"),
            new OutputFile(
                assetPath,
                ScriptAssetJson.Serialize(result.Image.ScriptAssets) + "\n"),
            new OutputFile(
                surfacePath,
                authoringSurfaceJson + "\n"),
            new OutputFile(chunkPath, chunk.Content),
        };
        foreach (IdentitySidecarDocument sidecar in result.Image.IdentitySidecars)
        {
            outputs.Add(new OutputFile(
                Path.Combine(outputDirectory, GetIdentityArtifactName(sidecar.SourcePath)),
                IdentitySidecarJson.Serialize(sidecar) + "\n"));
        }

        WriteTransactionally(outputs);
        foreach (OutputFile output in outputs)
        {
            Console.WriteLine(Path.GetFullPath(output.Path));
        }

        return 0;
    }

    private static bool TryParseUpgradeArguments(
        IReadOnlyList<string> args,
        bool isPlan,
        out UpgradeOptions? options)
    {
        options = null;
        string expectedCommand = isPlan ? "upgrade-plan" : "upgrade-apply";
        if (args.Count < 4 || args[0] != expectedCommand ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? outputPath = null;
        string? policyPath = null;
        string? reportPath = null;
        bool failOnBlocked = false;
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--fail-on-blocked" && !failOnBlocked)
            {
                failOnBlocked = true;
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
                case "--policy" when policyPath is null:
                    policyPath = value;
                    break;
                case "--report" when !isPlan && reportPath is null:
                    reportPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (outputPath is null || isPlan && reportPath is not null)
        {
            return false;
        }
        options = new UpgradeOptions(
            inputPath,
            outputPath,
            policyPath,
            reportPath,
            failOnBlocked);
        return true;
    }

    private static bool TryParseDiagnosticsBundleArguments(
        IReadOnlyList<string> args,
        out DiagnosticsBundleOptions? options)
    {
        options = null;
        if (args.Count < 4 || args[0] != "diagnostics-bundle" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputDirectory = args[1];
        string? outputPath = null;
        string? policyPath = null;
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
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--policy" when policyPath is null:
                    policyPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (outputPath is null)
        {
            return false;
        }
        options = new DiagnosticsBundleOptions(inputDirectory, outputPath, policyPath);
        return true;
    }

    private static bool TryParseUnrealProjectAdoptionArguments(
        IReadOnlyList<string> args,
        out UnrealProjectAdoptionCliOptions? options)
    {
        options = null;
        if (args.Count < 2 || args[0] != "adopt" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string projectPath = args[1];
        string? sdkRoot = null;
        string templateId = "minimal";
        string scriptName = "FirstScript";
        string? managedNamespace = null;
        string? reportPath = null;
        string? transactionId = null;
        bool templateSet = false;
        bool scriptNameSet = false;
        bool preview = false;
        bool apply = false;
        bool rollback = false;
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--preview" && !preview)
            {
                preview = true;
                continue;
            }
            if (option == "--apply" && !apply)
            {
                apply = true;
                continue;
            }
            if (option == "--rollback" && !rollback)
            {
                rollback = true;
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }
            string value = args[index++];
            switch (option)
            {
                case "--sdk-root" when sdkRoot is null:
                    sdkRoot = value;
                    break;
                case "--template" when !templateSet:
                    templateId = value;
                    templateSet = true;
                    break;
                case "--script-name" when !scriptNameSet:
                    scriptName = value;
                    scriptNameSet = true;
                    break;
                case "--namespace" when managedNamespace is null:
                    managedNamespace = value;
                    break;
                case "--report" when reportPath is null:
                    reportPath = value;
                    break;
                case "--transaction" when transactionId is null:
                    transactionId = value;
                    break;
                default:
                    return false;
            }
        }
        if (preview && apply || rollback && (preview || apply) ||
            rollback && (sdkRoot is not null || managedNamespace is not null ||
                reportPath is not null || templateSet || scriptNameSet) ||
            !rollback && transactionId is not null)
        {
            return false;
        }
        options = new UnrealProjectAdoptionCliOptions(
            projectPath,
            sdkRoot,
            templateId,
            scriptName,
            managedNamespace,
            reportPath,
            preview,
            rollback,
            transactionId);
        return true;
    }

    private static bool TryParseUnrealProjectDoctorArguments(
        IReadOnlyList<string> args,
        out UnrealProjectDoctorCliOptions? options)
    {
        options = null;
        if (args.Count < 2 || args[0] != "doctor" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }
        string? engineRoot = null;
        string? reportPath = null;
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
                case "--engine-root" when engineRoot is null:
                    engineRoot = value;
                    break;
                case "--report" when reportPath is null:
                    reportPath = value;
                    break;
                default:
                    return false;
            }
        }
        options = new UnrealProjectDoctorCliOptions(args[1], engineRoot, reportPath);
        return true;
    }

    private static bool TryParseUnrealBindingArguments(
        IReadOnlyList<string> args,
        out UnrealBindingOptions? options)
    {
        options = null;
        if (args.Count < 4 || args[0] != "ue-bindings" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string manifestPath = args[1];
        string? outputPath = null;
        string? nativeOutputPath = null;
        string? reportPath = null;
        string? bindingNamespace = null;
        string? nativeHeader = null;
        string? nativeNamespace = null;
        string? nodeCatalogOutputPath = null;
        string? browserOutputPath = null;
        string? nativeExtensionsPath = null;
        var projectPaths = new List<string>();
        string configuration = "Release";
        string? dotNetPath = null;
        bool failOnRejected = false;
        bool apiLibrary = false;
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--api-library" && !apiLibrary) { apiLibrary = true; continue; }
            if (option == "--fail-on-rejected" && !failOnRejected)
            {
                failOnRejected = true;
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--project":
                    projectPaths.Add(value);
                    break;
                case "--native-extensions" when nativeExtensionsPath is null:
                    nativeExtensionsPath = value;
                    break;
                case "--configuration":
                    configuration = value;
                    break;
                case "--dotnet" when dotNetPath is null:
                    dotNetPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--namespace" when bindingNamespace is null:
                    bindingNamespace = value;
                    break;
                case "--native-out" when nativeOutputPath is null:
                    nativeOutputPath = value;
                    break;
                case "--native-header" when nativeHeader is null:
                    nativeHeader = value;
                    break;
                case "--native-namespace" when nativeNamespace is null:
                    nativeNamespace = value;
                    break;
                case "--report" when reportPath is null:
                    reportPath = value;
                    break;
                case "--nodes-out" when nodeCatalogOutputPath is null:
                    nodeCatalogOutputPath = value;
                    break;
                case "--browser-out" when browserOutputPath is null:
                    browserOutputPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (outputPath is null || string.IsNullOrWhiteSpace(configuration) || apiLibrary && projectPaths.Count > 0)
        {
            return false;
        }

        options = new UnrealBindingOptions(
            manifestPath,
            outputPath,
            bindingNamespace ?? "Finare.Unreal.Generated",
            nativeOutputPath,
            nativeHeader ?? "FinareGeneratedThunks.h",
            nativeNamespace ?? "UE::Finare::Generated",
            reportPath,
            nodeCatalogOutputPath,
            browserOutputPath,
            failOnRejected, projectPaths, configuration, dotNetPath, nativeExtensionsPath, apiLibrary);
        return true;
    }

    private static bool TryParseUnrealReflectionHintArguments(
        IReadOnlyList<string> args,
        out UnrealReflectionHintOptions? options)
    {
        options = null;
        if (args.Count < 7 || args[0] != "ue-reflection-hints")
        {
            return false;
        }

        var projectPaths = new List<string>();
        string? bindingNamespace = null;
        string? nativeExtensionsPath = null;
        string? outputPath = null;
        string configuration = "Release";
        string? dotNetPath = null;
        int index = 1;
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
                case "--project":
                    projectPaths.Add(value);
                    break;
                case "--namespace" when bindingNamespace is null:
                    bindingNamespace = value;
                    break;
                case "--native-extensions" when nativeExtensionsPath is null:
                    nativeExtensionsPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--configuration" when configuration == "Release":
                    configuration = value;
                    break;
                case "--dotnet" when dotNetPath is null:
                    dotNetPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (projectPaths.Count == 0 || bindingNamespace is null || outputPath is null ||
            string.IsNullOrWhiteSpace(configuration))
        {
            return false;
        }
        options = new UnrealReflectionHintOptions(
            projectPaths,
            outputPath,
            configuration,
            dotNetPath, bindingNamespace, nativeExtensionsPath);
        return true;
    }

    private static bool TryParseUnrealDataPlaneArguments(
        IReadOnlyList<string> args,
        out UnrealDataPlaneOptions? options)
    {
        options = null;
        if (args.Count < 6 || args[0] != "ue-data-plane" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string schemaPath = args[1];
        string? managedOutputPath = null;
        string? nativeOutputPath = null;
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
                case "--managed-out" when managedOutputPath is null:
                    managedOutputPath = value;
                    break;
                case "--native-out" when nativeOutputPath is null:
                    nativeOutputPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (managedOutputPath is null || nativeOutputPath is null)
        {
            return false;
        }
        options = new UnrealDataPlaneOptions(
            schemaPath,
            managedOutputPath,
            nativeOutputPath);
        return true;
    }

    private static bool TryParseUnrealDataPlaneExtensionArguments(
        IReadOnlyList<string> args,
        out UnrealDataPlaneExtensionOptions? options)
    {
        options = null;
        if (args.Count < 8 || args[0] != "ue-data-plane-extension" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string schemaPath = args[1];
        string? managedOutputPath = null;
        string? nativeOutputPath = null;
        string? catalogOutputPath = null;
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
                case "--managed-out" when managedOutputPath is null:
                    managedOutputPath = value;
                    break;
                case "--native-out" when nativeOutputPath is null:
                    nativeOutputPath = value;
                    break;
                case "--catalog-out" when catalogOutputPath is null:
                    catalogOutputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (managedOutputPath is null || nativeOutputPath is null ||
            catalogOutputPath is null)
        {
            return false;
        }
        options = new UnrealDataPlaneExtensionOptions(
            schemaPath,
            managedOutputPath,
            nativeOutputPath,
            catalogOutputPath);
        return true;
    }

}
