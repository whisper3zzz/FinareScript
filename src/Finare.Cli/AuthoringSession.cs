using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Finare.Authoring;
using Finare.Core;
using Finare.CSharp;
using Finare.Graph;
using Finare.Runtime;
using Finare.Unreal;

namespace Finare.Cli;

internal sealed partial class AuthoringSession : IDisposable
{
    private readonly SemaphoreSlim gate = new(1, 1);
    private CoreClrDebugLoopbackTransport transport = new();
    private CSharpAuthoringWorkspace authoring;
    private readonly string sourcePath;
    private string sourceLogicalPath;
    private IReadOnlyDictionary<string, string> sourceFiles;
    private IReadOnlySet<string> readOnlySources;
    private IReadOnlyDictionary<string, string> identityFiles;
    private readonly Func<ProjectAuthoringInput>? refreshProject;
    private readonly Dictionary<string, string> persistedSources = new(StringComparer.Ordinal);
    private readonly string? identityPath;
    private readonly AuthoringArtifactOutputs artifactOutputs;
    private readonly CSharpProgramEmitter emitter = new();
    private readonly CSharpGraphRoundTripInspector roundTripInspector = new();
    private readonly Dictionary<string, PreparedAuthoringPreview> preparedPreviews =
        new(StringComparer.Ordinal);
    private readonly Dictionary<string, NativePublicationReservation> nativeReservations =
        new(StringComparer.Ordinal);
    private readonly Dictionary<string, NativePublicationFinishResponse> nativePublicationResults =
        new(StringComparer.Ordinal);
    private readonly Dictionary<string, FileBaseline> persistedArtifactBaselines =
        new(StringComparer.OrdinalIgnoreCase);
    private readonly List<SemanticId> breakpointIds = [];
    private IReadOnlyList<SemanticBreakpointBinding> bindings = [];
    private CoreClrDebugReloadResult reload;
    private CoreClrDebugExecution? execution;
    private CoreClrDebugPause? pause;
    private bool waitInProgress;
    private ActiveAuthoringGroup? activeGroup;
    private string? persistedIdentity;
    private readonly Dictionary<string, string?> persistedIdentities = new(StringComparer.Ordinal);
    private string historyPersistenceState;
    private string? historyPersistenceMessage;

