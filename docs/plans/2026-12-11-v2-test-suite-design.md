# 2026-12-11 — Finare v2.0 Test Suite Architecture & Case Design Blueprint

Status: proposed (awaiting user approval before writing test code)

## 1. Context & Design Principles

Phase 2B removed all legacy test fixtures across shipping UE runtime headers (`FinareInteropFixture`, `FinareEventExtensionFixture`, `FinareNativeExtensionFixture`, `FinareInteropParity*`, `FinareNativeCounter`, `FinareApiDiscoveryComponent`), the 61 legacy C++ Automation tests, `FinareHost` verification stubs, `samples/Unreal/Finare.Unreal.Demo`, `tests/Finare.Tests/Fixtures/`, and fixture-coupled C# tests.

All redesigned v2.0 tests obey five non-negotiable rules:

1. **Zero test pollution in shipping modules**:
   - `FinareRuntime`, `FinareEditor`, `FinareVisualEditor`, `HostProject/Source/FinareHost`, and `src/*` MUST contain zero test classes (`UFinare*Fixture`, test counters, test thunks, or verification harnesses).
   - Native test `UCLASS` / `UINTERFACE` / `USTRUCT` doubles live strictly inside `HostProject/Plugins/Finare/Source/FinareTests/Private/Fixtures/` (`/Script/FinareTests.*`) and are never included in `samples/Unreal/FinareRuntime.reflection.json` or shipping thunk generation.
2. **In-memory test builders over external fixture files**:
   - Managed tests (`tests/Finare.Tests`) build C# source strings, `UnrealReflectionManifest` records, JSON documents, and Visual HIR graphs directly via composable in-memory builders instead of checking in `.csproj`, `.usids`, `.surface.json`, or `.golden.*` snapshot trees.
   - Structural AST/source/contract assertions replace fragile whole-file golden string diffs.
3. **Hermetic execution & fast feedback**:
   - Every test owns its own temporary directory, `UWorld` / generation scope, and CoreCLR collectible load context, tearing them down deterministically on exit.
   - Managed tests (`L0`–`L1`) require zero UE installation and run in seconds in hosted CI.
4. **Pure C++ unit tests separated from CoreCLR/World integration tests**:
   - Serialization, Asset validation, Transaction Journal, EdGraph presentation/palette, and DataPlane struct layout tests run without booting CoreCLR or spinning up PIE/Game Worlds.
5. **Explicit ownership & CI tier mapping**:
   - Hosted CI (`ci.yml`): `L0` + `L1` + repository/tool validators + deterministic shipping codegen gate.
   - Self-hosted UE (`ue-self-hosted.yml` / local CLI): `L2` + `L3` + `L4` + `L5` via `UnrealEditor-Cmd.exe -NullRHI`.

---

## 2. Six-Tier Test Pyramid (`L0`–`L5`)

| Tier | Scope | Host Requirement | Primary Runner | Target Speed |
| --- | --- | --- | --- | --- |
| **L0** | Pure managed unit tests (`Core`, `Visual.Core`, `CSharp`, `Runtime`, `Compilation`, `Cli`) | .NET 10 SDK only | `dotnet test` | < 10s |
| **L1** | Codegen, Schema & ABI v2.0 binary contract tests (`Unreal`, `Unreal.Codegen`, `Unreal.Generators`) | .NET 10 SDK only | `dotnet test` | < 5s |
| **L2** | Native UE C++ unit tests (`FinareTests/Private/{Runtime,Editor,Visual}`) | UE 5.8 Cmd NullRHI (no CoreCLR) | `UnrealEditor-Cmd.exe` | < 15s |
| **L3** | End-to-End UE + CoreCLR integration tests (`FinareTests/Private/Integration`) | UE 5.8 Cmd NullRHI + .NET 10 | `UnrealEditor-Cmd.exe` | < 60s |
| **L4** | Visual C# bidirectional round-trip & EdGraph UI tests (`C# <-> HIR <-> EdGraph <-> Patch`) | UE 5.8 Cmd NullRHI + .NET 10 | `UnrealEditor-Cmd.exe` | < 30s |
| **L5** | Performance micro-benchmarks & packaged build smoke gates | UE 5.8 Package + NullRHI | Self-hosted / Release | Manual |

