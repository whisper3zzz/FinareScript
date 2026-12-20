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

public enum UnrealWorldManagedEntryStatus
{
    Success = 0,
    InvalidArgument = 1,
    DuplicateWorld = 2,
    NativeContextUnavailable = 3,
    WorldNotFound = 4,
    InternalFailure = 5,
    DuplicateScript = 6,
    ScriptNotFound = 7,
    ScriptContractMismatch = 8,
    DebugNotConfigured = 9,
    DebugExecutionBusy = 10,
}

public readonly record struct UnrealScriptContext(
    IUnrealInvocationBridge Bridge,
    UnrealObjectHandle Host,
    UnrealObjectHandle Target,
    ulong InstanceId,
    int Generation)
{
    public bool HasDistinctTarget => Host != Target;

    public UnrealWorldDataPlane DataPlane =>
        Bridge is IUnrealWorldDataPlaneProvider provider
            ? provider.DataPlane
            : UnrealWorldDataPlane.Unavailable;
}

public interface IUnrealManagedScript
{
    void OnStart(UnrealScriptContext context);

    void OnTick(float deltaSeconds);

    void OnStop();
}

internal sealed record UnrealManagedReloadPhase(
    string Name,
    string State,
    long DurationMicroseconds,
    string Detail);

internal sealed record UnrealManagedReloadTransaction(
    string SchemaVersion,
    string State,
    int FromGeneration,
    int CandidateGeneration,
    int ActiveGeneration,
    IReadOnlyList<UnrealManagedReloadPhase> Phases,
    string? Failure,
    CoreClrGenerationPrewarmSnapshot? Prewarm,
    CoreClrProgramLoaderPrewarmSnapshot? ProgramLoaderPrewarm);

