using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Finare.Core;
using Finare.Cli;
using Finare.CSharp;
using Finare.Unreal;
using Microsoft.CodeAnalysis;

namespace Finare.Tests;

[Trait("Category", "Delivery")]
public sealed class UnrealProjectAdoptionTests
{
    [Fact]
    public void CliPreviewsAppliesDiagnosesAndRerunsWithoutProductDiff()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        byte[] originalProject = File.ReadAllBytes(fixture.ProjectPath);
        string previewReport = Path.Combine(fixture.Root, "preview.json");

        int preview = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--sdk-root",
            fixture.SdkRoot,
            "--preview",
            "--report",
            previewReport,
        ]);

        Assert.Equal(0, preview);
        Assert.Equal(originalProject, File.ReadAllBytes(fixture.ProjectPath));
        Assert.False(Directory.Exists(Path.Combine(fixture.ProjectRoot, "Plugins", "Finare")));
        using (JsonDocument plan = JsonDocument.Parse(File.ReadAllText(previewReport)))
        {
            Assert.Equal(
                UnrealProjectAdoptionService.PlanSchemaVersion,
                plan.RootElement.GetProperty("schemaVersion").GetString());
            Assert.Equal("ready", plan.RootElement.GetProperty("status").GetString());
            Assert.True(plan.RootElement.GetProperty("summary").GetProperty("changed").GetInt32() > 5);
            Assert.Equal(0, plan.RootElement.GetProperty("summary").GetProperty("conflicts").GetInt32());
        }

        int applied = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--sdk-root",
            fixture.SdkRoot,
            "--apply",
        ]);

        Assert.Equal(0, applied);
        Assert.False(Directory.Exists(Path.Combine(fixture.ProjectRoot, "Contracts")));
        JsonObject project = JsonNode.Parse(File.ReadAllText(fixture.ProjectPath))!.AsObject();
        Assert.Equal("preserved", project["FixtureField"]!.GetValue<string>());
        JsonObject plugin = Assert.Single(
            project["Plugins"]!.AsArray().OfType<JsonObject>(),
            candidate => candidate["Name"]!.GetValue<string>() == "Finare");
        Assert.True(plugin["Enabled"]!.GetValue<bool>());
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Managed",
            "AdoptGame.Finare",
            "FirstScript.cs")));
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Binaries",
            "Managed",
            "Finare.Unreal.dll")));
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Tools",
            "start-finare-authoring.ps1")));
        string solutionPath = Path.Combine(
            fixture.ProjectRoot,
            "Managed",
            "AdoptGame.Finare",
            "AdoptGame.Finare.slnx");
        string workspacePath = Path.Combine(
            fixture.ProjectRoot,
            "AdoptGame.Finare.code-workspace");
        string ideManifestPath = Path.Combine(
            fixture.ProjectRoot,
            "Managed",
            "Finare.ide.json");
        Assert.True(File.Exists(solutionPath));
        Assert.Contains("AdoptGame.Finare.csproj", File.ReadAllText(solutionPath));
        Assert.True(File.Exists(workspacePath));
        using (JsonDocument workspace = JsonDocument.Parse(File.ReadAllText(workspacePath)))
        {
            Assert.Contains(
                workspace.RootElement.GetProperty("tasks").GetProperty("tasks").EnumerateArray(),
                static task => task.GetProperty("label").GetString() ==
                    "Finare: Build and prepare Unreal");
            JsonElement debugger = Assert.Single(
                workspace.RootElement.GetProperty("launch").GetProperty("configurations").EnumerateArray());
            Assert.Equal("coreclr", debugger.GetProperty("type").GetString());
            Assert.Equal("attach", debugger.GetProperty("request").GetString());
        }
        using (JsonDocument ideManifest = JsonDocument.Parse(File.ReadAllText(ideManifestPath)))
        {
            Assert.Equal(
                "unifiedscript.ide-workspace/v0.1",
                ideManifest.RootElement.GetProperty("schemaVersion").GetString());
            Assert.Equal(
                "Managed/AdoptGame.Finare/Generated/Unreal.bindings.generated.cs",
                ideManifest.RootElement.GetProperty("typedApi")
                    .GetProperty("generatedBindings").GetString());
        }
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Tools",
            "Documentation",
            "GETTING_STARTED.md")));

        string doctorReport = Path.Combine(fixture.Root, "doctor.json");
        int doctor = Program.Main([
            "doctor",
            fixture.ProjectPath,
            "--engine-root",
            fixture.EngineRoot,
            "--report",
            doctorReport,
        ]);
        Assert.Equal(0, doctor);
        using (JsonDocument report = JsonDocument.Parse(File.ReadAllText(doctorReport)))
        {
            Assert.Equal("passed", report.RootElement.GetProperty("status").GetString());
            Assert.Equal(0, report.RootElement.GetProperty("summary").GetProperty("failed").GetInt32());
            Assert.True(report.RootElement.GetProperty("summary").GetProperty("warnings").GetInt32() >= 1);
        }

        IReadOnlyDictionary<string, string> beforeRerun = SnapshotProductFiles(fixture.ProjectRoot);
        int rerun = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--sdk-root",
            Path.Combine(fixture.ProjectRoot, "Plugins", "Finare"),
        ]);
        Assert.Equal(0, rerun);
        Assert.Equal(beforeRerun, SnapshotProductFiles(fixture.ProjectRoot));
    }

    [Fact]
    public void TargetDiscoveryUsesTargetRulesTypeAndIgnoresClientAndServerFiles()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        UnrealProjectAdoptionPlan plan = fixture.CreatePlan();
        UnrealProjectAdoptionDesiredFile onboarding = Assert.Single(
            plan.DesiredFiles,
            file => file.RelativePath == "Config/Finare.onboarding.json");
        using JsonDocument document = JsonDocument.Parse(onboarding.Content);
        Assert.Equal(
            "AdoptGameEditor",
            document.RootElement.GetProperty("editorTarget").GetString());
        Assert.Equal(
            "AdoptGame",
            document.RootElement.GetProperty("gameTarget").GetString());
    }

    [Fact]
    public void FirstScriptTemplateTreatsInstigatorAsOptional()
    {
        DirectoryInfo? repository = new(AppContext.BaseDirectory);
        while (repository is not null &&
               !File.Exists(Path.Combine(repository.FullName, "Finare.slnx")))
        {
            repository = repository.Parent;
        }
        Assert.NotNull(repository);
        string template = File.ReadAllText(Path.Combine(
            repository!.FullName,
            "templates",
            "UnrealProject",
            "Managed",
            "FirstScript.cs.template"));
        Assert.Contains("public sealed partial class __SCRIPT_NAME__ : UnrealActorScript", template);
        Assert.Contains("protected override void OnBeginPlay()", template);
        Assert.Contains("public partial int StartValue", template);
        Assert.DoesNotContain("GetScriptStateInt32", template);
        Assert.DoesNotContain("SetScriptStateInt32", template);
        Assert.Contains("var actor = new Actor(Context.Target, Context.Bridge);", template);
        Assert.Contains("Pawn? instigator = actor.GetInstigator();", template);
        Assert.Contains("if (instigator is not null)", template);
        Assert.DoesNotContain("new Pawn(context.Target, context.Bridge)", template);
        Assert.DoesNotContain("IUnrealManagedScript", template);
        Assert.DoesNotContain("void OnStart(", template);
    }

    [Fact]
    public void FirstScriptTemplateCompilesAndUsesNativeActorState()
    {
        string repository = FindRepositoryRoot();
        string template = File.ReadAllText(Path.Combine(
            repository,
            "templates",
            "UnrealProject",
            "Managed",
            "FirstScript.cs.template"));
        string source = template
            .Replace("__PROJECT_NAME__", "Game", StringComparison.Ordinal)
            .Replace("__SCRIPT_NAME__", "FirstScript", StringComparison.Ordinal)
            .Replace("__MANAGED_NAMESPACE__", "Finare.Unreal", StringComparison.Ordinal);
        const string generatedFixtureSource = """
            using Finare.Unreal;

            namespace Finare.Unreal.Generated;

            public static class FirstScriptGeneratedFixtureExtensions
            {
                public static UnrealVector GetActorLocation(this Actor actor) => default;
                public static Pawn? GetInstigator(this Actor actor) => null;
            }

            public sealed class Actor
            {
                public Actor(UnrealObjectHandle handle, IUnrealInvocationBridge bridge) { }
            }

            public sealed class Pawn
            {
                public Pawn(UnrealObjectHandle handle, IUnrealInvocationBridge bridge) { }
                public UnrealObjectHandle GetController() => default;
            }

            """;
        var request = new CSharpCompilationRequest(
            "Fixture.Game",
            [
                new CSharpSourceDocument("Game/FirstScript.cs", source),
                new CSharpSourceDocument("Generated/FirstScriptFixture.cs", generatedFixtureSource),
            ],
            [
                typeof(UnrealActorScript).Assembly.Location,
                typeof(UnrealProjectAdoptionTests).Assembly.Location,
            ], sourceGeneratorPaths: [typeof(Finare.Unreal.Generators.UnrealNativePropertyGenerator).Assembly.Location]);

        CSharpAnalysisResult analysis = new CSharpSemanticPipeline().Analyze(request);
        Assert.True(analysis.Succeeded, string.Join(Environment.NewLine, analysis.Diagnostics));
        Assert.DoesNotContain("[Visual]", source, StringComparison.Ordinal);
        Assert.Contains("Math.Clamp", source, StringComparison.Ordinal);
        ScriptAssetDeclaration asset = Assert.Single(analysis.ScriptAssets!.Assets);
        Assert.Equal("Finare.Unreal.FirstScript", asset.QualifiedName);
        Assert.Equal("Game/FirstScript", asset.AssetPath);
        Assert.Equal(
            [ScriptLifecycleHookKind.BeginPlay, ScriptLifecycleHookKind.Tick, ScriptLifecycleHookKind.EndPlay],
            asset.LifecycleHooks!.Select(static hook => hook.Kind));
        Assert.Equal(
            ["OnBeginPlay", "OnTick", "OnEndPlay"],
            asset.LifecycleHooks!.Select(static hook => hook.ManagedName));
        ScriptStateDeclaration startValue = Assert.Single(
            asset.States,
            static state => state.Name == "StartValue");
        Assert.Equal(ScriptStateTypeKind.Integer, startValue.TypeKind);
        Assert.Equal(1, startValue.DefaultValue.GetInt32());

        var compilation = new CSharpCompilationHost().Create(request);
        using var assembly = new MemoryStream();
        Microsoft.CodeAnalysis.Emit.EmitResult emit = compilation.Emit(assembly);
        Assert.DoesNotContain(
            emit.Diagnostics,
            static diagnostic => diagnostic.Severity == DiagnosticSeverity.Error);

        assembly.Position = 0;
        Type? generatedType = System.Reflection.Assembly.Load(assembly.ToArray()).GetType(
            "Finare.Unreal.FirstScript",
            throwOnError: false);
        Assert.NotNull(generatedType);
        IUnrealManagedScript script = Assert.IsAssignableFrom<IUnrealManagedScript>(
            Activator.CreateInstance(generatedType!)!);
        var bridge = new TemplateExecutionBridge();
        UnrealObjectHandle target = UnrealObjectHandle.Create(11, 31);
        script.OnStart(new UnrealScriptContext(
            bridge,
            target,
            target,
            InstanceId: 17,
            Generation: 1));
        Assert.Equal(2, generatedType.GetProperty("StartValue")!.GetValue(script));
        script.OnStop();
        IUnrealManagedScript reloadedScript = Assert.IsAssignableFrom<IUnrealManagedScript>(
            Activator.CreateInstance(generatedType!)!);
        reloadedScript.OnStart(new UnrealScriptContext(
            bridge,
            target,
            target,
            InstanceId: 18,
            Generation: 2));
        Assert.Equal(3, generatedType.GetProperty("StartValue")!.GetValue(reloadedScript));
        reloadedScript.OnStop();
    }

    [Fact]
    public void UserEditBlocksUpgradeAndRollbackUntilItIsPreserved()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        byte[] originalProject = File.ReadAllBytes(fixture.ProjectPath);
        UnrealProjectAdoptionPlan plan = fixture.CreatePlan();
        UnrealProjectAdoptionApplyResult apply = UnrealProjectAdoptionService.Apply(plan);
        Assert.Equal("applied", apply.Status);

        string managedSource = Path.Combine(
            fixture.ProjectRoot,
            "Managed",
            "AdoptGame.Finare",
            "FirstScript.cs");
        byte[] adoptedSource = File.ReadAllBytes(managedSource);
        File.AppendAllText(managedSource, "// user edit\n", Encoding.UTF8);
        File.WriteAllText(
            Path.Combine(
                fixture.SdkRoot,
                "Templates",
                "UnrealProject",
                "Managed",
                "FirstScript.cs.template"),
            "namespace __MANAGED_NAMESPACE__;\npublic sealed class __SCRIPT_NAME__ { }\n// sdk-v2\n",
            new UTF8Encoding(false));

        int preview = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--sdk-root",
            fixture.SdkRoot,
            "--preview",
        ]);
        Assert.Equal(3, preview);
        int applyBlocked = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--sdk-root",
            fixture.SdkRoot,
        ]);
        Assert.Equal(65, applyBlocked);
        Assert.EndsWith("// user edit\n", File.ReadAllText(managedSource), StringComparison.Ordinal);

        int rollbackBlocked = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--rollback",
        ]);
        Assert.Equal(65, rollbackBlocked);
        Assert.True(File.Exists(managedSource));

        File.WriteAllBytes(managedSource, adoptedSource);
        int rolledBack = Program.Main([
            "adopt",
            fixture.ProjectPath,
            "--rollback",
        ]);
        Assert.Equal(0, rolledBack);
        Assert.Equal(originalProject, File.ReadAllBytes(fixture.ProjectPath));
        Assert.False(File.Exists(managedSource));
        Assert.False(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Saved",
            "Finare",
            "Adoption",
            "current.json")));
        Assert.Equal("keep", File.ReadAllText(Path.Combine(fixture.ProjectRoot, "Config", "DefaultGame.ini")));
    }

    [Fact]
    public void ProjectOwnedTemplateCustomizationsSurviveUnchangedSdkUpgradesButConflictWhenTemplateChanges()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        UnrealProjectAdoptionApplyResult first = UnrealProjectAdoptionService.Apply(
            fixture.CreatePlan());

        string onboarding = Path.Combine(
            fixture.ProjectRoot,
            "Config",
            "Finare.onboarding.json");
        string deployment = Path.Combine(
            fixture.ProjectRoot,
            "Deployment",
            "AdoptGame.finare-deployment.json");
        string source = Path.Combine(
            fixture.ProjectRoot,
            "Managed",
            "AdoptGame.Finare",
            "FirstScript.cs");
        File.WriteAllText(onboarding, "{\"custom\":\"config\"}\n", new UTF8Encoding(false));
        File.WriteAllText(deployment, "{\"custom\":\"deployment\"}\n", new UTF8Encoding(false));
        File.AppendAllText(source, "// custom source\n", Encoding.UTF8);
        byte[] onboardingBytes = File.ReadAllBytes(onboarding);
        byte[] deploymentBytes = File.ReadAllBytes(deployment);
        byte[] sourceBytes = File.ReadAllBytes(source);

        // A second SDK transaction changes a plugin payload while its rendered
        // project templates remain byte-identical.  The customized project
        // files stay unchanged and are omitted from the new receipt.
        File.WriteAllText(
            Path.Combine(fixture.SdkRoot, "Plugins", "Finare", "Resources", "Fixture.txt"),
            "resource-v2",
            new UTF8Encoding(false));
        UnrealProjectAdoptionPlan preservedPlan = fixture.CreatePlan();
        Assert.Equal(
            "unchanged",
            Assert.Single(
                preservedPlan.Document.Files,
                file => file.Path == "Config/Finare.onboarding.json").Action);
        Assert.Equal(
            "unchanged",
            Assert.Single(
                preservedPlan.Document.Files,
                file => file.Path == "Deployment/AdoptGame.finare-deployment.json").Action);
        Assert.Equal(
            "unchanged",
            Assert.Single(
                preservedPlan.Document.Files,
                file => file.Path == "Managed/AdoptGame.Finare/FirstScript.cs").Action);
        UnrealProjectAdoptionApplyResult second = UnrealProjectAdoptionService.Apply(preservedPlan);
        Assert.Equal("applied", second.Status);
        Assert.Equal(onboardingBytes, File.ReadAllBytes(onboarding));
        Assert.Equal(deploymentBytes, File.ReadAllBytes(deployment));
        Assert.Equal(sourceBytes, File.ReadAllBytes(source));

        // The newest receipt intentionally omits those unchanged customized
        // paths.  A later plugin-only upgrade must still resolve ownership
        // through the nearest receipt that contains each rendered template.
        File.WriteAllText(
            Path.Combine(fixture.SdkRoot, "Plugins", "Finare", "Resources", "Fixture.txt"),
            "resource-v3",
            new UTF8Encoding(false));
        UnrealProjectAdoptionPlan thirdPlan = fixture.CreatePlan();
        Assert.Equal(
            "unchanged",
            Assert.Single(
                thirdPlan.Document.Files,
                file => file.Path == "Config/Finare.onboarding.json").Action);
        UnrealProjectAdoptionApplyResult third = UnrealProjectAdoptionService.Apply(thirdPlan);
        Assert.Equal("applied", third.Status);
        Assert.Equal(onboardingBytes, File.ReadAllBytes(onboarding));
        Assert.Equal(deploymentBytes, File.ReadAllBytes(deployment));
        Assert.Equal(sourceBytes, File.ReadAllBytes(source));

        // A changed incoming template is a real conflict even though the
        // project has an earlier receipt for the rendered file.
        File.WriteAllText(
            Path.Combine(
                fixture.SdkRoot,
                "Templates",
                "UnrealProject",
                "Deployment",
                "Project.finare-deployment.json.template"),
            "{\"schemaVersion\":\"unifiedscript.unreal-script-deployment/v0.1\",\"scripts\":[],\"sdk\":\"v2\"}\n",
            new UTF8Encoding(false));
        UnrealProjectAdoptionPlan conflictPlan = fixture.CreatePlan();
        Assert.Equal(
            "conflict",
            Assert.Single(
                conflictPlan.Document.Files,
                file => file.Path == "Deployment/AdoptGame.finare-deployment.json").Action);
        Assert.Throws<InvalidDataException>(() => UnrealProjectAdoptionService.Apply(conflictPlan));
        Assert.Equal(onboardingBytes, File.ReadAllBytes(onboarding));
        Assert.Equal(deploymentBytes, File.ReadAllBytes(deployment));
        Assert.Equal(sourceBytes, File.ReadAllBytes(source));

        // Rolling back either unrelated SDK upgrade must not touch customized
        // project files that were intentionally absent from both receipts.
        UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, third.TransactionId);
        UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, second.TransactionId);
        Assert.Equal(onboardingBytes, File.ReadAllBytes(onboarding));
        Assert.Equal(deploymentBytes, File.ReadAllBytes(deployment));
        Assert.Equal(sourceBytes, File.ReadAllBytes(source));
        Assert.Equal("resource-v1", File.ReadAllText(Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Resources",
            "Fixture.txt")));
        Assert.NotEqual(first.TransactionId, second.TransactionId);
        Assert.NotEqual(second.TransactionId, third.TransactionId);
        Assert.Throws<InvalidDataException>(() =>
            UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, first.TransactionId));
        Assert.Equal(onboardingBytes, File.ReadAllBytes(onboarding));
        Assert.Equal(deploymentBytes, File.ReadAllBytes(deployment));
        Assert.Equal(sourceBytes, File.ReadAllBytes(source));
    }

    [Fact]
    public void RollbackAllowsConfiguredGeneratedSourceWithProductMarkersAndRejectsManualEdits()
    {
        using var fixture = new AdoptionFixture(nativeProject: false);
        File.WriteAllText(
            Path.Combine(
                fixture.SdkRoot,
                "Templates",
                "UnrealProject",
                "Config",
                "Finare.onboarding.json.template"),
            """
            {
              "schemaVersion": "unifiedscript.unreal-project-onboarding/v0.1",
              "editorTarget": "__EDITOR_TARGET__",
              "gameTarget": "__GAME_TARGET__",
              "projectModule": "__PROJECT_MODULE__",
              "bindings": {
                "nativeOutput": "../Plugins/Finare/Source/Runtime/Private/Generated/Fixture.generated.cpp"
              }
            }
            """,
            new UTF8Encoding(false));
        IReadOnlyDictionary<string, string> before = SnapshotProductFiles(fixture.ProjectRoot);
        UnrealProjectAdoptionPlan plan = fixture.CreatePlan();
        UnrealProjectAdoptionApplyResult applied = UnrealProjectAdoptionService.Apply(plan);
        string generatedPath = Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Source",
            "Runtime",
            "Private",
            "Generated",
            "Fixture.generated.cpp");

        File.WriteAllText(generatedPath, "// manual user edit\n", new UTF8Encoding(false));
        InvalidDataException rejected = Assert.Throws<InvalidDataException>(() =>
            UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, applied.TransactionId));
        Assert.Contains("Rollback would overwrite post-adoption changes", rejected.Message);

        File.WriteAllText(
            generatedPath,
            "// <auto-generated />\n#include \"FinareGeneratedThunks.h\"\nnamespace UE::Finare::Generated { }\n",
            new UTF8Encoding(false));
        UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, applied.TransactionId);
        Assert.Equal(before, SnapshotProductFiles(fixture.ProjectRoot));
    }

    [Fact]
    public void InterruptedApplyRestoresEveryPreviouslyCommittedFile()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        IReadOnlyDictionary<string, string> before = SnapshotProductFiles(fixture.ProjectRoot);
        UnrealProjectAdoptionPlan plan = fixture.CreatePlan();

        IOException exception = Assert.Throws<IOException>(() =>
            UnrealProjectAdoptionService.Apply(
                plan,
                index =>
                {
                    if (index == 2)
                    {
                        throw new IOException("Injected adoption interruption.");
                    }
                }));

        Assert.Contains("Injected", exception.Message, StringComparison.Ordinal);
        Assert.Equal(before, SnapshotProductFiles(fixture.ProjectRoot));
        Assert.False(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Saved",
            "Finare",
            "Adoption",
            "current.json")));
    }

    [Fact]
    public void OwnedSdkPayloadUpgradesAndRollsBackOneGenerationAtATime()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        UnrealProjectAdoptionApplyResult first = UnrealProjectAdoptionService.Apply(fixture.CreatePlan());
        string installedSource = Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Source",
            "Fixture.txt");
        Assert.Equal("plugin-v1", File.ReadAllText(installedSource));

        File.WriteAllText(
            Path.Combine(fixture.SdkRoot, "Plugins", "Finare", "Source", "Fixture.txt"),
            "plugin-v2",
            new UTF8Encoding(false));
        UnrealProjectAdoptionPlan upgradePlan = fixture.CreatePlan();
        UnrealProjectAdoptionPlanEntry upgrade = Assert.Single(
            upgradePlan.Document.Files,
            file => file.Path == "Plugins/Finare/Source/Fixture.txt");
        Assert.Equal("update", upgrade.Action);
        UnrealProjectAdoptionApplyResult second = UnrealProjectAdoptionService.Apply(upgradePlan);
        Assert.Equal("plugin-v2", File.ReadAllText(installedSource));

        UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, second.TransactionId);
        Assert.Equal("plugin-v1", File.ReadAllText(installedSource));
        UnrealProjectAdoptionApplyResult finalRollback = UnrealProjectAdoptionService.Rollback(
            fixture.ProjectPath,
            first.TransactionId);
        Assert.Equal("rolledBack", finalRollback.Status);
        Assert.False(File.Exists(installedSource));
    }

    [Fact]
    public void OwnershipWalksValidatedTransactionAncestryWhenGenerationsOmitUnchangedFiles()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        UnrealProjectAdoptionApplyResult first = UnrealProjectAdoptionService.Apply(fixture.CreatePlan());

        File.WriteAllText(
            Path.Combine(fixture.SdkRoot, "Plugins", "Finare", "Resources", "Fixture.txt"),
            "resource-v2",
            new UTF8Encoding(false));
        UnrealProjectAdoptionApplyResult second = UnrealProjectAdoptionService.Apply(fixture.CreatePlan());
        Assert.NotEqual(first.TransactionId, second.TransactionId);

        string installedSource = Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Source",
            "Fixture.txt");
        File.WriteAllText(
            Path.Combine(fixture.SdkRoot, "Plugins", "Finare", "Source", "Fixture.txt"),
            "plugin-v3",
            new UTF8Encoding(false));
        UnrealProjectAdoptionPlan thirdPlan = fixture.CreatePlan();
        Assert.Equal(
            "update",
            Assert.Single(
                thirdPlan.Document.Files,
                file => file.Path == "Plugins/Finare/Source/Fixture.txt").Action);
        UnrealProjectAdoptionService.Apply(thirdPlan);
        Assert.Equal("plugin-v3", File.ReadAllText(installedSource));

        File.WriteAllText(installedSource, "user edit", new UTF8Encoding(false));
        File.WriteAllText(
            Path.Combine(fixture.SdkRoot, "Plugins", "Finare", "Resources", "Fixture.txt"),
            "resource-v3",
            new UTF8Encoding(false));
        UnrealProjectAdoptionPlan blocked = fixture.CreatePlan();
        Assert.Equal(
            "conflict",
            Assert.Single(
                blocked.Document.Files,
                file => file.Path == "Plugins/Finare/Source/Fixture.txt").Action);
    }

    [Fact]
    public void ConfiguredGeneratedNativeOutputIsPreservedOnlyWhenItHasGeneratorMarkers()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        UnrealProjectAdoptionService.Apply(fixture.CreatePlan());
        string generatedRelative =
            "Plugins/Finare/Source/Runtime/Private/Generated/Fixture.generated.cpp";
        string generatedPath = Path.Combine(fixture.ProjectRoot, generatedRelative.Replace('/', Path.DirectorySeparatorChar));
        File.WriteAllText(
            Path.Combine(fixture.ProjectRoot, "Config", "Finare.onboarding.json"),
            "{\"bindings\":{\"nativeOutput\":\"../" + generatedRelative + "\"}}",
            new UTF8Encoding(false));
        File.WriteAllText(
            generatedPath,
            "// <auto-generated />\n#include \"FinareGeneratedThunks.h\"\nnamespace UE::Finare::Generated {}\n",
            new UTF8Encoding(false));

        UnrealProjectAdoptionPlan preserved = fixture.CreatePlan();
        Assert.Equal(
            "unchanged",
            Assert.Single(preserved.Document.Files, file => file.Path == generatedRelative).Action);

        File.WriteAllText(generatedPath, "// user edit\n", new UTF8Encoding(false));
        UnrealProjectAdoptionPlan blocked = fixture.CreatePlan();
        Assert.Equal(
            "conflict",
            Assert.Single(blocked.Document.Files, file => file.Path == generatedRelative).Action);
    }

    [Fact]
    public void BlueprintOnlyProjectReceivesTransactionalNativeHostTargets()
    {
        using var fixture = new AdoptionFixture(nativeProject: false);
        byte[] originalProject = File.ReadAllBytes(fixture.ProjectPath);
        UnrealProjectAdoptionApplyResult result = UnrealProjectAdoptionService.Apply(
            fixture.CreatePlan());
        Assert.Equal("applied", result.Status);

        string config = File.ReadAllText(Path.Combine(
            fixture.ProjectRoot,
            "Config",
            "Finare.onboarding.json"));
        Assert.Contains("\"editorTarget\": \"AdoptGameEditor\"", config, StringComparison.Ordinal);
        Assert.Contains("\"gameTarget\": \"AdoptGame\"", config, StringComparison.Ordinal);
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Source",
            "AdoptGame.Target.cs")));
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Source",
            "AdoptGameEditor.Target.cs")));
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Source",
            "AdoptGame",
            "AdoptGame.Build.cs")));
        Assert.True(File.Exists(Path.Combine(
            fixture.ProjectRoot,
            "Source",
            "AdoptGame",
            "AdoptGame.cpp")));
        Assert.Contains("\"Name\": \"AdoptGame\"", File.ReadAllText(fixture.ProjectPath));
        Assert.Contains("AdoptGame.Finare", File.ReadAllText(Path.Combine(
            fixture.ProjectRoot,
            "Managed",
            "AdoptGame.Finare",
            "AdoptGame.Finare.csproj")), StringComparison.Ordinal);

        string generatedSource = Path.Combine(
            fixture.ProjectRoot,
            "Plugins",
            "Finare",
            "Source",
            "Runtime",
            "Private",
            "Generated",
            "Fixture.generated.cpp");
        string generatedSourceBytes = File.ReadAllText(generatedSource);
        File.WriteAllText(generatedSource, "generated by project setup\n", new UTF8Encoding(false));

        UnrealProjectAdoptionPlan repair = fixture.CreatePlan();
        UnrealProjectAdoptionPlanEntry[] nativeHostFiles = repair.Document.Files
            .Where(static file => file.Kind == "native-host")
            .ToArray();
        Assert.Equal(4, nativeHostFiles.Length);
        Assert.All(nativeHostFiles, static file => Assert.Equal("unchanged", file.Action));
        UnrealProjectAdoptionPlanEntry generated = Assert.Single(
            repair.Document.Files,
            static file => file.Kind == "generated-source");
        Assert.Equal("unchanged", generated.Action);
        UnrealProjectDoctorReport doctor = UnrealProjectAdoptionService.Diagnose(
            fixture.ProjectPath,
            fixture.EngineRoot);
        Assert.Equal("passed", Check(doctor, "adoption-state").Status);
        Assert.Equal("unchanged", UnrealProjectAdoptionService.Apply(repair).Status);

        Assert.Throws<InvalidDataException>(() =>
            UnrealProjectAdoptionService.Rollback(fixture.ProjectPath, result.TransactionId));
        File.WriteAllText(generatedSource, generatedSourceBytes, new UTF8Encoding(false));

        UnrealProjectAdoptionApplyResult rollback = UnrealProjectAdoptionService.Rollback(
            fixture.ProjectPath,
            result.TransactionId);
        Assert.Equal("rolledBack", rollback.Status);
        Assert.Equal(originalProject, File.ReadAllBytes(fixture.ProjectPath));
        Assert.False(Directory.Exists(Path.Combine(fixture.ProjectRoot, "Source")));
    }

    [Fact]
    public void DoctorSeparatesEngineDeploymentAndOwnedPayloadFailures()
    {
        using var fixture = new AdoptionFixture(nativeProject: true);
        UnrealProjectAdoptionService.Apply(fixture.CreatePlan());
        File.WriteAllText(
            Path.Combine(
                fixture.ProjectRoot,
                "Plugins",
                "Finare",
                "Source",
                "Fixture.txt"),
            "post-adoption drift",
            new UTF8Encoding(false));
        File.Delete(Path.Combine(
            fixture.ProjectRoot,
            "Deployment",
            "AdoptGame.finare-deployment.json"));
        File.WriteAllText(
            Path.Combine(fixture.EngineRoot, "Engine", "Build", "Build.version"),
            "{\"MajorVersion\":5,\"MinorVersion\":9,\"PatchVersion\":0}\n",
            new UTF8Encoding(false));

        UnrealProjectDoctorReport report = UnrealProjectAdoptionService.Diagnose(
            fixture.ProjectPath,
            fixture.EngineRoot);

        Assert.Equal("failed", report.Status);
        Assert.Equal("failed", Check(report, "engine").Status);
        Assert.Contains("outside the supported 5.8", Check(report, "engine").Message);
        Assert.Equal("failed", Check(report, "deployment-manifest").Status);
        Assert.Equal("failed", Check(report, "adoption-state").Status);
        Assert.Contains("drifted", Check(report, "adoption-state").Message);
    }

    private static IReadOnlyDictionary<string, string> SnapshotProductFiles(string projectRoot)
    {
        string savedRoot = Path.Combine(projectRoot, "Saved") + Path.DirectorySeparatorChar;
        return Directory.EnumerateFiles(projectRoot, "*", SearchOption.AllDirectories)
            .Where(path => !path.StartsWith(savedRoot, StringComparison.OrdinalIgnoreCase))
            .OrderBy(static path => path, StringComparer.OrdinalIgnoreCase)
            .ToDictionary(
                path => Path.GetRelativePath(projectRoot, path).Replace('\\', '/'),
                path => Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path))),
                StringComparer.OrdinalIgnoreCase);
    }

    private static string FindRepositoryRoot()
    {
        DirectoryInfo? directory = new(AppContext.BaseDirectory);
        while (directory is not null &&
               !File.Exists(Path.Combine(directory.FullName, "Finare.slnx")))
        {
            directory = directory.Parent;
        }
        Assert.NotNull(directory);
        return directory!.FullName;
    }

    private static UnrealProjectDoctorCheck Check(
        UnrealProjectDoctorReport report,
        string id) => Assert.Single(report.Checks, check => check.Id == id);

    private sealed class TemplateExecutionBridge : IUnrealInvocationBridge
    {
        public List<(UnrealObjectHandle Target, string Path, object? Value)> Writes { get; } = [];

        public int PersistedStartValue { get; private set; } = 1;

        public T ReadProperty<T>(UnrealObjectHandle target, string propertyPath)
        {
            if (typeof(T) == typeof(int))
            {
                return (T)(object)PersistedStartValue;
            }
            return default!;
        }

        public void WriteProperty<T>(UnrealObjectHandle target, string propertyPath, T value)
        {
            Assert.EndsWith(":StartValue", propertyPath);
            PersistedStartValue = (int)(object)value!;
            Writes.Add((target, propertyPath, value));
        }

        public T Invoke<T>(
            UnrealObjectHandle target,
            string functionPath,
            IReadOnlyList<object?> arguments)
        {
            return default!;
        }

        public void Invoke(
            UnrealObjectHandle target,
            string functionPath,
            IReadOnlyList<object?> arguments)
        {
        }
    }

    [Fact]
    public void AdoptsExistingSourceWithoutModulesEntryAndRollsBackWithoutDeletingSource()
    {
        using var fixture = new AdoptionFixture(nativeProject: false);
        string buildCsPath = Path.Combine(fixture.ProjectRoot, "Source", "AdoptGame", "AdoptGame.Build.cs");
        string cppPath = Path.Combine(fixture.ProjectRoot, "Source", "AdoptGame", "AdoptGame.cpp");
        string gameTargetPath = Path.Combine(fixture.ProjectRoot, "Source", "AdoptGame.Target.cs");
        string editorTargetPath = Path.Combine(fixture.ProjectRoot, "Source", "AdoptGameEditor.Target.cs");
        Directory.CreateDirectory(Path.GetDirectoryName(buildCsPath)!);
        const string buildCs = "using UnrealBuildTool; public class AdoptGame : ModuleRules { public AdoptGame(ReadOnlyTargetRules t) : base(t) {} }\n";
        const string cpp = "#include \"Modules/ModuleManager.h\"\nIMPLEMENT_PRIMARY_GAME_MODULE(FDefaultGameModuleImpl, AdoptGame, \"AdoptGame\");\n";
        const string gameTarget = "using UnrealBuildTool; public class AdoptGameTarget : TargetRules { public AdoptGameTarget(TargetInfo t) : base(t) { Type = TargetType.Game; } }\n";
        const string editorTarget = "using UnrealBuildTool; public class AdoptGameEditorTarget : TargetRules { public AdoptGameEditorTarget(TargetInfo t) : base(t) { Type = TargetType.Editor; } }\n";
        File.WriteAllText(buildCsPath, buildCs, new UTF8Encoding(false));
        File.WriteAllText(cppPath, cpp, new UTF8Encoding(false));
        File.WriteAllText(gameTargetPath, gameTarget, new UTF8Encoding(false));
        File.WriteAllText(editorTargetPath, editorTarget, new UTF8Encoding(false));
        byte[] originalProjectBytes = File.ReadAllBytes(fixture.ProjectPath);

        string previewReport = Path.Combine(fixture.Root, "preview-source-no-modules.json");
        Assert.Equal(0, Program.Main([
            "adopt", fixture.ProjectPath,
            "--sdk-root", fixture.SdkRoot,
            "--preview",
            "--report", previewReport,
        ]));
        using (JsonDocument plan = JsonDocument.Parse(File.ReadAllText(previewReport)))
        {
            Assert.Equal("ready", plan.RootElement.GetProperty("status").GetString());
            Assert.Equal(0, plan.RootElement.GetProperty("summary").GetProperty("conflicts").GetInt32());
            Assert.DoesNotContain(
                plan.RootElement.GetProperty("files").EnumerateArray(),
                static entry => entry.GetProperty("path").GetString()!.StartsWith("Source/", StringComparison.Ordinal));
        }

        Assert.Equal(0, Program.Main([
            "adopt", fixture.ProjectPath,
            "--sdk-root", fixture.SdkRoot,
            "--apply",
        ]));
        JsonObject project = JsonNode.Parse(File.ReadAllText(fixture.ProjectPath))!.AsObject();
        JsonObject module = Assert.Single(project["Modules"]!.AsArray().OfType<JsonObject>());
        Assert.Equal("AdoptGame", module["Name"]!.GetValue<string>());
        Assert.Equal(buildCs, File.ReadAllText(buildCsPath));
        Assert.Equal(cpp, File.ReadAllText(cppPath));
        Assert.Equal(gameTarget, File.ReadAllText(gameTargetPath));
        Assert.Equal(editorTarget, File.ReadAllText(editorTargetPath));

        Assert.Equal(0, Program.Main([
            "adopt", fixture.ProjectPath,
            "--rollback",
        ]));
        Assert.Equal(originalProjectBytes, File.ReadAllBytes(fixture.ProjectPath));
        Assert.Equal(buildCs, File.ReadAllText(buildCsPath));
        Assert.Equal(cpp, File.ReadAllText(cppPath));
        Assert.Equal(gameTarget, File.ReadAllText(gameTargetPath));
        Assert.Equal(editorTarget, File.ReadAllText(editorTargetPath));
    }

    private sealed class AdoptionFixture : IDisposable
    {
        public AdoptionFixture(bool nativeProject)
        {
            Root = Path.Combine(
                Path.GetTempPath(),
                "FinareAdoptionTests",
                Guid.NewGuid().ToString("N"));
            ProjectRoot = Path.Combine(Root, "Project");
            SdkRoot = Path.Combine(Root, "Sdk");
            EngineRoot = Path.Combine(Root, "Engine");
            Directory.CreateDirectory(ProjectRoot);
            Directory.CreateDirectory(SdkRoot);
            ProjectPath = Path.Combine(ProjectRoot, "AdoptGame.uproject");
            Write(ProjectPath, nativeProject ? NativeProjectJson : BlueprintProjectJson);
            Write(Path.Combine(ProjectRoot, "Config", "DefaultGame.ini"), "keep");
            if (nativeProject)
            {
                Write(
                    Path.Combine(ProjectRoot, "Source", "AdoptGameEditor.Target.cs"),
                    "using UnrealBuildTool;\n" +
                    "public class AdoptGameEditorTarget : TargetRules\n" +
                    "{\n" +
                    "    public AdoptGameEditorTarget(TargetInfo Target) : base(Target)\n" +
                    "    { Type = TargetType.Editor; }\n" +
                    "}\n");
                Write(
                    Path.Combine(ProjectRoot, "Source", "AdoptGame.Target.cs"),
                    "using UnrealBuildTool;\n" +
                    "public class AdoptGameTarget : TargetRules\n" +
                    "{\n" +
                    "    public AdoptGameTarget(TargetInfo Target) : base(Target)\n" +
                    "    { Type = TargetType.Game; }\n" +
                    "}\n");
                Write(
                    Path.Combine(ProjectRoot, "Source", "AdoptGameClient.Target.cs"),
                    "using UnrealBuildTool;\n" +
                    "public class AdoptGameClientTarget : TargetRules\n" +
                    "{\n" +
                    "    public AdoptGameClientTarget(TargetInfo Target) : base(Target)\n" +
                    "    { Type = TargetType.Client; }\n" +
                    "    private sealed class AdoptGameTarget : TargetRules\n" +
                    "    {\n" +
                    "        public AdoptGameTarget(TargetInfo Target) : base(Target)\n" +
                    "        { Type = TargetType.Game; }\n" +
                    "    }\n" +
                    "}\n");
                Write(
                    Path.Combine(ProjectRoot, "Source", "AdoptGameServer.Target.cs"),
                    "using UnrealBuildTool;\n" +
                    "public class AdoptGameServerTarget : TargetRules\n" +
                    "{\n" +
                    "    public AdoptGameServerTarget(TargetInfo Target) : base(Target)\n" +
                    "    { Type = TargetType.Server; }\n" +
                    "}\n");
            }
            CreateSdk();
            CreateEngine();
        }

        public string Root { get; }

        public string ProjectRoot { get; }

        public string ProjectPath { get; }

        public string SdkRoot { get; }

        public string EngineRoot { get; }

        public UnrealProjectAdoptionPlan CreatePlan() =>
            UnrealProjectAdoptionService.CreatePlan(new UnrealProjectAdoptionOptions(
                ProjectPath,
                SdkRoot,
                "minimal",
                "FirstScript",
                null));

        public void Dispose()
        {
            try
            {
                Directory.Delete(Root, recursive: true);
            }
            catch (IOException)
            {
            }
            catch (UnauthorizedAccessException)
            {
            }
        }

        private void CreateSdk()
        {
            string templates = Path.Combine(SdkRoot, "Templates", "UnrealProject");
            Write(
                Path.Combine(templates, "finare.project-templates.json"),
                """
                {
                  "schemaVersion": "unifiedscript.project-template-catalog/v0.1",
                  "productVersion": "test",
                  "defaultTemplate": "minimal",
                  "templates": [
                    {
                      "id": "minimal",
                      "title": "Minimal",
                      "description": "Fixture",
                      "scriptTemplate": "Managed/FirstScript.cs.template",
                      "capabilities": ["lifecycle"],
                      "nonClaims": ["package"]
                    }
                  ]
                }
                """);
            Write(
                Path.Combine(templates, "Config", "Finare.onboarding.json.template"),
                """
                {
                  "schemaVersion": "unifiedscript.unreal-project-onboarding/v0.1",
                  "editorTarget": "__EDITOR_TARGET__",
                  "gameTarget": "__GAME_TARGET__",
                  "projectModule": "__PROJECT_MODULE__"
                }
                """);
            Write(
                Path.Combine(templates, "Deployment", "Project.finare-deployment.json.template"),
                """
                {
                  "schemaVersion": "unifiedscript.unreal-script-deployment/v0.1",
                  "scripts": [{ "typeName": "__MANAGED_NAMESPACE__.__SCRIPT_NAME__" }]
                }
                """);
            Write(
                Path.Combine(templates, "Managed", "Project.Finare.csproj.template"),
                """
                <Project Sdk="Microsoft.NET.Sdk">
                  <PropertyGroup>
                    <TargetFramework>net10.0</TargetFramework>
                    <AssemblyName>__ASSEMBLY_NAME__</AssemblyName>
                    <RootNamespace>__MANAGED_NAMESPACE__</RootNamespace>
                  </PropertyGroup>
                </Project>
                """);
            Write(
                Path.Combine(templates, "Managed", "Project.Finare.slnx.template"),
                """
                <Solution>
                  <Project Path="__ASSEMBLY_NAME__.csproj" />
                </Solution>
                """);
            Write(
                Path.Combine(templates, "IDE", "Project.Finare.code-workspace.template"),
                """
                {
                  "folders": [{ "name": "__PROJECT_NAME__", "path": "." }],
                  "tasks": {
                    "version": "2.0.0",
                    "tasks": [{
                      "label": "Finare: Build and prepare Unreal",
                      "type": "process",
                      "command": "powershell",
                      "args": ["${workspaceFolder:__PROJECT_NAME__}/__PROJECT_NAME__.uproject"]
                    }]
                  },
                  "launch": {
                    "version": "0.2.0",
                    "configurations": [{
                      "name": "Finare: Attach managed gameplay",
                      "type": "coreclr",
                      "request": "attach",
                      "processId": "${command:pickProcess}"
                    }]
                  }
                }
                """);
            Write(
                Path.Combine(templates, "IDE", "Finare.ide.json.template"),
                """
                {
                  "schemaVersion": "unifiedscript.ide-workspace/v0.1",
                  "project": "__PROJECT_NAME__.uproject",
                  "workspace": "__PROJECT_NAME__.Finare.code-workspace",
                  "solution": "Managed/__ASSEMBLY_NAME__/__ASSEMBLY_NAME__.slnx",
                  "managedProject": "Managed/__ASSEMBLY_NAME__/__ASSEMBLY_NAME__.csproj",
                  "typedApi": {
                    "generatedBindings": "Managed/__ASSEMBLY_NAME__/Generated/Unreal.bindings.generated.cs",
                    "runtimeAssembly": "Plugins/Finare/Binaries/Managed/Finare.Unreal.dll",
                    "apiBrowser": "Generated/__PROJECT_NAME__.api-browser.json"
                  },
                  "documentation": "Plugins/Finare/Tools/Documentation"
                }
                """);
            Write(
                Path.Combine(templates, "Managed", "FirstScript.cs.template"),
                """
                namespace __MANAGED_NAMESPACE__;
                public sealed class __SCRIPT_NAME__ { }
                """);
            Write(
                Path.Combine(templates, "Source", "Project.Build.cs.template"),
                "public class __PROJECT_MODULE__ {}\n");
            Write(
                Path.Combine(templates, "Source", "Project.cpp.template"),
                "IMPLEMENT_PRIMARY_GAME_MODULE(__PROJECT_MODULE__)\n");
            Write(
                Path.Combine(templates, "Source", "Project.Target.cs.template"),
                "using UnrealBuildTool;\n" +
                "public class __PROJECT_NAME__Target : TargetRules\n" +
                "{\n" +
                "    public __PROJECT_NAME__Target(TargetInfo Target) : base(Target)\n" +
                "    { Type = TargetType.Game; }\n" +
                "}\n");
            Write(
                Path.Combine(templates, "Source", "ProjectEditor.Target.cs.template"),
                "using UnrealBuildTool;\n" +
                "public class __PROJECT_NAME__EditorTarget : TargetRules\n" +
                "{\n" +
                "    public __PROJECT_NAME__EditorTarget(TargetInfo Target) : base(Target)\n" +
                "    { Type = TargetType.Editor; }\n" +
                "}\n");

            Write(
                Path.Combine(SdkRoot, "Plugins", "Finare", "Finare.uplugin"),
                "{\"FileVersion\":3,\"FriendlyName\":\"Finare\"}\n");
            Write(
                Path.Combine(SdkRoot, "Plugins", "Finare", "Source", "Fixture.txt"),
                "plugin-v1");
            Write(
                Path.Combine(
                    SdkRoot,
                    "Plugins",
                    "Finare",
                    "Source",
                    "Runtime",
                    "Private",
                    "Generated",
                    "Fixture.generated.cpp"),
                "sdk bootstrap generated source\n");
            Write(
                Path.Combine(SdkRoot, "Plugins", "Finare", "Resources", "Fixture.txt"),
                "resource-v1");
            foreach (string runtime in new[]
                     {
                         "Finare.Core.dll",
                         "Finare.Runtime.dll",
                         "Finare.Unreal.dll",
                         "Finare.Unreal.Generators.dll",
                         "Finare.Unreal.deps.json",
                     })
            {
                Write(Path.Combine(SdkRoot, "Managed", "Runtime", runtime), $"fixture:{runtime}");
            }
            Write(
                Path.Combine(SdkRoot, "Tools", "Finare.Cli", "Finare.Cli.dll"),
                "fixture-cli");
            Write(
                Path.Combine(SdkRoot, "Tools", "finare.cmd"),
                "@echo off\n");
            Write(
                Path.Combine(SdkRoot, "Tools", "setup-unreal-project.ps1"),
                "# fixture onboarding\n");
            Write(
                Path.Combine(SdkRoot, "Tools", "Finare.BuildGraph.psm1"),
                "# fixture build graph\n");
            Write(
                Path.Combine(SdkRoot, "Tools", "run-finare-onboarding-after-process.ps1"),
                "# fixture deferred onboarding\n");
            Write(
                Path.Combine(SdkRoot, "Tools", "start-finare-authoring.ps1"),
                "# fixture authoring launcher\n");
            Write(
                Path.Combine(SdkRoot, "Documentation", "GETTING_STARTED.md"),
                "# Finare fixture documentation\n");
        }

        private void CreateEngine()
        {
            Write(Path.Combine(EngineRoot, "Engine", "Build", "BatchFiles", "Build.bat"), "@echo off\n");
            Write(Path.Combine(EngineRoot, "Engine", "Binaries", "Win64", "UnrealEditor-Cmd.exe"), "fixture");
            Write(
                Path.Combine(EngineRoot, "Engine", "Build", "Build.version"),
                "{\"MajorVersion\":5,\"MinorVersion\":8,\"PatchVersion\":1}\n");
        }

        private static void Write(string path, string content)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            File.WriteAllText(path, content, new UTF8Encoding(false));
        }

        private const string NativeProjectJson = """
            {
              "FileVersion": 3,
              "EngineAssociation": "5.8",
              "FixtureField": "preserved",
              "Modules": [
                { "Name": "AdoptGame", "Type": "Runtime" }
              ],
              "Plugins": [
                { "Name": "Puerts", "Enabled": true }
              ]
            }
            """;

        private const string BlueprintProjectJson = """
            {
              "FileVersion": 3,
              "EngineAssociation": "5.8",
              "FixtureField": "preserved"
            }
            """;
    }
}
