using System.Collections.Concurrent;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;
using System.Text.Json;
using Finare.Core;
using Finare.Runtime;

namespace Finare.Unreal;

public static partial class UnrealWorldManagedEntryPoint
{
    internal sealed class ManagedScriptInstance : IDisposable
    {
        private readonly ulong _worldId;
        private readonly ulong _instanceId;
        private readonly IUnrealInvocationBridge _bridge;
        private readonly UnrealObjectHandle _host;
        private readonly UnrealObjectHandle _target;
        private readonly UnrealBlueprintOverrideActivationContract? _expectedBlueprintOverrideContract;
        private string _assemblyPath;
        private string _typeName;
        private ScriptGeneration _current;
        private readonly UnrealWorldDebugController _debug;
        private readonly UnrealGameplayProfiler _profiler;
        private UnrealManagedReloadTransaction? _lastReloadTransaction;
        private CoreClrGenerationPrewarmOperation? _lastReloadPrewarm;
        private PreparedScriptReload? _preparedReload;
        private bool _started;

        private ManagedScriptInstance(
            ulong worldId,
            ulong instanceId,
            IUnrealInvocationBridge bridge,
            UnrealObjectHandle host,
            UnrealObjectHandle target,
            string assemblyPath,
            string typeName,
            UnrealBlueprintOverrideActivationContract? expectedBlueprintOverrideContract)
        {
            _worldId = worldId;
            _instanceId = instanceId;
            _bridge = bridge;
            _host = host;
            _target = target;
            _expectedBlueprintOverrideContract = expectedBlueprintOverrideContract;
            _assemblyPath = Path.GetFullPath(assemblyPath);
            _typeName = typeName;
            _current = LoadGeneration(1, _assemblyPath, _typeName);
            _debug = new UnrealWorldDebugController(worldId, instanceId);
            _profiler = new UnrealGameplayProfiler(
                worldId,
                instanceId,
                (NativeUnrealInvocationBridge)bridge);
        }

        public static ManagedScriptInstance Create(
            ulong worldId,
            ulong instanceId,
            IUnrealInvocationBridge bridge,
            UnrealObjectHandle host,
            UnrealObjectHandle target,
            string assemblyPath,
            string typeName,
            UnrealBlueprintOverrideActivationContract? expectedBlueprintOverrideContract = null)
            => new(
                worldId,
                instanceId,
                bridge,
                host,
                target,
                assemblyPath,
                typeName,
                expectedBlueprintOverrideContract);

        public void Start()
        {
            StartGeneration(_current);
            _started = true;
        }

        public void Tick(float deltaSeconds)
        {
            if (_preparedReload is not null)
            {
                throw new InvalidOperationException(
                    "The managed script is inside a two-phase reload transaction.");
            }
            if (!_started)
            {
                throw new InvalidOperationException("The managed script is not started.");
            }
            ScriptGeneration current = _current;
            _ = current.Prewarm.ObserveFirstTick();
            _profiler.ExecuteTick(
                current.Script,
                current.Generation,
                _typeName,
                deltaSeconds);
            _ = current.Prewarm.Start();
        }

        public Exception? ConsumePendingEventFailure() =>
            _current.Bridge.ConsumePendingEventFailure();

        public bool IsProfilerEnabled => _profiler.Enabled;

        public void SetProfilerEnabled(bool enabled) => _profiler.SetEnabled(enabled);

        public string GetProfilerTrace() => _profiler.ExportJson();

        public bool IsDebugConfigured => _debug.IsConfigured;

        public bool IsDebugActive => _debug.IsActive;

        public void ConfigureDebug(string configurationJson) =>
            _debug.Configure(configurationJson, _current.Generation);

        public void BeginDebugTick(float deltaSeconds)
        {
            if (!_started)
            {
                throw new InvalidOperationException("The managed script is not started.");
            }
            ScriptGeneration generation = _current;
            _debug.BeginTick(
                generation.Generation,
                deltaSeconds,
                value => _profiler.ExecuteTick(
                    generation.Script,
                    generation.Generation,
                    _typeName,
                    value,
                    attachProbe: false),
                exception => CaptureBoundaryFailure(
                    _worldId,
                    _instanceId,
                    nameof(BeginScriptDebugTick),
                    exception),
                _profiler);
        }

        public string GetDebugState() => _debug.GetSnapshotJson();