public static partial class UnrealWorldManagedEntryPoint
{
    private static readonly ConcurrentDictionary<ulong, WorldEntry> Worlds = new();
    private static readonly ConcurrentDictionary<ulong, string> BoundaryErrors = new();
    private static readonly object LifecycleDiagnosticsGate = new();
    private static readonly List<WeakReference> RetiredLoadContexts = [];
    private static readonly FinareManagedDependencyCache DependencyCache =
        FinareManagedDependencyCache.Shared;
    private static readonly CoreClrProgramLoaderPrewarmOperation ProgramLoaderPrewarm =
        CoreClrProgramLoaderPrewarmOperation.Create(
            Path.GetDirectoryName(typeof(UnrealWorldManagedEntryPoint).Assembly.Location) ??
                Environment.CurrentDirectory,
            DependencyCache,
            ResolveProgramLoaderPrewarmOptions());
    private static readonly bool TraceProgramLoadPhases = string.Equals(
        Environment.GetEnvironmentVariable("FINARE_TRACE_PROGRAM_LOAD_PHASES"),
        "1",
        StringComparison.Ordinal);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static unsafe int GetManagedEntryApiV2(UnrealManagedEntryApiV2* outApi)
    {
        if (outApi == null)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        *outApi = new UnrealManagedEntryApiV2
        {
            AbiVersion = UnrealHostAbiV2.Version,
            StructSize = UnrealHostAbiV2.ManagedEntryApiSize,
            ValueSize = UnrealHostAbiV2.ValueSize,
            CallFrameSize = UnrealHostAbiV2.CallFrameSize,
            CreateWorld = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, nint, int>)&CreateWorld,
            DestroyWorld = (nint)(delegate* unmanaged[Cdecl]<ulong, int>)&DestroyWorld,
            GetWorldCount = (nint)(delegate* unmanaged[Cdecl]<int>)&GetWorldCount,
            CollectRetiredLoadContexts = (nint)(delegate* unmanaged[Cdecl]<int>)&CollectRetiredLoadContexts,
            CreateScript = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, ulong, ulong, nint, int, nint, int, int>)&CreateScript,
            CreateScriptWithBlueprintContract = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, ulong, ulong, nint, int, nint, int, nint, int, int>)&CreateScriptWithBlueprintContract,
            TickScript = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, float, int>)&TickScript,
            ConfigureScriptDebug = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, int>)&ConfigureScriptDebug,
            BeginScriptDebugTick = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, float, int>)&BeginScriptDebugTick,
            GetScriptDebugState = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, int>)&GetScriptDebugState,
            GetScriptReloadState = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, int>)&GetScriptReloadState,
            SetScriptProfilerEnabled = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int, int>)&SetScriptProfilerEnabled,
            GetScriptProfilerTrace = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, int>)&GetScriptProfilerTrace,
            ControlScriptDebug = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int, nint, int, int>)&ControlScriptDebug,
            DisableScriptDebug = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int>)&DisableScriptDebug,
            IsScriptDebugActive = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int>)&IsScriptDebugActive,
            DispatchEvent = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int, ulong, ulong, int>)&DispatchEvent,
            InvokeScriptFunctionV2 = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, nint, int, nint, int, nint, int>)&InvokeScriptFunctionV2,
            ReloadScript = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, nint, int, int>)&ReloadScript,
            PrepareScriptReload = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, nint, int, nint, int, int>)&PrepareScriptReload,
            CommitScriptReload = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int, int>)&CommitScriptReload,
            AbortScriptReload = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int, int>)&AbortScriptReload,
            FinalizeScriptReload = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int, int>)&FinalizeScriptReload,
            PrepareStaticLibraryReload = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, int, nint, int, int>)&PrepareStaticLibraryReload,
            CommitStaticLibraryReload = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, int, nint, int, int, int>)&CommitStaticLibraryReload,
            AbortStaticLibraryReload = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, int, nint, int, int, int>)&AbortStaticLibraryReload,
            FinalizeStaticLibraryReload = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, int, nint, int, int, int>)&FinalizeStaticLibraryReload,
            DestroyScript = (nint)(delegate* unmanaged[Cdecl]<ulong, ulong, int>)&DestroyScript,
            GetScriptCount = (nint)(delegate* unmanaged[Cdecl]<ulong, int>)&GetScriptCount,
            GetInvocationMetrics = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, nint, int>)&GetInvocationMetrics,
            GetLastError = (nint)(delegate* unmanaged[Cdecl]<ulong, nint, int, int>)&GetLastError,
            HasConstruction = (nint)(delegate* unmanaged[Cdecl]<byte*, int, byte*, int, byte*, int, int>)&HasConstruction,
            ConstructScript = (nint)(delegate* unmanaged[Cdecl]<nint, nint, nint, ulong, int, byte*, int, byte*, int, byte*, int, int>)&ConstructScript,
        };
        return (int)UnrealWorldManagedEntryStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int CreateWorld(ulong worldId, nint context, nint hostApi)
    {
        _ = ProgramLoaderPrewarm.Start();
        ClearBoundaryFailure(worldId);
        if (worldId == 0 || context == nint.Zero || hostApi == nint.Zero)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }

        WorldEntry entry;
        try
        {
            entry = new WorldEntry(worldId, context, hostApi);
        }
        catch (InvalidOperationException)
        {
            return (int)UnrealWorldManagedEntryStatus.NativeContextUnavailable;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(CreateWorld), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }

        if (Worlds.TryAdd(worldId, entry))
        {
            return (int)UnrealWorldManagedEntryStatus.Success;
        }

        entry.Dispose();
        return (int)UnrealWorldManagedEntryStatus.DuplicateWorld;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int DestroyWorld(ulong worldId)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryRemove(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }

        try
        {
            entry.Dispose();
            return (int)UnrealWorldManagedEntryStatus.Success;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(DestroyWorld), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int GetWorldCount() => Worlds.Count;

    /// <summary>
    /// Forces a diagnostic collection and returns retired collectible script
    /// contexts that remain alive. Production flow never depends on this call;
    /// lifecycle soak tests use it to turn unload intent into observable proof.
    /// </summary>
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int CollectRetiredLoadContexts() => CollectRetiredLoadContextsCore();

    internal static int CollectRetiredLoadContextsForTests() => CollectRetiredLoadContextsCore();

    private static int CollectRetiredLoadContextsCore()
    {
        for (int pass = 0; pass < 3; ++pass)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
        GC.Collect();

        lock (LifecycleDiagnosticsGate)
        {
            RetiredLoadContexts.RemoveAll(static reference => !reference.IsAlive);
            return RetiredLoadContexts.Count;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int CreateScript(
        ulong worldId,
        ulong instanceId,
        ulong host,
        ulong target,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength)
    {
        ClearBoundaryFailure(worldId);
        if (instanceId == 0 || host == 0 || target == 0)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }

        try
        {
            return (int)entry.CreateScript(
                instanceId,
                new UnrealObjectHandle(host),
                new UnrealObjectHandle(target),
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength),
                UnrealBlueprintOverrideActivationContract.Empty);
        }
        catch (UnrealBlueprintOverrideActivationException exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(CreateScript), exception);
            return (int)UnrealWorldManagedEntryStatus.ScriptContractMismatch;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(CreateScript), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    /// <summary>
    /// Optional v0.1 creation boundary. Native generated Blueprint classes use
    /// this entry when they have a persisted inherited-event contract. The
    /// legacy CreateScript export remains available for old callers, but it
    /// passes an explicit empty contract and therefore cannot bypass validation.
    /// </summary>
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int CreateScriptWithBlueprintContract(
        ulong worldId,
        ulong instanceId,
        ulong host,
        ulong target,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength,
        nint contractData,
        int contractLength)
    {
        ClearBoundaryFailure(worldId);
        if (instanceId == 0 || host == 0 || target == 0 ||
            contractData == nint.Zero ||
            contractLength <= 0 ||
            contractLength > UnrealBlueprintOverrideActivationContract.MaximumUtf8Bytes)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }

        try
        {
            UnrealBlueprintOverrideActivationContract contract =
                UnrealBlueprintOverrideActivationContract.Parse(
                    ReadUtf8(contractData, contractLength));
            return (int)entry.CreateScript(
                instanceId,
                new UnrealObjectHandle(host),
                new UnrealObjectHandle(target),
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength),
                contract);
        }
        catch (UnrealBlueprintOverrideActivationException exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(CreateScriptWithBlueprintContract),
                exception);
            return (int)UnrealWorldManagedEntryStatus.ScriptContractMismatch;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(CreateScriptWithBlueprintContract),
                exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int TickScript(ulong worldId, ulong instanceId, float deltaSeconds)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.TickScript(instanceId, deltaSeconds);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(TickScript), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int ConfigureScriptDebug(
        ulong worldId,
        ulong instanceId,
        nint configurationData,
        int configurationLength)
    {
        ClearBoundaryFailure(worldId);
        if (instanceId == 0 || configurationData == nint.Zero || configurationLength <= 0)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.ConfigureScriptDebug(
                instanceId,
                ReadUtf8(configurationData, configurationLength));
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(ConfigureScriptDebug), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int BeginScriptDebugTick(
        ulong worldId,
        ulong instanceId,
        float deltaSeconds)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.BeginScriptDebugTick(instanceId, deltaSeconds);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(BeginScriptDebugTick), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static unsafe int GetScriptDebugState(
        ulong worldId,
        ulong instanceId,
        nint buffer,
        int bufferCapacity)
    {
        if (worldId == 0 || instanceId == 0 || bufferCapacity < 0 ||
            !Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return 0;
        }
        try
        {
            string? json = entry.GetScriptDebugState(instanceId);
            if (string.IsNullOrEmpty(json))
            {
                return 0;
            }
            int requiredBytes = Encoding.UTF8.GetByteCount(json);
            if (buffer == nint.Zero || bufferCapacity <= requiredBytes)
            {
                return requiredBytes;
            }
            var destination = new Span<byte>((void*)buffer, bufferCapacity);
            int written = Encoding.UTF8.GetBytes(json, destination);
            destination[written] = 0;
            return written;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(GetScriptDebugState), exception);
            return 0;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static unsafe int GetScriptReloadState(
        ulong worldId,
        ulong instanceId,
        nint buffer,
        int bufferCapacity)
    {
        if (worldId == 0 || instanceId == 0 || bufferCapacity < 0 ||
            !Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return 0;
        }
        try
        {
            string? json = entry.GetScriptReloadState(instanceId);
            if (string.IsNullOrEmpty(json))
            {
                return 0;
            }
            int requiredBytes = Encoding.UTF8.GetByteCount(json);
            if (buffer == nint.Zero || bufferCapacity <= requiredBytes)
            {
                return requiredBytes;
            }
            var destination = new Span<byte>((void*)buffer, bufferCapacity);
            int written = Encoding.UTF8.GetBytes(json, destination);
            destination[written] = 0;
            return written;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(GetScriptReloadState), exception);
            return 0;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int SetScriptProfilerEnabled(
        ulong worldId,
        ulong instanceId,
        int enabled)
    {
        ClearBoundaryFailure(worldId);
        if (worldId == 0 || instanceId == 0 || enabled is < 0 or > 1 ||
            !Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        try
        {
            return (int)entry.SetScriptProfilerEnabled(instanceId, enabled != 0);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(SetScriptProfilerEnabled),
                exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static unsafe int GetScriptProfilerTrace(
        ulong worldId,
        ulong instanceId,
        nint buffer,
        int bufferCapacity)
    {
        if (worldId == 0 || instanceId == 0 || bufferCapacity < 0 ||
            !Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return 0;
        }
        try
        {
            string? json = entry.GetScriptProfilerTrace(instanceId);
            if (string.IsNullOrEmpty(json))
            {
                return 0;
            }
            int requiredBytes = Encoding.UTF8.GetByteCount(json);
            if (buffer == nint.Zero || bufferCapacity <= requiredBytes)
            {
                return requiredBytes;
            }
            var destination = new Span<byte>((void*)buffer, bufferCapacity);
            int written = Encoding.UTF8.GetBytes(json, destination);
            destination[written] = 0;
            return written;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(GetScriptProfilerTrace),
                exception);
            return 0;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int ControlScriptDebug(
        ulong worldId,
        ulong instanceId,
        int control,
        nint pauseIdData,
        int pauseIdLength)
    {
        ClearBoundaryFailure(worldId);
        if (instanceId == 0 || !Enum.IsDefined((UnrealWorldDebugControl)control) ||
            (control != (int)UnrealWorldDebugControl.Pause &&
             (pauseIdData == nint.Zero || pauseIdLength <= 0)))
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.ControlScriptDebug(
                instanceId,
                (UnrealWorldDebugControl)control,
                pauseIdLength > 0 ? ReadUtf8(pauseIdData, pauseIdLength) : null);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(ControlScriptDebug), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int DisableScriptDebug(ulong worldId, ulong instanceId)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.DisableScriptDebug(instanceId);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(DisableScriptDebug), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int IsScriptDebugActive(ulong worldId, ulong instanceId)
    {
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return -(int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        return entry.IsScriptDebugActive(instanceId);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int DispatchEvent(
        ulong worldId,
        ulong instanceId,
        int eventKind,
        ulong source,
        ulong argument)
    {
        ClearBoundaryFailure(worldId);
        if (instanceId == 0 || source == 0 ||
            !Enum.IsDefined((UnrealScriptEventKind)eventKind))
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.DispatchEvent(
                instanceId,
                new UnrealScriptEvent(
                    (UnrealScriptEventKind)eventKind,
                    new UnrealObjectHandle(source),
                    new UnrealObjectHandle(argument)));
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(DispatchEvent), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int InvokeScriptFunctionV2(
        ulong worldId,
        ulong instanceId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength,
        nint functionNameData,
        int functionNameLength,
        nint frameAddress)
    {
        ClearBoundaryFailure(worldId);
        bool staticCall = instanceId == 0;
        if (functionNameData == 0 || functionNameLength is <= 0 or > 1024 ||
            frameAddress == 0 ||
            (staticCall && (assemblyPathData == 0 || assemblyPathLength is <= 0 or > 32768 ||
                typeNameData == 0 || typeNameLength is <= 0 or > 4096)))
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            string functionName = ReadUtf8(functionNameData, functionNameLength);
            return (int)(staticCall
                ? entry.InvokeStaticFunctionV2(
                    ReadUtf8(assemblyPathData, assemblyPathLength),
                    ReadUtf8(typeNameData, typeNameLength),
                    functionName,
                    frameAddress)
                : entry.InvokeFunctionV2(
                    instanceId,
                    functionName,
                    frameAddress));
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(InvokeScriptFunctionV2), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int ReloadScript(
        ulong worldId,
        ulong instanceId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return -(int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            int generation = entry.ReloadScript(
                instanceId,
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength));
            return generation > 0
                ? generation
                : -(int)UnrealWorldManagedEntryStatus.ScriptNotFound;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(ReloadScript), exception);
            return -(int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int PrepareScriptReload(
        ulong worldId,
        ulong instanceId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return -(int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            int generation = entry.PrepareScriptReload(
                instanceId,
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength));
            return generation > 0
                ? generation
                : -(int)UnrealWorldManagedEntryStatus.ScriptNotFound;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(PrepareScriptReload),
                exception);
            return -(int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int CommitScriptReload(
        ulong worldId,
        ulong instanceId,
        int candidateGeneration)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return -(int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            int generation = entry.CommitScriptReload(instanceId, candidateGeneration);
            return generation > 0
                ? generation
                : -(int)UnrealWorldManagedEntryStatus.ScriptNotFound;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(CommitScriptReload),
                exception);
            return -(int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int AbortScriptReload(
        ulong worldId,
        ulong instanceId,
        int candidateGeneration)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.AbortScriptReload(instanceId, candidateGeneration);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(AbortScriptReload),
                exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int FinalizeScriptReload(
        ulong worldId,
        ulong instanceId,
        int candidateGeneration)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.FinalizeScriptReload(instanceId, candidateGeneration);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(
                worldId,
                instanceId,
                nameof(FinalizeScriptReload),
                exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int PrepareStaticLibraryReload(
        ulong worldId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength)
    {
        ClearBoundaryFailure(worldId);
        if (assemblyPathData == 0 || assemblyPathLength is <= 0 or > 32768 ||
            typeNameData == 0 || typeNameLength is <= 0 or > 4096)
        {
            return -(int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return -(int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return entry.PrepareStaticLibraryReload(
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength));
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(PrepareStaticLibraryReload), exception);
            return -(int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int CommitStaticLibraryReload(
        ulong worldId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength,
        int candidateGeneration)
    {
        ClearBoundaryFailure(worldId);
        if (assemblyPathData == 0 || assemblyPathLength is <= 0 or > 32768 ||
            typeNameData == 0 || typeNameLength is <= 0 or > 4096 || candidateGeneration <= 0)
        {
            return -(int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return -(int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return entry.CommitStaticLibraryReload(
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength),
                candidateGeneration);
        }
        catch (KeyNotFoundException exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(CommitStaticLibraryReload), exception);
            return -(int)UnrealWorldManagedEntryStatus.ScriptNotFound;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(CommitStaticLibraryReload), exception);
            return -(int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int AbortStaticLibraryReload(
        ulong worldId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength,
        int candidateGeneration)
    {
        ClearBoundaryFailure(worldId);
        if (assemblyPathData == 0 || assemblyPathLength is <= 0 or > 32768 ||
            typeNameData == 0 || typeNameLength is <= 0 or > 4096 || candidateGeneration <= 0)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            entry.AbortStaticLibraryReload(
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength),
                candidateGeneration);
            return (int)UnrealWorldManagedEntryStatus.Success;
        }
        catch (KeyNotFoundException exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(AbortStaticLibraryReload), exception);
            return (int)UnrealWorldManagedEntryStatus.ScriptNotFound;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(AbortStaticLibraryReload), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int FinalizeStaticLibraryReload(
        ulong worldId,
        nint assemblyPathData,
        int assemblyPathLength,
        nint typeNameData,
        int typeNameLength,
        int candidateGeneration)
    {
        ClearBoundaryFailure(worldId);
        if (assemblyPathData == 0 || assemblyPathLength is <= 0 or > 32768 ||
            typeNameData == 0 || typeNameLength is <= 0 or > 4096 || candidateGeneration <= 0)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            entry.FinalizeStaticLibraryReload(
                ReadUtf8(assemblyPathData, assemblyPathLength),
                ReadUtf8(typeNameData, typeNameLength),
                candidateGeneration);
            return (int)UnrealWorldManagedEntryStatus.Success;
        }
        catch (KeyNotFoundException exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(FinalizeStaticLibraryReload), exception);
            return (int)UnrealWorldManagedEntryStatus.ScriptNotFound;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(FinalizeStaticLibraryReload), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int DestroyScript(ulong worldId, ulong instanceId)
    {
        ClearBoundaryFailure(worldId);
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            return (int)entry.DestroyScript(instanceId);
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, instanceId, nameof(DestroyScript), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int GetScriptCount(ulong worldId)
        => Worlds.TryGetValue(worldId, out WorldEntry? entry)
            ? entry.ScriptCount
            : -(int)UnrealWorldManagedEntryStatus.WorldNotFound;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int GetInvocationMetrics(
        ulong worldId,
        nint callFrameInvocationCount,
        nint legacyInvocationCount)
    {
        ClearBoundaryFailure(worldId);
        if (callFrameInvocationCount == nint.Zero || legacyInvocationCount == nint.Zero)
        {
            return (int)UnrealWorldManagedEntryStatus.InvalidArgument;
        }
        if (!Worlds.TryGetValue(worldId, out WorldEntry? entry))
        {
            return (int)UnrealWorldManagedEntryStatus.WorldNotFound;
        }
        try
        {
            entry.GetInvocationMetrics(out long callFrame, out long legacy);
            Marshal.WriteInt64(callFrameInvocationCount, callFrame);
            Marshal.WriteInt64(legacyInvocationCount, legacy);
            return (int)UnrealWorldManagedEntryStatus.Success;
        }
        catch (Exception exception)
        {
            ReportBoundaryFailure(worldId, 0, nameof(GetInvocationMetrics), exception);
            return (int)UnrealWorldManagedEntryStatus.InternalFailure;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static unsafe int GetLastError(
        ulong worldId,
        nint buffer,
        int bufferCapacity)
    {
        if (worldId == 0 || bufferCapacity < 0 ||
            !BoundaryErrors.TryGetValue(worldId, out string? message))
        {
            return 0;
        }

        int requiredBytes = Encoding.UTF8.GetByteCount(message);
        if (buffer == nint.Zero || bufferCapacity <= requiredBytes)
        {
            return requiredBytes;
        }

        var destination = new Span<byte>((void*)buffer, bufferCapacity);
        int written = Encoding.UTF8.GetBytes(message, destination);
        destination[written] = 0;
        BoundaryErrors.TryRemove(worldId, out _);
        return written;
    }

    private static string ReadUtf8(nint data, int length)
    {
        if (length <= 0 || data == nint.Zero)
        {
            throw new ArgumentException("A non-empty UTF-8 slice is required.");
        }
        return Marshal.PtrToStringUTF8(data, length) ??
            throw new InvalidOperationException("The UTF-8 slice could not be decoded.");
    }

    private static void ClearBoundaryFailure(ulong worldId)
    {
        if (worldId != 0)
        {
            BoundaryErrors.TryRemove(worldId, out _);
        }
    }

    private static void ReportBoundaryFailure(
        ulong worldId,
        ulong instanceId,
        string operation,
        Exception exception)
    {
        _ = CaptureBoundaryFailure(worldId, instanceId, operation, exception);
    }

    private static string CaptureBoundaryFailure(
        ulong worldId,
        ulong instanceId,
        string operation,
        Exception exception)
    {
        UnrealRuntimeDiagnosticContext? diagnosticContext = null;
        if (worldId != 0 && instanceId != 0 &&
            Worlds.TryGetValue(worldId, out WorldEntry? world))
        {
            diagnosticContext = world.TryGetDiagnosticContext(instanceId);
        }
        string detail = UnrealRuntimeDiagnosticBuilder.CreateJson(
            worldId,
            instanceId,
            operation,
            exception,
            diagnosticContext);
        if (worldId != 0)
        {
            BoundaryErrors[worldId] = detail;
        }
        string message = $"[{DateTimeOffset.UtcNow:O}] {detail}{Environment.NewLine}";
        Console.Error.WriteLine(message);
        string? diagnosticPath = Environment.GetEnvironmentVariable(
            "FINARE_MANAGED_DIAGNOSTIC_PATH");
        if (string.IsNullOrWhiteSpace(diagnosticPath))
        {
            return detail;
        }
        try
        {
            File.AppendAllText(Path.GetFullPath(diagnosticPath), message);
        }
        catch
        {
            // Boundary reporting must never replace the original host status.
        }
        return detail;
    }

}
