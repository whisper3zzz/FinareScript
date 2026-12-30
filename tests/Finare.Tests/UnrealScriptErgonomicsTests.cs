using System.Reflection;
using Finare.Unreal;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealScriptErgonomicsTests
{
    [UnrealType("/Script/Test.FakeActor")]
    private sealed class FakeActor(UnrealObjectHandle handle, IUnrealInvocationBridge bridge)
        : UnrealObject(handle, bridge);

    [UnrealType("/Script/Test.FakeComponent")]
    private sealed class FakeComponent(UnrealObjectHandle handle, IUnrealInvocationBridge bridge)
        : UnrealObject(handle, bridge);

    [UnrealType("/Script/Test.FakeAsset")]
    private sealed class FakeAsset(UnrealObjectHandle handle, IUnrealInvocationBridge bridge)
        : UnrealObject(handle, bridge);

    [UnrealType("/Script/Test.FakeLibrary")]
    private sealed class FakeLibrary(UnrealObjectHandle handle, IUnrealInvocationBridge bridge)
        : UnrealObject(handle, bridge)
    {
        public static FakeLibrary Current => UnrealScriptCallScope.CreateService<FakeLibrary>();
        public UnrealObjectHandle BoundTarget => Handle;
    }

    private sealed class FakeErgonomicsBridge :
        IUnrealInvocationBridge,
        IUnrealObjectBridgeScope,
        IUnrealObjectTypeBridge
    {
        public object IdentityScope => this;
        public List<(string Path, IReadOnlyList<object?> Args)> Calls { get; } = [];
        public UnrealObjectHandle ComponentHandle { get; init; } = new((1UL << 32) | 20UL);
        public UnrealObjectHandle OtherComponentHandle { get; init; } = new((1UL << 32) | 21UL);
        public UnrealObjectHandle SpawnedHandle { get; init; } = new((1UL << 32) | 30UL);
        public UnrealObjectHandle AssetHandle { get; init; } = new((1UL << 32) | 40UL);
        public UnrealClassHandle ClassHandle { get; init; } = new((1UL << 32) | 50UL);

        public void ValidateAccess(UnrealObjectHandle handle)
        {
            if (!handle.IsWellFormed)
            {
                throw new ArgumentException("Invalid handle.");
            }
        }

        public IReadOnlyList<string> GetObjectTypePaths(UnrealObjectHandle target) =>
            (target.Value & 0xFFFFFFFFUL) switch
            {
                10 => ["/Script/Test.FakeActor", "/Script/CoreUObject.Object"],
                20 or 21 => ["/Script/Test.FakeComponent", "/Script/CoreUObject.Object"],
                30 => ["/Script/Test.FakeActor", "/Script/CoreUObject.Object"],
                40 => ["/Script/Test.FakeAsset", "/Script/CoreUObject.Object"],
                _ => ["/Script/CoreUObject.Object"],
            };

        public bool IsObjectOfClass(UnrealObjectHandle target, string classPath) =>
            GetObjectTypePaths(target).Contains(classPath, StringComparer.Ordinal);

        public T ReadProperty<T>(UnrealObjectHandle target, string propertyPath) =>
            throw new NotSupportedException();

        public void WriteProperty<T>(UnrealObjectHandle target, string propertyPath, T value) =>
            throw new NotSupportedException();

        public T Invoke<T>(UnrealObjectHandle target, string functionPath, IReadOnlyList<object?> arguments)
        {
            Calls.Add((functionPath, arguments));
            object result = functionPath switch
            {
                "/Script/FinareRuntime.FinareWorldLibrary:LoadClassByPath" => ClassHandle,
                "/Script/FinareRuntime.FinareWorldLibrary:LoadObjectByPath" => AssetHandle,
                "/Script/FinareRuntime.FinareWorldLibrary:SpawnActor" => SpawnedHandle,
                "/Script/Engine.Actor:GetComponentByClass" => ComponentHandle,
                "/Script/Engine.Actor:K2_GetComponentsByClass" => (IReadOnlyList<UnrealObjectHandle>)[OtherComponentHandle, ComponentHandle],
                "/Script/Engine.KismetSystemLibrary:GetObjectName" =>
                    ((UnrealObjectHandle)arguments[0]!).Value == ComponentHandle.Value ? "GunLocation" : "OtherComp",
                _ => throw new NotSupportedException($"Unexpected call '{functionPath}'."),
            };
            return (T)result;
        }

        public void Invoke(UnrealObjectHandle target, string functionPath, IReadOnlyList<object?> arguments) =>
            throw new NotSupportedException();
    }

    private sealed class TestErgonomicsScript : UnrealActorScript
    {
        public bool ScopeActiveInBeginPlay { get; private set; }
        public UnrealObjectHandle CurrentLibraryTargetInBeginPlay { get; private set; }
        public bool ScopeActiveInTick { get; private set; }
        public bool ScopeActiveInEndPlay { get; private set; }

        public FakeActor GetTargetActor() => TargetAs<FakeActor>();
        public FakeActor GetHostActor() => HostAs<FakeActor>();
        public FakeLibrary GetLibrary() => Library<FakeLibrary>();
        public UnrealClassHandle GetComponentClass() => LoadClass<FakeComponent>();
        public FakeAsset? GetAsset(string path) => LoadObject<FakeAsset>(path);
        public FakeActor? Spawn(string path) => SpawnActor<FakeActor>(path);
        public FakeComponent? GetFirstComponent() => FindComponent<FakeComponent>();
        public FakeComponent? GetNamedComponent(string name) => FindComponentByName<FakeComponent>(name);

        protected override void OnBeginPlay()
        {
            ScopeActiveInBeginPlay = UnrealScriptCallScope.HasCurrent;
            CurrentLibraryTargetInBeginPlay = FakeLibrary.Current.BoundTarget;
        }

        protected override void OnTick(float deltaSeconds)
        {
            ScopeActiveInTick = UnrealScriptCallScope.HasCurrent &&
                FakeLibrary.Current.BoundTarget == TargetHandle;
        }

        protected override void OnEndPlay()
        {
            ScopeActiveInEndPlay = UnrealScriptCallScope.HasCurrent &&
                FakeLibrary.Current.BoundTarget == TargetHandle;
        }
    }

    [Fact]
    public void AmbientCallScopeSupportsNestingRestoresOnExceptionAndRejectsMissingScope()
    {
        Assert.False(UnrealScriptCallScope.HasCurrent);
        Assert.Throws<InvalidOperationException>(() => FakeLibrary.Current);

        var bridge = new FakeErgonomicsBridge();
        var outerTarget = new UnrealObjectHandle((1UL << 32) | 10UL);
        var innerTarget = new UnrealObjectHandle((1UL << 32) | 20UL);

        using (UnrealScriptCallScope.Enter(outerTarget, bridge))
        {
            Assert.True(UnrealScriptCallScope.HasCurrent);
            Assert.Equal(outerTarget, FakeLibrary.Current.BoundTarget);

            Assert.Throws<InvalidOperationException>((Action)(() =>
            {
                using (UnrealScriptCallScope.Enter(innerTarget, bridge))
                {
                    Assert.Equal(innerTarget, FakeLibrary.Current.BoundTarget);
                    throw new InvalidOperationException("boom");
                }
            }));

            Assert.True(UnrealScriptCallScope.HasCurrent);
            Assert.Equal(outerTarget, FakeLibrary.Current.BoundTarget);
        }

        Assert.False(UnrealScriptCallScope.HasCurrent);
    }

    [Fact]
    public void ScriptErgonomicsHelpersAndLifecycleScopesWorkEndToEnd()
    {
        var bridge = new FakeErgonomicsBridge();
        var target = new UnrealObjectHandle((1UL << 32) | 10UL);
        var context = new UnrealScriptContext(bridge, target, target, InstanceId: 1, Generation: 1);
        var script = new TestErgonomicsScript();
        var managed = (IUnrealManagedScript)script;

        managed.OnStart(context);
        try
        {
            Assert.True(script.ScopeActiveInBeginPlay);
            Assert.Equal(target, script.CurrentLibraryTargetInBeginPlay);
            Assert.False(UnrealScriptCallScope.HasCurrent);

            managed.OnTick(0.016f);
            Assert.True(script.ScopeActiveInTick);
            Assert.False(UnrealScriptCallScope.HasCurrent);

            Assert.Equal(target, script.GetTargetActor().Handle);
            Assert.Equal(target, script.GetHostActor().Handle);
            Assert.Equal(target, script.GetLibrary().BoundTarget);
            Assert.Equal(bridge.ClassHandle, script.GetComponentClass());
            Assert.Equal(bridge.AssetHandle, script.GetAsset("/Game/Test.Test")?.Handle);
            Assert.Equal(bridge.SpawnedHandle, script.Spawn("/Game/Test.BP_Test_C")?.Handle);
            Assert.Equal(bridge.ComponentHandle, script.GetFirstComponent()?.Handle);
            Assert.Equal(bridge.ComponentHandle, script.GetNamedComponent("GunLocation")?.Handle);
            Assert.Null(script.GetNamedComponent("Missing"));
        }
        finally
        {
            managed.OnStop();
        }

        Assert.True(script.ScopeActiveInEndPlay);
        Assert.False(UnrealScriptCallScope.HasCurrent);
    }

    [Fact]
    public void BindingGeneratorEmitsCurrentAccessorForStaticLibrariesAndCompiles()
    {
        var manifest = UnrealReflectionManifest.Create(
            new UnrealEngineIdentity(5, 8, 4, "test"),
            ["Engine"],
            [
                new UnrealReflectedType(
                    "/Script/Engine.TestStatics",
                    "TestStatics",
                    "UTestStatics",
                    "Engine",
                    UnrealReflectedTypeKind.Class,
                    "/Script/Engine.BlueprintFunctionLibrary",
                    new UnrealTypeTraits(false, false),
                    [],
                    [
                        new UnrealReflectedFunction(
                            "/Script/Engine.TestStatics:Ping",
                            "Ping",
                            new UnrealTypeReference(UnrealValueKind.Int32, "int32"),
                            [],
                            new UnrealFunctionTraits(true, false, true)),
                    ],
                    "TestStatics.h"),
            ]);

        UnrealBindingGenerationResult result = new UnrealBindingGenerator().Generate(
            manifest,
            new UnrealBindingGeneratorOptions("Finare.TestGenerated"));

        Assert.Contains(
            "public static TestStatics Current => global::Finare.Unreal.UnrealScriptCallScope.CreateService<TestStatics>();",
            result.Source,
            StringComparison.Ordinal);

        SyntaxTree tree = CSharpSyntaxTree.ParseText(result.Source);
        string runtimeDir = Path.GetDirectoryName(typeof(object).Assembly.Location)!;
        MetadataReference[] references =
        [
            MetadataReference.CreateFromFile(Path.Combine(runtimeDir, "System.Runtime.dll")),
            MetadataReference.CreateFromFile(Path.Combine(runtimeDir, "System.Collections.dll")),
            MetadataReference.CreateFromFile(typeof(object).Assembly.Location),
            MetadataReference.CreateFromFile(typeof(UnrealObject).Assembly.Location),
        ];
        CSharpCompilation compilation = CSharpCompilation.Create(
            "Finare.TestGenerated.Check",
            [tree],
            references,
            new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));
        using var stream = new MemoryStream();
        var emit = compilation.Emit(stream);
        Assert.True(emit.Success, string.Join(Environment.NewLine, emit.Diagnostics));
    }

    [Fact]
    public void BindingGeneratorProjectsStructDefaultParameterOverloadsAndCompiles()
    {
        var manifest = UnrealReflectionManifest.Create(
            new UnrealEngineIdentity(5, 8, 4, "test"),
            ["CoreUObject", "Engine"],
            [
                new UnrealReflectedType(
                    "/Script/CoreUObject.Vector2D",
                    "Vector2D",
                    "FVector2D",
                    "CoreUObject",
                    UnrealReflectedTypeKind.Struct,
                    null,
                    new UnrealTypeTraits(false, false),
                    [
                        new UnrealReflectedProperty("/Script/CoreUObject.Vector2D:X", "X", new UnrealTypeReference(UnrealValueKind.Float64, "double"), new UnrealPropertyAccess(true, true, true)),
                        new UnrealReflectedProperty("/Script/CoreUObject.Vector2D:Y", "Y", new UnrealTypeReference(UnrealValueKind.Float64, "double"), new UnrealPropertyAccess(true, true, true)),
                    ],
                    [],
                    "UObject/NoExportTypes.h"),
                new UnrealReflectedType(
                    "/Script/CoreUObject.LinearColor",
                    "LinearColor",
                    "FLinearColor",
                    "CoreUObject",
                    UnrealReflectedTypeKind.Struct,
                    null,
                    new UnrealTypeTraits(false, false),
                    [
                        new UnrealReflectedProperty("/Script/CoreUObject.LinearColor:A", "A", new UnrealTypeReference(UnrealValueKind.Float32, "float"), new UnrealPropertyAccess(true, true, true)),
                        new UnrealReflectedProperty("/Script/CoreUObject.LinearColor:B", "B", new UnrealTypeReference(UnrealValueKind.Float32, "float"), new UnrealPropertyAccess(true, true, true)),
                        new UnrealReflectedProperty("/Script/CoreUObject.LinearColor:G", "G", new UnrealTypeReference(UnrealValueKind.Float32, "float"), new UnrealPropertyAccess(true, true, true)),
                        new UnrealReflectedProperty("/Script/CoreUObject.LinearColor:R", "R", new UnrealTypeReference(UnrealValueKind.Float32, "float"), new UnrealPropertyAccess(true, true, true)),
                    ],
                    [],
                    "UObject/NoExportTypes.h"),
                new UnrealReflectedType(
                    "/Script/Engine.DefaultStructDemo",
                    "DefaultStructDemo",
                    "UDefaultStructDemo",
                    "Engine",
                    UnrealReflectedTypeKind.Class,
                    "/Script/CoreUObject.Object",
                    new UnrealTypeTraits(false, false),
                    [],
                    [
                        new UnrealReflectedFunction(
                            "/Script/Engine.DefaultStructDemo:Configure",
                            "Configure",
                            new UnrealTypeReference(UnrealValueKind.String, "FString"),
                            [
                                new UnrealReflectedParameter("Label", new UnrealTypeReference(UnrealValueKind.String, "FString"), UnrealParameterDirection.Input) { DefaultValue = "i am default" },
                                new UnrealReflectedParameter("Vec", new UnrealTypeReference(UnrealValueKind.Struct, "FVector", "/Script/CoreUObject.Vector"), UnrealParameterDirection.Input) { DefaultValue = "1.100000,2.200000,3.300000" },
                                new UnrealReflectedParameter("Rot", new UnrealTypeReference(UnrealValueKind.Struct, "FRotator", "/Script/CoreUObject.Rotator"), UnrealParameterDirection.Input) { DefaultValue = "(Pitch=0.0,Yaw=90.0,Roll=0.0)" },
                                new UnrealReflectedParameter("Size", new UnrealTypeReference(UnrealValueKind.Struct, "FVector2D", "/Script/CoreUObject.Vector2D"), UnrealParameterDirection.Input) { DefaultValue = "(X=0.500,Y=0.250)" },
                                new UnrealReflectedParameter("Color", new UnrealTypeReference(UnrealValueKind.Struct, "FLinearColor", "/Script/CoreUObject.LinearColor"), UnrealParameterDirection.Input) { DefaultValue = "(R=1.000000,G=0.500000,B=0.000000,A=1.000000)" },
                            ],
                            new UnrealFunctionTraits(false, false, true)),
                    ],
                    "DefaultStructDemo.h"),
            ]);

        UnrealBindingGenerationResult result = new UnrealBindingGenerator().Generate(
            manifest,
            new UnrealBindingGeneratorOptions("Finare.TestGenerated"));

        Assert.DoesNotContain(result.Diagnostics, static d => d.Code == "USUE2008");
        Assert.Contains("public string Configure()", result.Source, StringComparison.Ordinal);
        Assert.Contains("new global::Finare.Unreal.UnrealVector(1.1d, 2.2d, 3.3d)", result.Source, StringComparison.Ordinal);
        Assert.Contains("new global::Finare.Unreal.UnrealRotator(0d, 90d, 0d)", result.Source, StringComparison.Ordinal);
        Assert.Contains("new Vector2D(X: 0.5d, Y: 0.25d)", result.Source, StringComparison.Ordinal);
        Assert.Contains("new LinearColor(A: 1f, B: 0f, G: 0.5f, R: 1f)", result.Source, StringComparison.Ordinal);

        SyntaxTree tree = CSharpSyntaxTree.ParseText(result.Source);
        string runtimeDir = Path.GetDirectoryName(typeof(object).Assembly.Location)!;
        MetadataReference[] references =
        [
            MetadataReference.CreateFromFile(Path.Combine(runtimeDir, "System.Runtime.dll")),
            MetadataReference.CreateFromFile(Path.Combine(runtimeDir, "System.Collections.dll")),
            MetadataReference.CreateFromFile(typeof(object).Assembly.Location),
            MetadataReference.CreateFromFile(typeof(UnrealObject).Assembly.Location),
        ];
        CSharpCompilation compilation = CSharpCompilation.Create(
            "Finare.TestGenerated.DefaultsCheck",
            [tree],
            references,
            new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));
        using var stream = new MemoryStream();
        var emit = compilation.Emit(stream);
        Assert.True(emit.Success, string.Join(Environment.NewLine, emit.Diagnostics));
    }
}