---

## 3. Redesigned Test Suite Catalog

### L0 — Pure Managed Unit Suites (`tests/Finare.Tests/`)

Retains the clean pure-C# suites verified in Phase 2B (~130+ files) plus focused additions where coverage gaps exist:

- **Kernel & Serialization (`Finare.Core`)**: `CompilationId`, `MemberId` deterministic FNV/hash stability, schema versioning, diagnostics envelope formatting.
- **Visual C# Graph Core (`Finare.Visual.Core`, `Finare.CSharp`)**:
  - AST <-> HIR lowering (branching, loops, lambdas, closures, properties, events).
  - Stable semantic identity allocation and `.usids` reconciliation across member renames and signature edits.
  - Declarative patch planner & Roslyn source rewriter (declaration preservation, formatting hygiene, diagnostic rollback on syntax/semantic errors).
- **Execution & Compilation Hosts (`Finare.Runtime`, `Finare.Compilation`, `Finare.Cli`)**:
  - Collectible `AssemblyLoadContext` load/unload verification (confirming `WeakReference` collection after unload).
  - Build cache invalidation, incremental recompilation, and modular CLI command validation (`Project`, `Build`, `Codegen`, `Authoring`, `Diagnostics`).

### L1 — Codegen, Schema & ABI v2.0 Managed Contract Suites (`tests/Finare.Tests/Unreal/`)

All tests operate on in-memory `UnrealReflectionManifest` / `UnrealDataPlaneLayoutSchema` instances using fluent C# builders (`ManifestBuilder`):

1. **`UnrealBindingGeneratorTests` (In-Memory)**:
   - UClass/UInterface/UStruct/UEnum C# proxy generation (`[UnrealType]`, typed property getters/setters, `Span`/buffer signatures).
   - Default parameter fallback emission (`USUE2008` warnings for non-projectable engine defaults without failing valid members).
   - Interface view generation (`IsInterface = true`, `TScriptInterface<I...>` parameter/return marshaling).
2. **`UnrealNativeThunkGeneratorTests` (In-Memory)**:
   - Deterministic C++ thunk emission matching shipping `Finare.Unreal.Codegen` rules (`UObject*` target resolution, enum/struct validation, `FFinareInvocationResult` error mapping).
3. **`UnrealAbiV2ContractTests` (Paired with Phase 3)**:
   - Unmanaged struct layout invariants (`static` size & offset assertions mirroring C++ `static_assert` for `FFinareValueV2` = 48 bytes, `FFinareCallFrameV2`, `FFinareHostApiV2` 5 sub-table pointers).
   - In-memory P/Invoke / function-pointer loopback adapter verifying:
     - `FFinareDispatchApiV2`: scalar/vector/string/`ByteBuffer`/`NativeData`/zero-copy `Span` borrow & stale-borrow rejection.
     - `FFinareObjectApiV2`: object scope open/close, handle retain/release, `IsA`/`Cast`, non-UObject native handle destruction notice.
     - `FFinareCallbackApiV2`: delegate subscribe/unsubscribe & generation fence rejection after reload.
     - `FFinareServiceApiV2`: shared DataPlane read/write cursor bounds & command ring overflow reporting.
     - `FFinareManagedEntryApiV2`: unified binary native-to-managed call frame (replacing scalar-only V1 & JSON fallback).
4. **`UnrealDataPlaneLayoutGeneratorTests`**:
   - Retained shipping DataPlane determinism test verifying `FinareRuntime.data-plane.json` matches `UnrealDataPlaneLayouts.g.cs` and `FinareDataPlaneLayouts.gen.h` byte-for-byte.
5. **`FinareCompatibilityTests`**:
   - Schema version compatibility policy enforcement across `schemas/*.json`.

### L2 — Native UE Module Unit Suites (`HostProject/Plugins/Finare/Source/FinareTests/Private/{Runtime,Editor,Visual}/`)