    public AuthoringSession(
        CSharpCompilationRequest request,
        string sourcePath,
        string? identityPath,
        AuthoringArtifactOutputs artifactOutputs,
        IReadOnlyDictionary<string, string>? sourceFiles,
        IReadOnlySet<string>? readOnlySources,
        Func<ProjectAuthoringInput>? refreshProject,
        IReadOnlyDictionary<string, string>? identityFiles)
    {
        ArgumentNullException.ThrowIfNull(request);
        ArgumentException.ThrowIfNullOrWhiteSpace(sourcePath);
        ArgumentNullException.ThrowIfNull(artifactOutputs);

        this.sourcePath = Path.GetFullPath(sourcePath);
        this.identityPath = identityPath is null ? null : Path.GetFullPath(identityPath);
        this.artifactOutputs = artifactOutputs.Normalize();
        this.refreshProject = refreshProject;
        this.readOnlySources = readOnlySources ?? new HashSet<string>(StringComparer.Ordinal);
        string normalizedSourcePath = this.sourcePath.Replace('\\', '/');
        CSharpSourceDocument primarySource = request.Sources.SingleOrDefault(source =>
                string.Equals(
                    Path.GetFullPath(sourceFiles is not null && sourceFiles.TryGetValue(source.LogicalPath, out string? physical)
                        ? physical : source.LogicalPath).Replace('\\', '/'),
                    normalizedSourcePath,
                    StringComparison.OrdinalIgnoreCase))
            ?? throw new ArgumentException(
                $"The authoring source '{this.sourcePath}' is not present in the compilation request.",
                nameof(sourcePath));
        sourceLogicalPath = primarySource.LogicalPath;
        var normalizedSourceFiles = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach ((string logicalPath, string physicalPath) in sourceFiles ??
            new Dictionary<string, string> { [sourceLogicalPath] = this.sourcePath })
        {
            normalizedSourceFiles.Add(logicalPath.Replace('\\', '/'), Path.GetFullPath(physicalPath));
        }
        this.sourceFiles = normalizedSourceFiles;
        var normalizedIdentityFiles = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach ((string logicalPath, string physicalPath) in identityFiles ??
            new Dictionary<string, string>())
        {
            normalizedIdentityFiles[logicalPath.Replace('\\', '/')] = Path.GetFullPath(physicalPath);
        }
        if (this.identityPath is not null)
            normalizedIdentityFiles[sourceLogicalPath] = this.identityPath;
        this.identityFiles = normalizedIdentityFiles;
        foreach (CSharpSourceDocument source in request.Sources)
        {
            if (!this.sourceFiles.TryGetValue(source.LogicalPath, out string? physicalPath))
            {
                throw new ArgumentException(
                    $"Compilation source '{source.LogicalPath}' has no physical authoring path.",
                    nameof(sourceFiles));
            }
            string diskSource = File.ReadAllText(physicalPath);
            if (!string.Equals(source.Source, diskSource, StringComparison.Ordinal))
            {
                throw new ArgumentException(
                    $"Compilation source '{source.LogicalPath}' does not match its file on disk.",
                    nameof(request));
            }
            persistedSources.Add(source.LogicalPath, diskSource);
        }
        persistedIdentity = this.identityPath is null
            ? null
            : File.Exists(this.identityPath)
                ? File.ReadAllText(this.identityPath)
                : null;
        foreach ((string logicalPath, string path) in this.identityFiles)
            persistedIdentities[logicalPath] = File.Exists(path) ? File.ReadAllText(path) : null;
        if (this.artifactOutputs.HistoryPath is null)
        {
            authoring = new CSharpAuthoringWorkspace(request);
            historyPersistenceState = "disabled";
        }
        else if (!File.Exists(this.artifactOutputs.HistoryPath))
        {
            authoring = new CSharpAuthoringWorkspace(request);
            historyPersistenceState = "empty";
        }
        else
        {
            try
            {
                CSharpAuthoringHistoryDocument history =
                    CSharpAuthoringHistoryJson.Deserialize(
                        File.ReadAllText(this.artifactOutputs.HistoryPath));
                authoring = CSharpAuthoringWorkspace.Restore(request, history);
                historyPersistenceState = "restored";
            }
            catch (Exception exception) when (
                exception is JsonException or InvalidDataException or ArgumentException)
            {
                authoring = new CSharpAuthoringWorkspace(request);
                historyPersistenceState = "rejected";
                historyPersistenceMessage = exception.Message;
            }
        }
        reload = transport.Reload(authoring.Current.Request);
        CaptureArtifactBaselines();
        Health = CreateHealth(reload.Generation);
        Workspace = CreateWorkspace(authoring.Current, reload.Generation);
    }

    public DebugHealthResponse Health { get; private set; }

    public AuthoringWorkspaceResponse Workspace { get; private set; }

    public void PublishInitialArtifacts()
    {
        EnsureFilesUnchanged();
        Persist(authoring.Current, authoring.ExportHistory(), PrepareGraphLayout(authoring.Current, authoring.Current));
    }

