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
    public async Task<DebugSessionResponse> StartAsync(
        DebugStartRequest request,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(request);
        await gate.WaitAsync(cancellationToken);
        try
        {
            if (activeGroup is not null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1009",
                    "Commit or cancel the active authoring group before starting debug execution.");
            }
            if (execution is not null)
            {
                throw new BreakpointProtocolException(
                    "UDB1004",
                    "The current debug execution is running or paused; finish it before starting again.");
            }
            if (request.ExpectedSourceCompilationId is { } expectedCompilation &&
                expectedCompilation != reload.Generation.SourceCompilationId)
            {
                throw new BreakpointProtocolException(
                    "UDB1002",
                    $"The loaded source compilation is '{reload.Generation.SourceCompilationId}', not '{expectedCompilation}'.");
            }
            if (request.ExpectedSemanticConfigurationId is { } expectedConfiguration &&
                expectedConfiguration != reload.Generation.SemanticConfigurationId)
            {
                throw new BreakpointProtocolException(
                    "UDB1002",
                    $"The loaded semantic configuration is '{reload.Generation.SemanticConfigurationId}', not '{expectedConfiguration}'.");
            }

            foreach (SemanticId breakpointId in breakpointIds)
            {
                _ = transport.RemoveBreakpoint(breakpointId);
            }

            breakpointIds.Clear();
            bindings = (request.BreakpointNodeIds ?? [])
                .Distinct()
                .Select(nodeId =>
                {
                    SemanticId breakpointId = SemanticId.FromKey(
                        $"visual-workbench-breakpoint/v0.1|{nodeId}");
                    breakpointIds.Add(breakpointId);
                    return transport.SetBreakpoint(
                            new SemanticBreakpoint(breakpointId, nodeId))
                        .Bindings
                        .Single(binding => binding.BreakpointId == breakpointId);
                })
                .ToArray();
            ExecutionArgument[] arguments = (request.Arguments ?? [])
                .Select(static argument => new ExecutionArgument(argument.GetRawText()))
                .ToArray();
            ScriptAssetReceiver? receiver = request.Receiver is null
                ? null
                : new ScriptAssetReceiver(
                    request.Receiver.AssetId,
                    (request.Receiver.StateOverrides ?? []).Select(static state =>
                        new ScriptStateOverride(state.StateId, state.Value.GetRawText())));
            execution = transport.Start(new ExecutionInvocation(
                request.MethodId,
                arguments,
                receiver));
            pause = null;
            return DebugSessionResponse.Running(
                reload.Generation,
                execution.ExecutionId,
                bindings);
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<DebugSessionResponse> WaitAsync(
        DebugExecutionRequest request,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(request);
        CoreClrDebugExecution currentExecution;
        IReadOnlyList<SemanticBreakpointBinding> currentBindings;
        await gate.WaitAsync(cancellationToken);
        try
        {
            currentExecution = RequireExecution(request.GenerationId, request.ExecutionId);
            if (waitInProgress)
            {
                throw new BreakpointProtocolException(
                    "UDB1011",
                    "A wait request is already active for the current debug execution.");
            }

            waitInProgress = true;
            currentBindings = bindings.ToArray();
        }
        finally
        {
            gate.Release();
        }

        DebugSessionResponse? response = null;
        try
        {
            response = await WaitForNextStateAsync(
                currentExecution,
                currentBindings,
                cancellationToken);
            return response;
        }
        finally
        {
            await gate.WaitAsync(CancellationToken.None);
            try
            {
                waitInProgress = false;
                if (response is not null && execution?.ExecutionId == currentExecution.ExecutionId)
                {
                    if (response.State == "paused")
                    {
                        pause = response.Pause;
                    }
                    else if (response.State == "completed")
                    {
                        execution = null;
                        pause = null;
                    }
                }
            }
            finally
            {
                gate.Release();
            }
        }
    }

    public async Task<DebugSessionResponse> PauseAsync(
        DebugExecutionRequest request,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(request);
        await gate.WaitAsync(cancellationToken);
        try
        {
            CoreClrDebugExecution currentExecution = RequireExecution(
                request.GenerationId,
                request.ExecutionId);
            if (pause is not null)
            {
                throw new BreakpointProtocolException(
                    "UDB1006",
                    "The debug execution is already paused.");
            }

            transport.Pause(reload.Generation.GenerationId, currentExecution.ExecutionId);
            return DebugSessionResponse.Running(
                reload.Generation,
                currentExecution.ExecutionId,
                bindings);
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<DebugSessionResponse> ResumeAsync(
        DebugResumeRequest request,
        CoreClrDebugStepKind? stepKind,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(request);
        await gate.WaitAsync(cancellationToken);
        try
        {
            CoreClrDebugExecution currentExecution = RequireExecution(
                request.GenerationId,
                request.ExecutionId);
            CoreClrDebugPause currentPause = RequirePause(request.PauseId);
            switch (stepKind)
            {
                case CoreClrDebugStepKind.Into:
                    transport.StepInto(reload.Generation.GenerationId, currentPause.PauseId);
                    break;
                case CoreClrDebugStepKind.Over:
                    transport.StepOver(reload.Generation.GenerationId, currentPause.PauseId);
                    break;
                case CoreClrDebugStepKind.Out:
                    transport.StepOut(reload.Generation.GenerationId, currentPause.PauseId);
                    break;
                case null:
                    transport.Continue(reload.Generation.GenerationId, currentPause.PauseId);
                    break;
                default:
                    throw new ArgumentOutOfRangeException(nameof(stepKind));
            }

            pause = null;
            return DebugSessionResponse.Running(
                reload.Generation,
                currentExecution.ExecutionId,
                bindings);
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<CoreClrDebugEvaluation> EvaluateAsync(
        DebugEvaluateRequest request,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(request);
        await gate.WaitAsync(cancellationToken);
        try
        {
            _ = RequireExecution(request.GenerationId, request.ExecutionId);
            CoreClrDebugPause currentPause = RequirePause(request.PauseId);
            return transport.Evaluate(
                reload.Generation.GenerationId,
                currentPause.PauseId,
                request.FrameId,
                request.Expression);
        }
        finally
        {
            gate.Release();
        }
    }

    public async Task<DebugLiveWorldPublishResponse> PublishLiveWorldAsync(
        DebugLiveWorldPublishRequest request,
        CancellationToken cancellationToken)
    {
        ArgumentNullException.ThrowIfNull(request);
        await gate.WaitAsync(cancellationToken);
        try
        {
            if (activeGroup is not null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1009",
                    "Commit or cancel the active authoring group before publishing a live World debug image.");
            }
            if (execution is not null)
            {
                throw new BreakpointProtocolException(
                    "UDB1004",
                    "Finish the loopback execution before publishing a live World debug image.");
            }
            if (request.ExpectedSourceCompilationId != reload.Generation.SourceCompilationId ||
                request.ExpectedSemanticConfigurationId !=
                reload.Generation.SemanticConfigurationId)
            {
                throw new BreakpointProtocolException(
                    "UDB1002",
                    "The live World publish request belongs to stale source or semantic configuration.");
            }
            if (artifactOutputs.ManagedAssemblyPath is null ||
                artifactOutputs.PortablePdbPath is null)
            {
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1004",
                    "Live World debugging requires both --managed-out and --pdb-out.");
            }

            EnsureFilesUnchanged();
            string transactionId = $"live-world-{Guid.NewGuid():N}";
            var phases = new List<ReloadTransactionPhaseResponse>();
            long phaseStart = Stopwatch.GetTimestamp();
            CSharpProgramEmitResult emitted;
            try
            {
                emitted = emitter.Emit(
                    authoring.Current.Request,
                    new CSharpDebugInstrumentation(
                        typeof(CoreClrDebugProbe).Assembly.Location));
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
                    "The published live World PE/PDB remained unchanged."));
                var failedTransaction = new ReloadTransactionResponse(
                    "unifiedscript.reload-transaction/v0.1",
                    transactionId,
                    "liveWorldDebug",
                    "rolledBack",
                    reload.Generation.Number,
                    reload.Generation.Number,
                    reload.Generation.Number,
                    phases,
                    exception.Message);
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1004",
                    "The instrumented live World assembly could not be emitted; the active artifact was not changed.",
                    reloadTransaction: failedTransaction,
                    innerException: exception);
            }
            if (!emitted.Succeeded || emitted.Image is null)
            {
                const string message =
                    "The instrumented live World assembly could not be emitted; the active artifact was not changed.";
                phases.Add(CompleteReloadPhase(
                    "compile",
                    phaseStart,
                    "failed",
                    $"The compiler returned {emitted.Diagnostics.Count} diagnostic(s)."));
                phases.Add(new ReloadTransactionPhaseResponse(
                    "rollback",
                    "unchanged",
                    0,
                    "The published live World PE/PDB remained unchanged."));
                var failedTransaction = new ReloadTransactionResponse(
                    "unifiedscript.reload-transaction/v0.1",
                    transactionId,
                    "liveWorldDebug",
                    "rolledBack",
                    reload.Generation.Number,
                    reload.Generation.Number,
                    reload.Generation.Number,
                    phases,
                    message);
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1004",
                    message,
                    emitted.Diagnostics,
                    reloadTransaction: failedTransaction);
            }
            phases.Add(CompleteReloadPhase(
                "compile",
                phaseStart,
                "succeeded",
                "Emitted the instrumented live World PE and portable PDB in memory."));
            phaseStart = Stopwatch.GetTimestamp();
            try
            {
                WriteTransactionally(
                [
                    new AuthoringOutput(
                        artifactOutputs.ManagedAssemblyPath,
                        emitted.Image.PortableExecutable),
                    new AuthoringOutput(
                        artifactOutputs.PortablePdbPath,
                        emitted.Image.PortablePdb),
                ]);
            }
            catch (Exception exception)
            {
                phases.Add(CompleteReloadPhase(
                    "artifactPublication",
                    phaseStart,
                    "failed",
                    exception.Message));
                phases.Add(new ReloadTransactionPhaseResponse(
                    "rollback",
                    "restored",
                    0,
                    "The transactional writer restored the previous live World PE/PDB."));
                var failedTransaction = new ReloadTransactionResponse(
                    "unifiedscript.reload-transaction/v0.1",
                    transactionId,
                    "liveWorldDebug",
                    "rolledBack",
                    reload.Generation.Number,
                    reload.Generation.Number,
                    reload.Generation.Number,
                    phases,
                    exception.Message);
                throw new AuthoringProtocolException(
                    AuthoringFailureKind.Conflict,
                    "UAW1013",
                    "The live World debug artifact publication failed; the previous PE/PDB was restored.",
                    rollbackState: "restored",
                    reloadTransaction: failedTransaction,
                    innerException: exception);
            }
            phases.Add(CompleteReloadPhase(
                "artifactPublication",
                phaseStart,
                "succeeded",
                "Atomically replaced the live World PE and portable PDB."));
            var transaction = new ReloadTransactionResponse(
                "unifiedscript.reload-transaction/v0.1",
                transactionId,
                "liveWorldDebug",
                "published",
                reload.Generation.Number,
                reload.Generation.Number,
                reload.Generation.Number,
                phases,
                null);
            return new DebugLiveWorldPublishResponse(
                "unifiedscript.live-world-debug-publish/v0.1",
                reload.Generation,
                artifactOutputs.ManagedAssemblyPath,
                artifactOutputs.PortablePdbPath,
                transaction);
        }
        finally
        {
            gate.Release();
        }
    }

    private CoreClrDebugExecution RequireExecution(
        SemanticId generationId,
        long executionId)
    {
        if (generationId.IsEmpty || generationId != reload.Generation.GenerationId)
        {
            throw new BreakpointProtocolException(
                "UDB1002",
                "The debug command belongs to a stale or different CoreCLR program generation.");
        }

        CoreClrDebugExecution current = execution ??
            throw new BreakpointProtocolException(
                "UDB1005",
                "There is no active debug execution.");
        if (executionId <= 0 || current.ExecutionId != executionId)
        {
            throw new BreakpointProtocolException(
                "UDB1005",
                $"Debug execution '{executionId}' is stale or does not exist.");
        }

        return current;
    }

    private CoreClrDebugPause RequirePause(SemanticId pauseId)
    {
        CoreClrDebugPause current = pause ??
            throw new BreakpointProtocolException(
                "UDB1006",
                "The debug execution is not paused.");
        if (pauseId.IsEmpty || current.PauseId != pauseId)
        {
            throw new BreakpointProtocolException(
                "UDB1006",
                $"Pause '{pauseId}' is stale or is not the current suspended execution.");
        }

        return current;
    }

    private static ReloadTransactionPhaseResponse CompleteReloadPhase(
        string name,
        long startedTimestamp,
        string state,
        string detail)
    {
        long elapsedTicks = Stopwatch.GetTimestamp() - startedTimestamp;
        long microseconds = Math.Max(
            0,
            (long)Math.Ceiling(elapsedTicks * 1_000_000d / Stopwatch.Frequency));
        return new ReloadTransactionPhaseResponse(
            name,
            state,
            microseconds,
            detail.Length <= 2048 ? detail : detail[..2048]);
    }

    private static DebugHealthResponse CreateHealth(CoreClrProgramGeneration generation) => new(
        "unifiedscript.debug-health/v0.1",
        "ready",
        generation.GenerationId,
        generation.SourceCompilationId,
        generation.SemanticConfigurationId);

    private async Task<DebugSessionResponse> WaitForNextStateAsync(
        CoreClrDebugExecution currentExecution,
        IReadOnlyList<SemanticBreakpointBinding> bindings,
        CancellationToken cancellationToken)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        timeout.CancelAfter(TimeSpan.FromSeconds(15));
        Task<CoreClrDebugPause> pauseTask = transport.WaitForPauseAsync(
            currentExecution.ExecutionId,
            timeout.Token);
        Task<ExecutionResult> completionTask = transport.WaitForCompletionAsync(
            currentExecution.ExecutionId,
            timeout.Token);
        try
        {
            Task completed = await Task.WhenAny(pauseTask, completionTask);
            timeout.Cancel();
            if (completed == pauseTask && pauseTask.IsCompletedSuccessfully)
            {
                CoreClrDebugPause nextPause = await pauseTask;
                IReadOnlyList<CoreClrDebugStackFrame> frames = transport.GetStackTrace(
                    reload.Generation.GenerationId,
                    nextPause.PauseId);
                DebugFrameLocalsResponse[] frameLocals = frames
                    .Where(static frame => frame.HasLocals)
                    .Select(frame => new DebugFrameLocalsResponse(
                        frame.FrameId,
                        transport.GetLocals(
                            reload.Generation.GenerationId,
                            nextPause.PauseId,
                            frame.FrameId)))
                    .ToArray();
                IReadOnlyList<CoreClrDebugValue> locals = frameLocals.FirstOrDefault()?.Locals ?? [];
                return DebugSessionResponse.Paused(
                    reload.Generation,
                    currentExecution.ExecutionId,
                    nextPause,
                    frames,
                    locals,
                    frameLocals,
                    bindings);
            }

            ExecutionResult result = await completionTask;
            return DebugSessionResponse.Completed(
                reload.Generation,
                currentExecution.ExecutionId,
                result,
                bindings);
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            return DebugSessionResponse.Running(
                reload.Generation,
                currentExecution.ExecutionId,
                bindings);
        }
    }

}