Pure C++ Automation tests (prefix `Finare.Unit.*`) runnable quickly in NullRHI without starting CoreCLR:

- **`Runtime/` (`Finare.Unit.Runtime.*`)**:
  - `ObjectRegistryTests`: handle generation ABA protection, generation bump on stale handle lookup, `OpenScope`/`CloseScope` deterministic release.
  - `DataPlaneLayoutTests`: `static_assert` ABI size/alignment checks and C++ buffer boundary guards on `FinareDataPlaneLayouts.gen.h`.
  - `NativeValueCodecTests`: C++ <-> `FFinareValueV2` scalar/string/array/set/map/struct round-trips and max nesting depth guard.
  - `AssetAndClassBindingTests`: `UFinareAsset` configuration validation, malformed path rejection, `FFinareClassBinding` serialization round-trip.
  - `DeclarationMaterializerTests`: runtime declaration JSON parsing & validation (valid/missing/corrupted fields).
- **`Editor/` (`Finare.Unit.Editor.*`)**:
  - `ClassOperationJournalTests`: WAL receipt `Prepare -> AssetsMutated -> ExternalPublished -> Commit` state machine and crash recovery rollback (`RestoreCapturedFiles` + `RecoverPending`).
  - `EditorPathsAndReloadTests`: `{PluginDir}` / `{ProjectDir}` normalization and `FFinareDailyBuildQueue` coalescing state machine.
  - `EditorDiagnosticsTests`: domain classification (`compile`, `lifetime`, `coverage`, `reload`, `generation`) and `FFinareEditorDiagnostics::ReadReport` parsing.
  - `AssetDefinitionAndFactoryTests`: factory creation invariants and duplicate/rename guard rules (using `FinareTests`-private dummy assets in `/Engine/Transient`).
- **`Visual/` (`Finare.Unit.Visual.*`)**:
  - `AuthoringSurfaceReaderTests`: strict JSON parsing/validation of `AuthoringSurface` schema (`v0.5`), rejecting duplicate member IDs, dangling edge ports, or invalid spans (in-memory JSON strings, no external sample file).
  - `AuthoringWorkbenchDiagnosticsTests`: `FFinareAuthoringWorkbench::BuildEditorDiagnostics` and `BuildReloadDiagnostic` conversion to `FFinareEditorDiagnostic`.
  - `EdGraphAndLayoutTests`: `UFinareEdGraph` node/pin reconstruction, `FFinareGraphLayoutStore` `.usgraph` sidecar load/save round-trip, `FFinareNodePaletteModel` fuzzy scoring + favorites/recents ordering, and `FFinareGraphPresentation` pure-node compaction.

### L3 — End-to-End UE + CoreCLR Integration Suites (`FinareTests/Private/Integration/` + `Private/Fixtures/`)

Uses **module-private test UObjects** in `FinareTests/Private/Fixtures/` (`UFinareTestObject`, `AFinareTestActor`, `UFinareTestComponent`, `IFinareTestContract`) + real Unreal Engine classes (`AActor`, `UActorComponent`, `UWorld`, `UGameplayStatics`):

1. **`Finare.Integration.CoreClrLifecycle`**:
   - CoreCLR runtime host initialization, multiple simultaneous `UFinareWorldSubsystem` instances with isolated `WorldHostId`s, and clean teardown / GC reclaim without leaked handles.
2. **`Finare.Integration.AbiV2Dispatch`** (paired with Phase 3):
   - Property read/write & `UFunction` invocation across primitives, structs (`FVector`, `FTransform`), containers (`TArray`, `TSet`, `TMap`), `TSoftObjectPtr`, `TSoftClassPtr`, and `TScriptInterface<IFinareTestContract>`.
   - Zero-copy `ByteBuffer` / `Span` borrow and illegal re-entrant borrow rejection.
   - Reflected delegate callbacks (`Finare.Integration.Callbacks`) & generation teardown auto-unsubscription.
   - `FFinareManagedEntryApiV2` managed lifecycle (`OnStart`, `OnTick`, `OnEndPlay`) and custom C# methods callable from C++ / Blueprint.
