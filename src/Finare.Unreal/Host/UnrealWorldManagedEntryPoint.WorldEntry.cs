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
    private sealed class WorldEntry : IDisposable
    {
        private readonly object _gate = new();
        private readonly ulong _worldId;
        private readonly InProcessUnrealNativeInvocationTransport _transport;
        private readonly Dictionary<ulong, ManagedScriptInstance> _scripts = [];
        private readonly Dictionary<string, ManagedStaticLibrary> _staticLibraries =
            new(StringComparer.Ordinal);
        private bool _disposed;

        public WorldEntry(ulong worldId, nint context, nint hostApi)
        {
            _worldId = worldId;
            _transport = new InProcessUnrealNativeInvocationTransport(
                context,
                hostApi);
            Bridge = new NativeUnrealInvocationBridge(_transport, worldId);
        }

        public NativeUnrealInvocationBridge Bridge { get; }

        public int ScriptCount
        {
            get
            {
                lock (_gate)
                {
                    return _scripts.Count;
                }
            }
        }

        public void GetInvocationMetrics(out long callFrame, out long legacy)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                IUnrealInvocationMetrics metrics = Bridge;
                callFrame = metrics.CallFrameInvocationCount;
                legacy = metrics.LegacyInvocationCount;
            }
        }

        public UnrealRuntimeDiagnosticContext? TryGetDiagnosticContext(ulong instanceId)
        {
            lock (_gate)
            {
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.GetDiagnosticContext()
                    : null;
            }
        }

        public UnrealWorldManagedEntryStatus CreateScript(
            ulong instanceId,
            UnrealObjectHandle host,
            UnrealObjectHandle target,
            string assemblyPath,
            string typeName,
            UnrealBlueprintOverrideActivationContract expectedBlueprintOverrideContract)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (_scripts.ContainsKey(instanceId))
                {
                    return UnrealWorldManagedEntryStatus.DuplicateScript;
                }

                ManagedScriptInstance script = ManagedScriptInstance.Create(
                    _worldId,
                    instanceId,
                    Bridge,
                    host,
                    target,
                    assemblyPath,
                    typeName,
                    expectedBlueprintOverrideContract);
                try
                {
                    script.Start();
                }
                catch
                {
                    script.Dispose();
                    throw;
                }
                _scripts.Add(instanceId, script);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public UnrealWorldManagedEntryStatus TickScript(
            ulong instanceId,
            float deltaSeconds)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                if (script.ConsumePendingEventFailure() is { } pendingEventFailure)
                {
                    ReportBoundaryFailure(
                        _worldId,
                        instanceId,
                        nameof(TickScript),
                        pendingEventFailure);
                    return UnrealWorldManagedEntryStatus.InternalFailure;
                }
                script.Tick(deltaSeconds);
                if (script.ConsumePendingEventFailure() is { } eventFailure)
                {
                    ReportBoundaryFailure(
                        _worldId,
                        instanceId,
                        nameof(TickScript),
                        eventFailure);
                    return UnrealWorldManagedEntryStatus.InternalFailure;
                }
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public UnrealWorldManagedEntryStatus ConfigureScriptDebug(
            ulong instanceId,
            string configurationJson)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.ConfigureDebug(configurationJson);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public UnrealWorldManagedEntryStatus BeginScriptDebugTick(
            ulong instanceId,
            float deltaSeconds)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                if (!script.IsDebugConfigured)
                {
                    return UnrealWorldManagedEntryStatus.DebugNotConfigured;
                }
                if (script.IsDebugActive)
                {
                    return UnrealWorldManagedEntryStatus.DebugExecutionBusy;
                }
                script.BeginDebugTick(deltaSeconds);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public string? GetScriptDebugState(ulong instanceId)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.GetDebugState()
                    : null;
            }
        }

        public string? GetScriptReloadState(ulong instanceId)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.GetReloadState()
                    : null;
            }
        }

        public UnrealWorldManagedEntryStatus SetScriptProfilerEnabled(
            ulong instanceId,
            bool enabled)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.SetProfilerEnabled(enabled);
                Bridge.SetProfilerEnabled(
                    _scripts.Values.Any(static candidate => candidate.IsProfilerEnabled));
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public string? GetScriptProfilerTrace(ulong instanceId)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.GetProfilerTrace()
                    : null;
            }
        }

        public UnrealWorldManagedEntryStatus ControlScriptDebug(
            ulong instanceId,
            UnrealWorldDebugControl control,
            string? pauseId)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                if (!script.IsDebugConfigured)
                {
                    return UnrealWorldManagedEntryStatus.DebugNotConfigured;
                }
                script.ControlDebug(control, pauseId);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public UnrealWorldManagedEntryStatus DisableScriptDebug(ulong instanceId)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.DisableDebug();
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public int IsScriptDebugActive(ulong instanceId)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return !_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? -(int)UnrealWorldManagedEntryStatus.ScriptNotFound
                    : script.IsDebugActive ? 1 : 0;
            }
        }

        public UnrealWorldManagedEntryStatus DispatchEvent(
            ulong instanceId,
            UnrealScriptEvent scriptEvent)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.DispatchEvent(scriptEvent);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        internal UnrealWorldManagedEntryStatus InvokeManagedFunction(
            ulong instanceId,
            string functionName,
            nint frameAddress)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.InvokeManagedFunction(functionName, frameAddress);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        internal UnrealWorldManagedEntryStatus InvokeStaticFunction(
            string assemblyPath,
            string typeName,
            string functionName,
            nint frameAddress)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                string fullAssemblyPath = Path.GetFullPath(assemblyPath);
                string key = fullAssemblyPath + "\0" + typeName;
                if (!_staticLibraries.TryGetValue(key, out ManagedStaticLibrary? library))
                {
                    library = ManagedStaticLibrary.Create(
                        _worldId,
                        fullAssemblyPath,
                        typeName, Bridge);
                    _staticLibraries.Add(key, library);
                }
                library.Invoke(functionName, frameAddress);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        internal int PrepareStaticLibraryReload(string assemblyPath, string typeName)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                string key = GetStaticLibraryKey(assemblyPath, typeName);
                return _staticLibraries.TryGetValue(key, out ManagedStaticLibrary? library)
                    ? library.PrepareReload()
                    : 0;
            }
        }

        internal int CommitStaticLibraryReload(
            string assemblyPath,
            string typeName,
            int candidateGeneration)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                string key = GetStaticLibraryKey(assemblyPath, typeName);
                return RequireStaticLibrary(key).CommitPreparedReload(candidateGeneration);
            }
        }

        internal void AbortStaticLibraryReload(
            string assemblyPath,
            string typeName,
            int candidateGeneration)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                string key = GetStaticLibraryKey(assemblyPath, typeName);
                RequireStaticLibrary(key).AbortPreparedReload(candidateGeneration);
            }
        }

        internal void FinalizeStaticLibraryReload(
            string assemblyPath,
            string typeName,
            int candidateGeneration)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                string key = GetStaticLibraryKey(assemblyPath, typeName);
                RequireStaticLibrary(key).FinalizePreparedReload(candidateGeneration);
            }
        }

        private static string GetStaticLibraryKey(string assemblyPath, string typeName) =>
            Path.GetFullPath(assemblyPath) + "\0" + typeName;

        private ManagedStaticLibrary RequireStaticLibrary(string key) =>
            _staticLibraries.TryGetValue(key, out ManagedStaticLibrary? library)
                ? library
                : throw new KeyNotFoundException(
                    "The managed static library cache slot is not loaded for this World.");

        public int ReloadScript(
            ulong instanceId,
            string assemblyPath,
            string typeName)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.Reload(assemblyPath, typeName)
                    : 0;
            }
        }

        public int PrepareScriptReload(
            ulong instanceId,
            string assemblyPath,
            string typeName)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.PrepareReload(assemblyPath, typeName)
                    : 0;
            }
        }

        public int CommitScriptReload(ulong instanceId, int candidateGeneration)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                return _scripts.TryGetValue(instanceId, out ManagedScriptInstance? script)
                    ? script.CommitPreparedReload(candidateGeneration)
                    : 0;
            }
        }

        public UnrealWorldManagedEntryStatus AbortScriptReload(
            ulong instanceId,
            int candidateGeneration)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.AbortPreparedReload(candidateGeneration);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public UnrealWorldManagedEntryStatus FinalizeScriptReload(
            ulong instanceId,
            int candidateGeneration)
        {
            lock (_gate)
            {
                ObjectDisposedException.ThrowIf(_disposed, this);
                if (!_scripts.TryGetValue(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.FinalizePreparedReload(candidateGeneration);
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public UnrealWorldManagedEntryStatus DestroyScript(ulong instanceId)
        {
            lock (_gate)
            {
                if (!_scripts.Remove(instanceId, out ManagedScriptInstance? script))
                {
                    return UnrealWorldManagedEntryStatus.ScriptNotFound;
                }
                script.Dispose();
                Bridge.SetProfilerEnabled(
                    _scripts.Values.Any(static candidate => candidate.IsProfilerEnabled));
                return UnrealWorldManagedEntryStatus.Success;
            }
        }

        public void Dispose()
        {
            lock (_gate)
            {
                if (_disposed)
                {
                    return;
                }
                _disposed = true;
                List<Exception>? failures = null;
                foreach (ManagedScriptInstance script in _scripts.Values)
                {
                    try
                    {
                        script.Dispose();
                    }
                    catch (Exception exception)
                    {
                        (failures ??= []).Add(exception);
                    }
                }
                _scripts.Clear();
                foreach (ManagedStaticLibrary library in _staticLibraries.Values)
                {
                    try
                    {
                        library.Dispose();
                    }
                    catch (Exception exception)
                    {
                        (failures ??= []).Add(exception);
                    }
                }
                _staticLibraries.Clear();
                Bridge.SetProfilerEnabled(false);
                _transport.Dispose();
                if (failures is not null)
                {
                    throw new AggregateException(
                        "One or more managed scripts failed during World teardown.",
                        failures);
                }
            }
        }
    }

}