        public string GetReloadState()
        {
            UnrealManagedReloadTransaction? transaction = _lastReloadTransaction;
            if (transaction is null)
            {
                return string.Empty;
            }
            return JsonSerializer.Serialize(
                transaction with
                {
                    Prewarm = _lastReloadPrewarm?.GetSnapshot(),
                    ProgramLoaderPrewarm = ProgramLoaderPrewarm.GetSnapshot(),
                },
                UnifiedJson.CreateOptions(writeIndented: false));
        }

        public void ControlDebug(UnrealWorldDebugControl control, string? pauseId) =>
            _debug.Control(control, pauseId);

        public void DisableDebug() => _debug.Disable();

        public void DispatchEvent(UnrealScriptEvent scriptEvent)
        {
            if (_preparedReload is not null)
            {
                throw new InvalidOperationException(
                    "The managed script is inside a two-phase reload transaction.");
            }
            if (!_started)
            {
                throw new InvalidOperationException("The managed script is not started.");
            }
            if (_current.Script is IUnrealManagedEventSink sink)
            {
                sink.OnUnrealEvent(scriptEvent);
            }
        }

        internal void InvokeFunctionV2(string functionName, nint frameAddress)
        {
            if (_preparedReload is not null)
            {
                throw new InvalidOperationException(
                    "The managed script is inside a two-phase reload transaction.");
            }
            if (!_started)
            {
                throw new InvalidOperationException("The managed script is not started.");
            }
            _current.FunctionsV2.Invoke(
                _current.Script,
                functionName,
                frameAddress);
        }

        public int Reload(string assemblyPath, string typeName)
        {
            int candidateGeneration = PrepareReload(assemblyPath, typeName);
            try
            {
                int generation = CommitPreparedReload(candidateGeneration);
                FinalizePreparedReload(candidateGeneration);
                return generation;
            }
            catch
            {
                if (_preparedReload is not null)
                {
                    try
                    {
                        AbortPreparedReload(candidateGeneration);
                    }
                    catch
                    {
                        // Preserve the original boundary failure. Abort records
                        // its own failed restoration in the reload receipt.
                    }
                }
                throw;
            }
        }

