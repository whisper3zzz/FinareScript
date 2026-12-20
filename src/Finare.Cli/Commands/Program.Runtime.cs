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
    private static int RunChunkPack(IReadOnlyList<string> args)
    {
        if (!TryParseChunkPackArguments(args, out ChunkPackOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without chunk-pack options.");
        var sections = new List<FinareChunkSection>
        {
            ReadChunkSection(
                FinareChunkSectionKind.RuntimeManifest,
                FinareChunkSectionFlags.RuntimeRequired,
                options.RuntimeManifestPath),
            ReadChunkSection(
                FinareChunkSectionKind.ManagedAssembly,
                FinareChunkSectionFlags.RuntimeRequired,
                options.AssemblyPath),
            ReadChunkSection(
                FinareChunkSectionKind.DeclarationData,
                FinareChunkSectionFlags.RuntimeRequired,
                options.DeclarationPath),
            ReadChunkSection(
                FinareChunkSectionKind.BindingManifest,
                FinareChunkSectionFlags.RuntimeRequired,
                options.BindingManifestPath),
            ReadChunkSection(
                FinareChunkSectionKind.DependencyManifest,
                FinareChunkSectionFlags.RuntimeRequired,
                options.DependencyManifestPath),
        };
        AddOptionalChunkSection(
            sections,
            FinareChunkSectionKind.PortablePdb,
            FinareChunkSectionFlags.Debug,
            options.PortablePdbPath);
        AddOptionalChunkSection(
            sections,
            FinareChunkSectionKind.SourceMap,
            FinareChunkSectionFlags.Debug,
            options.SourceMapPath);
        AddOptionalChunkSection(
            sections,
            FinareChunkSectionKind.AuthoringSurface,
            FinareChunkSectionFlags.Editor,
            options.AuthoringSurfacePath);

        byte[] content = FinareChunkCodec.Write(sections);
        FinareChunk chunk = FinareProgramChunk.Read(content);
        string outputPath = Path.GetFullPath(options.OutputPath);
        WriteTransactionally([new OutputFile(outputPath, content)]);
        Console.WriteLine(outputPath);
        Console.WriteLine(chunk.ContentDigest);
        return 0;
    }

    private static int RunChunkInspect(IReadOnlyList<string> args)
    {
        if (args.Count != 2 || args[0] != "chunk-inspect" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            PrintUsage();
            return 64;
        }

        string inputPath = Path.GetFullPath(args[1]);
        if (!File.Exists(inputPath))
        {
            Console.Error.WriteLine($"Chunk input does not exist: {inputPath}");
            return 66;
        }

        using FileStream stream = File.OpenRead(inputPath);
        FinareChunk chunk = FinareProgramChunk.Read(stream);
        Console.WriteLine(JsonSerializer.Serialize(new
        {
            schemaVersion = "unifiedscript.chunk-inspection/v0.1",
            path = inputPath,
            formatVersion = chunk.FormatVersion,
            byteLength = chunk.ByteLength,
            contentDigest = chunk.ContentDigest,
            sections = chunk.Sections.Select(static section => new
            {
                kind = section.Kind.ToString(),
                kindId = $"0x{(uint)section.Kind:x8}",
                flags = section.Flags.ToString(),
                byteLength = section.Data.Length,
            }),
        }, UnifiedJson.CreateOptions()));
        return 0;
    }

    private static int RunChunkProfile(IReadOnlyList<string> args)
    {
        if (!TryParseChunkProfileArguments(args, out ChunkProfileOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without chunk profile options.");
        string inputPath = Path.GetFullPath(options.InputPath);
        if (!File.Exists(inputPath))
        {
            Console.Error.WriteLine($"Chunk input does not exist: {inputPath}");
            return 66;
        }
        string outputPath = Path.GetFullPath(options.OutputPath);
        EnsureDifferentPath(
            inputPath,
            outputPath,
            "Chunk profiling cannot overwrite its compiled input.");
        FinareCompiledChunkLoadProfileReport report =
            new FinareCompiledChunkLoadProfiler().Profile(
                inputPath,
                options.ReferencePaths,
                options.TrialCount,
                options.PrepareEntryMethods);
        WriteTransactionally([
            new OutputFile(
                outputPath,
                FinareCompiledChunkLoadProfileJson.Serialize(report)),
        ]);
        long[] totalLoads = report.Trials
            .Select(static trial => trial.TotalLoadNanoseconds)
            .Order()
            .ToArray();
        int middle = totalLoads.Length / 2;
        long medianLoad = totalLoads.Length % 2 == 1
            ? totalLoads[middle]
            : checked((totalLoads[middle - 1] + totalLoads[middle]) / 2);
        Console.WriteLine(outputPath);
        Console.WriteLine(report.ContentDigest);
        Console.WriteLine(
            $"trials={report.TrialCount}; " +
            $"medianLoadNs={medianLoad}; " +
            $"firstLoadNs={report.Trials[0].TotalLoadNanoseconds}; " +
            $"jitPrepare={report.EntryMethodJitPreparation}");
        return 0;
    }

    private static int RunChunkFirstTickProfile(IReadOnlyList<string> args)
    {
        if (!TryParseChunkFirstTickProfileArguments(
                args,
                out ChunkFirstTickProfileOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without first-Tick profile options.");
        string inputPath = Path.GetFullPath(options.InputPath);
        if (!File.Exists(inputPath))
        {
            Console.Error.WriteLine($"Chunk input does not exist: {inputPath}");
            return 66;
        }
        string outputPath = Path.GetFullPath(options.OutputPath);
        EnsureDifferentPath(
            inputPath,
            outputPath,
            "First-Tick profiling cannot overwrite its compiled input.");
        string[] references = options.ReferencePaths
            .Select(Path.GetFullPath)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();

        using var stream = new FileStream(
            inputPath,
            FileMode.Open,
            FileAccess.Read,
            FileShare.ReadWrite | FileShare.Delete,
            bufferSize: 64 * 1024,
            FileOptions.SequentialScan);
        CoreClrCompiledChunkSession session =
            new CoreClrCompiledChunkHost().Load(stream, references);
        CoreClrGenerationPrewarmOperation? prewarm = null;
        try
        {
            object instance = session.CreateEntryInstance(options.TypeName);
            if (instance is not IUnrealManagedScript script)
            {
                throw new InvalidDataException(
                    $"First-Tick profile type '{options.TypeName}' does not implement " +
                    $"{nameof(IUnrealManagedScript)}.");
            }
            prewarm = CoreClrGenerationPrewarmOperation.Create(
                instance.GetType(),
                options.DisablePrewarm
                    ? CoreClrGenerationPrewarmOptions.Disabled
                    : CoreClrGenerationPrewarmOptions.Default);

            long scheduleStarted = Stopwatch.GetTimestamp();
            bool scheduled = prewarm.Start();
            long scheduleNanoseconds = ElapsedNanoseconds(scheduleStarted);
            if (options.FrameGapMilliseconds > 0)
            {
                Thread.Sleep(options.FrameGapMilliseconds);
            }

            CoreClrGenerationPrewarmSnapshot atFirstTick = prewarm.ObserveFirstTick();
            long allocatedBefore = GC.GetAllocatedBytesForCurrentThread();
            long firstTickStarted = Stopwatch.GetTimestamp();
            script.OnTick(1.0f / 60.0f);
            long firstTickNanoseconds = ElapsedNanoseconds(firstTickStarted);
            long firstTickAllocatedBytes = Math.Max(
                0,
                GC.GetAllocatedBytesForCurrentThread() - allocatedBefore);

            long teardownStarted = Stopwatch.GetTimestamp();
            prewarm.Cancel();
            session.Dispose();
            long teardownNanoseconds = ElapsedNanoseconds(teardownStarted);
            if (!prewarm.Completion.Wait(TimeSpan.FromSeconds(5)))
            {
                throw new InvalidOperationException(
                    "Background generation prewarm did not stop within five seconds.");
            }
            CoreClrGenerationPrewarmSnapshot finalPrewarm = prewarm.GetSnapshot();

            string json = JsonSerializer.Serialize(new
            {
                schemaVersion = "unifiedscript.generation-prewarm-trial/v0.1",
                chunkFormatVersion = session.Chunk.FormatVersion,
                contentDigest = session.Chunk.ContentDigest,
                runtimeVersion = Environment.Version.ToString(),
                typeName = options.TypeName,
                variant = options.DisablePrewarm ? "disabled" : "background",
                frameGapMilliseconds = options.FrameGapMilliseconds,
                scheduled,
                scheduleNanoseconds,
                firstTickNanoseconds,
                firstTickAllocatedBytes,
                teardownNanoseconds,
                prewarmAtFirstTick = atFirstTick,
                finalPrewarm,
            }, UnifiedJson.CreateOptions(writeIndented: true));
            WriteTransactionally([new OutputFile(outputPath, json)]);
            Console.WriteLine(outputPath);
            Console.WriteLine(
                $"variant={(options.DisablePrewarm ? "disabled" : "background")}; " +
                $"firstTickNs={firstTickNanoseconds}; scheduleNs={scheduleNanoseconds}; " +
                $"teardownNs={teardownNanoseconds}; " +
                $"preparedBeforeFirstTick={atFirstTick.PreparedBeforeFirstTickCount}");
            return 0;
        }
        finally
        {
            prewarm?.Cancel();
            session.Dispose();
        }
    }

    private static FinareChunkSection ReadChunkSection(
        FinareChunkSectionKind kind,
        FinareChunkSectionFlags flags,
        string path)
    {
        if (!File.Exists(path))
        {
            throw new FileNotFoundException($"Chunk section '{kind}' does not exist.", path);
        }

        return new FinareChunkSection(kind, flags, File.ReadAllBytes(path));
    }

    private static long ElapsedNanoseconds(long startedTimestamp) => checked(
        (long)Math.Ceiling(
            Math.Max(0, Stopwatch.GetTimestamp() - startedTimestamp) *
            1_000_000_000d /
            Stopwatch.Frequency));

    private static void AddOptionalChunkSection(
        ICollection<FinareChunkSection> sections,
        FinareChunkSectionKind kind,
        FinareChunkSectionFlags flags,
        string? path)
    {
        if (path is not null)
        {
            sections.Add(ReadChunkSection(kind, flags, path));
        }
    }

    private static int RunExecute(IReadOnlyList<string> args)
    {
        if (!TryParseExecuteArguments(args, out ExecuteOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without execution options.");
        if (!File.Exists(options.InputPath))
        {
            Console.Error.WriteLine($"Input file does not exist: {options.InputPath}");
            return 66;
        }

        MethodEffectCatalog effectCatalog = LoadEffectCatalog(options.EffectCatalogPath);
        CSharpSourceDocument[] sources = LoadSources(
            [options.InputPath],
            options.IdentityPath is null ? [] : [options.IdentityPath]);
        var request = new CSharpCompilationRequest(
            options.AssemblyName,
            sources,
            options.ReferencePaths,
            effectCatalog);
        try
        {
            using CoreClrExecutionSession session = new CoreClrExecutionHost().CompileAndLoad(request);
            SemanticId methodId = options.MethodId ??
                session.ResolveExportedMethodId(options.QualifiedMethodName!);
            ExecutionArgument[] arguments = ParseExecutionArguments(options.ArgumentsJson);
            ScriptAssetReceiver? receiver = options.Receiver is null
                ? null
                : ResolveExecutionReceiver(session, options.Receiver);
            ExecutionResult result = session.Execute(new ExecutionInvocation(methodId, arguments, receiver));
            Console.WriteLine(ExecutionJson.Serialize(result));
            return result.Outcome == ExecutionOutcome.Returned ? 0 : 3;
        }
        catch (ExecutionCompilationException exception)
        {
            foreach (UnifiedDiagnostic diagnostic in exception.Diagnostics)
            {
                Console.Error.WriteLine(FormatDiagnostic(diagnostic));
            }

            Console.Error.WriteLine(exception.Message);
            return 2;
        }
        catch (ExecutionInvocationException exception)
        {
            Console.Error.WriteLine($"error {exception.Code}: {exception.Message}");
            return 3;
        }
    }

    private static ScriptAssetReceiver ResolveExecutionReceiver(
        CoreClrExecutionSession session,
        string selector)
    {
        ScriptAssetDeclaration[] matches = session.ScriptAssets.Assets
            .Where(asset => string.Equals(asset.Id.Value, selector, StringComparison.Ordinal) ||
                string.Equals(asset.QualifiedName, selector, StringComparison.Ordinal))
            .ToArray();
        return matches.Length switch
        {
            1 => new ScriptAssetReceiver(matches[0].Id),
            0 => throw new ExecutionInvocationException(
                "UVR1008",
                $"Script Asset receiver '{selector}' does not exist in the loaded program."),
            _ => throw new ExecutionInvocationException(
                "UVR1008",
                $"Script Asset receiver selector '{selector}' is ambiguous; use its semantic ID."),
        };
    }

    private static int RunDebugServe(IReadOnlyList<string> args)
    {
        if (!TryParseDebugServeArguments(args, out DebugServeOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without debug server options.");
        if (!File.Exists(options.InputPath))
        {
            Console.Error.WriteLine($"Input file does not exist: {options.InputPath}");
            return 66;
        }

        if (options.ContentRoot is not null && !Directory.Exists(options.ContentRoot))
        {
            Console.Error.WriteLine($"Visual workbench root does not exist: {options.ContentRoot}");
            return 66;
        }
        if (options.ApiBrowserPath is not null && !File.Exists(options.ApiBrowserPath))
        {
            Console.Error.WriteLine($"Unreal API browser does not exist: {options.ApiBrowserPath}");
            return 66;
        }

        string fullInputPath = Path.GetFullPath(options.InputPath);
        string identityPath = options.IdentityPath ?? options.InputPath + ".usids";
        string historyPath = options.HistoryPath ?? options.InputPath + ".ushistory.json";
        CSharpCompilationRequest request;
        Dictionary<string, string> sourceFiles;
        IReadOnlyDictionary<string, string> identityFiles;
        IReadOnlySet<string>? readOnlySources = null;
        if (options.ProjectPath is null)
        {
            string logicalPath = GetLogicalInputPath(fullInputPath);
            IdentitySidecarDocument identitySidecar = File.Exists(identityPath)
                ? LoadIdentitySidecar(identityPath)
                : IdentitySidecarDocument.CreateEmpty(logicalPath);
            string[] additionalSourcePaths = options.AdditionalSourcePaths
                .Select(Path.GetFullPath)
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToArray();
            string? missingSource = additionalSourcePaths.FirstOrDefault(path => !File.Exists(path));
            if (missingSource is not null)
            {
                Console.Error.WriteLine($"Additional source file does not exist: {missingSource}");
                return 66;
            }
            CSharpSourceDocument[] sources =
            [
                new CSharpSourceDocument(logicalPath, File.ReadAllText(fullInputPath), identitySidecar),
                .. additionalSourcePaths
                    .Where(path => !string.Equals(path, fullInputPath, StringComparison.OrdinalIgnoreCase))
                    .Select(path => new CSharpSourceDocument(
                        GetLogicalInputPath(path), File.ReadAllText(path),
                        IdentitySidecarDocument.CreateEmpty(GetLogicalInputPath(path)))),
            ];
            sourceFiles = new Dictionary<string, string>(StringComparer.Ordinal) { [logicalPath] = fullInputPath };
            foreach (string path in additionalSourcePaths.Where(path =>
                !string.Equals(path, fullInputPath, StringComparison.OrdinalIgnoreCase)))
                sourceFiles.Add(GetLogicalInputPath(path), path);
            identityFiles = new Dictionary<string, string>(StringComparer.Ordinal)
            {
                [logicalPath] = Path.GetFullPath(identityPath),
            };
            request = new CSharpCompilationRequest(options.AssemblyName, sources,
                options.ReferencePaths, LoadEffectCatalog(options.EffectCatalogPath));
        }
        else
        {
            try
            {
                ProjectAuthoringInput project = ProjectAuthoringInput.Load(
                    options.ProjectPath, fullInputPath, options.IdentityPath,
                    new CSharpProjectLoadOptions(options.Configuration, options.TargetFramework,
                        options.Restore, options.Build), LoadEffectCatalog(options.EffectCatalogPath));
                request = project.Request;
                sourceFiles = new Dictionary<string, string>(project.SourceFiles, StringComparer.Ordinal);
                identityPath = project.IdentityPath;
                readOnlySources = project.ReadOnlySources;
                identityFiles = project.IdentityFiles;
            }
            catch (CSharpProjectLoadException exception)
            {
                Console.Error.WriteLine($"error USCS3001: {exception.Message}");
                return 2;
            }
        }
        UnrealApiBrowserDocument? apiBrowser = options.ApiBrowserPath is null
            ? null
            : UnrealApiBrowserJson.Deserialize(File.ReadAllText(options.ApiBrowserPath));
        try
        {
            using var server = new CoreClrDebugHttpServer(
                request,
                fullInputPath,
                identityPath,
                options.ContentRoot,
                options.Port,
                new AuthoringArtifactOutputs(
                    options.DeclarationOutputPath,
                    options.SurfaceOutputPath,
                    options.ManagedAssemblyOutputPath,
                    options.PortablePdbOutputPath,
                    historyPath,
                    options.GraphLayoutPath,
                    options.CompiledChunkOutputPath),
                sourceFiles,
                apiBrowser,
                readOnlySources,
                options.PublishInitial,
                options.ProjectPath is null ? null : () => ProjectAuthoringInput.Load(
                    options.ProjectPath, fullInputPath, options.IdentityPath,
                    new CSharpProjectLoadOptions(options.Configuration, options.TargetFramework, Restore: false, Build: false),
                    LoadEffectCatalog(options.EffectCatalogPath)),
                identityFiles);
            using var cancellation = new CancellationTokenSource();
            ConsoleCancelEventHandler cancelHandler = (_, eventArgs) =>
            {
                eventArgs.Cancel = true;
                cancellation.Cancel();
            };
            Console.CancelKeyPress += cancelHandler;
            try
            {
                Console.WriteLine(
                    $"Finare visual debug server ready at http://127.0.0.1:{options.Port}/");
                server.RunAsync(cancellation.Token).GetAwaiter().GetResult();
            }
            finally
            {
                Console.CancelKeyPress -= cancelHandler;
            }

            return 0;
        }
        catch (ExecutionCompilationException exception)
        {
            foreach (UnifiedDiagnostic diagnostic in exception.Diagnostics)
            {
                Console.Error.WriteLine(FormatDiagnostic(diagnostic));
            }

            Console.Error.WriteLine(exception.Message);
            return 2;
        }
    }

    private static int RunDebugFrameServe(IReadOnlyList<string> args)
    {
        if (!TryParseDebugFrameServeArguments(args, out DebugFrameServeOptions? options))
        {
            PrintUsage();
            return 64;
        }

        options = options ?? throw new InvalidOperationException(
            "Argument parsing succeeded without remote debug frame server options.");
        if (!File.Exists(options.InputPath))
        {
            Console.Error.WriteLine($"Input file does not exist: {options.InputPath}");
            return 66;
        }

        string fullInputPath = Path.GetFullPath(options.InputPath);
        string logicalPath = GetLogicalInputPath(fullInputPath);
        string identityPath = options.IdentityPath ?? options.InputPath + ".usids";
        IdentitySidecarDocument identitySidecar = File.Exists(identityPath)
            ? LoadIdentitySidecar(identityPath)
            : IdentitySidecarDocument.CreateEmpty(logicalPath);
        string[] additionalSourcePaths = options.AdditionalSourcePaths
            .Select(Path.GetFullPath)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToArray();
        string? missingSource = additionalSourcePaths.FirstOrDefault(path => !File.Exists(path));
        if (missingSource is not null)
        {
            Console.Error.WriteLine($"Additional source file does not exist: {missingSource}");
            return 66;
        }

        CSharpSourceDocument[] sources =
        [
            new CSharpSourceDocument(
                logicalPath,
                File.ReadAllText(fullInputPath),
                identitySidecar),
            .. additionalSourcePaths
                .Where(path => !string.Equals(path, fullInputPath, StringComparison.OrdinalIgnoreCase))
                .Select(path => new CSharpSourceDocument(
                    GetLogicalInputPath(path),
                    File.ReadAllText(path),
                    IdentitySidecarDocument.CreateEmpty(GetLogicalInputPath(path)))),
        ];
        var request = new CSharpCompilationRequest(
            options.AssemblyName,
            sources,
            options.ReferencePaths,
            LoadEffectCatalog(options.EffectCatalogPath));
        try
        {
            using var transport = new CoreClrDebugLoopbackTransport();
            CoreClrDebugReloadResult reload = transport.Reload(request);
            var server = new CoreClrDebugTcpServer(
                transport,
                options.Port,
                options.MaximumConnections);
            try
            {
                server.Start();
                using var cancellation = new CancellationTokenSource();
                ConsoleCancelEventHandler cancelHandler = (_, eventArgs) =>
                {
                    eventArgs.Cancel = true;
                    cancellation.Cancel();
                };
                Console.CancelKeyPress += cancelHandler;
                try
                {
                    var ready = new DebugFrameServerReady(
                        DebugFrameServerReady.CurrentSchemaVersion,
                        $"tcp://127.0.0.1:{server.LocalEndpoint.Port}",
                        reload.Generation,
                        CoreClrDebugFrameCodec.ProtocolVersion,
                        CoreClrDebugFrameCodec.HeaderSize,
                        CoreClrDebugFrameCodec.MaximumPayloadBytes,
                        server.MaximumConnections);
                    Console.WriteLine(JsonSerializer.Serialize(
                        ready,
                        UnifiedJson.CreateOptions(writeIndented: false)));
                    server.RunAsync(cancellation.Token).GetAwaiter().GetResult();
                }
                finally
                {
                    Console.CancelKeyPress -= cancelHandler;
                }
            }
            finally
            {
                server.DisposeAsync().AsTask().GetAwaiter().GetResult();
            }

            return 0;
        }
        catch (ExecutionCompilationException exception)
        {
            foreach (UnifiedDiagnostic diagnostic in exception.Diagnostics)
            {
                Console.Error.WriteLine(FormatDiagnostic(diagnostic));
            }

            Console.Error.WriteLine(exception.Message);
            return 2;
        }
    }

    private static bool TryParseChunkPackArguments(
        IReadOnlyList<string> args,
        out ChunkPackOptions? options)
    {
        options = null;
        if (args.Count < 13 || args[0] != "chunk-pack")
        {
            return false;
        }

        string? outputPath = null;
        string? runtimeManifestPath = null;
        string? assemblyPath = null;
        string? declarationPath = null;
        string? bindingManifestPath = null;
        string? dependencyManifestPath = null;
        string? portablePdbPath = null;
        string? sourceMapPath = null;
        string? authoringSurfacePath = null;
        int index = 1;
        while (index < args.Count)
        {
            string option = args[index++];
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--runtime-manifest" when runtimeManifestPath is null:
                    runtimeManifestPath = value;
                    break;
                case "--assembly" when assemblyPath is null:
                    assemblyPath = value;
                    break;
                case "--declaration" when declarationPath is null:
                    declarationPath = value;
                    break;
                case "--bindings" when bindingManifestPath is null:
                    bindingManifestPath = value;
                    break;
                case "--dependencies" when dependencyManifestPath is null:
                    dependencyManifestPath = value;
                    break;
                case "--pdb" when portablePdbPath is null:
                    portablePdbPath = value;
                    break;
                case "--source-map" when sourceMapPath is null:
                    sourceMapPath = value;
                    break;
                case "--authoring-surface" when authoringSurfacePath is null:
                    authoringSurfacePath = value;
                    break;
                default:
                    return false;
            }
        }

        if (outputPath is null || runtimeManifestPath is null || assemblyPath is null ||
            declarationPath is null || bindingManifestPath is null ||
            dependencyManifestPath is null)
        {
            return false;
        }

        options = new ChunkPackOptions(
            outputPath,
            runtimeManifestPath,
            assemblyPath,
            declarationPath,
            bindingManifestPath,
            dependencyManifestPath,
            portablePdbPath,
            sourceMapPath,
            authoringSurfacePath);
        return true;
    }

    private static bool TryParseChunkProfileArguments(
        IReadOnlyList<string> args,
        out ChunkProfileOptions? options)
    {
        options = null;
        if (args.Count < 4 || args[0] != "chunk-profile" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? outputPath = null;
        int trialCount = 3;
        bool trialCountSet = false;
        bool prepareEntryMethods = true;
        var referencePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--no-jit-prepare" && prepareEntryMethods)
            {
                prepareEntryMethods = false;
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }
            string value = args[index++];
            switch (option)
            {
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--trials" when int.TryParse(value, out int parsedTrials) &&
                    parsedTrials is >= 1 and <= 50 && !trialCountSet:
                    trialCount = parsedTrials;
                    trialCountSet = true;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                default:
                    return false;
            }
        }
        if (outputPath is null)
        {
            return false;
        }
        options = new ChunkProfileOptions(
            inputPath,
            outputPath,
            trialCount,
            prepareEntryMethods,
            referencePaths);
        return true;
    }

    private static bool TryParseChunkFirstTickProfileArguments(
        IReadOnlyList<string> args,
        out ChunkFirstTickProfileOptions? options)
    {
        options = null;
        if (args.Count < 6 || args[0] != "chunk-first-tick-profile" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? typeName = null;
        string? outputPath = null;
        int frameGapMilliseconds = 16;
        bool frameGapSet = false;
        bool disablePrewarm = false;
        var referencePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--disable-prewarm" && !disablePrewarm)
            {
                disablePrewarm = true;
                continue;
            }
            if (index >= args.Count)
            {
                return false;
            }
            string value = args[index++];
            switch (option)
            {
                case "--type" when typeName is null && !string.IsNullOrWhiteSpace(value):
                    typeName = value;
                    break;
                case "--out" when outputPath is null:
                    outputPath = value;
                    break;
                case "--frame-gap-ms" when int.TryParse(value, out int parsedGap) &&
                    parsedGap is >= 0 and <= 100 && !frameGapSet:
                    frameGapMilliseconds = parsedGap;
                    frameGapSet = true;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                default:
                    return false;
            }
        }
        if (typeName is null || outputPath is null)
        {
            return false;
        }
        options = new ChunkFirstTickProfileOptions(
            inputPath,
            outputPath,
            typeName,
            frameGapMilliseconds,
            disablePrewarm,
            referencePaths);
        return true;
    }

    private static bool TryParseExecuteArguments(
        IReadOnlyList<string> args,
        out ExecuteOptions? options)
    {
        options = null;
        if (args.Count < 4 || args[0] != "execute" || args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? qualifiedMethodName = null;
        SemanticId? methodId = null;
        string argumentsJson = "[]";
        bool hasArguments = false;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string? identityPath = null;
        string? receiver = null;
        var referencePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--method" when qualifiedMethodName is null:
                    qualifiedMethodName = value;
                    break;
                case "--method-id" when methodId is null && SemanticId.TryParse(value, out SemanticId parsed):
                    methodId = parsed;
                    break;
                case "--args" when !hasArguments:
                    argumentsJson = value;
                    hasArguments = true;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                case "--identity" when identityPath is null:
                    identityPath = value;
                    break;
                case "--receiver" when receiver is null:
                    receiver = value;
                    break;
                default:
                    return false;
            }
        }

        if ((qualifiedMethodName is null) == (methodId is null))
        {
            return false;
        }

        options = new ExecuteOptions(
            inputPath,
            qualifiedMethodName,
            methodId,
            argumentsJson,
            effectCatalogPath,
            assemblyName ?? "Finare.Execution",
            referencePaths,
            identityPath,
            receiver);
        return true;
    }

    private static bool TryParseDebugServeArguments(
        IReadOnlyList<string> args,
        out DebugServeOptions? options)
    {
        options = null;
        if (args.Count < 2 || args[0] != "debug-serve" || args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? contentRoot = null;
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string? identityPath = null;
        string? declarationOutputPath = null;
        string? surfaceOutputPath = null;
        string? managedAssemblyOutputPath = null;
        string? portablePdbOutputPath = null;
        string? historyPath = null;
        string? graphLayoutPath = null;
        string? apiBrowserPath = null;
        string? projectPath = null;
        string configuration = "Debug";
        string? targetFramework = null;
        string? compiledChunkOutputPath = null;
        bool hasConfiguration = false;
        bool restore = true;
        bool build = true;
        bool publishInitial = false;
        int port = 4173;
        bool hasPort = false;
        var referencePaths = new List<string>();
        var additionalSourcePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (option == "--no-restore" && restore) { restore = false; continue; }
            if (option == "--no-build" && build) { build = false; continue; }
            if (option == "--publish-initial" && !publishInitial) { publishInitial = true; continue; }
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--root" when contentRoot is null:
                    contentRoot = value;
                    break;
                case "--port" when !hasPort && int.TryParse(value, out int parsedPort):
                    port = parsedPort;
                    hasPort = true;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                case "--source":
                    additionalSourcePaths.Add(value);
                    break;
                case "--identity" when identityPath is null:
                    identityPath = value;
                    break;
                case "--asset-out" when declarationOutputPath is null:
                    declarationOutputPath = value;
                    break;
                case "--surface-out" when surfaceOutputPath is null:
                    surfaceOutputPath = value;
                    break;
                case "--managed-out" when managedAssemblyOutputPath is null:
                    managedAssemblyOutputPath = value;
                    break;
                case "--pdb-out" when portablePdbOutputPath is null:
                    portablePdbOutputPath = value;
                    break;
                case "--history" when historyPath is null:
                    historyPath = value;
                    break;
                case "--layout-out" when graphLayoutPath is null:
                    graphLayoutPath = value;
                    break;
                case "--api-browser" when apiBrowserPath is null:
                    apiBrowserPath = value;
                    break;
                case "--project" when projectPath is null:
                    projectPath = value;
                    break;
                case "--configuration" when !hasConfiguration:
                    configuration = value;
                    hasConfiguration = true;
                    break;
                case "--framework" when targetFramework is null:
                    targetFramework = value;
                    break;
                case "--chunk-out" when compiledChunkOutputPath is null:
                    compiledChunkOutputPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (port is < 1024 or > 65535)
        {
            return false;
        }
        if (projectPath is null && (hasConfiguration || targetFramework is not null || !restore || !build))
            return false;
        if (projectPath is not null && (assemblyName is not null || referencePaths.Count != 0 || additionalSourcePaths.Count != 0))
            return false; // MSBuild, not command-line source guesses, owns the project compilation.

        options = new DebugServeOptions(
            inputPath,
            contentRoot,
            port,
            effectCatalogPath,
            assemblyName ?? "Finare.Analysis",
            referencePaths,
            identityPath,
            additionalSourcePaths,
            declarationOutputPath,
            surfaceOutputPath,
            managedAssemblyOutputPath,
            portablePdbOutputPath,
            historyPath,
            graphLayoutPath,
            apiBrowserPath,
            projectPath, configuration, targetFramework, restore, build, compiledChunkOutputPath, publishInitial);
        return true;
    }

    private static bool TryParseDebugFrameServeArguments(
        IReadOnlyList<string> args,
        out DebugFrameServeOptions? options)
    {
        options = null;
        if (args.Count < 2 || args[0] != "debug-frame-serve" ||
            args[1].StartsWith("--", StringComparison.Ordinal))
        {
            return false;
        }

        string inputPath = args[1];
        string? effectCatalogPath = null;
        string? assemblyName = null;
        string? identityPath = null;
        int port = 4174;
        int maximumConnections = 32;
        bool hasPort = false;
        bool hasMaximumConnections = false;
        var referencePaths = new List<string>();
        var additionalSourcePaths = new List<string>();
        int index = 2;
        while (index < args.Count)
        {
            string option = args[index++];
            if (index >= args.Count)
            {
                return false;
            }

            string value = args[index++];
            switch (option)
            {
                case "--port" when !hasPort && int.TryParse(value, out int parsedPort):
                    port = parsedPort;
                    hasPort = true;
                    break;
                case "--max-connections" when !hasMaximumConnections &&
                    int.TryParse(value, out int parsedMaximumConnections):
                    maximumConnections = parsedMaximumConnections;
                    hasMaximumConnections = true;
                    break;
                case "--effects" when effectCatalogPath is null:
                    effectCatalogPath = value;
                    break;
                case "--assembly" when assemblyName is null:
                    assemblyName = value;
                    break;
                case "--reference":
                    referencePaths.Add(value);
                    break;
                case "--source":
                    additionalSourcePaths.Add(value);
                    break;
                case "--identity" when identityPath is null:
                    identityPath = value;
                    break;
                default:
                    return false;
            }
        }

        if (port is > 0 and < 1024 or > 65535 ||
            maximumConnections is < 1 or > 256)
        {
            return false;
        }

        options = new DebugFrameServeOptions(
            inputPath,
            port,
            maximumConnections,
            effectCatalogPath,
            assemblyName ?? "Finare.RemoteDebug",
            referencePaths,
            identityPath,
            additionalSourcePaths);
        return true;
    }

    private static ExecutionArgument[] ParseExecutionArguments(string argumentsJson)
    {
        using JsonDocument document = JsonDocument.Parse(argumentsJson);
        if (document.RootElement.ValueKind != JsonValueKind.Array)
        {
            throw new ExecutionInvocationException(
                "UVR1005",
                "--args must contain one JSON array whose elements match the method parameters.");
        }

        return document.RootElement
            .EnumerateArray()
            .Select(static element => new ExecutionArgument(element.GetRawText()))
            .ToArray();
    }

}
