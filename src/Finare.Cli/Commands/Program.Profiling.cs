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
    private static int RunUnrealProfileDiagnosis(IReadOnlyList<string> args)
    {
        const long MaximumDiagnosisInputBytes = 16L * 1024 * 1024;
        if (!TryParseUnrealProfileDiagnosisArguments(
                args,
                out UnrealProfileDiagnosisOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without gameplay diagnosis options.");
        foreach (string input in new[]
        {
            options.BaselinePath,
            options.CurrentPath,
            options.EvidencePath,
        })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine($"Gameplay diagnosis input does not exist: {input}");
                return 66;
            }
            if (new FileInfo(input).Length > MaximumDiagnosisInputBytes)
            {
                Console.Error.WriteLine(
                    $"Gameplay diagnosis input exceeds 16 MiB: {input}");
                return 65;
            }
        }
        try
        {
            UnrealGameplayProfileTrace baseline =
                UnrealGameplayDiagnosisJson.DeserializeTrace(
                    File.ReadAllText(options.BaselinePath));
            UnrealGameplayProfileTrace current =
                UnrealGameplayDiagnosisJson.DeserializeTrace(
                    File.ReadAllText(options.CurrentPath));
            UnrealGameplayDiagnosisEvidence evidence =
                UnrealGameplayDiagnosisJson.DeserializeEvidence(
                    File.ReadAllText(options.EvidencePath));
            UnrealGameplayDiagnosisReport report = UnrealGameplayDiagnosis.Analyze(
                baseline,
                current,
                evidence.DebugObservation,
                evidence.NodeLocations,
                evidence.Options);
            string outputPath = Path.GetFullPath(options.OutputPath);
            WriteAtomically(
                outputPath,
                UnrealGameplayDiagnosisJson.Serialize(report) + "\n");
            Console.WriteLine(outputPath);
            Console.WriteLine(
                $"Gameplay diagnosis: " +
                $"{(report.AcceptanceSatisfied ? "LOCATED" : "INCOMPLETE")} " +
                $"(defect={report.LocatedGameplayDefect}, " +
                $"regression={report.LocatedPerformanceRegression}, " +
                $"findings={report.Findings.Count})");
            return report.AcceptanceSatisfied ? 0 : 3;
        }
        catch (InvalidDataException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 65;
        }
    }

    private static int RunUnrealWorkloadComparison(IReadOnlyList<string> args)
    {
        const long MaximumPerformanceInputBytes = 32L * 1024 * 1024;
        if (!TryParseUnrealWorkloadComparisonArguments(
                args,
                out UnrealWorkloadComparisonOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without workload comparison options.");
        foreach (string input in new[]
        {
            options.ManifestPath,
            options.FinareResultPath,
            options.PuertsResultPath,
        })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine($"Performance comparison input does not exist: {input}");
                return 66;
            }
            if (new FileInfo(input).Length > MaximumPerformanceInputBytes)
            {
                Console.Error.WriteLine(
                    $"Performance comparison input exceeds 32 MiB: {input}");
                return 65;
            }
        }
        try
        {
            UnrealPerformanceSuiteManifest manifest =
                UnrealPerformanceSuiteJson.DeserializeManifest(
                    File.ReadAllText(options.ManifestPath));
            UnrealPerformanceEngineResult unifiedScript =
                UnrealPerformanceSuiteJson.DeserializeResult(
                    File.ReadAllText(options.FinareResultPath));
            UnrealPerformanceEngineResult puerts =
                UnrealPerformanceSuiteJson.DeserializeResult(
                    File.ReadAllText(options.PuertsResultPath));
            UnrealPerformanceComparisonReport report =
                UnrealPerformanceWorkloadSuite.Compare(
                    manifest,
                    unifiedScript,
                    puerts);
            string outputPath = Path.GetFullPath(options.OutputPath);
            WriteAtomically(
                outputPath,
                UnrealPerformanceSuiteJson.SerializeReport(report) + "\n");
            Console.WriteLine(outputPath);
            Console.WriteLine(
                $"Performance comparison: MATCHED " +
                $"(workloads={report.Workloads.Count}, " +
                $"trials={manifest.TrialCount}, schedule={report.Schedule.Count})");
            return 0;
        }
        catch (InvalidDataException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 65;
        }
    }

    private static int RunUnrealWorkloadBudget(IReadOnlyList<string> args)
    {
        const long MaximumPerformanceInputBytes = 32L * 1024 * 1024;
        if (!TryParseUnrealWorkloadBudgetArguments(
                args,
                out UnrealWorkloadBudgetOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without workload budget options.");
        foreach (string input in new[]
        {
            options.ManifestPath,
            options.ComparisonPath,
            options.BudgetPath,
        })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine($"Performance budget input does not exist: {input}");
                return 66;
            }
            if (new FileInfo(input).Length > MaximumPerformanceInputBytes)
            {
                Console.Error.WriteLine(
                    $"Performance budget input exceeds 32 MiB: {input}");
                return 65;
            }
        }
        try
        {
            UnrealPerformanceSuiteManifest manifest =
                UnrealPerformanceSuiteJson.DeserializeManifest(
                    File.ReadAllText(options.ManifestPath));
            UnrealPerformanceComparisonReport comparison =
                UnrealPerformanceSuiteJson.DeserializeReport(
                    File.ReadAllText(options.ComparisonPath));
            UnrealPerformanceBudgetManifest budgets =
                UnrealPerformanceBudgetJson.DeserializeManifest(
                    File.ReadAllText(options.BudgetPath));
            UnrealPerformanceBudgetReport report = UnrealPerformanceBudgets.Evaluate(
                manifest,
                comparison,
                budgets);
            string outputPath = Path.GetFullPath(options.OutputPath);
            WriteAtomically(
                outputPath,
                UnrealPerformanceBudgetJson.SerializeReport(report) + "\n");
            Console.WriteLine(outputPath);
            Console.WriteLine(
                $"Performance budget: {report.Status.ToUpperInvariant()} " +
                $"(weightedRatio={report.WeightedRatio:F6}, " +
                $"maximum={report.MaximumWeightedRatio:F6}, " +
                $"regressions={(report.RegressionGatesPassed ? "passed" : "failed")})");
            return 0;
        }
        catch (InvalidDataException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 65;
        }
    }

    private static int RunUnrealUsabilityBudget(IReadOnlyList<string> args)
    {
        const long MaximumUsabilityInputBytes = 64L * 1024 * 1024;
        if (!TryParseUnrealUsabilityBudgetArguments(
                args,
                out UnrealUsabilityBudgetOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without usability budget options.");
        foreach (string input in new[]
        {
            options.PackagedFirstPlayPath,
            options.DailyReloadPath,
            options.AutomationEvidencePath,
            options.BudgetPath,
        })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine($"Usability budget input does not exist: {input}");
                return 66;
            }
            if (new FileInfo(input).Length > MaximumUsabilityInputBytes)
            {
                Console.Error.WriteLine(
                    $"Usability budget input exceeds 64 MiB: {input}");
                return 65;
            }
        }

        UnrealUsabilityBudgetManifest budgets =
            UnrealUsabilityRegressionJson.DeserializeManifest(
                File.ReadAllText(options.BudgetPath));
        UnrealUsabilityRegressionReport report = UnrealUsabilityRegression.Evaluate(
            budgets,
            options.PackagedFirstPlayPath,
            options.DailyReloadPath,
            options.AutomationEvidencePath);
        string outputPath = Path.GetFullPath(options.OutputPath);
        WriteAtomically(
            outputPath,
            UnrealUsabilityRegressionJson.SerializeReport(report) + "\n");
        Console.WriteLine(outputPath);
        Console.WriteLine(
            $"Unreal usability budget: {report.Status.ToUpperInvariant()} " +
            $"(scenarios={report.Scenarios.Count}, violations={report.Violations.Count})");
        return options.FailOnRegression && report.Status != "passed" ? 65 : 0;
    }

    private static int RunUnrealWorkloadAssembly(IReadOnlyList<string> args)
    {
        const long MaximumCaptureBytes = 4L * 1024 * 1024;
        if (!TryParseUnrealWorkloadAssemblyArguments(
                args,
                out UnrealWorkloadAssemblyOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without workload assembly options.");
        if (!File.Exists(options.ManifestPath))
        {
            Console.Error.WriteLine(
                $"Performance manifest does not exist: {options.ManifestPath}");
            return 66;
        }
        if (!Directory.Exists(options.CaptureDirectory))
        {
            Console.Error.WriteLine(
                $"Performance capture directory does not exist: {options.CaptureDirectory}");
            return 66;
        }
        string[] capturePaths = Directory.GetFiles(
            options.CaptureDirectory,
            "*.json",
            SearchOption.TopDirectoryOnly);
        if (capturePaths.Length == 0 || capturePaths.Length > 4096)
        {
            Console.Error.WriteLine(
                "Performance capture directory must contain 1-4096 JSON files.");
            return 65;
        }
        try
        {
            UnrealPerformanceSuiteManifest manifest =
                UnrealPerformanceSuiteJson.DeserializeManifest(
                    File.ReadAllText(options.ManifestPath));
            var captures = new List<UnrealPerformanceTrialCapture>(capturePaths.Length);
            foreach (string path in capturePaths.Order(StringComparer.Ordinal))
            {
                if (new FileInfo(path).Length > MaximumCaptureBytes)
                {
                    throw new InvalidDataException(
                        $"Performance trial capture exceeds 4 MiB: {path}");
                }
                captures.Add(UnrealPerformanceSuiteJson.DeserializeCapture(
                    File.ReadAllText(path)));
            }
            UnrealPerformanceEngineResult result =
                UnrealPerformanceWorkloadSuite.AssembleResult(
                    manifest,
                    options.EngineId,
                    captures);
            string outputPath = Path.GetFullPath(options.OutputPath);
            WriteAtomically(
                outputPath,
                UnrealPerformanceSuiteJson.SerializeResult(result) + "\n");
            Console.WriteLine(outputPath);
            Console.WriteLine(
                $"Performance result: ASSEMBLED " +
                $"(engine={result.EngineId}, trials={result.Trials.Count})");
            return 0;
        }
        catch (InvalidDataException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 65;
        }
    }

    private static int RunUnrealWorkloadCapture(IReadOnlyList<string> args)
    {
        const long MaximumMeasurementBytes = 4L * 1024 * 1024;
        if (!TryParseUnrealWorkloadCaptureArguments(
                args,
                out UnrealWorkloadCaptureOptions? options))
        {
            PrintUsage();
            return 64;
        }
        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without workload capture options.");
        foreach (string input in new[] { options.ManifestPath, options.MeasurementPath })
        {
            if (!File.Exists(input))
            {
                Console.Error.WriteLine(
                    $"Performance capture input does not exist: {input}");
                return 66;
            }
            if (new FileInfo(input).Length > MaximumMeasurementBytes)
            {
                Console.Error.WriteLine(
                    $"Performance capture input exceeds 4 MiB: {input}");
                return 65;
            }
        }
        try
        {
            UnrealPerformanceSuiteManifest manifest =
                UnrealPerformanceSuiteJson.DeserializeManifest(
                    File.ReadAllText(options.ManifestPath));
            UnrealPerformanceRawMeasurement measurement =
                UnrealPerformanceSuiteJson.DeserializeRawMeasurement(
                    File.ReadAllText(options.MeasurementPath));
            UnrealPerformanceTrialCapture capture =
                UnrealPerformanceWorkloadSuite.CreateCapture(manifest, measurement);
            string outputPath = Path.GetFullPath(options.OutputPath);
            WriteAtomically(
                outputPath,
                UnrealPerformanceSuiteJson.SerializeCapture(capture) + "\n");
            Console.WriteLine(outputPath);
            Console.WriteLine(
                $"Performance trial: CAPTURED " +
                $"(engine={capture.EngineId}, " +
                $"workload={capture.Trial.WorkloadId}, " +
                $"trial={capture.Trial.Trial}, " +
                $"ordinal={capture.Trial.ExecutionOrdinal})");
            return 0;
        }
        catch (InvalidDataException exception)
        {
            Console.Error.WriteLine(exception.Message);
            return 65;
        }
    }

    private static bool TryParseUnrealProfileDiagnosisArguments(
        IReadOnlyList<string> args,
        out UnrealProfileDiagnosisOptions? options)
    {
        options = null;
        if (args.Count != 9 || args[0] != "ue-profile-diagnose")
        {
            return false;
        }
        string? baselinePath = null;
        string? currentPath = null;
        string? evidencePath = null;
        string? outputPath = null;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            string value = args[index++];
            switch (option)
            {
                case "--baseline" when baselinePath is null:
                    baselinePath = value;
                    break;
                case "--current" when currentPath is null:
                    currentPath = value;
                    break;
                case "--evidence" when evidencePath is null:
                    evidencePath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (baselinePath is null || currentPath is null ||
            evidencePath is null || outputPath is null)
        {
            return false;
        }
        options = new UnrealProfileDiagnosisOptions(
            baselinePath,
            currentPath,
            evidencePath,
            outputPath);
        return true;
    }

    private static bool TryParseUnrealWorkloadComparisonArguments(
        IReadOnlyList<string> args,
        out UnrealWorkloadComparisonOptions? options)
    {
        options = null;
        if (args.Count != 9 || args[0] != "ue-workload-compare")
        {
            return false;
        }
        string? manifestPath = null;
        string? unifiedScriptResultPath = null;
        string? puertsResultPath = null;
        string? outputPath = null;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            string value = args[index++];
            switch (option)
            {
                case "--manifest" when manifestPath is null:
                    manifestPath = value;
                    break;
                case "--unified" when unifiedScriptResultPath is null:
                    unifiedScriptResultPath = value;
                    break;
                case "--puerts" when puertsResultPath is null:
                    puertsResultPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (manifestPath is null || unifiedScriptResultPath is null ||
            puertsResultPath is null || outputPath is null)
        {
            return false;
        }
        options = new UnrealWorkloadComparisonOptions(
            manifestPath,
            unifiedScriptResultPath,
            puertsResultPath,
            outputPath);
        return true;
    }

    private static bool TryParseUnrealWorkloadBudgetArguments(
        IReadOnlyList<string> args,
        out UnrealWorkloadBudgetOptions? options)
    {
        options = null;
        if (args.Count != 9 || args[0] != "ue-workload-budget")
        {
            return false;
        }
        string? manifestPath = null;
        string? comparisonPath = null;
        string? budgetPath = null;
        string? outputPath = null;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            string value = args[index++];
            switch (option)
            {
                case "--manifest" when manifestPath is null:
                    manifestPath = value;
                    break;
                case "--comparison" when comparisonPath is null:
                    comparisonPath = value;
                    break;
                case "--budgets" when budgetPath is null:
                    budgetPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (manifestPath is null || comparisonPath is null ||
            budgetPath is null || outputPath is null)
        {
            return false;
        }
        options = new UnrealWorkloadBudgetOptions(
            manifestPath,
            comparisonPath,
            budgetPath,
            outputPath);
        return true;
    }

    private static bool TryParseUnrealUsabilityBudgetArguments(
        IReadOnlyList<string> args,
        out UnrealUsabilityBudgetOptions? options)
    {
        options = null;
        if (args.Count is < 11 or > 12 || args[0] != "ue-usability-budget")
        {
            return false;
        }
        string? packagedFirstPlayPath = null;
        string? dailyReloadPath = null;
        string? automationEvidencePath = null;
        string? budgetPath = null;
        string? outputPath = null;
        bool failOnRegression = false;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--fail-on-regression" && !failOnRegression)
            {
                failOnRegression = true;
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }
            string value = args[index++];
            switch (option)
            {
                case "--packaged-first-play" when packagedFirstPlayPath is null:
                    packagedFirstPlayPath = value;
                    break;
                case "--daily-reload" when dailyReloadPath is null:
                    dailyReloadPath = value;
                    break;
                case "--automation-evidence" when automationEvidencePath is null:
                    automationEvidencePath = value;
                    break;
                case "--budgets" when budgetPath is null:
                    budgetPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (packagedFirstPlayPath is null || dailyReloadPath is null ||
            automationEvidencePath is null || budgetPath is null || outputPath is null)
        {
            return false;
        }
        options = new UnrealUsabilityBudgetOptions(
            packagedFirstPlayPath,
            dailyReloadPath,
            automationEvidencePath,
            budgetPath,
            outputPath,
            failOnRegression);
        return true;
    }

    private static bool TryParseUnrealWorkloadAssemblyArguments(
        IReadOnlyList<string> args,
        out UnrealWorkloadAssemblyOptions? options)
    {
        options = null;
        if (args.Count != 9 || args[0] != "ue-workload-assemble")
        {
            return false;
        }
        string? manifestPath = null;
        string? captureDirectory = null;
        string? engineId = null;
        string? outputPath = null;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            string value = args[index++];
            switch (option)
            {
                case "--manifest" when manifestPath is null:
                    manifestPath = value;
                    break;
                case "--captures" when captureDirectory is null:
                    captureDirectory = value;
                    break;
                case "--engine" when engineId is null:
                    engineId = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (manifestPath is null || captureDirectory is null ||
            engineId is null || outputPath is null)
        {
            return false;
        }
        options = new UnrealWorkloadAssemblyOptions(
            manifestPath,
            captureDirectory,
            engineId,
            outputPath);
        return true;
    }

    private static bool TryParseUnrealWorkloadCaptureArguments(
        IReadOnlyList<string> args,
        out UnrealWorkloadCaptureOptions? options)
    {
        options = null;
        if (args.Count != 7 || args[0] != "ue-workload-capture")
        {
            return false;
        }
        string? manifestPath = null;
        string? measurementPath = null;
        string? outputPath = null;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            string value = args[index++];
            switch (option)
            {
                case "--manifest" when manifestPath is null:
                    manifestPath = value;
                    break;
                case "--measurement" when measurementPath is null:
                    measurementPath = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                default:
                    return false;
            }
        }
        if (manifestPath is null || measurementPath is null || outputPath is null)
        {
            return false;
        }
        options = new UnrealWorkloadCaptureOptions(
            manifestPath,
            measurementPath,
            outputPath);
        return true;
    }

}
