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
    internal sealed class ManagedStaticLibrary : IDisposable
    {
        private readonly ulong _worldId;
        private readonly string _assemblyPath;
        private readonly string _typeName;
        private readonly IUnrealInvocationBridge? _bridge;
        private StaticLibraryGeneration? _current;
        private PreparedStaticLibraryReload? _preparedReload;
        private int _nextGeneration;
        private bool _disposed;

        private ManagedStaticLibrary(
            ulong worldId,
            string assemblyPath,
            string typeName,
            StaticLibraryGeneration current,
            IUnrealInvocationBridge? bridge)
        {
            _worldId = worldId;
            _assemblyPath = assemblyPath;
            _typeName = typeName;
            _current = current;
            _bridge = bridge;
            _nextGeneration = checked(current.Generation + 1);
        }

        public static ManagedStaticLibrary Create(
            ulong worldId,
            string assemblyPath,
            string typeName,
            IUnrealInvocationBridge? bridge = null)
        {
            string fullAssemblyPath = Path.GetFullPath(assemblyPath);
            StaticLibraryGeneration current = LoadGeneration(
                worldId,
                fullAssemblyPath,
                typeName,
                generation: 1, bridge);
            return new ManagedStaticLibrary(
                worldId,
                fullAssemblyPath,
                typeName,
                current, bridge);
        }

        public void Invoke(string functionName, nint frameAddress)
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            var current = _current ?? throw new ObjectDisposedException(nameof(ManagedStaticLibrary));
            current.Functions.Invoke(target: null, functionName, frameAddress, current.Bridge);
        }

        internal int PrepareReload()
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            if (_preparedReload is not null)
            {
                throw new InvalidOperationException(
                    "A managed static library reload candidate is already prepared.");
            }

            int candidateGeneration = _nextGeneration;
            _nextGeneration = checked(_nextGeneration + 1);
            StaticLibraryGeneration candidate = LoadGeneration(
                _worldId,
                _assemblyPath,
                _typeName,
                candidateGeneration, _bridge);
            try
            {
                ValidateCompatible(
                    _current ?? throw new ObjectDisposedException(nameof(ManagedStaticLibrary)),
                    candidate);
                _preparedReload = new PreparedStaticLibraryReload(candidate);
                return candidateGeneration;
            }
            catch
            {
                candidate.Dispose();
                throw;
            }
        }

        internal int CommitPreparedReload(int candidateGeneration)
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            PreparedStaticLibraryReload prepared = RequirePreparedReload(candidateGeneration);
            if (prepared.IsCommitted)
            {
                return prepared.Candidate.Generation;
            }

            prepared.Previous = _current ??
                throw new ObjectDisposedException(nameof(ManagedStaticLibrary));
            _current = prepared.Candidate;
            prepared.IsCommitted = true;
            return prepared.Candidate.Generation;
        }

        internal void AbortPreparedReload(int candidateGeneration)
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            PreparedStaticLibraryReload prepared = RequirePreparedReload(candidateGeneration);
            if (prepared.IsCommitted)
            {
                _current = prepared.Previous ??
                    throw new InvalidOperationException(
                        "A committed static library reload has no retained previous generation.");
            }

            _preparedReload = null;
            prepared.Candidate.Dispose();
        }

        internal void FinalizePreparedReload(int candidateGeneration)
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            PreparedStaticLibraryReload prepared = RequirePreparedReload(candidateGeneration);
            if (!prepared.IsCommitted)
            {
                throw new InvalidOperationException(
                    "A managed static library reload candidate must be committed before finalization.");
            }

            _preparedReload = null;
            prepared.Previous?.Dispose();
        }

        internal IReadOnlyList<WeakReference> GetLoadContextReferencesForTests()
        {
            var references = new List<WeakReference>();
            if (_current is not null)
            {
                references.Add(new WeakReference(_current.LoadContext));
            }
            if (_preparedReload is not null)
            {
                references.Add(new WeakReference(_preparedReload.Candidate.LoadContext));
                if (_preparedReload.Previous is not null)
                {
                    references.Add(new WeakReference(_preparedReload.Previous.LoadContext));
                }
            }
            return references;
        }

        public void Dispose()
        {
            if (_disposed)
            {
                return;
            }
            _disposed = true;
            PreparedStaticLibraryReload? prepared = _preparedReload;
            _preparedReload = null;
            StaticLibraryGeneration? current = _current;
            _current = null;
            List<Exception>? failures = null;
            try
            {
                prepared?.Candidate.Dispose();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            try
            {
                prepared?.Previous?.Dispose();
                if (prepared is not null)
                {
                    prepared.Previous = null;
                }
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            try
            {
                current?.Dispose();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            if (failures is not null)
            {
                throw new AggregateException(
                    "One or more static library generations failed during World teardown.",
                    failures);
            }
        }

        private PreparedStaticLibraryReload RequirePreparedReload(int candidateGeneration)
        {
            PreparedStaticLibraryReload prepared = _preparedReload ??
                throw new InvalidOperationException(
                    "No managed static library reload candidate is prepared.");
            if (candidateGeneration <= 0 ||
                prepared.Candidate.Generation != candidateGeneration)
            {
                throw new InvalidOperationException(
                    $"Prepared static library reload token '{candidateGeneration}' does not match " +
                    $"candidate generation '{prepared.Candidate.Generation}'.");
            }
            return prepared;
        }

        private static StaticLibraryGeneration LoadGeneration(
            ulong worldId,
            string assemblyPath,
            string typeName,
            int generation, IUnrealInvocationBridge? bridge)
        {
            var loadContext = new ScriptAssemblyLoadContext(
                worldId,
                instanceId: 0,
                generation,
                assemblyPath);
            try
            {
                Assembly assembly = loadContext.LoadMainAssembly();
                loadContext.ValidateEntryType(assembly, typeName);
                Type type = assembly.GetType(typeName, throwOnError: true)!;
                ValidateStaticLibraryType(type, typeName);
                UnrealManagedFunctionDispatcherV2 functions =
                    UnrealManagedFunctionDispatcherV2.Create(type, staticOnly: true);
                return new StaticLibraryGeneration(generation, loadContext, functions,
                    bridge is null ? null : new UnrealGenerationInvocationBridge(bridge));
            }
            catch
            {
                RetireLoadContext(loadContext);
                throw;
            }
        }

        private static void ValidateStaticLibraryType(Type type, string typeName)
        {
            UnrealScriptClassAttribute? scriptClass =
                type.GetCustomAttribute<UnrealScriptClassAttribute>(inherit: false);
            if (!type.IsAbstract || !type.IsSealed ||
                scriptClass?.Kind != UnrealScriptClassKind.BlueprintFunctionLibrary)
            {
                throw new InvalidOperationException(
                    $"Managed static library '{typeName}' must be a static class marked " +
                    $"[{nameof(UnrealScriptClassAttribute)}({nameof(UnrealScriptClassKind.BlueprintFunctionLibrary)})].");
            }
        }

        private static void ValidateCompatible(
            StaticLibraryGeneration previous,
            StaticLibraryGeneration candidate)
        {
            foreach ((string functionName, UnrealManagedFunctionDispatcherV2.UnrealManagedFunctionSignature signature) in
                     previous.Functions.Signatures)
            {
                if (!candidate.Functions.Signatures.TryGetValue(
                        functionName,
                        out UnrealManagedFunctionDispatcherV2.UnrealManagedFunctionSignature? candidateSignature))
                {
                    throw new InvalidOperationException(
                        $"Static library reload removes callable function '{functionName}'.");
                }
                if (!string.Equals(
                        signature.Canonical,
                        candidateSignature.Canonical,
                        StringComparison.Ordinal))
                {
                    throw new InvalidOperationException(
                        $"Static library reload changes callable function '{functionName}' signature.");
                }
            }
        }

        private sealed class PreparedStaticLibraryReload(StaticLibraryGeneration candidate)
        {
            public StaticLibraryGeneration Candidate { get; } = candidate;

            public StaticLibraryGeneration? Previous { get; set; }

            public bool IsCommitted { get; set; }
        }

        private sealed class StaticLibraryGeneration(
            int generation,
            ScriptAssemblyLoadContext loadContext,
            UnrealManagedFunctionDispatcherV2 functions,
            UnrealGenerationInvocationBridge? bridge) : IDisposable
        {
            private bool _disposed;

            public int Generation { get; } = generation;

            public ScriptAssemblyLoadContext LoadContext { get; } = loadContext;

            public UnrealManagedFunctionDispatcherV2 Functions { get; } = functions;
            public UnrealGenerationInvocationBridge? Bridge { get; } = bridge;

            public void Dispose()
            {
                if (_disposed)
                {
                    return;
                }
                _disposed = true;
                try { Bridge?.Dispose(); }
                finally { RetireLoadContext(LoadContext); }
            }
        }
    }

    private sealed record ScriptGeneration(
        int Generation,
        ScriptAssemblyLoadContext LoadContext,
        IUnrealManagedScript Script,
        UnrealGenerationInvocationBridge Bridge,
        UnrealManagedFunctionDispatcherV2 FunctionsV2,
        IReadOnlyDictionary<string, UnrealBlueprintOverrideRoute> BlueprintOverrides,
        CoreClrGenerationPrewarmOperation Prewarm) : IDisposable
    {
        private bool _disposed;

        public void Dispose()
        {
            if (_disposed)
            {
                return;
            }
            _disposed = true;
            List<Exception>? failures = null;
            try
            {
                Prewarm.Cancel();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            try
            {
                Bridge.Dispose();
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            try
            {
                RetireLoadContext(LoadContext);
            }
            catch (Exception exception)
            {
                (failures ??= []).Add(exception);
            }
            if (failures is not null)
            {
                throw new AggregateException(
                    "The managed script generation did not retire cleanly.",
                    failures);
            }
        }
    }

    private sealed class ScriptAssemblyLoadContext : AssemblyLoadContext
    {
        private readonly AssemblyDependencyResolver? _resolver;
        private readonly string _programPath;
        private readonly string _programDirectory;
        private readonly FinareChunk? _chunk;
        private readonly FinareRuntimeManifest? _manifest;
        private readonly FinareRuntimeDependencyManifest? _dependencies;
        private readonly FinareManagedDependencyCache _dependencyCache;

        public ScriptAssemblyLoadContext(
            ulong worldId,
            ulong instanceId,
            int generation,
            string programPath,
            FinareManagedDependencyCache? dependencyCache = null)
            : base(
                $"Finare.Unreal.World.{worldId}.Script.{instanceId}.Generation.{generation}",
                isCollectible: true)
        {
            _dependencyCache = dependencyCache ?? DependencyCache;
            _programPath = programPath;
            _programDirectory = Path.GetDirectoryName(programPath) ?? Environment.CurrentDirectory;
            if (!string.Equals(
                Path.GetExtension(programPath),
                ".uschunk",
                StringComparison.OrdinalIgnoreCase))
            {
                _resolver = new AssemblyDependencyResolver(programPath);
                return;
            }

            using FileStream stream = OpenSharedRead(programPath);
            _chunk = FinareProgramChunk.Read(stream);
            _manifest = FinareRuntimeManifestBinary.Decode(_chunk.GetRequiredSection(
                FinareChunkSectionKind.RuntimeManifest).Data.Span);
            FinareRuntimeDeclarationDocument declarations =
                FinareRuntimeDeclarationBinary.Decode(_chunk.GetRequiredSection(
                    FinareChunkSectionKind.DeclarationData).Data.Span);
            _ = FinareRuntimeBindingManifestBinary.Decode(_chunk.GetRequiredSection(
                FinareChunkSectionKind.BindingManifest).Data.Span);
            _dependencies = FinareRuntimeDependencyManifestBinary.Decode(
                _chunk.GetRequiredSection(
                    FinareChunkSectionKind.DependencyManifest).Data.Span);
            if (_manifest.SourceCompilationId != declarations.SourceCompilationId ||
                _manifest.SemanticConfigurationId != declarations.SemanticConfigurationId)
            {
                throw new InvalidDataException(
                    "Compiled chunk runtime manifest and declarations have different identities.");
            }
        }

        public Assembly LoadMainAssembly()
        {
            if (_chunk is null)
            {
                return LoadAssemblyFile(_programPath);
            }

            using var assemblyStream = new MemoryStream(_chunk.GetRequiredSection(
                FinareChunkSectionKind.ManagedAssembly).Data.ToArray(), writable: false);
            if (!_chunk.TryGetSection(
                FinareChunkSectionKind.PortablePdb,
                out FinareChunkSection? pdbSection) || pdbSection is null)
            {
                return LoadFromStream(assemblyStream);
            }

            using var pdbStream = new MemoryStream(pdbSection.Data.ToArray(), writable: false);
            return LoadFromStream(assemblyStream, pdbStream);
        }

        public void ValidateEntryType(Assembly assembly, string typeName)
        {
            if (_manifest is null)
            {
                return;
            }

            if (!string.Equals(
                assembly.GetName().Name,
                _manifest.AssemblyName,
                StringComparison.Ordinal))
            {
                throw new InvalidDataException(
                    $"Chunk assembly '{assembly.GetName().Name}' does not match manifest " +
                    $"'{_manifest.AssemblyName}'.");
            }
            if (!_manifest.EntryTypeNames.Contains(typeName, StringComparer.Ordinal))
            {
                throw new InvalidDataException(
                    $"Managed script type '{typeName}' is not a declared chunk entry type.");
            }
        }

        protected override Assembly? Load(AssemblyName assemblyName)
        {
            Assembly? sharedContract = new[]
                {
                    typeof(IUnrealManagedScript).Assembly,
                    typeof(global::Finare.VisualAttribute).Assembly,
                    typeof(global::Finare.Runtime.CoreClrDebugProbe).Assembly,
                }
                .Distinct()
                .FirstOrDefault(candidate => AssemblyName.ReferenceMatchesDefinition(
                    candidate.GetName(),
                    assemblyName));
            if (sharedContract is not null)
            {
                if (_dependencies is not null &&
                    string.IsNullOrWhiteSpace(sharedContract.Location))
                {
                    throw new InvalidDataException(
                        $"Chunk dependency '{assemblyName.Name}' has no verifiable location.");
                }
                if (_dependencies is not null)
                {
                    _ = ValidateDependency(
                        sharedContract.Location,
                        assemblyName,
                        sharedContract);
                }
                return sharedContract;
            }

            string? dependencyPath = _resolver?.ResolveAssemblyToPath(assemblyName);
            if (dependencyPath is null && assemblyName.Name is not null)
            {
                string adjacentPath = Path.Combine(_programDirectory, assemblyName.Name + ".dll");
                if (File.Exists(adjacentPath))
                {
                    dependencyPath = adjacentPath;
                }
            }
            if (dependencyPath is null)
            {
                return null;
            }
            FinareManagedDependencyVerification? verification =
                ValidateDependency(dependencyPath, assemblyName);
            return verification is null
                ? LoadAssemblyFile(dependencyPath)
                : LoadAssemblySnapshot(verification.Dependency);
        }

        private FinareManagedDependencyVerification? ValidateDependency(
            string path,
            AssemblyName requestedName,
            Assembly? sharedAssembly = null)
        {
            if (_dependencies is null || requestedName.Name is null)
            {
                return null;
            }

            FinareRuntimeDependency? dependency = _dependencies.Dependencies
                .SingleOrDefault(candidate =>
                    candidate.Kind == FinareRuntimeDependencyKind.ManagedAssembly &&
                    string.Equals(candidate.Name, requestedName.Name, StringComparison.OrdinalIgnoreCase));
            if (dependency is null)
            {
                throw new InvalidDataException(
                    $"Chunk dependency '{requestedName.Name}' is not declared.");
            }

            return _dependencyCache.Verify(path, dependency, sharedAssembly);
        }

        private Assembly LoadAssemblySnapshot(
            FinareVerifiedManagedDependency dependency)
        {
            using var stream = new MemoryStream(dependency.Content, writable: false);
            return LoadFromStream(stream);
        }

        private Assembly LoadAssemblyFile(string path)
        {
            using FileStream assemblyStream = OpenSharedRead(path);
            string pdbPath = Path.ChangeExtension(path, ".pdb");
            if (!File.Exists(pdbPath))
            {
                return LoadFromStream(assemblyStream);
            }

            using FileStream pdbStream = OpenSharedRead(pdbPath);
            return LoadFromStream(assemblyStream, pdbStream);
        }

        private static FileStream OpenSharedRead(string path)
            => new(
                path,
                FileMode.Open,
                FileAccess.Read,
                FileShare.ReadWrite | FileShare.Delete);
    }

    private static void RetireLoadContext(AssemblyLoadContext loadContext)
    {
        lock (LifecycleDiagnosticsGate)
        {
            RetiredLoadContexts.Add(new WeakReference(loadContext));
        }
        loadContext.Unload();
    }

    private static CoreClrProgramLoaderPrewarmOptions ResolveProgramLoaderPrewarmOptions() =>
        string.Equals(
            Environment.GetEnvironmentVariable(
                "FINARE_DISABLE_PROGRAM_LOADER_PREWARM"),
            "1",
            StringComparison.Ordinal)
            ? CoreClrProgramLoaderPrewarmOptions.Disabled
            : CoreClrProgramLoaderPrewarmOptions.Default;

    internal static CoreClrProgramLoaderPrewarmSnapshot
        GetProgramLoaderPrewarmSnapshotForTests() => ProgramLoaderPrewarm.GetSnapshot();

    internal static string ValidateCompiledProgramForTests(
        string programPath,
        string typeName,
        FinareManagedDependencyCache? dependencyCache = null)
    {
        var loadContext = new ScriptAssemblyLoadContext(
            1,
            1,
            1,
            programPath,
            dependencyCache);
        try
        {
            Assembly assembly = loadContext.LoadMainAssembly();
            loadContext.ValidateEntryType(assembly, typeName);
            return assembly.GetType(typeName, throwOnError: true)!.FullName!;
        }
        finally
        {
            RetireLoadContext(loadContext);
        }
    }
}
