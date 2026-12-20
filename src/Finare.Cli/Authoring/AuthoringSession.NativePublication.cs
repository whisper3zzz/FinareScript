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
    public async Task<NativePublicationPrepareResponse> PrepareNativePublicationAsync(
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            if (transaction.PreviewToken is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1020",
                    "Native publication requires the exact accepted authoring preview token.");
            }

            if (nativePublicationResults.TryGetValue(transaction.PreviewToken, out NativePublicationFinishResponse? adopted))
            {
                if (!string.Equals(adopted.TransactionId, transaction.TransactionId, StringComparison.Ordinal))
                    throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1021", "The preview token belongs to another native publication transaction.");
                return adopted.Prepare;
            }
            if (nativeReservations.TryGetValue(transaction.PreviewToken, out NativePublicationReservation? existing))
            {
                if (!string.Equals(existing.Prepare.TransactionId, transaction.TransactionId, StringComparison.Ordinal))
                    throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1021", "The preview token belongs to another native publication transaction.");
                return existing.Prepare;
            }
            ValidateTransaction(transaction);

            EnsureFilesUnchanged();
            PreparedAuthoringPreview prepared = RequirePreparedPreview(
                authoring.Current,
                transaction,
                publishesRuntime: true);
            EnsureNativePublicationIdentityStable(
                authoring.Current.Analysis.ScriptAssets!,
                prepared.Candidate.Analysis.ScriptAssets!);
            CSharpAuthoringMutation? preparedMutation = prepared.HistoryMutation is null
                ? new CSharpAuthoringMutation(
                    authoring.Current.Revision,
                    prepared.Candidate,
                    prepared.Diagnostics)
                : null;
            CSharpAuthoringHistoryDocument history = prepared.HistoryMutation is not null
                ? authoring.PreviewCommit(prepared.HistoryMutation, transaction.TransactionId)
                : authoring.PreviewCommit(
                    preparedMutation!,
                    transaction.TransactionId,
                    transaction.Description);
            PreparedAuthoringOutputs outputs = BuildPreparedOutputs(
                prepared.Candidate,
                history,
                prepared.GraphLayout);
            CoreClrDebugPreparedReload? candidateReload = null;
            try
            {
                candidateReload = transport.PrepareReload(prepared.Candidate.Request);
                NativePublicationPrepareResponse response = CreateNativePublicationPrepare(
                    authoring.Current,
                    prepared,
                    outputs,
                    transaction.TransactionId,
                    transaction.PreviewToken);
                EnsureNativePublicationBaselinesUnchanged(response.Outputs);
                nativeReservations.Add(
                    transaction.PreviewToken,
                    new NativePublicationReservation(
                        response,
                        prepared.Candidate,
                        history,
                        prepared.GraphLayout,
                        prepared.HistoryMutation,
                        candidateReload));
                candidateReload = null;
                return response;
            }
            catch
            {
                candidateReload?.Dispose();
                throw;
            }
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<NativePublicationFinishResponse> FinishNativePublicationAsync(
        AuthoringTransactionContext transaction,
        NativePublicationFinishRequest finish,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        ArgumentNullException.ThrowIfNull(finish);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            if (transaction.PreviewToken is null ||
                !string.Equals(transaction.PreviewToken, finish.PreviewToken, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.InvalidInput,
                    "UAW1008",
                    "Native publication finish must identify the preview token from its request header.");
            }
            if (nativePublicationResults.TryGetValue(transaction.PreviewToken, out NativePublicationFinishResponse? adopted))
            {
                if (!string.Equals(adopted.TransactionId, transaction.TransactionId, StringComparison.Ordinal))
                    throw new AuthoringProtocolException(AuthoringFailureKind.Conflict, "UAW1021", "The preview token belongs to another native publication transaction.");
                return adopted;
            }
            if (!nativeReservations.TryGetValue(transaction.PreviewToken, out NativePublicationReservation? reservation))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1021",
                    "The native publication reservation is missing or has already been cancelled.");
            }
            if (!string.Equals(reservation.Prepare.TransactionId, transaction.TransactionId, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1021",
                    "The preview token belongs to another native publication transaction.");
            }
            ValidateTransaction(transaction, allowNativeReservation: true);
            if (!finish.Succeeded)
            {
                EnsureNativePublicationCancellationBaseline(reservation.Prepare.Outputs);
                nativeReservations.Remove(transaction.PreviewToken);
                preparedPreviews.Remove(transaction.PreviewToken);
                reservation.CandidateReload.Dispose();
                NativePublicationFinishResponse cancelled = new(
                    "unifiedscript.native-publication-finish/v0.1",
                    "cancelled",
                    transaction.TransactionId,
                    reservation.Prepare,
                    null,
                    finish.Error);
                nativePublicationResults[transaction.PreviewToken] = cancelled;
                return cancelled;
            }

            EnsureNativePublicationCandidateOutputs(reservation.Prepare.Outputs);
            AuthoringWorkspaceResponse workspace = AdoptNativePublication(
                reservation,
                transaction);
            NativePublicationFinishResponse result = new(
                "unifiedscript.native-publication-finish/v0.1",
                "adopted",
                transaction.TransactionId,
                reservation.Prepare,
                workspace,
                null);
            nativeReservations.Remove(transaction.PreviewToken);
            nativePublicationResults[transaction.PreviewToken] = result;
            return result;
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<NativePublicationFinishResponse> CancelNativePublicationAsync(
        AuthoringTransactionContext transaction,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(transaction);
        await gate.WaitAsync(cancellationToken);
        try
        {
            EnsureAuthoringAvailable();
            if (transaction.PreviewToken is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.InvalidInput,
                    "UAW1008",
                    "Native publication cancel must identify the preview token from its request header.");
            }
            if (nativePublicationResults.TryGetValue(transaction.PreviewToken, out NativePublicationFinishResponse? completed))
            {
                if (!string.Equals(completed.TransactionId, transaction.TransactionId, StringComparison.Ordinal))
                {
                    throw new AuthoringProtocolException(
                        AuthoringFailureKind.Conflict,
                        "UAW1021",
                        "The preview token belongs to another native publication transaction.");
                }
                return completed;
            }
            if (!nativeReservations.TryGetValue(transaction.PreviewToken, out NativePublicationReservation? reservation))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1021",
                    "The native publication reservation is missing or has already been cancelled.");
            }
            if (!string.Equals(reservation.Prepare.TransactionId, transaction.TransactionId, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1021",
                    "The preview token belongs to another native publication transaction.");
            }
            ValidateTransaction(transaction, allowNativeReservation: true);
            EnsureNativePublicationCancellationBaseline(reservation.Prepare.Outputs);
            nativeReservations.Remove(transaction.PreviewToken);
            preparedPreviews.Remove(transaction.PreviewToken);
            reservation.CandidateReload.Dispose();
            NativePublicationFinishResponse cancelled = new(
                "unifiedscript.native-publication-finish/v0.1",
                "cancelled",
                transaction.TransactionId,
                reservation.Prepare,
                null,
                "Cancelled by the native participant before authoring adoption.");
            nativePublicationResults[transaction.PreviewToken] = cancelled;
            return cancelled;
        }
        finally
        {
            gate.Release();
        }
    }

    private static IReadOnlyList<NativePublicationBindingChange> BuildNativeBindingChanges(
        ScriptAssetDocument beforeAssets,
        ScriptAssetDocument afterAssets)
    {
        Dictionary<string, ScriptAssetDeclaration> beforeByPath = beforeAssets.Assets.ToDictionary(
            static asset => asset.AssetPath,
            StringComparer.Ordinal);
        Dictionary<string, ScriptAssetDeclaration> afterByPath = afterAssets.Assets.ToDictionary(
            static asset => asset.AssetPath,
            StringComparer.Ordinal);
        var bindings = new List<NativePublicationBindingChange>();
        foreach (string path in beforeByPath.Keys.Concat(afterByPath.Keys).Distinct(StringComparer.Ordinal).Order(StringComparer.Ordinal))
        {
            beforeByPath.TryGetValue(path, out ScriptAssetDeclaration? before);
            afterByPath.TryGetValue(path, out ScriptAssetDeclaration? after);
            // A native ClassBinding is keyed by more than its carrier paths.  A
            // declaration rename or a new semantic asset id changes the native
            // owner identity even when the selected carrier and parent stay the
            // same, so it must go through the same coordinated publication.
            bool hasNativeIdentity = before?.ClassBinding is not null || after?.ClassBinding is not null;
            if (!hasNativeIdentity ||
                (before?.ClassBinding == after?.ClassBinding &&
                    before?.Id == after?.Id &&
                    string.Equals(before?.QualifiedName, after?.QualifiedName, StringComparison.Ordinal)))
                continue;
            bindings.Add(new NativePublicationBindingChange(
                path,
                after?.Id.Value ?? before?.Id.Value ?? string.Empty,
                before?.ClassBinding,
                after?.ClassBinding));
        }
        return bindings;
    }

    private static void EnsureNativePublicationIdentityStable(
        ScriptAssetDocument beforeAssets,
        ScriptAssetDocument afterAssets)
    {
        foreach (NativePublicationBindingChange change in
            BuildNativeBindingChanges(beforeAssets, afterAssets))
        {
            ScriptAssetDeclaration? before = beforeAssets.Assets.SingleOrDefault(
                asset => string.Equals(asset.AssetPath, change.AssetPath, StringComparison.Ordinal));
            ScriptAssetDeclaration? after = afterAssets.Assets.SingleOrDefault(
                asset => string.Equals(asset.AssetPath, change.AssetPath, StringComparison.Ordinal));
            if (before is null || after is null || before.ClassBinding is null || after.ClassBinding is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1031",
                    $"Native Script Asset '{change.AssetPath}' was added or removed. Use the supported Rename/identity operation before native publication.");
            }
            if (before.Id != after.Id ||
                !string.Equals(before.QualifiedName, after.QualifiedName, StringComparison.Ordinal) ||
                !string.Equals(before.ClassBinding.Kind, after.ClassBinding.Kind, StringComparison.Ordinal) ||
                !string.Equals(before.ClassBinding.GeneratedClassPath, after.ClassBinding.GeneratedClassPath, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1031",
                    $"Native Script Asset identity '{change.AssetPath}' changed class ID, qualified name, carrier kind, or generated class path. Use the supported Rename/identity operation; native parent publication cannot change identity.");
            }
        }
    }

    private NativePublicationPrepareResponse CreateNativePublicationPrepare(
        CSharpAuthoringSnapshot baseline,
        PreparedAuthoringPreview prepared,
        PreparedAuthoringOutputs outputs,
        string transactionId,
        string? previewToken)
    {
        if (string.IsNullOrWhiteSpace(previewToken))
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1020",
                "Native publication requires the exact accepted authoring preview token.");
        }
        ScriptAssetDocument beforeAssets = baseline.Analysis.ScriptAssets!;
        ScriptAssetDocument afterAssets = prepared.Candidate.Analysis.ScriptAssets!;
        return new NativePublicationPrepareResponse(
            "unifiedscript.native-publication-prepare/v0.1",
            transactionId,
            previewToken,
            prepared.BaselineRevision,
            prepared.Candidate.Revision,
            prepared.PublishesRuntime,
            prepared.HistoryMutation?.TransactionId ?? transactionId,
            prepared.HistoryMutation is null
                ? "commit"
                : prepared.HistoryMutation.Direction == CSharpAuthoringHistoryDirection.Undo
                    ? "undo"
                    : "redo",
            prepared.Candidate.Analysis.ScriptAssets!,
            BuildNativeBindingChanges(beforeAssets, afterAssets),
            outputs.Outputs.Select(CreateNativePublicationOutput).ToArray());
    }

    private NativePublicationOutput CreateNativePublicationOutput(AuthoringOutput output)
    {
        bool exists = File.Exists(output.Path);
        byte[] baseline = exists ? File.ReadAllBytes(output.Path) : [];
        return new NativePublicationOutput(
            output.Path,
            exists,
            ComputeByteDigest(baseline),
            ComputeByteDigest(output.Content),
            output.Content);
    }

    private void EnsureNativePublicationBaselinesUnchanged(
        IReadOnlyList<NativePublicationOutput> outputs)
    {
        foreach (NativePublicationOutput output in outputs)
        {
            bool exists = File.Exists(output.Path);
            byte[] current = exists ? File.ReadAllBytes(output.Path) : [];
            if (exists != output.BaselineExists ||
                !string.Equals(ComputeByteDigest(current), output.BaselineDigest, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1002",
                    $"Authoring output '{output.Path}' changed after native publication prepare; refresh and prepare again.");
            }
        }
    }

    private void EnsureNoNativePublicationReservation()
    {
        if (nativeReservations.Count > 0)
        {
            throw new AuthoringProtocolException(
                AuthoringFailureKind.Conflict,
                "UAW1022",
                "A native publication is reserved; cancel or finish it before starting another authoring operation.");
        }
    }

    private AuthoringWorkspaceResponse AdoptNativePublication(
        NativePublicationReservation reservation,
        AuthoringTransactionContext transaction)
    {
        if (reservation.HistoryMutation is not null)
        {
            authoring.Commit(reservation.HistoryMutation, transaction.TransactionId);
        }
        else
        {
            authoring.Commit(
                new CSharpAuthoringMutation(
                    authoring.Current.Revision,
                    reservation.Candidate,
                    []),
                transaction.TransactionId,
                transaction.Description);
        }

        reservation.CandidateReload.Commit();
        reload = reservation.CandidateReload.Result;
        bindings = reload.Breakpoints.Bindings;
        preparedPreviews.Clear();
        if (artifactOutputs.HistoryPath is not null)
        {
            historyPersistenceState = "persisted";
            historyPersistenceMessage = null;
        }
        foreach (CSharpSourceDocument source in reservation.Candidate.Request.Sources)
            persistedSources[source.LogicalPath] = source.Source;
        IdentitySidecarDocument? sidecar = reservation.Candidate.Analysis.IdentitySidecars.SingleOrDefault(item =>
            string.Equals(item.SourcePath, sourceLogicalPath, StringComparison.Ordinal));
        persistedIdentity = sidecar is null ? persistedIdentity : IdentitySidecarJson.Serialize(sidecar) + "\n";
        foreach (NativePublicationOutput output in reservation.Prepare.Outputs)
        {
            persistedArtifactBaselines[Path.GetFullPath(output.Path)] = new FileBaseline(
                true,
                output.CandidateDigest);
        }
        CapturePersistedIdentityFiles();
        Health = CreateHealth(reload.Generation);
        var reloadTransaction = new ReloadTransactionResponse(
            "unifiedscript.reload-transaction/v0.1",
            transaction.TransactionId,
            "authoring",
            "published",
            reload.Generation.Number - 1,
            reload.Generation.Number,
            reload.Generation.Number,
            [new ReloadTransactionPhaseResponse(
                "nativePublicationAdopt",
                "succeeded",
                0,
                "Adopted the preloaded candidate after the native participant committed its journal.")],
            null);
        Workspace = CreateWorkspace(authoring.Current, reload.Generation, reloadTransaction);
        return Workspace;
    }

    private static void EnsureNativePublicationCandidateOutputs(
        IReadOnlyList<NativePublicationOutput> outputs)
    {
        foreach (NativePublicationOutput output in outputs)
        {
            if (!File.Exists(output.Path))
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1022",
                    $"Native publication did not write prepared output '{output.Path}'.");
            byte[] current = File.ReadAllBytes(output.Path);
            if (!string.Equals(ComputeByteDigest(current), output.CandidateDigest, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1022",
                    $"Native publication output '{output.Path}' does not match the prepared candidate bytes.");
            }
        }
    }

    private static void EnsureNativePublicationCancellationBaseline(
        IReadOnlyList<NativePublicationOutput> outputs)
    {
        foreach (NativePublicationOutput output in outputs)
        {
            bool exists = File.Exists(output.Path);
            byte[] current = exists ? File.ReadAllBytes(output.Path) : [];
            string digest = ComputeByteDigest(current);
            if (exists != output.BaselineExists ||
                !string.Equals(digest, output.BaselineDigest, StringComparison.Ordinal))
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1023",
                    $"Native publication output '{output.Path}' is no longer at its prepared baseline; finish or recover the native transaction before cancelling.");
            }
        }
    }

    private static void EnsureNativeIdentityUsesNativePublication(
        CSharpAuthoringSnapshot baseline,
        CSharpAuthoringSnapshot candidate)
    {
        ScriptAssetDocument? beforeAssets = baseline.Analysis.ScriptAssets;
        ScriptAssetDocument? afterAssets = candidate.Analysis.ScriptAssets;
        if (beforeAssets is null || afterAssets is null ||
            BuildNativeBindingChanges(beforeAssets, afterAssets).Count == 0)
        {
            return;
        }

        throw new AuthoringProtocolException(
            AuthoringFailureKind.Conflict,
            "UAW1030",
            "This authoring operation changes a native Script Asset binding or identity. " +
            "Prepare native publication for the exact preview before committing source, declaration, history, group, or refresh changes.");
    }

}
