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
    private sealed record ProjectIdentityInput(
        string Path,
        IdentitySidecarDocument Sidecar);

    private sealed record AnalyzeOptions(
        IReadOnlyList<string> InputPaths,
        string? OutputDirectory,
        string? EffectCatalogPath,
        string? AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        IReadOnlyList<string> IdentityPaths,
        string Configuration,
        string? TargetFramework,
        bool Restore,
        bool Build);

    private sealed record ExecuteOptions(
        string InputPath,
        string? QualifiedMethodName,
        SemanticId? MethodId,
        string ArgumentsJson,
        string? EffectCatalogPath,
        string AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        string? IdentityPath,
        string? Receiver);

    private sealed record DebugServeOptions(
        string InputPath,
        string? ContentRoot,
        int Port,
        string? EffectCatalogPath,
        string AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        string? IdentityPath,
        IReadOnlyList<string> AdditionalSourcePaths,
        string? DeclarationOutputPath,
        string? SurfaceOutputPath,
        string? ManagedAssemblyOutputPath,
        string? PortablePdbOutputPath,
        string? HistoryPath,
        string? GraphLayoutPath,
        string? ApiBrowserPath,
        string? ProjectPath,
        string Configuration,
        string? TargetFramework,
        bool Restore,
        bool Build,
        string? CompiledChunkOutputPath,
        bool PublishInitial);

    private sealed record DebugFrameServeOptions(
        string InputPath,
        int Port,
        int MaximumConnections,
        string? EffectCatalogPath,
        string AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        string? IdentityPath,
        IReadOnlyList<string> AdditionalSourcePaths);

    private sealed record DebugFrameServerReady(
        string SchemaVersion,
        string Endpoint,
        CoreClrProgramGeneration Generation,
        ushort ProtocolVersion,
        int HeaderBytes,
        int MaximumPayloadBytes,
        int MaximumConnections)
    {
        public const string CurrentSchemaVersion =
            "unifiedscript.debug-frame-server/v0.1";
    }

    private sealed record UnrealProfileDiagnosisOptions(
        string BaselinePath,
        string CurrentPath,
        string EvidencePath,
        string OutputPath);

    private sealed record UnrealWorkloadComparisonOptions(
        string ManifestPath,
        string FinareResultPath,
        string PuertsResultPath,
        string OutputPath);

    private sealed record UnrealWorkloadBudgetOptions(
        string ManifestPath,
        string ComparisonPath,
        string BudgetPath,
        string OutputPath);

    private sealed record UnrealUsabilityBudgetOptions(
        string PackagedFirstPlayPath,
        string DailyReloadPath,
        string AutomationEvidencePath,
        string BudgetPath,
        string OutputPath,
        bool FailOnRegression);

    private sealed record UnrealWorkloadAssemblyOptions(
        string ManifestPath,
        string CaptureDirectory,
        string EngineId,
        string OutputPath);

    private sealed record UnrealWorkloadCaptureOptions(
        string ManifestPath,
        string MeasurementPath,
        string OutputPath);

    private sealed record UnrealBindingOptions(
        string ManifestPath,
        string OutputPath,
        string Namespace,
        string? NativeOutputPath,
        string NativeHeader,
        string NativeNamespace,
        string? ReportPath,
        string? NodeCatalogOutputPath,
        string? BrowserOutputPath,
        bool FailOnRejected,
        IReadOnlyList<string> ProjectPaths,
        string Configuration,
        string? DotNetPath,
        string? NativeExtensionsPath,
        bool ApiLibrary);

    private sealed record UnrealReflectionHintOptions(
        IReadOnlyList<string> ProjectPaths,
        string OutputPath,
        string Configuration,
        string? DotNetPath,
        string Namespace,
        string? NativeExtensionsPath);

    private sealed record UnrealDataPlaneOptions(
        string SchemaPath,
        string ManagedOutputPath,
        string NativeOutputPath);

    private sealed record UnrealDataPlaneExtensionOptions(
        string SchemaPath,
        string ManagedOutputPath,
        string NativeOutputPath,
        string CatalogOutputPath);

    private sealed record ChunkPackOptions(
        string OutputPath,
        string RuntimeManifestPath,
        string AssemblyPath,
        string DeclarationPath,
        string BindingManifestPath,
        string DependencyManifestPath,
        string? PortablePdbPath,
        string? SourceMapPath,
        string? AuthoringSurfacePath);

    private sealed record ChunkProfileOptions(
        string InputPath,
        string OutputPath,
        int TrialCount,
        bool PrepareEntryMethods,
        IReadOnlyList<string> ReferencePaths);

    private sealed record ChunkFirstTickProfileOptions(
        string InputPath,
        string OutputPath,
        string TypeName,
        int FrameGapMilliseconds,
        bool DisablePrewarm,
        IReadOnlyList<string> ReferencePaths);

    private sealed record UpgradeOptions(
        string InputPath,
        string OutputPath,
        string? PolicyPath,
        string? ReportPath,
        bool FailOnBlocked);

    private sealed record DiagnosticsBundleOptions(
        string InputDirectory,
        string OutputPath,
        string? PolicyPath);

    private sealed record UnrealProjectAdoptionCliOptions(
        string ProjectPath,
        string? SdkRoot,
        string TemplateId,
        string ScriptName,
        string? ManagedNamespace,
        string? ReportPath,
        bool Preview,
        bool Rollback,
        string? TransactionId);

    private sealed record UnrealProjectDoctorCliOptions(
        string ProjectPath,
        string? EngineRoot,
        string? ReportPath);

    private sealed record ScriptClassReferencePlanOptions(
        string ProjectPath,
        string ManagedTypeName,
        string? ReplacementTypeName,
        string OutputPath,
        string Configuration,
        string? TargetFramework,
        bool Restore,
        bool Build,
        string? DotNetPath);

    private sealed record IdentityOptions(
        string InputPath,
        string OutputPath,
        string? ProjectPath,
        string? EffectCatalogPath,
        string? AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        string Configuration,
        string? TargetFramework,
        string? DotNetPath,
        bool Restore,
        bool Build);

    private sealed record RoundTripOptions(
        string VisualSourcePath,
        string CodeSourcePath,
        string RequirementPath,
        string ReportPath,
        string? VisualIdentityPath,
        string? CodeIdentityPath,
        string AssemblyName,
        IReadOnlyList<string> ReferencePaths);

    private sealed record ProjectPatchOptions(
        string ProjectPath,
        string EditDocumentPath,
        string OutputDirectory,
        string? EffectCatalogPath,
        string? AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        IReadOnlyList<string> IdentityPaths,
        string Configuration,
        string? TargetFramework,
        bool Restore,
        bool Build);

    private sealed record LayoutOptions(
        string GraphPath,
        string? LayoutPath,
        string OutputPath);

    private sealed record SemanticDiffOptions(
        string BaselinePath,
        string TargetPath,
        string OutputPath,
        bool FailOnChange);

    private sealed record SemanticMergeOptions(
        string BaselinePath,
        string OursPath,
        string TheirsPath,
        string ReportPath,
        string OutputPath);

    private sealed record AiProposalPackOptions(
        string PlanPath,
        string Title,
        string Intent,
        string Producer,
        string ProducerVersion,
        string? Model,
        string OutputPath);

    private sealed record PatchOptions(
        string InputPath,
        string EditDocumentPath,
        string OutputPath,
        string? EffectCatalogPath,
        string AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        string? IdentityPath,
        string? IdentityOutputPath);

    private sealed record DeclarationPatchOptions(
        string InputPath,
        string PatchPath,
        string OutputPath,
        string AssetOutputPath,
        string? EffectCatalogPath,
        string AssemblyName,
        IReadOnlyList<string> ReferencePaths,
        string? IdentityPath,
        string? IdentityOutputPath);

    private sealed record OutputFile(string Path, byte[] Content)
    {
        public OutputFile(string path, string content)
            : this(path, System.Text.Encoding.UTF8.GetBytes(content))
        {
        }
    }

    private sealed record PendingOutput(string Path, string TemporaryPath, string BackupPath);
}