        public int PrepareReload(string assemblyPath, string typeName)
        {
            if (_debug.IsActive)
            {
                throw new InvalidOperationException(
                    "A live World debug execution must be disabled before script reload.");
            }
            if (_preparedReload is not null)
            {
                throw new InvalidOperationException(
                    "A managed reload candidate is already prepared for this script instance.");
            }
            _debug.Disable();
            string nextAssemblyPath = Path.GetFullPath(assemblyPath);
            ScriptGeneration previous = _current;
            int candidateGeneration = checked(previous.Generation + 1);
            var phases = new List<UnrealManagedReloadPhase>();
            ScriptGeneration? next = null;
            long phaseStart = Stopwatch.GetTimestamp();
            bool generationLoaded = false;
            try
            {
                next = LoadGeneration(candidateGeneration, nextAssemblyPath, typeName);
                generationLoaded = true;
                phases.Add(CompletePhase(
                    "generationLoad",
                    phaseStart,
                    "succeeded",
                    "Loaded the candidate assembly into a collectible script context."));
                if (_expectedBlueprintOverrideContract is not null)
                {
                    phases.Add(new UnrealManagedReloadPhase(
                        "activationContractValidation",
                        "succeeded",
                        0,
                        "The loaded managed type matches the persisted Blueprint override contract before activation."));
                }
                phaseStart = Stopwatch.GetTimestamp();
                ValidateBlueprintOverrideCompatibility(previous, next);
                phases.Add(CompletePhase(
                    "overrideContractValidation",
                    phaseStart,
                    "succeeded",
                    "The complete Blueprint override route set and V2 ABI signatures match the active generation."));
            }
            catch (Exception exception)
            {
                string failedPhase = exception is UnrealBlueprintOverrideActivationException
                    ? "activationContractValidation"
                    : generationLoaded
                        ? "overrideContractValidation"
                        : "generationLoad";
                phases.Add(CompletePhase(
                    failedPhase,
                    phaseStart,
                    "failed",
                    exception.Message));
                if (next is not null)
                {
                    try
                    {
                        next.Dispose();
                    }
                    catch (Exception cleanupException)
                    {
                        phases.Add(new UnrealManagedReloadPhase(
                            "candidateRetirement",
                            "failed",
                            0,
                            cleanupException.Message));
                    }
                }
                phases.Add(new UnrealManagedReloadPhase(
                    "rollback",
                    "unchanged",
                    0,
                    "The active generation was never stopped, swapped, or retired."));
                SetReloadTransaction(
                    "rolledBack",
                    previous.Generation,
                    candidateGeneration,
                    previous.Generation,
                    phases,
                    exception);
                throw;
            }

            bool previousWasStarted = _started;
            bool previousStopAttempted = false;
            bool candidateStartAttempted = false;
            string activePhase = "oldGenerationStop";
            try
            {
                if (_started)
                {
                    activePhase = "oldGenerationStop";
                    phaseStart = Stopwatch.GetTimestamp();
                    _started = false;
                    previousStopAttempted = true;
                    StopGeneration(previous);
                    phases.Add(CompletePhase(
                        "oldGenerationStop",
                        phaseStart,
                        "succeeded",
                        "Stopped the old script and released every generation-owned event subscription."));
                }

                activePhase = "candidateStart";
                phaseStart = Stopwatch.GetTimestamp();
                UnrealScriptContext context = CreateContext(next);
                candidateStartAttempted = true;
                next.Script.OnStart(context);
                phases.Add(CompletePhase(
                    "candidateStart",
                    phaseStart,
                    "succeeded",
                    "Started the candidate script against its generation-owned bridge."));

                activePhase = "eventRebinding";
                phaseStart = Stopwatch.GetTimestamp();
                IReadOnlyList<IUnrealEventSubscription> subscriptions =
                    UnrealEventBinder.BindAttributedEvents(next.Script, context);
                phases.Add(CompletePhase(
                    "eventRebinding",
                    phaseStart,
                    "succeeded",
                    $"Bound {subscriptions.Count} reflected event subscription(s)."));
                activePhase = "backgroundPrewarm";
                phaseStart = Stopwatch.GetTimestamp();
                bool prewarmStarted = next.Prewarm.Start();
                CoreClrGenerationPrewarmSnapshot prewarm = next.Prewarm.GetSnapshot();
                phases.Add(CompletePhase(
                    "backgroundPrewarm",
                    phaseStart,
                    prewarmStarted ? "scheduled" : "disabled",
                    prewarmStarted
                        ? $"Scheduled at most {prewarm.MaximumMethodCount} method(s) with a " +
                            $"{prewarm.TimeBudgetNanoseconds / 1_000_000d:0.###} ms budget."
                        : "Background prewarm is disabled for the controlled compatibility lane."));
                phases.Add(new UnrealManagedReloadPhase(
                    "oldGenerationRetention",
                    "retained",
                    0,
                    "The stopped previous generation remains loaded and recoverable until the complete batch commits."));
            }
            catch (Exception exception)
            {
                phases.Add(CompletePhase(
                    activePhase,
                    phaseStart,
                    "failed",
                    exception.Message));
                List<Exception>? cleanupFailures = null;
                try
                {
                    if (candidateStartAttempted)
                    {
                        StopGeneration(next);
                    }
                    else
                    {
                        next.Bridge.ClearSubscriptions();
                    }
                }
                catch (Exception cleanupException)
                {
                    (cleanupFailures ??= []).Add(cleanupException);
                }
                try
                {
                    next.Dispose();
                }
                catch (Exception cleanupException)
                {
                    (cleanupFailures ??= []).Add(cleanupException);
                }

                phaseStart = Stopwatch.GetTimestamp();
                try
                {
                    if (previousWasStarted && previousStopAttempted)
                    {
                        StartGeneration(previous);
                        _started = true;
                    }
                    else
                    {
                        _started = previousWasStarted;
                    }
                    phases.Add(CompletePhase(
                        "rollback",
                        phaseStart,
                        previousStopAttempted ? "restored" : "unchanged",
                        previousStopAttempted
                            ? "Restarted the previous generation and rebound its events."
                            : "The active generation was never stopped."));
                }
                catch (Exception restoreException)
                {
                    _started = false;
                    phases.Add(CompletePhase(
                        "rollback",
                        phaseStart,
                        "failed",
                        restoreException.Message));
                    var restorationFailures = new List<Exception> { exception };
                    if (cleanupFailures is not null)
                    {
                        restorationFailures.AddRange(cleanupFailures);
                    }
                    restorationFailures.Add(restoreException);
                    var aggregate = new AggregateException(
                        "The candidate generation failed and the previous generation could not be restored.",
                        restorationFailures);
                    SetReloadTransaction(
                        "failed",
                        previous.Generation,
                        candidateGeneration,
                        previous.Generation,
                        phases,
                        aggregate,
                        next.Prewarm);
                    throw aggregate;
                }

                Exception reported;
                if (cleanupFailures is null)
                {
                    reported = exception;
                }
                else
                {
                    cleanupFailures.Insert(0, exception);
                    reported = new AggregateException(
                        "The candidate generation failed and its resources did not retire cleanly.",
                        cleanupFailures);
                }
                SetReloadTransaction(
                    "rolledBack",
                    previous.Generation,
                    candidateGeneration,
                    previous.Generation,
                    phases,
                    reported,
                    next.Prewarm);
                throw reported;
            }

            _preparedReload = new PreparedScriptReload(
                previous,
                next,
                _assemblyPath,
                _typeName,
                nextAssemblyPath,
                typeName,
                previousWasStarted,
                previousStopAttempted,
                phases);
            phases.Add(new UnrealManagedReloadPhase(
                "batchPrepare",
                "succeeded",
                0,
                "The candidate completed load, start, and event rebinding without publishing its generation."));
            SetReloadTransaction(
                "prepared",
                previous.Generation,
                candidateGeneration,
                previous.Generation,
                phases,
                failure: null,
                next.Prewarm);
            return candidateGeneration;
        }