3. **`Finare.Integration.HotReloadBarrier`**:
   - Multi-component preflight -> prepare -> commit -> finalize barrier: failing `OnStart` on component #2 aborts all candidates and rolls back atomically to active generation N.
   - Static `BlueprintFunctionLibrary` multi-world per-participant reload rollback and commit.
4. **`Finare.Integration.BlueprintAndNativeConstruction`**:
   - `FinareBlueprintClassMaterializer` generating `UFinareBlueprintGeneratedClass` with replicated/edited properties, custom events (`BlueprintImplementableEvent`/`Super`), and parent invocation.
   - `OnConstruct(UnrealConstructionContext)` creating default subobjects, surviving CDO save/reopen, and instantiating independent world actors.
   - Class Rename, Parent-Change, and Delete/Recovery transactional asset operations.

### L4 — Visual C# Bidirectional Round-Trip Suite (`Finare.Visual.RoundTrip.*`)

- Verifies lossless C# -> AuthoringSurface v0.5 -> `UFinareEdGraph` -> user graph edit (node move, pin wire, literal edit, add/delete action) -> `FFinareAuthoringWorkbench` patch request -> Roslyn C# source update -> reload cycle without dropping comments, `.usids` identities, or opaque C# method bodies.
- Verifies stale-revision / syntax-error rejection preserves both disk C# source and `.usids` sidecar unchanged (`Rollback.IsConfirmed()`).

### L5 — Performance & Packaging Gates (Self-Hosted / Release)

- Micro-benchmark harness checking ABI v2.0 call throughput & DataPlane frame budget (zero per-tick managed allocation on steady-state dispatch) in NullRHI.
- SDK packaging smoke test (`tools/package-finare-sdk.ps1`) verifying zero machine-path leaks, clean 4-module plugin source tree, and clean adoption into a fresh blank `.uproject`.

---

## 4. Phased Implementation Roadmap

1. **Wave 1 (Pre-Phase 3 Safety Net — ~8–10 focused tests)**:
   - Implement `L1` in-memory `ManifestBuilder` + core codegen unit tests (`UnrealBindingGeneratorTests`, `UnrealNativeThunkGeneratorTests`).
   - Implement `L2` C++ unit tests for `ObjectRegistry`, `ClassOperationJournal`, `EditorDiagnostics`, and `AuthoringSurfaceReader`.
   - Implement `L3` minimal `Finare.Integration.CoreClrLifecycle` smoke test in `FinareTests`.
2. **Wave 2 (Alongside Phase 3 ABI v2.0 Convergence)**:
   - Implement `L1` `UnrealAbiV2ContractTests` and `L3` `Finare.Integration.AbiV2Dispatch`, `Callbacks`, and `HotReloadBarrier` against `FFinareHostApiV2` directly (avoiding wasted tests on deleted ABI v1–v5).
3. **Wave 3 (Alongside Phase 4 Decomposition & Phase 5 Product Closure)**:
   - Implement remaining `L2`/`L3` tests per decomposed sub-module (`BlueprintMaterializer`, `NativeConstruction`, `ClassAssetOperations`), full `L4` Visual round-trip suite, and `L5` packaged/benchmark gates.

---

## 5. CI & Harness Mapping

| Workflow / Tool | Tests Executed | Frequency |
| --- | --- | --- |
| `.github/workflows/ci.yml` (`hosted`) | `L0` + `L1` (`dotnet test`), `tools/validate_project.py`, `tools/run-tool-tests.py`, `tools/run-deterministic-generation-gate.ps1` | Every push / PR |
| `.github/workflows/ue-self-hosted.yml` (`native`) | `Build.bat FinareHostEditor`, `L2` (`Finare.Unit.*`), `L3` (`Finare.Integration.*`), `L4` (`Finare.Visual.*`) | Manual `workflow_dispatch` |
| `tools/harness.py` + `HostProject` CLI | Incremental local verification matching changed module (`Runtime`, `Editor`, `VisualEditor`, `Unreal.Codegen`) | On-demand local dev |
