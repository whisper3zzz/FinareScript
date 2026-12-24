# 2026-12-10 — Finare v2.0 Architecture Re-planning and Refactoring Blueprint

Status: completed

## Outcome and scope

- **Target outcome**: Re-architect Finare into a clean, dual-plane v2.0 system that preserves **Visual C# bidirectional graph editing** as a first-class capability while completely isolating the **pure C# execution runtime** from compiler/graph/codegen/tooling bloat, unifying the Native-Managed Interop ABI, decomposing multi-thousand-line God files, isolating test fixtures from shipping modules, and keeping CI/CD fast and hang-free.
- **Confirmed product boundaries**:
  - Visual C# bidirectional graph editing is **retained** and decoupled into its own compile-time / Editor module (`Finare.Visual.Core`, `FinareVisualEditor`).
  - Breaking internal contract/ABI/layout changes are **authorized** for v2.0.
  - Legacy Puerts migration tooling (`UnrealPuerts*`) and the standalone JS prototype (`prototype/visual-editor`) are **to be removed directly** (not archived in `extras/`).

## Architecture decisions

### 1. Dual-plane physical isolation (C# solution: 4 layers, 10 projects)

1. **Layer 0 — `Finare.Abstractions`**: attributes (`Visual`, `ScriptAsset`, `Expose`), `MemberId`, unified diagnostics, `CompiledModule` / `ScriptManifest` runtime contracts. Zero Roslyn, Graph, CLR, or UE dependencies.
2. **Layer 1 — Execution Plane (Shipping closure)**:
   - `Finare.Runtime`: CoreCLR collectible host, chunk/generation management, optional debugger protocol.
   - `Finare.Unreal.Runtime` (split from the 36k-line `Finare.Unreal`): `UnrealObject` typed views, World/generation binding, native construction, ABI v2.0 transport (<10k LOC).
   - `Finare.Unreal.Generators`: incremental Roslyn source generator for `partial` reflected properties and call stubs.