        public int CommitPreparedReload(int candidateGeneration)
        {
            PreparedScriptReload prepared = RequirePreparedReload(candidateGeneration);
            if (prepared.IsCommitted)
            {
                return prepared.Candidate.Generation;
            }

            long phaseStart = Stopwatch.GetTimestamp();
            _current = prepared.Candidate;
            _assemblyPath = prepared.CandidateAssemblyPath;
            _typeName = prepared.CandidateTypeName;
            _started = true;
            prepared.IsCommitted = true;
            prepared.Phases.Add(CompletePhase(
                "generationSwap",
                phaseStart,
                "succeeded",
                "Published the prepared candidate while retaining the stopped previous generation for batch rollback."));
            prepared.Phases.Add(new UnrealManagedReloadPhase(
                "batchCommit",
                "succeeded",
                0,
                "Committed the prepared generation without invoking script code or retiring the rollback generation."));
            SetReloadTransaction(
                "commitPendingFinalize",
                prepared.Previous.Generation,
                prepared.Candidate.Generation,
                prepared.Candidate.Generation,
                prepared.Phases,
                failure: null,
                prepared.Candidate.Prewarm);
            return prepared.Candidate.Generation;
        }

        public void AbortPreparedReload(int candidateGeneration)
        {
            PreparedScriptReload prepared = RequirePreparedReload(candidateGeneration);
            if (prepared.IsCommitted)
            {
                _current = prepared.Previous;
                _assemblyPath = prepared.PreviousAssemblyPath;
                _typeName = prepared.PreviousTypeName;
            }
            _started = false;

            List<Exception>? failures = null;
            long phaseStart = Stopwatch.GetTimestamp();
            try
            {
                StopGeneration(prepared.Candidate);
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            try
            {
                prepared.Candidate.Dispose();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }

            try
            {
                if (prepared.PreviousWasStarted && prepared.PreviousStopAttempted)
                {
                    StartGeneration(prepared.Previous);
                    _started = true;
                }
                else
                {
                    _started = prepared.PreviousWasStarted;
                }
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
                _started = false;
            }

            _preparedReload = null;
            string rollbackState = failures is null ? "restored" : "failed";
            string rollbackDetail = failures is null
                ? "Discarded the candidate and restarted the retained previous generation without changing its identity."
                : "The previous generation identity was restored, but candidate cleanup or lifecycle restart reported a failure.";
            prepared.Phases.Add(CompletePhase(
                "batchRollback",
                phaseStart,
                rollbackState,
                rollbackDetail));
            Exception? failure = failures is null
                ? null
                : new AggregateException(
                    "The two-phase reload batch could not restore every lifecycle resource cleanly.",
                    failures);
            SetReloadTransaction(
                failures is null ? "rolledBack" : "failed",
                prepared.Previous.Generation,
                prepared.Candidate.Generation,
                prepared.Previous.Generation,
                prepared.Phases,
                failure,
                prepared.Candidate.Prewarm);
            if (failure is not null)
            {
                throw failure;
            }
        }

        public void FinalizePreparedReload(int candidateGeneration)
        {
            PreparedScriptReload prepared = RequirePreparedReload(candidateGeneration);
            if (!prepared.IsCommitted)
            {
                throw new InvalidOperationException(
                    "A managed reload candidate must be committed before finalization.");
            }

            _preparedReload = null;
            long phaseStart = Stopwatch.GetTimestamp();
            Exception? retirementFailure = null;
            try
            {
                prepared.Previous.Dispose();
            }
            catch (Exception exception)
            {
                retirementFailure = exception;
            }
            prepared.Phases.Add(CompletePhase(
                "oldContextRetirement",
                phaseStart,
                retirementFailure is null ? "scheduled" : "retained",
                retirementFailure is null
                    ? "Released the retained old generation and requested collectible-context unload after the whole batch committed."
                    : "The candidate remains active, but old-generation cleanup reported a retained resource."));
            SetReloadTransaction(
                "committed",
                prepared.Previous.Generation,
                prepared.Candidate.Generation,
                prepared.Candidate.Generation,
                prepared.Phases,
                retirementFailure,
                prepared.Candidate.Prewarm);
        }

        private PreparedScriptReload RequirePreparedReload(int candidateGeneration)
        {
            PreparedScriptReload prepared = _preparedReload ??
                throw new InvalidOperationException(
                    "No managed reload candidate is prepared for this script instance.");
            if (candidateGeneration <= 0 ||
                prepared.Candidate.Generation != candidateGeneration)
            {
                throw new InvalidOperationException(
                    $"Prepared reload token '{candidateGeneration}' does not match candidate generation '{prepared.Candidate.Generation}'.");
            }
            return prepared;
        }

        public void Dispose()
        {
            if (_preparedReload is not null)
            {
                try
                {
                    AbortPreparedReload(_preparedReload.Candidate.Generation);
                }
                catch
                {
                    // Continue with active-generation teardown below. The
                    // boundary caller reports aggregate World cleanup failures.
                }
            }
            try
            {
                _debug.Dispose();
                if (_started)
                {
                    _current.Script.OnStop();
                    _started = false;
                }
            }
            finally
            {
                _current.Dispose();
            }
        }

        private sealed class PreparedScriptReload(
            ScriptGeneration previous,
            ScriptGeneration candidate,
            string previousAssemblyPath,
            string previousTypeName,
            string candidateAssemblyPath,
            string candidateTypeName,
            bool previousWasStarted,
            bool previousStopAttempted,
            List<UnrealManagedReloadPhase> phases)
        {
            public ScriptGeneration Previous { get; } = previous;

            public ScriptGeneration Candidate { get; } = candidate;

            public string PreviousAssemblyPath { get; } = previousAssemblyPath;

            public string PreviousTypeName { get; } = previousTypeName;

            public string CandidateAssemblyPath { get; } = candidateAssemblyPath;

            public string CandidateTypeName { get; } = candidateTypeName;

            public bool PreviousWasStarted { get; } = previousWasStarted;

            public bool PreviousStopAttempted { get; } = previousStopAttempted;

            public List<UnrealManagedReloadPhase> Phases { get; } = phases;

            public bool IsCommitted { get; set; }
        }

        private UnrealScriptContext CreateContext(ScriptGeneration generation)
            => new(generation.Bridge, _host, _target, _instanceId, generation.Generation);

        public UnrealRuntimeDiagnosticContext GetDiagnosticContext() => new(
            _current.Generation,
            _assemblyPath,
            _typeName,
            _host,
            _target);

        private void StartGeneration(ScriptGeneration generation)
        {
            UnrealScriptContext context = CreateContext(generation);
            generation.Script.OnStart(context);
            _ = UnrealEventBinder.BindAttributedEvents(generation.Script, context);
        }

        private static void StopGeneration(ScriptGeneration generation)
        {
            List<Exception>? failures = null;
            try
            {
                generation.Script.OnStop();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            try
            {
                generation.Bridge.ClearSubscriptions();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            if (failures is not null)
            {
                throw new AggregateException(
                    "The managed generation did not stop cleanly.",
                    failures);
            }
        }

        private static UnrealManagedReloadPhase CompletePhase(
            string name,
            long startedTimestamp,
            string state,
            string detail)
        {
            long elapsedTicks = Stopwatch.GetTimestamp() - startedTimestamp;
            long microseconds = Math.Max(
                0,
                (long)Math.Ceiling(
                    elapsedTicks * 1_000_000d / Stopwatch.Frequency));
            return new UnrealManagedReloadPhase(name, state, microseconds, detail);
        }

        private void SetReloadTransaction(
            string state,
            int fromGeneration,
            int candidateGeneration,
            int activeGeneration,
            IReadOnlyList<UnrealManagedReloadPhase> phases,
            Exception? failure,
            CoreClrGenerationPrewarmOperation? prewarm = null)
        {
            _lastReloadPrewarm = prewarm;
            _lastReloadTransaction = new UnrealManagedReloadTransaction(
                "unifiedscript.managed-reload-transaction/v0.1",
                state,
                fromGeneration,
                candidateGeneration,
                activeGeneration,
                phases,
                failure?.Message,
                Prewarm: null,
                ProgramLoaderPrewarm: null);
        }

        private ScriptGeneration LoadGeneration(
            int generation,
            string assemblyPath,
            string typeName)
        {
            long phaseStarted = Stopwatch.GetTimestamp();
            var loadContext = new ScriptAssemblyLoadContext(
                _worldId,
                _instanceId,
                generation,
                assemblyPath);
            long contextTicks = Stopwatch.GetTimestamp() - phaseStarted;
            try
            {
                phaseStarted = Stopwatch.GetTimestamp();
                Assembly assembly = loadContext.LoadMainAssembly();
                long assemblyTicks = Stopwatch.GetTimestamp() - phaseStarted;
                phaseStarted = Stopwatch.GetTimestamp();
                loadContext.ValidateEntryType(assembly, typeName);
                Type type = assembly.GetType(typeName, throwOnError: true)!;
                long typeTicks = Stopwatch.GetTimestamp() - phaseStarted;
                _expectedBlueprintOverrideContract?.ValidateType(type);
                phaseStarted = Stopwatch.GetTimestamp();
                if (Activator.CreateInstance(type) is not IUnrealManagedScript script)
                {
                    throw new InvalidOperationException(
                        $"Managed script type '{typeName}' does not implement {nameof(IUnrealManagedScript)}.");
                }
                long activationTicks = Stopwatch.GetTimestamp() - phaseStarted;
                phaseStarted = Stopwatch.GetTimestamp();
                var generationBridge = new UnrealGenerationInvocationBridge(_bridge);
                UnrealManagedFunctionDispatcherV2 functionsV2 =
                    UnrealManagedFunctionDispatcherV2.Create(type, staticOnly: false);
                CoreClrGenerationPrewarmOperation prewarm =
                    CoreClrGenerationPrewarmOperation.Create(
                        type,
                        ResolvePrewarmOptions());
                long preparationTicks = Stopwatch.GetTimestamp() - phaseStarted;
                if (TraceProgramLoadPhases)
                {
                    Console.Error.WriteLine(
                        $"Finare managed load phases: Type={typeName}, " +
                        $"Mode={(assemblyPath.EndsWith(".uschunk", StringComparison.OrdinalIgnoreCase) ? "chunk" : "loose")}, " +
                        $"ContextMs={StopwatchTicksToMilliseconds(contextTicks):0.######}, " +
                        $"AssemblyMs={StopwatchTicksToMilliseconds(assemblyTicks):0.######}, " +
                        $"TypeMs={StopwatchTicksToMilliseconds(typeTicks):0.######}, " +
                        $"ActivationMs={StopwatchTicksToMilliseconds(activationTicks):0.######}, " +
                        $"PreparationMs={StopwatchTicksToMilliseconds(preparationTicks):0.######}");
                }
                return new ScriptGeneration(
                    generation,
                    loadContext,
                    script,
                    generationBridge,
                    functionsV2,
                    functionsV2.BlueprintOverrides,
                    prewarm);
            }
            catch
            {
                RetireLoadContext(loadContext);
                throw;
            }
        }

        private static double StopwatchTicksToMilliseconds(long ticks) =>
            Math.Max(0, ticks) * 1000d / Stopwatch.Frequency;

        private static void ValidateBlueprintOverrideCompatibility(
            ScriptGeneration previous,
            ScriptGeneration candidate)
        {
            const string recovery =
                "Stop the affected instance, synchronize the Script Class, and restart it to apply an override contract change.";
            IReadOnlyDictionary<string, UnrealBlueprintOverrideRoute> previousRoutes =
                previous.BlueprintOverrides;
            IReadOnlyDictionary<string, UnrealBlueprintOverrideRoute> candidateRoutes =
                candidate.BlueprintOverrides;
            foreach ((string routeKey, UnrealBlueprintOverrideRoute previousRoute) in previousRoutes)
            {
                if (!candidateRoutes.TryGetValue(routeKey, out UnrealBlueprintOverrideRoute? candidateRoute))
                {
                    throw new InvalidOperationException(
                        $"Blueprint override route '{previousRoute.DisplayName}' was removed " +
                        $"by managed method '{previousRoute.ManagedMethodIdentity}'. " +
                        $"The active generation remains running. {recovery}");
                }

                var differences = new List<string>();
                bool managedMethodIdentityMatches = previousRoute.StableManagedMethodIdentity is not null &&
                    candidateRoute.StableManagedMethodIdentity is not null
                    ? string.Equals(
                        previousRoute.StableManagedMethodIdentity,
                        candidateRoute.StableManagedMethodIdentity,
                        StringComparison.Ordinal)
                    : previousRoute.StableManagedMethodIdentity is null &&
                        candidateRoute.StableManagedMethodIdentity is null &&
                        string.Equals(
                            previousRoute.ManagedMethodIdentity,
                            candidateRoute.ManagedMethodIdentity,
                            StringComparison.Ordinal);
                if (!managedMethodIdentityMatches)
                {
                    string previousStableIdentity = previousRoute.StableManagedMethodIdentity ?? "<legacy full identity>";
                    string candidateStableIdentity = candidateRoute.StableManagedMethodIdentity ?? "<legacy full identity>";
                    differences.Add(
                        $"managed method changed from '{previousRoute.ManagedMethodIdentity}' " +
                        $"to '{candidateRoute.ManagedMethodIdentity}' " +
                        $"(stable identity '{previousStableIdentity}' to '{candidateStableIdentity}')");
                }
                if (!string.Equals(
                        previousRoute.DeclaringClassPath,
                        candidateRoute.DeclaringClassPath,
                        StringComparison.Ordinal))
                {
                    differences.Add(
                        $"declaring class changed from '{previousRoute.DeclaringClassPath}' " +
                        $"to '{candidateRoute.DeclaringClassPath}'");
                }
                if (!string.Equals(
                        previousRoute.FunctionName,
                        candidateRoute.FunctionName,
                        StringComparison.Ordinal))
                {
                    differences.Add(
                        $"function name changed from '{previousRoute.FunctionName}' " +
                        $"to '{candidateRoute.FunctionName}'");
                }
                if (previousRoute.SuperMode != candidateRoute.SuperMode)
                {
                    differences.Add(
                        $"SuperMode changed from '{previousRoute.SuperMode}' " +
                        $"to '{candidateRoute.SuperMode}'");
                }
                if (!string.Equals(
                        previousRoute.AbiSignature,
                        candidateRoute.AbiSignature,
                        StringComparison.Ordinal))
                {
                    differences.Add("the V2 ABI signature changed");
                }
                if (differences.Count != 0)
                {
                    throw new InvalidOperationException(
                        $"Blueprint override contract changed for route '{previousRoute.DisplayName}' " +
                        $"(managed method '{previousRoute.ManagedMethodIdentity}'): " +
                        string.Join("; ", differences) +
                        $". The active generation remains running. {recovery}");
                }
            }

            foreach ((string routeKey, UnrealBlueprintOverrideRoute candidateRoute) in candidateRoutes)
            {
                if (!previousRoutes.ContainsKey(routeKey))
                {
                    throw new InvalidOperationException(
                        $"Blueprint override route '{candidateRoute.DisplayName}' was added " +
                        $"by managed method '{candidateRoute.ManagedMethodIdentity}'. " +
                        $"The active generation remains running. {recovery}");
                }
            }
        }

        private static CoreClrGenerationPrewarmOptions ResolvePrewarmOptions() =>
            string.Equals(
                Environment.GetEnvironmentVariable(
                    "FINARE_DISABLE_BACKGROUND_PREWARM"),
                "1",
                StringComparison.Ordinal)
                ? CoreClrGenerationPrewarmOptions.Disabled
                : CoreClrGenerationPrewarmOptions.Default;
    }

}
