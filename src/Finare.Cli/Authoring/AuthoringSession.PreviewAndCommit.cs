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
    public Task<AuthoringWorkspaceResponse> ApplyAsync(
        DeclarationPatchDocument patch,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(patch);
        return ApplyAsync(workspace => workspace.Prepare(patch), transaction, cancellationToken);
    }

    public Task<AuthoringWorkspaceResponse> ApplyAsync(
        SemanticPatchDocument patch,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(patch);
        return ApplyAsync(workspace => workspace.Prepare(patch), transaction, cancellationToken);
    }

    public Task<AuthoringWorkspaceResponse> ApplyAsync(
        SemanticPatchPlanDocument plan,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(plan);
        return ApplyAsync(workspace => workspace.Prepare(plan), transaction, cancellationToken);
    }

    public Task<AuthoringWorkspaceResponse> ApplyAsync(
        CSharpSourceTextPatchDocument patch,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(patch);
        return ApplyAsync(workspace => workspace.Prepare(patch), transaction, cancellationToken);
    }

    public Task<AuthoringPreviewResponse> PreviewAsync(
        DeclarationPatchDocument patch,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(patch);
        return PreviewAsync(workspace => workspace.Prepare(patch), transaction, cancellationToken);
    }

    public Task<AuthoringPreviewResponse> PreviewAsync(
        SemanticPatchDocument patch,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(patch);
        return PreviewAsync(workspace => workspace.Prepare(patch), transaction, cancellationToken);
    }

    public Task<AuthoringPreviewResponse> PreviewAsync(
        SemanticPatchPlanDocument plan,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(plan);
        return PreviewAsync(workspace => workspace.Prepare(plan), transaction, cancellationToken);
    }

    public Task<AuthoringPreviewResponse> PreviewAsync(
        CSharpSourceTextPatchDocument patch,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(patch);
        return PreviewAsync(workspace => workspace.Prepare(patch), transaction, cancellationToken);
    }

    public async Task<AuthoringPreviewResponse> PreviewGroupCommitAsync(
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

            CSharpAuthoringMutation mutation = authoring.PrepareDraftCommit(group.Draft);
            return CreatePreview(
                authoring.Current,
                mutation.Snapshot!,
                mutation.Diagnostics,
                transaction,
                publishesRuntime: true);
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<AuthoringPreviewResponse> PreviewHistoryAsync(
        CSharpAuthoringHistoryDirection direction,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            ValidateTransaction(transaction);
            EnsureFilesUnchanged();
            CSharpAuthoringHistoryState history = authoring.History;
            if ((direction == CSharpAuthoringHistoryDirection.Undo && !history.CanUndo) ||
                (direction == CSharpAuthoringHistoryDirection.Redo && !history.CanRedo))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1007",
                    direction == CSharpAuthoringHistoryDirection.Undo
                        ? "There is no committed authoring transaction to undo."
                        : "There is no undone authoring transaction to redo.");
            }

            CSharpAuthoringHistoryMutation mutation =
                direction == CSharpAuthoringHistoryDirection.Undo
                    ? authoring.PrepareUndo()
                    : authoring.PrepareRedo();
            return CreatePreview(
                authoring.Current,
                mutation.Snapshot,
                [],
                transaction,
                publishesRuntime: true,
                historyMutation: mutation);
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<AuthoringWorkspaceResponse> NavigateHistoryAsync(
        CSharpAuthoringHistoryDirection direction,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            ValidateTransaction(transaction);
            EnsureFilesUnchanged();
            CSharpAuthoringHistoryState history = authoring.History;
            if ((direction == CSharpAuthoringHistoryDirection.Undo && !history.CanUndo) ||
                (direction == CSharpAuthoringHistoryDirection.Redo && !history.CanRedo))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1007",
                    direction == CSharpAuthoringHistoryDirection.Undo
                        ? "There is no committed authoring transaction to undo."
                        : "There is no undone authoring transaction to redo.");
            }

            CSharpAuthoringHistoryMutation mutation =
                direction == CSharpAuthoringHistoryDirection.Undo
                    ? authoring.PrepareUndo()
                    : authoring.PrepareRedo();
            mutation = mutation with
            {
                Snapshot = ResolvePreparedSnapshot(
                    authoring.Current,
                    mutation.Snapshot,
                    transaction,
                    publishesRuntime: true,
                    out PreparedGraphLayout? graphLayout),
            };
            CSharpAuthoringHistoryDocument persistedHistory = authoring.PreviewCommit(
                mutation,
                transaction.TransactionId);
            return CommitPreparedSnapshot(
                mutation.Snapshot,
                () => authoring.Commit(mutation, transaction.TransactionId),
                persistedHistory,
                transaction.TransactionId,
                graphLayout);
        }
        finally
        {
            gate.Release();
        }
    }

    private async Task<AuthoringPreviewResponse> PreviewAsync(
        Func<CSharpAuthoringWorkspace, CSharpAuthoringMutation> prepare,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            EnsureNoNativePublicationReservation();
            if (transaction.GroupId is not null)
            {
                ActiveAuthoringGroup group = RequireActiveGroup(
                    transaction,
                    requireGroupOperationId: false);
                EnsureFilesUnchanged();
                if (string.Equals(transaction.TransactionId, group.Id, StringComparison.Ordinal))
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.InvalidInput,
                        "UAW1008",
                        "A staged operation ID must differ from its grouped transaction ID.");
                }
                if (group.Draft.ContainsOperationId(transaction.TransactionId))
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.Conflict,
                        "UAW1006",
                        $"Staged authoring operation ID '{transaction.TransactionId}' was already accepted.");
                }

                CSharpAuthoringMutation stagedMutation = prepare(group.Draft);
                if (!stagedMutation.Succeeded || stagedMutation.Snapshot is null)
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.Conflict,
                        "UAW1003",
                        "The staged semantic patch was rejected; the grouped draft was not changed.",
                        stagedMutation.Diagnostics);
                }
                return CreatePreview(
                    group.Draft.Current,
                    stagedMutation.Snapshot,
                    stagedMutation.Diagnostics,
                    transaction,
                    publishesRuntime: false);
            }

            ValidateTransaction(transaction);
            EnsureFilesUnchanged();
            CSharpAuthoringMutation mutation = prepare(authoring);
            if (!mutation.Succeeded || mutation.Snapshot is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1003",
                    "The semantic patch was rejected; no source or runtime generation was changed.",
                    mutation.Diagnostics);
            }
            return CreatePreview(
                authoring.Current,
                mutation.Snapshot,
                mutation.Diagnostics,
                transaction,
                publishesRuntime: true);
        }
        finally
        {
            gate.Release();
        }
    }

    private AuthoringPreviewResponse CreatePreview(
        CSharpAuthoringSnapshot baseline,
        CSharpAuthoringSnapshot candidate,
        IReadOnlyList<UnifiedDiagnostic> diagnostics,
        AuthoringTransactionContext transaction,
        bool publishesRuntime,
        CSharpAuthoringHistoryMutation? historyMutation = null)
    {
        ValidateEditableSources(candidate);
        Dictionary<string, string> beforeSources = baseline.Request.Sources.ToDictionary(
            static source => source.LogicalPath,
            static source => source.Source,
            StringComparer.Ordinal);
        Dictionary<string, string> afterSources = candidate.Request.Sources.ToDictionary(
            static source => source.LogicalPath,
            static source => source.Source,
            StringComparer.Ordinal);
        string[] paths = beforeSources.Keys
            .Concat(afterSources.Keys)
            .Distinct(StringComparer.Ordinal)
            .Order(StringComparer.Ordinal)
            .ToArray();
        List<AuthoringPreviewFile> files = paths
            .Select(path => new AuthoringPreviewFile(
                path,
                beforeSources.GetValueOrDefault(path, string.Empty),
                afterSources.GetValueOrDefault(path, string.Empty)))
            .Where(static file => !string.Equals(
                file.BeforeText,
                file.AfterText,
                StringComparison.Ordinal))
            .ToList();
        PreparedGraphLayout? graphLayout = publishesRuntime
            ? PrepareGraphLayout(baseline, candidate)
            : null;
        CSharpGraphRoundTripReport roundTrip = graphLayout?.Report ??
            roundTripInspector.Inspect(baseline, candidate).Report;
        if (graphLayout is not null && !string.Equals(
                graphLayout.BaselineText,
                graphLayout.CandidateText,
                StringComparison.Ordinal))
        {
            files.Add(new AuthoringPreviewFile(
                graphLayout.Path,
                graphLayout.BaselineText,
                graphLayout.CandidateText));
        }
        string previewToken = ComputePreviewToken(
            baseline,
            candidate,
            transaction,
            publishesRuntime,
            graphLayout);
        if (preparedPreviews.Count >= 32)
        {
            preparedPreviews.Clear();
        }
        preparedPreviews[previewToken] = new PreparedAuthoringPreview(
            baseline.Revision,
            transaction.BaselineRevision,
            transaction.TransactionId,
            transaction.Description,
            transaction.GroupId,
            transaction.BoundPayloadId,
            publishesRuntime,
            candidate,
            diagnostics,
            graphLayout,
            historyMutation);
        return new AuthoringPreviewResponse(
            "unifiedscript.authoring-preview/v0.3",
            baseline.Revision,
            candidate.Revision,
            transaction.TransactionId,
            transaction.Description,
            publishesRuntime,
            previewToken,
            new SemanticGraphDiffer().Compare(baseline.Graph, candidate.Graph),
            roundTrip,
            files,
            diagnostics,
            candidate.Analysis.ScriptAssets,
            BuildNativeBindingChanges(baseline.Analysis.ScriptAssets!, candidate.Analysis.ScriptAssets!));
    }

    private static string ComputePreviewToken(
        CSharpAuthoringSnapshot baseline,
        CSharpAuthoringSnapshot candidate,
        AuthoringTransactionContext transaction,
        bool publishesRuntime,
        PreparedGraphLayout? graphLayout)
    {
        var tokenSource = new StringBuilder();
        AppendTokenPart(tokenSource, baseline.Revision.ToString());
        AppendTokenPart(tokenSource, candidate.Revision.ToString());
        AppendTokenPart(tokenSource, transaction.TransactionId);
        AppendTokenPart(tokenSource, transaction.Description);
        AppendTokenPart(tokenSource, transaction.GroupId ?? string.Empty);
        AppendTokenPart(tokenSource, transaction.BaselineRevision?.ToString() ?? string.Empty);
        AppendTokenPart(tokenSource, transaction.BoundPayloadId?.Value ?? string.Empty);
        AppendTokenPart(tokenSource, publishesRuntime ? "publish" : "draft");
        foreach (CSharpSourceDocument source in candidate.Request.Sources.OrderBy(
            static source => source.LogicalPath,
            StringComparer.Ordinal))
        {
            AppendTokenPart(tokenSource, source.LogicalPath);
            AppendTokenPart(tokenSource, source.Source);
            AppendTokenPart(
                tokenSource,
                source.IdentitySidecar is null
                    ? string.Empty
                    : IdentitySidecarJson.Serialize(source.IdentitySidecar, writeIndented: false));
        }
        AppendTokenPart(
            tokenSource,
            ScriptAssetJson.Serialize(candidate.Analysis.ScriptAssets!, writeIndented: false));
        AppendTokenPart(tokenSource, GraphJson.Serialize(candidate.Graph, writeIndented: false));
        if (graphLayout is not null)
        {
            AppendTokenPart(tokenSource, graphLayout.Path);
            AppendTokenPart(tokenSource, graphLayout.BaselineDigest);
            AppendTokenPart(tokenSource, graphLayout.CandidateText);
        }
        return Convert.ToHexString(
                SHA256.HashData(Encoding.UTF8.GetBytes(tokenSource.ToString())))
            .ToLowerInvariant();
    }

    private static void AppendTokenPart(StringBuilder builder, string value)
    {
        builder.Append(value.Length).Append(':').Append(value).Append(';');
    }

    private PreparedGraphLayout? PrepareGraphLayout(
        CSharpAuthoringSnapshot baseline,
        CSharpAuthoringSnapshot candidate)
    {
        if (artifactOutputs.GraphLayoutPath is null)
        {
            return null;
        }

        string path = artifactOutputs.GraphLayoutPath;
        string baselineText = File.Exists(path) ? File.ReadAllText(path) : string.Empty;
        try
        {
            GraphLayoutDocument baselineLayout = baselineText.Length == 0
                ? GraphLayoutDocument.CreateEmpty()
                : GraphLayoutJson.Deserialize(baselineText);
            CSharpGraphRoundTripInspection inspection = roundTripInspector.Inspect(
                baseline,
                candidate,
                baselineLayout);
            string baselineCanonical = GraphLayoutJson.Serialize(
                baselineLayout,
                writeIndented: false);
            string candidateCanonical = GraphLayoutJson.Serialize(
                inspection.CandidateLayout!,
                writeIndented: false);
            string candidateText = string.Equals(
                    baselineCanonical,
                    candidateCanonical,
                    StringComparison.Ordinal)
                ? baselineText
                : GraphLayoutJson.Serialize(
                    inspection.CandidateLayout!,
                    writeIndented: true) + "\n";
            return new PreparedGraphLayout(
                path,
                ComputeTextDigest(baselineText),
                baselineText,
                candidateText,
                inspection.Report);
        }
        catch (Exception exception) when (
            exception is JsonException or InvalidDataException or ArgumentException)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1016",
                $"The graph layout cannot join the authoring transaction: {exception.Message}",
                innerException: exception);
        }
    }

    private static string ComputeTextDigest(string text) =>
        "sha256:" + Convert.ToHexString(
                SHA256.HashData(Encoding.UTF8.GetBytes(text)))
            .ToLowerInvariant();

    private static string ComputeByteDigest(byte[] bytes) =>
        "sha256:" + Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();

    private static void ValidateGraphLayoutBaseline(PreparedGraphLayout? graphLayout)
    {
        if (graphLayout is null)
        {
            return;
        }
        string currentText = File.Exists(graphLayout.Path)
            ? File.ReadAllText(graphLayout.Path)
            : string.Empty;
        if (!string.Equals(
                ComputeTextDigest(currentText),
                graphLayout.BaselineDigest,
                StringComparison.Ordinal))
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1015",
                "The graph layout changed after the diff preview; refresh and review the synchronized layout again.");
        }
    }

    private CSharpAuthoringMutation PrepareMutation(
        CSharpAuthoringWorkspace workspace,
        Func<CSharpAuthoringWorkspace, CSharpAuthoringMutation> prepare,
        AuthoringTransactionContext transaction,
        bool publishesRuntime,
        out PreparedGraphLayout? graphLayout)
    {
        if (transaction.PreviewToken is null)
        {
            CSharpAuthoringMutation mutation = prepare(workspace);
            graphLayout = publishesRuntime && mutation.Succeeded && mutation.Snapshot is not null
                ? PrepareGraphLayout(workspace.Current, mutation.Snapshot)
                : null;
            return mutation;
        }
        PreparedAuthoringPreview prepared = TakePreparedPreview(
            workspace.Current,
            transaction,
            publishesRuntime);
        graphLayout = prepared.GraphLayout;
        return new CSharpAuthoringMutation(
            workspace.Current.Revision,
            prepared.Candidate,
            prepared.Diagnostics);
    }

    private CSharpAuthoringSnapshot ResolvePreparedSnapshot(
        CSharpAuthoringSnapshot baseline,
        CSharpAuthoringSnapshot fallbackCandidate,
        AuthoringTransactionContext transaction,
        bool publishesRuntime,
        out PreparedGraphLayout? graphLayout)
    {
        if (transaction.PreviewToken is null)
        {
            graphLayout = publishesRuntime
                ? PrepareGraphLayout(baseline, fallbackCandidate)
                : null;
            return fallbackCandidate;
        }
        PreparedAuthoringPreview prepared = TakePreparedPreview(
            baseline,
            transaction,
            publishesRuntime);
        graphLayout = prepared.GraphLayout;
        return prepared.Candidate;
    }

    private PreparedAuthoringPreview TakePreparedPreview(
        CSharpAuthoringSnapshot baseline,
        AuthoringTransactionContext transaction,
        bool publishesRuntime)
    {
        PreparedAuthoringPreview prepared = RequirePreparedPreview(
            baseline,
            transaction,
            publishesRuntime);
        if (transaction.PreviewToken is null ||
            !preparedPreviews.Remove(transaction.PreviewToken))
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1012",
                "The candidate no longer matches the confirmed diff preview; no source, artifact, history, or runtime generation was changed.");
        }
        return prepared;
    }

    private PreparedAuthoringPreview RequirePreparedPreview(
        CSharpAuthoringSnapshot baseline,
        AuthoringTransactionContext transaction,
        bool publishesRuntime)
    {
        if (transaction.PreviewToken is null ||
            !preparedPreviews.TryGetValue(
                transaction.PreviewToken,
                out PreparedAuthoringPreview? prepared) ||
            nativeReservations.ContainsKey(transaction.PreviewToken) ||
            prepared.BaselineRevision != baseline.Revision ||
            prepared.ClientBaselineRevision != transaction.BaselineRevision ||
            !string.Equals(
                prepared.TransactionId,
                transaction.TransactionId,
                StringComparison.Ordinal) ||
            !string.Equals(
                prepared.Description,
                transaction.Description,
                StringComparison.Ordinal) ||
            !string.Equals(prepared.GroupId, transaction.GroupId, StringComparison.Ordinal) ||
            prepared.BoundPayloadId != transaction.BoundPayloadId ||
                prepared.PublishesRuntime != publishesRuntime)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1012",
                "The candidate no longer matches the confirmed diff preview; no source, artifact, history, or runtime generation was changed.");
        }
        ValidateGraphLayoutBaseline(prepared.GraphLayout);
        return prepared;
    }

    private async Task<AuthoringWorkspaceResponse> ApplyAsync(
        Func<CSharpAuthoringWorkspace, CSharpAuthoringMutation> prepare,
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            EnsureNoNativePublicationReservation();
            if (transaction.GroupId is not null)
            {
                ActiveAuthoringGroup group = RequireActiveGroup(
                    transaction,
                    requireGroupOperationId: false);
                EnsureFilesUnchanged();
                if (string.Equals(transaction.TransactionId, group.Id, StringComparison.Ordinal))
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.InvalidInput,
                        "UAW1008",
                        "A staged operation ID must differ from its grouped transaction ID.");
                }
                if (group.Draft.ContainsOperationId(transaction.TransactionId))
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.Conflict,
                        "UAW1006",
                        $"Staged authoring operation ID '{transaction.TransactionId}' was already accepted.");
                }

                if (transaction.PreviewToken is not null)
                {
                    PreparedAuthoringPreview guardedPreview = RequirePreparedPreview(
                        group.Draft.Current,
                        transaction,
                        publishesRuntime: false);
                    EnsureNativeIdentityUsesNativePublication(
                        group.Draft.Current,
                        guardedPreview.Candidate);
                }

                CSharpAuthoringMutation stagedMutation = PrepareMutation(
                    group.Draft,
                    prepare,
                    transaction,
                    publishesRuntime: false,
                    out _);
                if (!stagedMutation.Succeeded || stagedMutation.Snapshot is null)
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.Conflict,
                        "UAW1003",
                        "The staged semantic patch was rejected; the grouped draft was not changed.",
                        stagedMutation.Diagnostics);
                }
                EnsureNativeIdentityUsesNativePublication(
                    group.Draft.Current,
                    stagedMutation.Snapshot);
                group.Draft.Commit(
                    stagedMutation,
                    transaction.TransactionId,
                    transaction.Description);
                activeGroup = group with
                {
                    StagedOperationCount = checked(group.StagedOperationCount + 1),
                };
                preparedPreviews.Clear();
                Workspace = CreateWorkspace(activeGroup.Draft.Current, reload.Generation);
                return Workspace;
            }

            ValidateTransaction(transaction);
            EnsureFilesUnchanged();
            if (transaction.PreviewToken is not null)
            {
                PreparedAuthoringPreview guardedPreview = RequirePreparedPreview(
                    authoring.Current,
                    transaction,
                    publishesRuntime: true);
                EnsureNativeIdentityUsesNativePublication(
                    authoring.Current,
                    guardedPreview.Candidate);
            }
            CSharpAuthoringMutation mutation = PrepareMutation(
                authoring,
                prepare,
                transaction,
                publishesRuntime: true,
                out PreparedGraphLayout? graphLayout);
            if (!mutation.Succeeded || mutation.Snapshot is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1003",
                    "The semantic patch was rejected; no source or runtime generation was changed.",
                    mutation.Diagnostics);
            }
            CSharpAuthoringHistoryDocument persistedHistory = authoring.PreviewCommit(
                mutation,
                transaction.TransactionId,
                transaction.Description);
            return CommitPreparedSnapshot(
                mutation.Snapshot,
                () => authoring.Commit(
                    mutation,
                    transaction.TransactionId,
                    transaction.Description),
                persistedHistory,
                transaction.TransactionId,
                graphLayout);
        }
        finally
        {
            gate.Release();
        }
    }

    private void EnsureAuthoringAvailable()
    {
        if (execution is not null)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1001",
                "Finish the active debug execution before changing the authoring workspace.");
        }
    }

    private void ValidateTransaction(
        AuthoringTransactionContext transaction,
        bool allowNativeReservation = false)
    {
        if (!allowNativeReservation && nativeReservations.Count > 0)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1022",
                "A native publication is reserved; cancel or finish it before starting another authoring operation.");
        }
        if (activeGroup is not null)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1009",
                $"Authoring group '{activeGroup.Id}' is active; use its group ID or commit/cancel it first.");
        }
        if (transaction.BaselineRevision is long baselineRevision &&
            baselineRevision != authoring.Current.Revision)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1005",
                $"Authoring transaction revision '{baselineRevision}' is stale; " +
                $"the current revision is '{authoring.Current.Revision}'.");
        }

        if (authoring.ContainsOperationId(transaction.TransactionId))
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1006",
                $"Authoring transaction ID '{transaction.TransactionId}' was already committed.");
        }
    }

    private ActiveAuthoringGroup RequireActiveGroup(
        AuthoringTransactionContext transaction,
        bool requireGroupOperationId = true)
    {
        ActiveAuthoringGroup group = activeGroup ??
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1010",
                "There is no active grouped authoring transaction.");
        if (!string.Equals(transaction.GroupId, group.Id, StringComparison.Ordinal))
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1009",
                $"Request group '{transaction.GroupId ?? "<none>"}' does not match active group '{group.Id}'.");
        }
        if (requireGroupOperationId &&
            !string.Equals(transaction.TransactionId, group.Id, StringComparison.Ordinal))
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.InvalidInput,
                "UAW1008",
                "Commit and cancel requests must use the grouped transaction ID as their operation ID.");
        }
        if (transaction.BaselineRevision is long baselineRevision &&
            baselineRevision != group.Draft.Current.Revision)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1005",
                $"Grouped draft revision '{baselineRevision}' is stale; " +
                $"the current draft revision is '{group.Draft.Current.Revision}'.");
        }
        return group;
    }

    private AuthoringWorkspaceResponse CommitPreparedSnapshot(
        CSharpAuthoringSnapshot snapshot,
        Action commit,
        CSharpAuthoringHistoryDocument persistedHistory,
        string transactionId,
        PreparedGraphLayout? graphLayout)
    {
        CSharpAuthoringSnapshot previous = authoring.Current;
        EnsureNativeIdentityUsesNativePublication(previous, snapshot);
        long fromGeneration = reload.Generation.Number;
        var phases = new List<ReloadTransactionPhaseResponse>();
        long phaseStart = Stopwatch.GetTimestamp();
        CoreClrDebugReloadResult nextReload;
        try
        {
            nextReload = transport.Reload(snapshot.Request);
            phases.Add(CompleteReloadPhase(
                "compile",
                phaseStart,
                "succeeded",
                "Compiled and loaded the candidate Workbench CoreCLR generation."));
        }
        catch (Exception exception)
        {
            phases.Add(CompleteReloadPhase(
                "compile",
                phaseStart,
                "failed",
                exception.Message));
            phases.Add(new ReloadTransactionPhaseResponse(
                "rollback",
                "unchanged",
                0,
                "No source, artifact, history, or active generation was changed."));
            var failedTransaction = new ReloadTransactionResponse(
                "unifiedscript.reload-transaction/v0.1",
                transactionId,
                "authoring",
                "rolledBack",
                fromGeneration,
                fromGeneration + 1,
                fromGeneration,
                phases,
                exception.Message);
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1004",
                "The candidate runtime generation was rejected; the previous source, artifacts, history, and runtime generation remain active.",
                reloadTransaction: failedTransaction,
                innerException: exception);
        }
        phaseStart = Stopwatch.GetTimestamp();
        try
        {
            ValidateGraphLayoutBaseline(graphLayout);
            Persist(snapshot, persistedHistory, graphLayout);
            phases.Add(CompleteReloadPhase(
                "artifactPublication",
                phaseStart,
                "succeeded",
                "Atomically published source, identities, graph layout, authoring artifacts, PE/PDB, and history."));
        }
        catch (Exception exception)
        {
            phases.Add(CompleteReloadPhase(
                "artifactPublication",
                phaseStart,
                "failed",
                exception.Message));
            phaseStart = Stopwatch.GetTimestamp();
            try
            {
                reload = transport.Reload(previous.Request);
                Health = CreateHealth(reload.Generation);
                Workspace = CreateWorkspace(previous, reload.Generation);
                phases.Add(CompleteReloadPhase(
                    "rollback",
                    phaseStart,
                    "restored",
                    "Restored the previous runtime program as a new Workbench generation."));
            }
            catch (Exception restoreException)
            {
                phases.Add(CompleteReloadPhase(
                    "rollback",
                    phaseStart,
                    "failed",
                    restoreException.Message));
                var failedTransaction = new ReloadTransactionResponse(
                    "unifiedscript.reload-transaction/v0.1",
                    transactionId,
                    "authoring",
                    "failed",
                    fromGeneration,
                    nextReload.Generation.Number,
                    reload.Generation.Number,
                    phases,
                    restoreException.Message);
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.ExecutionFailed,
                    "UAW1014",
                    "The authoring commit failed and the previous runtime program could not be fully restored.",
                    rollbackState: "failed",
                    reloadTransaction: failedTransaction,
                    innerException: new AggregateException(exception, restoreException));
            }

            var restoredTransaction = new ReloadTransactionResponse(
                "unifiedscript.reload-transaction/v0.1",
                transactionId,
                "authoring",
                "rolledBack",
                fromGeneration,
                nextReload.Generation.Number,
                reload.Generation.Number,
                phases,
                exception.Message);
            if (exception is AuthoringProtocolException authoringException)
            {
                throw authoringException.WithRollback("restored", restoredTransaction);
            }
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1013",
                "The authoring commit failed; the previous source, artifacts, history, and runtime program were restored as a new generation.",
                rollbackState: "restored",
                reloadTransaction: restoredTransaction,
                innerException: exception);
        }

        phaseStart = Stopwatch.GetTimestamp();
        commit();
        preparedPreviews.Clear();
        if (artifactOutputs.HistoryPath is not null)
        {
            historyPersistenceState = "persisted";
            historyPersistenceMessage = null;
        }
        reload = nextReload;
        bindings = reload.Breakpoints.Bindings;
        Health = CreateHealth(reload.Generation);
        phases.Add(CompleteReloadPhase(
            "workbenchGenerationSwap",
            phaseStart,
            "succeeded",
            "Committed authoring history and exposed the candidate Workbench generation."));
        var transaction = new ReloadTransactionResponse(
            "unifiedscript.reload-transaction/v0.1",
            transactionId,
            "authoring",
            "published",
            fromGeneration,
            reload.Generation.Number,
            reload.Generation.Number,
            phases,
            null);
        Workspace = CreateWorkspace(authoring.Current, reload.Generation, transaction);
        return Workspace;
    }

    private void EnsureFilesUnchanged()
    {
        foreach ((string logicalPath, string physicalPath) in sourceFiles)
        {
            string diskSource = File.ReadAllText(physicalPath);
            if (!string.Equals(diskSource, persistedSources[logicalPath], StringComparison.Ordinal))
            {
                string message =
                    $"Source '{logicalPath}' changed outside the workbench; reload before saving.";
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1002",
                    message,
                    [new UnifiedDiagnostic(
                        "UAW1002",
                        UnifiedDiagnosticSeverity.Error,
                        message,
                        SourceSpan.Unknown(logicalPath))]);
            }
        }
        foreach ((string logicalPath, string path) in identityFiles)
        {
            string? diskIdentity = File.Exists(path) ? File.ReadAllText(path) : null;
            if (!persistedIdentities.TryGetValue(logicalPath, out string? persisted) ||
                !string.Equals(diskIdentity, persisted, StringComparison.Ordinal))
            {
                const string message =
                    "The identity sidecar changed outside the workbench; reload before saving.";
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1002",
                    message,
                    [new UnifiedDiagnostic(
                        "UAW1002",
                        UnifiedDiagnosticSeverity.Error,
                        message,
                        SourceSpan.Unknown(logicalPath))]);
            }
        }
        foreach ((string path, FileBaseline baseline) in persistedArtifactBaselines)
        {
            bool exists = File.Exists(path);
            byte[] current = exists ? File.ReadAllBytes(path) : [];
            if (exists != baseline.Exists ||
                !string.Equals(ComputeByteDigest(current), baseline.Digest, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1002",
                    $"Authoring artifact '{path}' changed outside the workbench; reload before saving.");
            }
        }
    }

    private IEnumerable<string> KnownArtifactPaths() =>
        new[]
        {
            artifactOutputs.DeclarationPath,
            artifactOutputs.SurfacePath,
            artifactOutputs.ManagedAssemblyPath,
            artifactOutputs.PortablePdbPath,
            artifactOutputs.HistoryPath,
            artifactOutputs.GraphLayoutPath,
            artifactOutputs.CompiledChunkPath,
            identityPath,
        }.OfType<string>().Concat(identityFiles.Values)
            .Distinct(StringComparer.OrdinalIgnoreCase);

    private void CaptureArtifactBaselines()
    {
        persistedArtifactBaselines.Clear();
        foreach (string path in KnownArtifactPaths())
        {
            if (IsGraphLayoutPath(path))
            {
                continue;
            }
            bool exists = File.Exists(path);
            // A missing optional artifact has no external bytes to protect yet.
            // It is captured once a prepared transaction publishes it; graph
            // layouts still carry their exact preview baseline through
            // PreparedGraphLayout, so a file created before preview is valid
            // while a file changed after preview is rejected.
            if (exists)
            {
                persistedArtifactBaselines[path] = new FileBaseline(
                    true,
                    ComputeByteDigest(File.ReadAllBytes(path)));
            }
        }
    }

    private void CaptureArtifactBaselines(IReadOnlyList<AuthoringOutput> outputs)
    {
        foreach (AuthoringOutput output in outputs)
        {
            string path = Path.GetFullPath(output.Path);
            if (IsGraphLayoutPath(path))
            {
                continue;
            }
            persistedArtifactBaselines[path] = new FileBaseline(
                true,
                ComputeByteDigest(output.Content));
        }
    }

    private bool IsGraphLayoutPath(string path) =>
        artifactOutputs.GraphLayoutPath is not null &&
        string.Equals(
            Path.GetFullPath(path),
            artifactOutputs.GraphLayoutPath,
            StringComparison.OrdinalIgnoreCase);

    private void ValidateEditableSources(CSharpAuthoringSnapshot snapshot)
    {
        foreach (CSharpSourceDocument source in snapshot.Request.Sources)
        {
            if (readOnlySources.Contains(source.LogicalPath) && source.Source != persistedSources[source.LogicalPath])
                throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1017",
                    $"'{source.LogicalPath}' is a project compilation input; open that source in its own authoring session before editing it.");
        }
    }

    private PreparedAuthoringOutputs BuildPreparedOutputs(
        CSharpAuthoringSnapshot snapshot,
        CSharpAuthoringHistoryDocument history,
        PreparedGraphLayout? graphLayout,
        ImportedProjectInput? imported = null)
    {
        if (imported is null) ValidateEditableSources(snapshot);
        IReadOnlyDictionary<string, string> files = imported?.Input.SourceFiles ?? sourceFiles;
        IReadOnlyDictionary<string, string> baseline = imported?.DiskSources ?? persistedSources;
        IReadOnlyDictionary<string, string> outputIdentityFiles =
            imported?.Input.IdentityFiles ?? identityFiles;
        var artifactPaths = new[] { artifactOutputs.DeclarationPath, artifactOutputs.SurfacePath,
            artifactOutputs.ManagedAssemblyPath, artifactOutputs.PortablePdbPath,
            artifactOutputs.HistoryPath, artifactOutputs.GraphLayoutPath, artifactOutputs.CompiledChunkPath }
            .OfType<string>()
            .Concat(outputIdentityFiles.Values);
        foreach (string path in artifactPaths)
            if (files.Values.Any(source => string.Equals(source, path, StringComparison.OrdinalIgnoreCase)))
                throw new ArgumentException($"Authoring artifact '{path}' cannot overwrite a compilation source.");
        var outputs = snapshot.Request.Sources
            .Where(source => source.Source != baseline[source.LogicalPath])
            .Select(source => new AuthoringOutput(
                files[source.LogicalPath],
                Encoding.UTF8.GetBytes(source.Source)))
            .ToList();
        string? nextIdentity = null;
        string primaryLogical = imported?.PrimaryLogical ?? sourceLogicalPath;
        IReadOnlySet<string> editableReadOnly = imported?.Input.ReadOnlySources ?? readOnlySources;
        foreach (IdentitySidecarDocument sidecar in snapshot.Analysis.IdentitySidecars)
        {
            if (!outputIdentityFiles.TryGetValue(sidecar.SourcePath, out string? sidecarPath) ||
                (editableReadOnly.Contains(sidecar.SourcePath) &&
                 !string.Equals(sidecar.SourcePath, primaryLogical, StringComparison.Ordinal)))
                continue;
            string sidecarText = IdentitySidecarJson.Serialize(sidecar) + "\n";
            if (string.Equals(sidecar.SourcePath, primaryLogical, StringComparison.Ordinal))
                nextIdentity = sidecarText;
            outputs.Add(new AuthoringOutput(sidecarPath, Encoding.UTF8.GetBytes(sidecarText)));
        }

        ScriptAssetDocument scriptAssets = snapshot.Analysis.ScriptAssets!;
        AuthoringSurfaceDocument surface = new AuthoringSurfaceProjector().Project(
            scriptAssets,
            snapshot.Graph,
            snapshot.Analysis.DeclarationOwners);
        if (artifactOutputs.DeclarationPath is not null)
        {
            outputs.Add(new AuthoringOutput(
                artifactOutputs.DeclarationPath,
                Encoding.UTF8.GetBytes(ScriptAssetJson.Serialize(scriptAssets) + "\n")));
        }
        if (artifactOutputs.SurfacePath is not null)
        {
            outputs.Add(new AuthoringOutput(
                artifactOutputs.SurfacePath,
                Encoding.UTF8.GetBytes(AuthoringSurfaceJson.Serialize(surface) + "\n")));
        }
        if (graphLayout is not null)
        {
            outputs.Add(new AuthoringOutput(
                graphLayout.Path,
                Encoding.UTF8.GetBytes(graphLayout.CandidateText)));
        }

        if (artifactOutputs.ManagedAssemblyPath is not null ||
            artifactOutputs.PortablePdbPath is not null || artifactOutputs.CompiledChunkPath is not null)
        {
            CSharpProgramEmitResult emitted = emitter.Emit(snapshot.Request);
            if (!emitted.Succeeded || emitted.Image is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1004",
                    "The candidate managed assembly could not be emitted; no authoring artifact was changed.",
                    emitted.Diagnostics);
            }
            if (artifactOutputs.ManagedAssemblyPath is not null)
                outputs.Add(new AuthoringOutput(artifactOutputs.ManagedAssemblyPath, emitted.Image.PortableExecutable));
            if (artifactOutputs.PortablePdbPath is not null)
                outputs.Add(new AuthoringOutput(artifactOutputs.PortablePdbPath, emitted.Image.PortablePdb));
            if (artifactOutputs.CompiledChunkPath is not null)
            {
                CSharpProgramChunkEmitResult chunk = new CSharpProgramChunkCompiler().Compile(
                    emitted.Image,
                    new CSharpProgramChunkOptions(RuntimeReferencePaths: snapshot.Request.RuntimeReferencePaths));
                outputs.Add(new AuthoringOutput(artifactOutputs.CompiledChunkPath, chunk.Content));
            }
        }
        if (artifactOutputs.HistoryPath is not null)
        {
            outputs.Add(new AuthoringOutput(
                artifactOutputs.HistoryPath,
                Encoding.UTF8.GetBytes(CSharpAuthoringHistoryJson.Serialize(history) + "\n")));
        }
        if (imported is not null)
        {
            if (InputIdentity(imported.Input) != InputIdentity(LoadRefreshInput()))
                throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1002",
                    "Project inputs changed while refreshing; retry after saving. No external source edit was overwritten.");
            if (imported.ArchivedHistory is not null) outputs.Add(imported.ArchivedHistory);
        }
        return new PreparedAuthoringOutputs(outputs, nextIdentity);
    }

    private void Persist(
        CSharpAuthoringSnapshot snapshot,
        CSharpAuthoringHistoryDocument history,
        PreparedGraphLayout? graphLayout,
        ImportedProjectInput? imported = null)
    {
        PreparedAuthoringOutputs prepared = BuildPreparedOutputs(snapshot, history, graphLayout, imported);
        WriteTransactionally(prepared.Outputs);
        if (imported is not null)
        {
            sourceFiles = imported.Input.SourceFiles;
            readOnlySources = imported.Input.ReadOnlySources;
            identityFiles = imported.Input.IdentityFiles;
            sourceLogicalPath = imported.PrimaryLogical;
            persistedSources.Clear();
        }
        foreach (CSharpSourceDocument source in snapshot.Request.Sources)
            persistedSources[source.LogicalPath] = source.Source;
        persistedIdentity = prepared.NextIdentity;
        CapturePersistedIdentityFiles();
        if (imported is null)
            CaptureArtifactBaselines(prepared.Outputs);
        else
            // A project refresh may replace or remove physical sidecars.
            // Rebuild the full baseline after adopting its identity map so
            // a retired sidecar is not treated as an external mutation on
            // the next transaction.
            CaptureArtifactBaselines();
    }

    private AuthoringWorkspaceResponse CreateWorkspace(
        CSharpAuthoringSnapshot snapshot,
        CoreClrProgramGeneration generation,
        ReloadTransactionResponse? reloadTransaction = null)
    {
        ScriptAssetDocument scriptAssets = snapshot.Analysis.ScriptAssets!;
        AuthoringSurfaceDocument surface = new AuthoringSurfaceProjector().Project(
            scriptAssets,
            snapshot.Graph,
            snapshot.Analysis.DeclarationOwners);
        return new AuthoringWorkspaceResponse(
            "unifiedscript.authoring-workspace/v0.5",
            snapshot.Revision,
            sourceLogicalPath,
            snapshot.Request.Sources.Single(source =>
                string.Equals(source.LogicalPath, sourceLogicalPath, StringComparison.Ordinal)).Source,
            scriptAssets,
            snapshot.Graph,
            surface,
            snapshot.Analysis.Profile,
            CreateHistoryResponse(),
            generation,
            activeGroup is null
                ? null
                : new AuthoringGroupResponse(
                    activeGroup.Id,
                    activeGroup.Description,
                    activeGroup.BaselineRevision,
                    activeGroup.StagedOperationCount),
            reloadTransaction);
    }

    private AuthoringHistoryResponse CreateHistoryResponse()
    {
        CSharpAuthoringHistoryState history = authoring.History;
        return new AuthoringHistoryResponse(
            history.CanUndo,
            history.CanRedo,
            history.UndoDepth,
            history.RedoDepth,
            history.UndoTransactionId,
            history.UndoDescription,
            history.RedoTransactionId,
            history.RedoDescription,
            authoring.LastOperationId,
            historyPersistenceState,
            historyPersistenceMessage);
    }

    private static void WriteTransactionally(IReadOnlyList<AuthoringOutput> outputs)
    {
        string[] fullPaths = outputs.Select(output => Path.GetFullPath(output.Path)).ToArray();
        if (fullPaths.Distinct(StringComparer.OrdinalIgnoreCase).Count() != fullPaths.Length)
        {
            throw new ArgumentException("Authoring output paths must be distinct.", nameof(outputs));
        }

        var pending = new List<PendingAuthoringOutput>(outputs.Count);
        var moved = new List<PendingAuthoringOutput>(outputs.Count);
        bool committed = false;
        try
        {
            for (int index = 0; index < outputs.Count; index++)
            {
                string fullPath = fullPaths[index];
                string directory = Path.GetDirectoryName(fullPath) ?? Environment.CurrentDirectory;
                Directory.CreateDirectory(directory);
                string nonce = Guid.NewGuid().ToString("N");
                string temporary = Path.Combine(
                    directory,
                    $".{Path.GetFileName(fullPath)}.{nonce}.tmp");
                string backup = Path.Combine(
                    directory,
                    $".{Path.GetFileName(fullPath)}.{nonce}.bak");
                File.WriteAllBytes(temporary, outputs[index].Content);
                pending.Add(new PendingAuthoringOutput(fullPath, temporary, backup));
            }

            foreach (PendingAuthoringOutput output in pending)
            {
                if (File.Exists(output.Path))
                {
                    File.Move(output.Path, output.BackupPath);
                }

                File.Move(output.TemporaryPath, output.Path);
                moved.Add(output);
            }

            committed = true;
        }
        catch
        {
            foreach (PendingAuthoringOutput output in moved.AsEnumerable().Reverse())
            {
                TryDelete(output.Path);
            }

            foreach (PendingAuthoringOutput output in pending.AsEnumerable().Reverse())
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
            foreach (PendingAuthoringOutput output in pending)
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
        catch (Exception exception) when (
            exception is IOException or UnauthorizedAccessException)
        {
        }
    }

}