3. **Layer 2 — Compilation & Visual C# Plane (non-Shipping)**:
   - `Finare.Visual.Core` (consolidates `Finare.Semantics`, `Finare.Graph`, `Finare.Authoring`, HIR/Patch/Layout/IdentitySidecar from `Finare.Core`, and visual snapshots from `Finare.ProgramModel`).
   - `Finare.CSharp`: separated into `Compilation/` (pure C# emit + source map) and `Visual/` (profile validator, HIR lowerer, identity reconciler, patch rewriter).
   - `Finare.Compilation`: build cache, hot-reload orchestration, source debug adapter.
4. **Layer 3 — Offline Codegen & Tooling**:
   - `Finare.Unreal.Codegen` (split from `Finare.Unreal`): reflection model, API contract, binding/thunk/data-plane generators.
   - `Finare.Cli`: slim entrypoint + modular command handlers (`Project`, `Build`, `Codegen`, `Authoring`, `Debug`, `Diagnostics`).

### 2. UE Plugin Reorganization (4 modules)

In `HostProject/Plugins/Finare`:
- `FinareRuntime` (`Runtime`): CoreCLR host, ABI v2.0 transport, object/native-object registries, receiver routing, native construction, async/data-plane, replication bridge. **Zero test fixtures or unit tests.**
- `FinareEditor` (`Editor`): reflection exporter, decomposed Blueprint class materializer, asset operations, source watcher, Build & Reload, project setup, commandlets. **No Slate visual graph UI.**
- `FinareVisualEditor` (`Editor`): standalone visual graph editor module (`FinareEdGraph`, `FinareAuthoringSurface`, `SFinareAuthoringSurface`, `FinareAuthoringWorkbench`, `FinareAuthoringTransBuffer`, `FinareDebugWorkbench`, `SFinareDebugPanel`).
- `FinareTests` (`DeveloperTool` / `UncookedOnly`): all C++ Automation tests and all `Finare*Fixture` test classes (`FinareInteropFixture`, `FinareEventExtensionFixture`, `FinareNativeCounter`, `FinareApiDiscoveryComponent`, etc.).

### 3. Unified Interop ABI v2.0

Consolidate ABI V1/V2/V3/V4/V5 and the 9 trailing optional transport tables into a single root table `FFinareHostApiV2` (`AbiVersion = 2`, `StructSize`, `Capabilities`, single `RetainContext`/`ReleaseContext`) with 5 orthogonal sub-tables:
1. `FFinareDispatchApiV2`: unified 48-byte `FFinareValueV2` + caller-borrowed arena `FFinareCallFrameV2`, live `NativeData` path operations, and synchronous zero-copy numeric `Span` borrow.
2. `FFinareObjectApiV2`: UObject reference scopes (`OpenScope`/`CloseScope`/`Retain`/`Release`, `IsA`/`Cast`) and non-UObject native C++ object registry.
3. `FFinareCallbackApiV2`: reflected delegate subscriptions and callback scopes (including `std::function` weak endpoints).
4. `FFinareServiceApiV2`: shared World snapshot views, gameplay command/event data ring, async/latent service.
5. `FFinareManagedEntryApiV2`: unified binary native-to-managed entry frame replacing scalar-only V1 and JSON fallback paths.

### 4. God-file decomposition targets

Target max ~400–1,000 LOC per file across:
- `FinareBlueprintClassMaterializer.cpp` (9,771 LOC) -> `Materializer/`
- `SFinareAuthoringSurface.cpp` (9,682 LOC) + `FinareAuthoringSurface.cpp` (4,177 LOC) -> `FinareVisualEditor` sub-components
- `CSharpSourcePatchApplier.cs` (8,867 LOC) + `CSharpDeclarationPatchApplier.cs` (2,796 LOC) + `CSharpPatchPlanApplier.cs` (1,838 LOC) -> `Finare.CSharp/Visual/Patching/`
- `Finare.Cli/Program.cs` (6,227 LOC) + `AuthoringSession.cs` (2,767 LOC) -> modular CLI commands & session handlers
- `FinareComponent.cpp` (4,078 LOC) + `FinareBlueprint.cpp` (3,066 LOC) + `FinareDeclarationMaterializer.cpp` (2,936 LOC) -> `ExecutionHost/`, `ReceiverRouting/`, `ReplicationBridge/`, `RuntimeDeclarationLoader/`
- `FinareNativeTransport.cpp` (3,807 LOC) + `InProcessUnrealNativeInvocationTransport.cs` (2,296 LOC) + `UnrealWorldManagedEntryPoint.cs` (3,038 LOC) -> 5 ABI v2.0 transport units + `WorldGenerationCoordinator`
- `FinareClassAssetOperations.cpp` (3,377 LOC) -> `RenameOperation`, `DuplicateOperation`, `DeleteAndRecoveryOperation`, `ActiveHierarchyGuard`

## Phased roadmap

- **Phase 0 (CI/CD Overhaul & Baseline — Completed)**: Split GitHub Actions into automatic hosted CI ([ci.yml](../../.github/workflows/ci.yml)) and manual `workflow_dispatch` UE self-hosted CI ([ue-self-hosted.yml](../../.github/workflows/ue-self-hosted.yml)), remove daily unattended `schedule` cron, enforce `cancel-in-progress: true`, `fail-fast: true`, and explicit `timeout-minutes`, update [ci_policy.py](../../tools/ci_policy.py) and [CI.md](../CI.md), fix `CSharpSourceGeneratorTests` category trait and stale generated data-plane headers.
- **Phase 1 (C# Module Reorganization & Dual-Plane Decoupling — Completed)**: Consolidated Visual/HIR/Semantics/Graph/Authoring/Patch contracts into `Finare.Visual.Core`, kept `Finare.Core` as a lean 12-file runtime kernel, extracted `Finare.Unreal.Codegen` from `Finare.Unreal`, moved compilation-coupled execution/debug hosts into `Finare.Compilation`, directly removed `UnrealPuerts*` and `prototype/visual-editor`, severed `Finare.Runtime` / `Finare.Unreal` from `Finare.Visual.Core`, and enforced the dual-plane shipping closure via [architecture.py](../../tools/repository_checks/architecture.py) (9 projects under `src/`).
- **Phase 2 (UE Plugin 4-Module Split & Fixture Isolation)**:
  - **Phase 2A — Completed**: Split `HostProject/Plugins/Finare` into 4 modules in [Finare.uplugin](../../HostProject/Plugins/Finare/Finare.uplugin) (`FinareRuntime`: `Runtime`, `FinareEditor`: `Editor`, `FinareVisualEditor`: `Editor`, `FinareTests`: `Editor`):
    - Extracted `FinareEditorPaths` and `FinareEditorReload` into `FinareEditor`, decoupled `FinareEditorModule` via `IFinareEditorModule::RegisterVisualAuthoringHandlers` with lazy `FinareVisualEditor` loading, and decoupled `FFinareEditorDiagnostics` from Visual types by moving `BuildEditorDiagnostics` / `BuildReloadDiagnostic` onto `FFinareAuthoringWorkbench`.
    - Relocated all 20 Visual Graph/Authoring/Debug UI files into `FinareVisualEditor` (`FINAREVISUALEDITOR_API`) and removed `GraphEditor` / `HTTP` dependencies from `FinareEditor.Build.cs`.
    - Relocated all 61 C++ Automation test files (25 runtime + 36 editor) and `FinareBlockBreakerDataPlaneExtension.gen.h` into `FinareTests`, updated generation/test/SDK scripts (`generate-unreal-data-plane-extension.ps1`, `run-deterministic-generation-gate.ps1`, `Finare.Tests.csproj`, `package-finare-sdk.ps1`), and enforced 4-module isolation invariants in [validate_project.py](../../tools/validate_project.py).
  - **Phase 2B — Completed (Fixture & Legacy Test Cleanup + Test Design Blueprint)**:
    - Removed all 10 UE Runtime test fixture files (`FinareInteropFixture.*`, `FinareEventExtensionFixture.*`, `FinareNativeExtensionFixture.h`, `FinareInteropParityFixture.h`, `FinareInteropParityThunks.*`, `FinareNativeCounter.h`, `FinareApiDiscoveryComponent.h`), stripped fixture types (`92 -> 87`) from `samples/Unreal/FinareRuntime.reflection.json`, updated `HostProject/Config/Finare.onboarding.json`, and regenerated clean shipping bindings/thunks (`FinareRuntime.bindings.cs`, `FinareRuntime.native-thunks.generated.cpp`, `FinareRuntime.api-*.json`, `FinareRuntime.binding-coverage.json`).
    - Removed all 61 legacy C++ Automation tests from `FinareTests` (retaining `FinareTests.Build.cs` and `FinareTestsModule.cpp`), removed all 16 legacy verification/UMG demo harnesses from `HostProject/Source/FinareHost/`, and removed `samples/Unreal/Finare.Unreal.Demo`, `samples/Unreal/Diagnostics`, `samples/Unreal/UMG.*`, `BlockBreaker.data-plane-extension.*`, `tests/Finare.Tests/Fixtures/`, and fixture-coupled C# test files.
    - Updated `Finare.slnx`, `tests/Finare.Tests/Finare.Tests.csproj`, `tools/run-deterministic-generation-gate.ps1` (6 shipping artifacts), broken `docs/` fixture links, and `tools/validate_project.py` (enforcing zero fixture files in `FinareRuntime` and removal of `tests/Finare.Tests/Fixtures` and `Finare.Unreal.Demo`).
    - Authored the clean-slate v2.0 Test Case Design Blueprint in [2026-12-11-v2-test-suite-design.md](2026-12-11-v2-test-suite-design.md) for review before writing new test implementations.
- **Phase 3 (Unified ABI v2.0 Convergence — Completed)**:
  - Defined symmetric ABI v2.0 C++/C# headers ([FinareHostApiV2.h](../../HostProject/Plugins/Finare/Source/FinareRuntime/Public/FinareHostApiV2.h) and [UnrealHostApiV2.cs](../../src/Finare.Unreal/UnrealHostApiV2.cs)): `FFinareHostApiV2` (72B, `Finare_GetHostApiV2()`), `FFinareDispatchApiV2` (120B, unified `ByPath` + `ById` `FFinareCallFrameV2` + `NativeData`), `FFinareObjectApiV2` (128B, UObject leases + NativeObject scopes/text/memory), `FFinareCallbackApiV2` (64B), `FFinareServiceApiV2` (32B), and `FFinareManagedEntryApiV2` (280B, 33 function pointers via single `GetManagedEntryApiV2` bootstrap).
  - Removed `FinareManagedFunctionAbi.h` and all V1/V2/V3/V4 legacy C++ transport structs, `extern "C"` sub-table exports, `InvokeManagedScriptFunction` V1 paths, and 32 per-method `LoadEntryPoint` calls from `FinareRuntime`; converged `FinareCoreClrHost`, `FinareWorldSubsystem`, `FinareComponent`, `FinareBlueprint`, `FinareNativeConstruction`, and `src/Finare.Unreal` (`UnrealWorldManagedEntryPoint`, `InProcessUnrealNativeInvocationTransport`) onto `HostApiV2`/`ManagedEntryApiV2`.
  - Added Wave 2 ABI v2.0 contracts and runtime/CoreCLR tests (`UnrealHostApiV2ContractTests.cs`, `FinareTestObjects.h`, `FinareHostApiV2Tests.cpp`, `FinareCoreClrAbiV2Tests.cpp`) and enforced Phase 3 ABI v2.0 invariants in [validate_project.py](../../tools/validate_project.py).
- **Phase 4 (God-File Decomposition — Completed)**: Decomposed all 7 hotspot clusters (15 God files) into cohesive single-responsibility units with zero behavior regression:
  - **Phase 4A (Transport & CLI)**: `FinareNativeTransport.cpp` (`3,219 -> 89 LOC`, `Transport/` 4 `.cpp` + 1 `.h`), `UnrealWorldManagedEntryPoint.cs` (`3,204 -> 1,123 LOC`, `Host/` 3 `.cs`), `InProcessUnrealNativeInvocationTransport.cs` (`2,068 -> 647 LOC`, `Transport/` 2 `.cs`), `Finare.Cli/Program.cs` (`5,938 -> 734 LOC`, `Commands/` 6 `.cs`), `Finare.Cli/AuthoringSession.cs` (`2,899 -> 522 LOC`, `Authoring/` 3 `.cs`).
  - **Phase 4B (C# Patching & UE Runtime)**: `CSharpSourcePatchApplier.cs` (`9,503 -> 927 LOC`, `Visual/Patching/` 8 partial `.cs`), `CSharpDeclarationPatchApplier.cs` (`2,990 -> 895 LOC`, 3 partial `.cs`), `CSharpPatchPlanApplier.cs` (`1,964 -> 585 LOC`, 2 partial `.cs`), `FinareComponent.cpp` (`4,269 -> 1,202 LOC`, `Component/` 3 `.cpp` + 1 `.h`), `FinareBlueprint.cpp` (`2,976 -> 1,034 LOC`, `Blueprint/` 3 `.cpp` + 1 `.h`), `FinareDeclarationMaterializer.cpp` (`3,037 -> 823 LOC`, `Declaration/` 3 `.cpp` + 1 `.h`).
  - **Phase 4C (UE Editor & VisualEditor)**: `FinareClassAssetOperations.cpp` (`3,502 -> 817 LOC`, `AssetOperations/` 3 `.cpp` + 1 `.h`), `FinareAuthoringSurface.cpp` (`4,384 -> 507 LOC`, `AuthoringSurface/` 4 `.cpp` + 1 `.h`), `FinareBlueprintClassMaterializer.cpp` (`10,112 -> 1,180 LOC`, `Materializer/` 9 `.cpp` + 1 `.h`), `SFinareAuthoringSurface.cpp` (`9,374 -> 1,498 LOC`, `Widgets/AuthoringSurface/` 11 `.cpp` + 1 `.h`).
- **Phase 5 (Product Feature Completion — Completed)**:
  - **Step 1 (`133cc8e`)**: Stabilized native `OnConstruct` with token-independent `ctor-v1` IL+call-graph fingerprinting (`UnrealConstructionFingerprint`), ALT+GT thread-pinned construction scope (`FFinareNativeBridgeContext` + lazy `TUniquePtr<FFinareNativeObjectRegistry>`), `StaticLoadClass` Game Thread fallback, and cross-hierarchy CDO default override preservation (`PreviousManagedConstructionDefaults` captured in `FFinareBlueprintCompilerContext` constructor).
  - **Step 2 (`4f40ba7`)**: Widened UHT reflection fallback (`UnrealBindingCoverage` / `UnrealApiLibrary`) for public non-`NativeInterfaceCall` `UInterface` methods, reflected `Latent` (`FLatentActionInfo`) functions, accessible struct fields, and added native-validated typed `LoadObjectAsync<T>`.
  - **Step 3 (`252356a`)**: Aligned SDK packaging/installer/release manifest/adoption with UE 5.8.4, ABI v2.0 (`hostApi=2`, `managedEntryApi=2`), and `Finare.Runtime.dll`; added `Finare.Unreal.ProjectSetup` tests and `-FinareVerifyPackaged` hook in `FinareRuntimeModule.cpp`; fixed Win64 Game target `C4390` in `FinareNativeData.inl`, `compiledChunkPath` + declaration identity hydration in `FinareSyncAssetsCommandlet`, auto-creation of missing `UFinareBlueprint` shells (`BP_FirstScript`) in `FinareSyncClassesCommandlet`, and `generated-source` rollback handling in `UnrealProjectAdoption.cs`. Verified end-to-end: clean Blueprint-only `.uproject` → onboarding Apply → zero-change skip (11 skipped) → Win64 Development `BuildCookRun` → standalone `AdoptedBlueprintGame.exe` CoreCLR + `.uschunk` + `BP_FirstScript_C` smoke with poisoned external `DOTNET_ROOT`/`FINARE_DOTNET_ROOT` → Doctor/Repair/Rollback.
- **Phase 6 (Tooling, Documentation & Release Closure — Completed)**: Removed 15 dead unreferenced v1 fixture scripts from `tools/`, archived 52 v1.x docs into `docs/archive/v1/` (with `docs/archive/v1/README.md` and repaired relative links), added and executed UE 5.8.4 ABI v2.0 microbenchmark (`Finare.Benchmark.AbiV2.DispatchAndManagedEntry`), and published cohesive v2.0 docs (`README.md`, `CONTRIBUTING.md`, `docs/ABI_V2.md`, `docs/ARCHITECTURE.md`, `docs/CAPABILITIES.md`, `docs/ROADMAP.md`, `docs/TESTING.md`, `docs/DOCUMENTATION.md`).

## Relevant verification

- Phase 0 gates:
  - `python -B tools/run-tool-tests.py`
  - `python -B tools/validate_project.py`
  - `tools/run-deterministic-generation-gate.ps1`
  - `dotnet test tests/Finare.Tests/Finare.Tests.csproj -c Debug --filter "FullyQualifiedName~CSharpSourceGeneratorTests"`
- Phase 2A verification:
  - `Build.bat FinareHostEditor Win64 Development` (`UnrealEditor-FinareRuntime.dll`, `UnrealEditor-FinareEditor.dll`, `UnrealEditor-FinareVisualEditor.dll`, `UnrealEditor-FinareTests.dll`) — succeeded.
  - `UnrealEditor-Cmd.exe` NullRHI Automation smoke tests (`Finare.Unreal.ObjectRegistry.*` 3/3, `Finare.Unreal.Diagnostics.UnifiedEditorContract`, `Finare.Unreal.Editor.AuthoringSurface.{ClassBasePatch,ScalarDefaultRoundtrip,StructDefaultPrecondition}`, `Finare.Unreal.Editor.ReloadBatchPreflight`) — passed; pre-existing fixture drift noted in `Finare.Unreal.Editor.AuthoringSurface.{Workbench,V05RejectsWithinAssetDuplicateFunction}` (`Finare.Unreal.Demo.surface.json` holds 19 assets vs asserted 1).
  - `python -B tools/validate_project.py` (10/10 invariants), `python -B tools/run-tool-tests.py` (74 ok, 1 Windows symlink skip), `tools/run-deterministic-generation-gate.ps1` (PASS 9/9), and `dotnet test --filter "FullyQualifiedName~DataPlane"` (5/5).
- Phase 2B verification (post fixture cleanup):
  - `dotnet build Finare.slnx -c Debug` — 0 warnings, 0 errors.
  - `dotnet test tests/Finare.Tests/Finare.Tests.csproj -c Debug` — 942/942 passed.
  - `Build.bat FinareHostEditor Win64 Development` (`UnrealEditor-FinareRuntime.dll`, `UnrealEditor-FinareEditor.dll`, `UnrealEditor-FinareVisualEditor.dll`, `UnrealEditor-FinareTests.dll`, `UnrealEditor-FinareHost.dll`) — succeeded.
  - `python -B tools/validate_project.py` (11/11 invariants), `python -B tools/run-tool-tests.py` (74 ok, 1 Windows symlink skip), and `tools/run-deterministic-generation-gate.ps1` (PASS 6/6).
- Phase 3 verification:
  - `dotnet test tests/Finare.Tests/Finare.Tests.csproj -c Debug` — 944/944 passed.
  - `Build.bat FinareHostEditor Win64 Development` (`UnrealEditor-FinareRuntime.dll`, `UnrealEditor-FinareEditor.dll`, `UnrealEditor-FinareVisualEditor.dll`, `UnrealEditor-FinareTests.dll`) — succeeded.
  - `UnrealEditor-Cmd.exe` NullRHI Automation tests (`Finare.Unit.Runtime.HostApiV2`, `Finare.Integration.CoreClrLifecycle`) — 2/2 passed (0 errors, 0 warnings).
  - `python -B tools/validate_project.py` (12/12 invariants), `python -B tools/run-tool-tests.py`, and `tools/run-deterministic-generation-gate.ps1` (PASS 6/6).
- Phase 4 verification:
  - `dotnet test tests/Finare.Tests/Finare.Tests.csproj -c Debug` — 944/944 passed (post Phase 4A and Phase 4B; no C# files changed in Phase 4C).
  - `Build.bat FinareHostEditor Win64 Development` (`UnrealEditor-FinareRuntime.dll`, `UnrealEditor-FinareEditor.dll`, `UnrealEditor-FinareVisualEditor.dll`) — succeeded (0 errors).
  - `UnrealEditor-Cmd.exe` NullRHI Automation tests (`Finare.Unit.Runtime.HostApiV2`, `Finare.Integration.CoreClrLifecycle`) — 2/2 passed (0 errors, 0 warnings).
  - `python -B tools/validate_project.py` (12/12 invariants) and `python -B tools/run-tool-tests.py` (74 ok, 1 Windows symlink skip).
- Phase 5 & Phase 6 verification:
  - Phase 5 Step 3 (`252356a`): `dotnet test` (19/19), `Build.bat FinareHostEditor` (0 errors/warnings), UE NullRHI (8/8), `package-finare-sdk.ps1` (`30269edc...`), `test-packaged-adoption.ps1` (2/2), `test-packaged-native-onboarding.ps1` (`PASS`, standalone `AdoptedBlueprintGame.exe` `startupMs=224.718` with poisoned `DOTNET_ROOT`).
  - Phase 6: UE NullRHI (9/9) including `Finare.Benchmark.AbiV2.DispatchAndManagedEntry` (`readPropNs=1356.45`, `writePropNs=1208.33`, `invokeAddNs=2072.19`, `managedEntryNs=33.80`).