    public async Task<AuthoringWorkspaceResponse> RefreshAsync(
        AuthoringTransactionContext transaction, CancellationToken cancellationToken)
    {
        await gate.WaitAsync(cancellationToken);
        try
        {
            ValidateTransaction(transaction);
            if (execution is not null)
                throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1001",
                    "Finish the active debug execution before refreshing project inputs.");
            ProjectAuthoringInput input;
            CSharpAuthoringMutation mutation;
            try
            {
                input = LoadRefreshInput();
                mutation = authoring.PrepareRefresh(input.Request);
            }
            catch (Exception exception) when (exception is CSharpProjectLoadException or IOException or ArgumentException or JsonException)
            {
                throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1018",
                    $"Project refresh failed: {exception.Message}. Existing authoring and disk edits were preserved.", innerException: exception);
            }
            if (!mutation.Succeeded || mutation.Snapshot is null)
                throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1018",
                    "External sources did not compile; the old workspace and runtime remain active. Fix the disk sources and refresh again.", mutation.Diagnostics);

            CSharpAuthoringSnapshot candidate = mutation.Snapshot;
            EnsureNativeIdentityUsesNativePublication(authoring.Current, candidate);
            string primaryLogical = input.SourceFiles.Single(pair =>
                string.Equals(pair.Value, sourcePath, StringComparison.OrdinalIgnoreCase)).Key;
            bool samePaths = SamePaths(sourceFiles, input.SourceFiles) &&
                authoring.Current.Request.ReferencePaths.SequenceEqual(input.Request.ReferencePaths, StringComparer.OrdinalIgnoreCase) &&
                authoring.Current.Request.RuntimeReferencePaths.SequenceEqual(input.Request.RuntimeReferencePaths, StringComparer.OrdinalIgnoreCase);
            bool sameIdentityPaths = SamePhysicalPaths(identityFiles, input.IdentityFiles);
            bool sameIdentity = InputIdentity(
                    authoring.Current.Request,
                    sourceFiles,
                    identityFiles,
                    readOnlySources) ==
                InputIdentity(
                    input.Request,
                    input.SourceFiles,
                    input.IdentityFiles,
                    input.ReadOnlySources);
            if (samePaths && sameIdentityPaths && sameIdentity &&
                candidate.Request.ConfigurationId == authoring.Current.Request.ConfigurationId &&
                candidate.Analysis.ScriptAssets!.SourceCompilationId == authoring.Current.Analysis.ScriptAssets!.SourceCompilationId)
            {
                // A normal build may rewrite an equivalent sidecar. Adopt its bytes,
                // but do not publish or invent another runtime generation for a no-op.
                persistedIdentity = ReadIdentityText();
                CapturePersistedIdentityFiles();
                return Workspace;
            }

            bool rebase = !samePaths || !sameIdentityPaths ||
                candidate.Request.ConfigurationId != authoring.Current.Request.ConfigurationId ||
                candidate.Request.Sources.Any(source => source.LogicalPath != primaryLogical &&
                    (!persistedSources.TryGetValue(source.LogicalPath, out string? before) || before != source.Source));
            CSharpAuthoringWorkspace? rebased = rebase
                ? authoring.Rebase(mutation, transaction.TransactionId, "Refresh project from disk") : null;
            CSharpAuthoringHistoryDocument history = rebased?.ExportHistory() ??
                authoring.PreviewCommit(mutation, transaction.TransactionId, "Refresh source from disk");
            AuthoringOutput? archive = null;
            if (rebase && artifactOutputs.HistoryPath is not null &&
                (authoring.History.CanUndo || authoring.History.CanRedo))
            {
                byte[] previousHistory = Encoding.UTF8.GetBytes(CSharpAuthoringHistoryJson.Serialize(authoring.ExportHistory()) + "\n");
                string digest = Convert.ToHexString(SHA256.HashData(previousHistory)).ToLowerInvariant();
                archive = new AuthoringOutput(Path.Combine(artifactOutputs.HistoryPath + ".retired", digest + ".json"), previousHistory);
            }
            var imported = new ImportedProjectInput(input, primaryLogical,
                input.Request.Sources.ToDictionary(source => source.LogicalPath, source => source.Source, StringComparer.Ordinal),
                input.IdentityFiles, archive);
            PreparedGraphLayout? layout = PrepareGraphLayout(authoring.Current, candidate);
            long previousGeneration = reload.Generation.Number;
            long started = Stopwatch.GetTimestamp();
            CoreClrDebugReloadResult refreshed;
            try
            {
                refreshed = transport.Reload(candidate.Request, () =>
                {
                    ValidateGraphLayoutBaseline(layout);
                    Persist(candidate, history, layout, imported);
                });
            }
            catch (Exception exception)
            {
                throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1018",
                    $"Project refresh was not published: {exception.Message}. The old loaded generation and external source edits were preserved.",
                    exception is ExecutionCompilationException compilation ? compilation.Diagnostics : [], innerException: exception);
            }
            if (rebased is not null) authoring = rebased;
            else authoring.Commit(mutation, transaction.TransactionId, "Refresh source from disk");
            preparedPreviews.Clear();
            reload = refreshed;
            bindings = reload.Breakpoints.Bindings;
            Health = CreateHealth(reload.Generation);
            historyPersistenceState = artifactOutputs.HistoryPath is null ? "disabled" : "persisted";
            historyPersistenceMessage = rebase
                ? archive is null ? "Project context changed; Undo starts at the refreshed inputs."
                    : $"Project context changed; previous Undo history is retained at '{archive.Path}'."
                : null;
            var receipt = new ReloadTransactionResponse("unifiedscript.reload-transaction/v0.1", transaction.TransactionId,
                "authoring", "published", previousGeneration, refreshed.Generation.Number, refreshed.Generation.Number,
                [CompleteReloadPhase("projectRefresh", started, "succeeded", "Read current inputs, compiled, published matching artifacts and adopted the new project snapshot.")], null);
            Workspace = CreateWorkspace(authoring.Current, reload.Generation, receipt);
            return Workspace;
        }
        finally { gate.Release(); }
    }

    private ProjectAuthoringInput LoadRefreshInput()
    {
        if (refreshProject is not null) return refreshProject();
        CSharpCompilationRequest previous = authoring.Current.Request;
        CSharpSourceDocument[] sources = previous.Sources.Select(source => new CSharpSourceDocument(
            source.LogicalPath, File.ReadAllText(sourceFiles[source.LogicalPath]),
            identityFiles.TryGetValue(source.LogicalPath, out string? path) && File.Exists(path)
                ? IdentitySidecarJson.Deserialize(File.ReadAllText(path)) : source.IdentitySidecar,
            source.IdentityPins)).ToArray();
        return new ProjectAuthoringInput(new CSharpCompilationRequest(previous.AssemblyName, sources,
            previous.ReferencePaths, previous.EffectCatalog, previous.Settings, previous.RuntimeReferencePaths,
            previous.IncludeDefaultReferences, previous.SourceGeneratorPaths), sourcePath, identityPath ?? sourcePath + ".usids", sourceFiles,
            readOnlySources, identityFiles);
    }

    private string? ReadIdentityText() => identityPath is not null && File.Exists(identityPath) ? File.ReadAllText(identityPath) : null;

    private void CapturePersistedIdentityFiles()
    {
        foreach ((string logicalPath, string path) in identityFiles)
            persistedIdentities[logicalPath] = File.Exists(path) ? File.ReadAllText(path) : null;
    }

    private static bool SamePaths(IReadOnlyDictionary<string, string> left, IReadOnlyDictionary<string, string> right) =>
        left.Count == right.Count && left.All(pair => right.TryGetValue(pair.Key, out string? path) &&
            string.Equals(pair.Value, path, StringComparison.OrdinalIgnoreCase));

    private static bool SamePhysicalPaths(
        IReadOnlyDictionary<string, string> left,
        IReadOnlyDictionary<string, string> right) =>
        left.Values.Select(Path.GetFullPath).Order(StringComparer.OrdinalIgnoreCase)
            .SequenceEqual(right.Values.Select(Path.GetFullPath).Order(StringComparer.OrdinalIgnoreCase),
                StringComparer.OrdinalIgnoreCase);

    private static string InputIdentity(ProjectAuthoringInput input) => InputIdentity(
        input.Request, input.SourceFiles, input.IdentityFiles);

    private static string InputIdentity(
        CSharpCompilationRequest request,
        IReadOnlyDictionary<string, string> sourceFiles,
        IReadOnlyDictionary<string, string> identityFiles,
        IReadOnlySet<string>? excludedSources = null) => string.Join("|",
        request.ConfigurationId.Value,
        string.Join("|", sourceFiles.OrderBy(pair => pair.Key, StringComparer.Ordinal)
            .Select(pair => pair.Key + "=" + pair.Value)),
        string.Join("|", identityFiles.Values.Select(Path.GetFullPath)
            .Order(StringComparer.OrdinalIgnoreCase)),
        string.Join("|", request.Sources.Where(source => excludedSources is null ||
                !excludedSources.Contains(source.LogicalPath)).Select(source => source.LogicalPath + ":" +
            CSharpSourceTextPatchJson.ComputeContentDigest(source.Source) + ":" +
            (source.IdentitySidecar is null ? "" : IdentitySidecarJson.Serialize(source.IdentitySidecar)))));

    private sealed record ImportedProjectInput(ProjectAuthoringInput Input, string PrimaryLogical,
        IReadOnlyDictionary<string, string> DiskSources,
        IReadOnlyDictionary<string, string> IdentityFiles,
        AuthoringOutput? ArchivedHistory);

    public AuthoringRollbackResponse CreateRollbackResponse(string state)
    {
        string message = state switch
        {
            "unchanged" =>
                "The rejected transaction performed no source, artifact, history, or runtime-generation write.",
            "restored" =>
                "The failed commit restored the previous source, artifacts, history, and runtime program as the reported generation.",
            "failed" =>
                "The transaction failed and the previous runtime program could not be fully restored.",
            _ => "The transaction rollback state is unknown.",
        };
        return new AuthoringRollbackResponse(
            state,
            Workspace.Revision,
            reload.Generation.Number,
            message);
    }

    public async Task<AuthoringWorkspaceResponse> BeginGroupAsync(
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            if (activeGroup is not null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1009",
                    $"Authoring group '{activeGroup.Id}' is already active; commit or cancel it first.");
            }
            if (transaction.GroupId is not null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.InvalidInput,
                    "UAW1008",
                    "Beginning an authoring group must not send an existing group ID.");
            }
            ValidateTransaction(transaction);
            EnsureFilesUnchanged();
            activeGroup = new ActiveAuthoringGroup(
                transaction.TransactionId,
                transaction.Description,
                authoring.Current.Revision,
                authoring.CreateDraft(),
                0);
            preparedPreviews.Clear();
            Workspace = CreateWorkspace(activeGroup.Draft.Current, reload.Generation);
            return Workspace;
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<AuthoringWorkspaceResponse> CommitGroupAsync(
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            EnsureNoNativePublicationReservation();
            ActiveAuthoringGroup group = RequireActiveGroup(transaction);
            EnsureFilesUnchanged();
            if (group.StagedOperationCount == 0)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1011",
                    "A grouped authoring transaction must stage at least one accepted edit before commit.");
            }

            CSharpAuthoringMutation mutation = PrepareMutation(
                authoring,
                _ => authoring.PrepareDraftCommit(group.Draft),
                transaction,
                publishesRuntime: true,
                out PreparedGraphLayout? graphLayout);
            CSharpAuthoringHistoryDocument persistedHistory = authoring.PreviewCommit(
                mutation,
                group.Id,
                group.Description);
            AuthoringWorkspaceResponse committed = CommitPreparedSnapshot(
                mutation.Snapshot!,
                () => authoring.Commit(mutation, group.Id, group.Description),
                persistedHistory,
                group.Id,
                graphLayout);
            activeGroup = null;
            preparedPreviews.Clear();
            Workspace = CreateWorkspace(
                authoring.Current,
                reload.Generation,
                committed.ReloadTransaction);
            return Workspace;
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<AuthoringWorkspaceResponse> CancelGroupAsync(
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureNoNativePublicationReservation();
            _ = RequireActiveGroup(transaction);
            activeGroup = null;
            preparedPreviews.Clear();
            Workspace = CreateWorkspace(authoring.Current, reload.Generation);
            return Workspace;
        }
        finally
        {
            gate.Release();
        }
    }

    public void Dispose()
    {
        // Request handlers are intentionally detached by the listener. A long-poll
        // handler can still be unwinding through its gate-protected cleanup after
        // the listener has closed, so disposing the semaphore here would race that
        // cleanup. SemaphoreSlim owns no external handle until WaitHandle is used.
        foreach (NativePublicationReservation reservation in nativeReservations.Values)
            reservation.CandidateReload.Dispose();
        transport.Dispose();
    }

    private sealed record AuthoringOutput(string Path, byte[] Content);

    private sealed record PreparedAuthoringOutputs(
        IReadOnlyList<AuthoringOutput> Outputs,
        string? NextIdentity);

    private sealed record FileBaseline(bool Exists, string Digest);

    private sealed record PendingAuthoringOutput(
        string Path,
        string TemporaryPath,
        string BackupPath);

    private sealed record ActiveAuthoringGroup(
        string Id,
        string Description,
        long BaselineRevision,
        CSharpAuthoringWorkspace Draft,
        int StagedOperationCount);

    private sealed record PreparedAuthoringPreview(
        long BaselineRevision,
        long? ClientBaselineRevision,
        string TransactionId,
        string Description,
        string? GroupId,
        SemanticId? BoundPayloadId,
        bool PublishesRuntime,
        CSharpAuthoringSnapshot Candidate,
        IReadOnlyList<UnifiedDiagnostic> Diagnostics,
        PreparedGraphLayout? GraphLayout,
        CSharpAuthoringHistoryMutation? HistoryMutation);

    private sealed record PreparedGraphLayout(
        string Path,
        string BaselineDigest,
        string BaselineText,
        string CandidateText,
        CSharpGraphRoundTripReport Report);

    private sealed record NativePublicationReservation(
        NativePublicationPrepareResponse Prepare,
        CSharpAuthoringSnapshot Candidate,
        CSharpAuthoringHistoryDocument History,
        PreparedGraphLayout? GraphLayout,
        CSharpAuthoringHistoryMutation? HistoryMutation,
        CoreClrDebugPreparedReload CandidateReload);
}
