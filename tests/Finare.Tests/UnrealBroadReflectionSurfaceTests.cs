using Finare.Unreal;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealBroadReflectionSurfaceTests
{
    private static readonly UnrealEngineIdentity TestEngine = new(5, 8, 4, "++UE5+Release-5.8");
    private static readonly MetadataReference[] BaseReferences = BuildBaseReferences();

    private static MetadataReference[] BuildBaseReferences()
    {
        var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") is string tpa)
        {
            foreach (string entry in tpa.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries))
            {
                if (File.Exists(entry))
                {
                    paths.Add(entry);
                }
            }
        }
        string unrealDll = typeof(UnrealObjectScript).Assembly.Location;
        paths.Add(unrealDll);
        string coreDll = Path.Combine(Path.GetDirectoryName(unrealDll)!, "Finare.Core.dll");
        if (File.Exists(coreDll)) paths.Add(coreDll);
        string runtimeDll = Path.Combine(Path.GetDirectoryName(unrealDll)!, "Finare.Runtime.dll");
        if (File.Exists(runtimeDll)) paths.Add(runtimeDll);
        return paths.Select(p => (MetadataReference)MetadataReference.CreateFromFile(p)).ToArray();
    }

    private static void AssertCompilesWithRoslyn(string source, string assemblyName)
    {
        SyntaxTree tree = CSharpSyntaxTree.ParseText(source);
        CSharpCompilation compilation = CSharpCompilation.Create(
            assemblyName,
            [tree],
            BaseReferences,
            new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));
        using var stream = new MemoryStream();
        var result = compilation.Emit(stream);
        if (!result.Success)
        {
            string errors = string.Join(Environment.NewLine, result.Diagnostics.Where(d => d.Severity == DiagnosticSeverity.Error));
            Assert.Fail($"Generated C# failed to compile:{Environment.NewLine}{errors}{Environment.NewLine}{source}");
        }
    }

    [Fact]
    public void BlueprintDefinedInterfaceProjectsViaReflectionFallbackAndCompiles()
    {
        const string interfacePath = "/Game/Interfaces/BPI_Interactable.BPI_Interactable_C";
        const string actorPath = "/Game/Actors/BP_Crate.BP_Crate_C";

        var manifest = UnrealReflectionManifest.Create(
            TestEngine,
            ["Game"],
            [
                new UnrealReflectedType(
                    interfacePath,
                    "BPI_Interactable_C",
                    "UBPI_Interactable_C",
                    "Game",
                    UnrealReflectedTypeKind.Class,
                    "/Script/CoreUObject.Interface",
                    new UnrealTypeTraits(Abstract: true, BlueprintType: true) { Interface = true },
                    [],
                    [
                        new UnrealReflectedFunction(
                            interfacePath + ":Interact",
                            "Interact",
                            new UnrealTypeReference(UnrealValueKind.Int32, "int32"),
                            [
                                new UnrealReflectedParameter(
                                    "Bonus",
                                    new UnrealTypeReference(UnrealValueKind.Int32, "int32"),
                                    UnrealParameterDirection.Input),
                            ],
                            new UnrealFunctionTraits(Static: false, Pure: false, Callable: true) { NativeInterfaceCall = false }),
                    ]),
                new UnrealReflectedType(
                    actorPath,
                    "BP_Crate_C",
                    "ABP_Crate_C",
                    "Game",
                    UnrealReflectedTypeKind.Class,
                    null,
                    new UnrealTypeTraits(Abstract: false, BlueprintType: true),
                    [],
                    [])
                {
                    InterfacePaths = [interfacePath],
                },
            ]);

        UnrealApiContractProjection projection = UnrealApiLibrary.Project(manifest, "Finare.TestGame");
        UnrealBindingGenerationResult managed = new UnrealBindingGenerator().Generate(
            projection.SelectedReflection,
            new UnrealBindingGeneratorOptions("Finare.TestGame"));
        UnrealNativeThunkGenerationResult native = new UnrealNativeThunkGenerator().Generate(
            projection.NativeReflection,
            new UnrealNativeThunkGeneratorOptions("TestThunks.h", "UE::Test"));
        UnrealBindingCoverageReport coverage = UnrealBindingCoverageReport.Create(projection, managed, native);

        Assert.Contains(projection.Contract.Policy.Rules, r =>
            r.MemberPath == interfacePath + ":Interact" && r.Route == UnrealBindingRoute.ReflectionFallback);
        UnrealBindingCoverageEntry entry = Assert.Single(coverage.Entries, e => e.Path == interfacePath + ":Interact");
        Assert.Equal(UnrealBindingDisposition.ReflectionFallback, entry.Disposition);
        Assert.Equal(0, coverage.Summary.RejectedCount);
        Assert.Contains("IsInterface = true", managed.Source, StringComparison.Ordinal);
        Assert.Contains("Interact(", managed.Source, StringComparison.Ordinal);
        AssertCompilesWithRoslyn(managed.Source, "BpInterfaceCompileTest");
    }

    [Fact]
    public void PureNativeInterfaceStillRequiresNativeThunk()
    {
        const string interfacePath = "/Script/TestMod.NativeOnlyInterface";
        var manifest = UnrealReflectionManifest.Create(
            TestEngine,
            ["TestMod"],
            [
                new UnrealReflectedType(
                    interfacePath,
                    "NativeOnlyInterface",
                    "UNativeOnlyInterface",
                    "TestMod",
                    UnrealReflectedTypeKind.Class,
                    "/Script/CoreUObject.Interface",
                    new UnrealTypeTraits(Abstract: true, BlueprintType: false) { Interface = true },
                    [],
                    [
                        new UnrealReflectedFunction(
                            interfacePath + ":DirectCall",
                            "DirectCall",
                            new UnrealTypeReference(UnrealValueKind.Void, "void"),
                            [],
                            new UnrealFunctionTraits(Static: false, Pure: false, Callable: true) { NativeInterfaceCall = true }),
                    ]),
            ]);

        UnrealApiContractProjection projection = UnrealApiLibrary.Project(manifest, "Finare.TestNative");
        Assert.DoesNotContain(projection.Contract.Policy.Rules, r =>
            r.MemberPath == interfacePath + ":DirectCall" && r.Route == UnrealBindingRoute.ReflectionFallback);
    }

    [Fact]
    public void ReflectedLatentFunctionWithLatentActionInfoProjectsAndCompiles()
    {
        const string latentStructPath = "/Script/Engine.LatentActionInfo";
        const string libPath = "/Script/Engine.KismetSystemLibrary";
        var manifest = UnrealReflectionManifest.Create(
            TestEngine,
            ["Engine"],
            [
                new UnrealReflectedType(
                    latentStructPath,
                    "LatentActionInfo",
                    "FLatentActionInfo",
                    "Engine",
                    UnrealReflectedTypeKind.Struct,
                    null,
                    new UnrealTypeTraits(Abstract: false, BlueprintType: true),
                    [
                        new UnrealReflectedProperty(
                            latentStructPath + ":Linkage",
                            "Linkage",
                            new UnrealTypeReference(UnrealValueKind.Int32, "int32"),
                            new UnrealPropertyAccess(Readable: true, Writable: true, EditorVisible: false, UnrealNativeAccess.Public)),
                    ],
                    []),
                new UnrealReflectedType(
                    libPath,
                    "KismetSystemLibrary",
                    "UKismetSystemLibrary",
                    "Engine",
                    UnrealReflectedTypeKind.Class,
                    null,
                    new UnrealTypeTraits(Abstract: false, BlueprintType: true),
                    [],
                    [
                        new UnrealReflectedFunction(
                            libPath + ":Delay",
                            "Delay",
                            new UnrealTypeReference(UnrealValueKind.Void, "void"),
                            [
                                new UnrealReflectedParameter(
                                    "Duration",
                                    new UnrealTypeReference(UnrealValueKind.Float32, "float"),
                                    UnrealParameterDirection.Input),
                                new UnrealReflectedParameter(
                                    "LatentInfo",
                                    new UnrealTypeReference(UnrealValueKind.Struct, "FLatentActionInfo", latentStructPath),
                                    UnrealParameterDirection.Input),
                            ],
                            new UnrealFunctionTraits(Static: true, Pure: false, Callable: true))
                        {
                            Metadata = new UnrealBlueprintMetadata { Latent = true, LatentInfoParameter = "LatentInfo" },
                        },
                    ]),
            ]);

        UnrealApiContractProjection projection = UnrealApiLibrary.Project(manifest, "Finare.TestLatent");
        UnrealBindingGenerationResult managed = new UnrealBindingGenerator().Generate(
            projection.SelectedReflection,
            new UnrealBindingGeneratorOptions("Finare.TestLatent"));

        Assert.Contains(projection.Contract.Policy.Rules, r =>
            r.MemberPath == libPath + ":Delay" && r.Route == UnrealBindingRoute.ReflectionFallback);
        Assert.Contains("Latent = true", managed.Source, StringComparison.Ordinal);
        Assert.Contains("LatentInfoParameter = \"LatentInfo\"", managed.Source, StringComparison.Ordinal);
        Assert.Contains("Delay(", managed.Source, StringComparison.Ordinal);
        AssertCompilesWithRoslyn(managed.Source, "LatentProjectionCompileTest");
    }

    [Fact]
    public void BlueprintUserDefinedStructFieldsProjectAndGenerateNativeView()
    {
        const string structPath = "/Game/Structs/S_ItemStats.S_ItemStats";
        var manifest = UnrealReflectionManifest.Create(
            TestEngine,
            ["Game"],
            [
                new UnrealReflectedType(
                    structPath,
                    "S_ItemStats",
                    "FS_ItemStats",
                    "Game",
                    UnrealReflectedTypeKind.Struct,
                    null,
                    new UnrealTypeTraits(Abstract: false, BlueprintType: true),
                    [
                        new UnrealReflectedProperty(
                            structPath + ":AttackPower",
                            "AttackPower",
                            new UnrealTypeReference(UnrealValueKind.Int32, "int32"),
                            new UnrealPropertyAccess(Readable: true, Writable: true, EditorVisible: true, UnrealNativeAccess.Public)),
                        new UnrealReflectedProperty(
                            structPath + ":HiddenInternal",
                            "HiddenInternal",
                            new UnrealTypeReference(UnrealValueKind.Int32, "int32"),
                            new UnrealPropertyAccess(Readable: true, Writable: false, EditorVisible: false, UnrealNativeAccess.Private)),
                    ],
                    []),
            ]);

        UnrealApiContractProjection projection = UnrealApiLibrary.Project(manifest, "Finare.TestStructs");
        UnrealBindingGenerationResult managed = new UnrealBindingGenerator().Generate(
            projection.SelectedReflection,
            new UnrealBindingGeneratorOptions("Finare.TestStructs"));

        Assert.Contains(structPath, projection.ReflectedStructPaths!);
        Assert.Contains("AttackPower", managed.Source, StringComparison.Ordinal);
        Assert.DoesNotContain("HiddenInternal", managed.Source, StringComparison.Ordinal);
        Assert.Contains("readonly record struct S_ItemStats", managed.Source, StringComparison.Ordinal);
        Assert.Contains("NativeView", managed.Source, StringComparison.Ordinal);
        AssertCompilesWithRoslyn(managed.Source, "BpStructCompileTest");
    }

    [Fact]
    public async Task TypedLoadObjectAsyncWrapsMatchingTypeAndRejectsMismatch()
    {
        var transport = new FakeAsyncTransport();
        var bridge = new FakeTypedBridge(transport, "/Script/Test.ExpectedActor");
        var script = new TestAsyncScript();
        var handle = UnrealObjectHandle.Create(0, 1);

        ((IUnrealManagedScript)script).OnStart(new UnrealScriptContext(bridge, handle, handle, 10, 1));
        try
        {
            Task<ExpectedActorView> okTask = script.LoadTypedAsync<ExpectedActorView>("/Game/Assets/A_Ok.A_Ok");
            transport.CompleteLast(UnrealObjectHandle.Create(1, 1), UnrealAsyncCompletionStatusV5.Succeeded);
            ((IUnrealManagedScript)script).OnTick(0.016f);
            ExpectedActorView loaded = await okTask;
            Assert.Equal(UnrealObjectHandle.Create(1, 1), loaded.Handle);

            bridge.ActiveClassPath = "/Script/Test.OtherObject";
            Task<ExpectedActorView> mismatchTask = script.LoadTypedAsync<ExpectedActorView>("/Game/Assets/A_Bad.A_Bad");
            transport.CompleteLast(UnrealObjectHandle.Create(2, 1), UnrealAsyncCompletionStatusV5.Succeeded);
            ((IUnrealManagedScript)script).OnTick(0.016f);
            await Assert.ThrowsAsync<InvalidCastException>(() => mismatchTask);
        }
        finally
        {
            ((IUnrealManagedScript)script).OnStop();
        }
    }

    [UnrealType("/Script/Test.ExpectedActor")]
    private sealed class ExpectedActorView(UnrealObjectHandle handle, IUnrealInvocationBridge bridge)
        : UnrealObject(handle, bridge);

    private sealed class TestAsyncScript : UnrealObjectScript
    {
        public Task<T> LoadTypedAsync<T>(string path) where T : UnrealObject => LoadObjectAsync<T>(path);
    }

    private sealed class FakeAsyncTransport : IUnrealAsyncServiceTransport
    {
        private readonly List<(ulong RequestId, ulong InstanceId, uint Generation, UnrealAsyncOperationV5 Op)> _pending = [];
        private readonly List<UnrealAsyncCompletionV5> _completed = [];
        public UnrealAsyncCapabilitiesV5 AsyncCapabilities => UnrealAsyncServiceAbiV5.RequiredCapabilities;

        public bool Submit(ulong ownerInstanceId, uint ownerGeneration, ulong requestId,
            UnrealAsyncOperationV5 operation, float durationSeconds, float timeoutSeconds, string payload)
        {
            _pending.Add((requestId, ownerInstanceId, ownerGeneration, operation));
            return true;
        }

        public void CompleteLast(UnrealObjectHandle handle, UnrealAsyncCompletionStatusV5 status)
        {
            var item = _pending[^1];
            _pending.RemoveAt(_pending.Count - 1);
            _completed.Add(new UnrealAsyncCompletionV5
            {
                RequestId = item.RequestId,
                OwnerInstanceId = item.InstanceId,
                OwnerGeneration = item.Generation,
                Operation = item.Op,
                Status = status,
                ResultHandle = handle.Value,
            });
        }

        public bool PumpOwner(ulong ownerInstanceId, uint ownerGeneration, float deltaSeconds) => true;

        public bool Cancel(ulong ownerInstanceId, uint ownerGeneration, ulong requestId) =>
            _pending.RemoveAll(p => p.RequestId == requestId) > 0;

        public bool Poll(ulong ownerInstanceId, uint ownerGeneration, out ulong worldHostId, out UnrealAsyncCompletionV5[] completions)
        {
            worldHostId = 1;
            completions = _completed.Where(c => c.OwnerInstanceId == ownerInstanceId && c.OwnerGeneration == ownerGeneration).ToArray();
            _completed.RemoveAll(c => c.OwnerInstanceId == ownerInstanceId && c.OwnerGeneration == ownerGeneration);
            return true;
        }

        public uint CancelOwner(ulong ownerInstanceId, uint ownerGeneration) =>
            (uint)_pending.RemoveAll(p => p.InstanceId == ownerInstanceId && p.Generation == ownerGeneration);
    }

    private sealed class FakeTypedBridge(FakeAsyncTransport transport, string initialClassPath)
        : IUnrealInvocationBridge, IUnrealObjectTypeBridge, IUnrealAsyncServiceProvider
    {
        public string ActiveClassPath { get; set; } = initialClassPath;
        public IUnrealAsyncServiceTransport? AsyncTransport => transport;
        public T ReadProperty<T>(UnrealObjectHandle target, string path) => throw new NotSupportedException();
        public void WriteProperty<T>(UnrealObjectHandle target, string path, T value) => throw new NotSupportedException();
        public T Invoke<T>(UnrealObjectHandle target, string path, IReadOnlyList<object?> arguments) => throw new NotSupportedException();
        public void Invoke(UnrealObjectHandle target, string path, IReadOnlyList<object?> arguments) => throw new NotSupportedException();
        public IReadOnlyList<string> GetObjectTypePaths(UnrealObjectHandle target) => [ActiveClassPath];
        public bool IsObjectOfClass(UnrealObjectHandle target, string classPath) =>
            string.Equals(ActiveClassPath, classPath, StringComparison.Ordinal);
    }
}
