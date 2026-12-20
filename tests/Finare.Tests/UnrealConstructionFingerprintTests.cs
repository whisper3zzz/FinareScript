using System.Runtime.Loader;
using System.Text;
using Finare.Unreal;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed unsafe class UnrealConstructionFingerprintTests
{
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
        paths.Add(typeof(UnrealObjectScript).Assembly.Location);
        string coreDll = Path.Combine(Path.GetDirectoryName(typeof(UnrealObjectScript).Assembly.Location)!, "Finare.Core.dll");
        if (File.Exists(coreDll)) paths.Add(coreDll);
        string runtimeDll = Path.Combine(Path.GetDirectoryName(typeof(UnrealObjectScript).Assembly.Location)!, "Finare.Runtime.dll");
        if (File.Exists(runtimeDll)) paths.Add(runtimeDll);
        return paths.Select(p => (MetadataReference)MetadataReference.CreateFromFile(p)).ToArray();
    }

    private static string CompileToTempDll(string source, string assemblyName, string tempDir)
    {
        SyntaxTree tree = CSharpSyntaxTree.ParseText(source);
        CSharpCompilation compilation = CSharpCompilation.Create(
            assemblyName,
            [tree],
            BaseReferences,
            new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary, optimizationLevel: OptimizationLevel.Debug));

        string dllPath = Path.Combine(tempDir, assemblyName + ".dll");
        var emit = compilation.Emit(dllPath);
        if (!emit.Success)
        {
            string diagnostics = string.Join(Environment.NewLine, emit.Diagnostics.Where(d => d.Severity == DiagnosticSeverity.Error));
            throw new InvalidOperationException($"Test compilation failed:{Environment.NewLine}{diagnostics}");
        }
        return dllPath;
    }

    private static (int Status, string Output) InvokeHasConstruction(string dllPath, string typeName)
    {
        UnrealManagedEntryApiV2 api = default;
        delegate* unmanaged[Cdecl]<UnrealManagedEntryApiV2*, int> getApi = &UnrealWorldManagedEntryPoint.GetManagedEntryApiV2;
        int initStatus = getApi(&api);
        Assert.Equal(0, initStatus);
        var entry = (delegate* unmanaged[Cdecl]<byte*, int, byte*, int, byte*, int, int>)api.HasConstruction;
        byte[] programBytes = Encoding.UTF8.GetBytes(dllPath);
        byte[] typeBytes = Encoding.UTF8.GetBytes(typeName);
        byte[] outputBuffer = new byte[4096];
        fixed (byte* pProg = programBytes, pType = typeBytes, pOut = outputBuffer)
        {
            int status = entry(
                pProg, programBytes.Length,
                pType, typeBytes.Length,
                pOut, outputBuffer.Length);
            int nullIndex = Array.IndexOf(outputBuffer, (byte)0);
            string text = nullIndex > 0 ? Encoding.UTF8.GetString(outputBuffer, 0, nullIndex) : string.Empty;
            return (status, text);
        }
    }

    private static string ComputeInCollectibleContext(string dllPath, string typeName)
    {
        var alc = new AssemblyLoadContext("CtorFingerprintTest", isCollectible: true);
        try
        {
            using FileStream fs = File.OpenRead(dllPath);
            var asm = alc.LoadFromStream(fs);
            Type scriptType = asm.GetType(typeName, throwOnError: true)!;
            return UnrealConstructionFingerprint.Compute(scriptType, dllPath);
        }
        finally
        {
            alc.Unload();
        }
    }

    private static string WithTempDir(Func<string, string> action)
    {
        string dir = Path.Combine(Path.GetTempPath(), "FinareCtorFp_" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            return action(dir);
        }
        finally
        {
            try { Directory.Delete(dir, recursive: true); } catch { }
        }
    }

    [Fact]
    public void UnrelatedMethodAndClassEditsProduceIdenticalFingerprint()
    {
        WithTempDir(dir =>
        {
            const string sourceV1 = """
                using Finare.Unreal;

                public sealed class SampleActorScript : UnrealObjectScript
                {
                    public void TickGameplay() { _ = 1 + 2; }
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        SetupBody(context, "Body");
                    }
                    private static void SetupBody(UnrealConstructionContext ctx, string name)
                    {
                        _ = name.Length;
                        _ = ctx.IsClassDefaultObject;
                    }
                }
                """;
            const string sourceV2 = """
                using Finare.Unreal;

                public sealed class UnrelatedHelperA { public int X => 42; }
                public sealed class UnrelatedHelperB { public string Hello() => "added string shifts tokens"; }

                public sealed class SampleActorScript : UnrealObjectScript
                {
                    public void AddedMethodBeforeOnConstruct() { _ = "shifts metadata tokens"; }
                    public void TickGameplay() { _ = 999 * 777; }
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        SetupBody(context, "Body");
                    }
                    private static void SetupBody(UnrealConstructionContext ctx, string name)
                    {
                        _ = name.Length;
                        _ = ctx.IsClassDefaultObject;
                    }
                }
                """;

            string dll1 = CompileToTempDll(sourceV1, "CtorUnrelV1", dir);
            string dll2 = CompileToTempDll(sourceV2, "CtorUnrelV2", dir);
            string fp1 = ComputeInCollectibleContext(dll1, "SampleActorScript");
            string fp2 = ComputeInCollectibleContext(dll2, "SampleActorScript");

            Assert.StartsWith(UnrealConstructionFingerprint.Prefix, fp1, StringComparison.Ordinal);
            Assert.Equal(fp1, fp2);
            return fp1;
        });
    }

    [Fact]
    public void ChangingLiteralOrSubobjectNameInOnConstructChangesFingerprint()
    {
        WithTempDir(dir =>
        {
            const string template = """
                using Finare.Unreal;

                public sealed class SampleActorScript : UnrealObjectScript
                {
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        _ = context.GetDefaultSubobject<UnrealObject>("__NAME__");
                    }
                }
                """;

            string dll1 = CompileToTempDll(template.Replace("__NAME__", "Body"), "CtorLitV1", dir);
            string dll2 = CompileToTempDll(template.Replace("__NAME__", "Chassis"), "CtorLitV2", dir);
            string fp1 = ComputeInCollectibleContext(dll1, "SampleActorScript");
            string fp2 = ComputeInCollectibleContext(dll2, "SampleActorScript");

            Assert.NotEqual(fp1, fp2);
            return fp1;
        });
    }

    [Fact]
    public void ChangingPrivateHelperCalledByOnConstructChangesFingerprint()
    {
        WithTempDir(dir =>
        {
            const string template = """
                using Finare.Unreal;

                public sealed class SampleActorScript : UnrealObjectScript
                {
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        Configure();
                    }
                    private static int Configure() => __VAL__;
                }
                """;

            string dll1 = CompileToTempDll(template.Replace("__VAL__", "100"), "CtorHelpV1", dir);
            string dll2 = CompileToTempDll(template.Replace("__VAL__", "200"), "CtorHelpV2", dir);
            Assert.NotEqual(
                ComputeInCollectibleContext(dll1, "SampleActorScript"),
                ComputeInCollectibleContext(dll2, "SampleActorScript"));
            return string.Empty;
        });
    }

    [Fact]
    public void ChangingStaticInitializerUsedByOnConstructChangesFingerprint()
    {
        WithTempDir(dir =>
        {
            const string template = """
                using Finare.Unreal;

                public sealed class SampleActorScript : UnrealObjectScript
                {
                    private static readonly float DefaultSpeed = ComputeSpeed();
                    private static float ComputeSpeed() => __SPEED__f;

                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        _ = DefaultSpeed;
                    }
                }
                """;

            string dll1 = CompileToTempDll(template.Replace("__SPEED__", "400"), "CtorCctorV1", dir);
            string dll2 = CompileToTempDll(template.Replace("__SPEED__", "600"), "CtorCctorV2", dir);
            Assert.NotEqual(
                ComputeInCollectibleContext(dll1, "SampleActorScript"),
                ComputeInCollectibleContext(dll2, "SampleActorScript"));
            return string.Empty;
        });
    }

    [Fact]
    public void ChangingBaseOnConstructChangesDerivedFingerprint()
    {
        WithTempDir(dir =>
        {
            const string template = """
                using Finare.Unreal;

                public abstract class BaseActorScript : UnrealObjectScript
                {
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        System.GC.KeepAlive(__BASE__);
                    }
                }

                public sealed class DerivedActorScript : BaseActorScript
                {
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        base.OnConstruct(context);
                    }
                }
                """;

            string dll1 = CompileToTempDll(template.Replace("__BASE__", "1"), "CtorBaseV1", dir);
            string dll2 = CompileToTempDll(template.Replace("__BASE__", "2"), "CtorBaseV2", dir);
            Assert.NotEqual(
                ComputeInCollectibleContext(dll1, "DerivedActorScript"),
                ComputeInCollectibleContext(dll2, "DerivedActorScript"));
            return string.Empty;
        });
    }

    [Fact]
    public void HasConstructionReturnsDigestForHookAndEmptyForNoHook()
    {
        WithTempDir(dir =>
        {
            const string source = """
                using Finare.Unreal;

                public sealed class NoHookScript : UnrealObjectScript
                {
                    public void Tick() { }
                }

                public sealed class WithHookScript : UnrealObjectScript
                {
                    protected override void OnConstruct(UnrealConstructionContext context)
                    {
                        _ = "Body";
                    }
                }
                """;

            string dll = CompileToTempDll(source, "CtorEntryApi", dir);
            (int noHookStatus, string noHookOutput) = InvokeHasConstruction(dll, "NoHookScript");
            Assert.Equal(0, noHookStatus);
            Assert.Equal(string.Empty, noHookOutput);

            (int hookStatus, string hookOutput) = InvokeHasConstruction(dll, "WithHookScript");
            Assert.Equal(1, hookStatus);
            Assert.StartsWith(UnrealConstructionFingerprint.Prefix, hookOutput, StringComparison.Ordinal);
            return hookOutput;
        });
    }
}
