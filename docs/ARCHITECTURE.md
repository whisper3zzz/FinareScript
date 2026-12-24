# Finare v2.0 Architecture

Finare uses C# as the primary gameplay language with an optional, identity-stable
visual graph authoring surface for methods that satisfy the
[Visual C# profile](VISUAL_CSHARP_PROFILE.md). Both surfaces compile to the same
Roslyn PE/PDB output and execute inside an embedded collectible CoreCLR host.

## 1. Dual-plane physical isolation (C# solution: 9 projects)

Enforced by `tools/repository_checks/architecture.py` and `tools/validate_project.py`:

```mermaid
flowchart TB
    subgraph Exec["Execution Plane (Shipping closure — zero Roslyn/Visual/Codegen)"]
        Core["Finare.Core"]
        Runtime["Finare.Runtime"]
        Unreal["Finare.Unreal"]
        Gen["Finare.Unreal.Generators (Analyzer only)"]
        Runtime --> Core
        Unreal --> Core
        Unreal --> Runtime
        Unreal -.analyzer.-> Gen
    end
    subgraph Tool["Compilation, Visual C# & Codegen Plane (non-Shipping)"]
        VisualCore["Finare.Visual.Core"]
        CSharp["Finare.CSharp"]
        Compilation["Finare.Compilation"]
        Codegen["Finare.Unreal.Codegen"]
        Cli["Finare.Cli"]
        CSharp --> VisualCore
        CSharp --> Core
        Compilation --> CSharp
        Compilation --> Runtime
        Codegen --> Unreal
        Cli --> Compilation
        Cli --> Codegen
    end
```

- **Execution plane**:
  - `Finare.Core`: lean runtime kernel (attributes, stable IDs, chunk/manifest contracts).
  - `Finare.Runtime`: collectible CoreCLR host, generation lifecycle, optional debugger transport.
  - `Finare.Unreal`: typed `UnrealObject` views, World/generation coordinator (`Host/`), ABI v2.0 transport (`Transport/`), `OnConstruct` IL+call-graph fingerprinting (`UnrealConstructionFingerprint`), async/data-plane helpers.
  - `Finare.Unreal.Generators`: incremental Roslyn source generator (build-time analyzer only) emitting `partial` reflected property accessors.
- **Compilation, Visual C# & Codegen plane**:
  - `Finare.Visual.Core`: consolidated HIR, Semantics, Graph, Authoring Surface, layout, patch, and `.usids` identity sidecar contracts.
  - `Finare.CSharp`: Roslyn lowering, compilation emit, source maps, and decomposed `Visual/Patching/` writers.
  - `Finare.Compilation`: build cache, hot-reload orchestration, authoring HTTP/session services, and debug adapter.
  - `Finare.Unreal.Codegen`: reflection model, UHT coverage classification, C# binding & C++ thunk generation, data-plane extension codegen.
  - `Finare.Cli`: modular CLI entrypoint with `Commands/` handlers (`adopt`, `doctor`, `emit`, `ue-bindings`, `guide`, `diagnostics-bundle`, authoring).

## 2. UE Plugin 4-module isolation

Under `HostProject/Plugins/Finare/Finare.uplugin`:

| Module | Type | Responsibility |
| --- | --- | --- |
| `FinareRuntime` | `Runtime` | CoreCLR hostfxr bootstrap, Unified ABI v2.0 transport (`Transport/`), UObject & native C++ registries, receiver routing, `Component/`, `Blueprint/`, `Declaration/`, `OnConstruct`, async/data-plane, replication bridge. **Zero test fixtures or Automation tests.** |
| `FinareEditor` | `Editor` | Reflection exporter, Blueprint class materializer (`Materializer/`), asset lifecycle operations (`AssetOperations/`), source watcher, `FinareSyncAssets` / `FinareSyncClasses` / `FinareExport` commandlets, Project Setup UI. **No `GraphEditor` or `FinareVisualEditor` dependency.** |
| `FinareVisualEditor` | `Editor` | Standalone visual authoring surface (`AuthoringSurface/`, `Widgets/AuthoringSurface/`), `FinareEdGraph`, `FinareAuthoringWorkbench`, `FinareDebugWorkbench`. Lazily loaded via `IFinareEditorModule::RegisterVisualAuthoringHandlers`. |
| `FinareTests` | `Editor` | All C++ Automation tests (`Runtime/`, `Integration/`) and all `UFinareTest*` / `AFinareTest*` test fixtures (`Private/Fixtures/FinareTestObjects.h`). |

## 3. Unified Interop ABI v2.0

See [ABI_V2.md](ABI_V2.md) for the complete struct layout, table contracts, and
measured UE 5.8.4 microbenchmark results.

- Single root native table `FFinareHostApiV2` (`AbiVersion = 2`, 72B) with 4 orthogonal sub-tables: `Dispatch` (120B), `Objects` (128B), `Callbacks` (64B), `Services` (32B).
- Single managed entry table `FFinareManagedEntryApiV2` (280B, 33 `[UnmanagedCallersOnly]` pointers) acquired through a single `GetManagedEntryApiV2` bootstrap.
- Replaces legacy ABI V1/V2/V3/V4/V5 tables and 32 per-method `LoadEntryPoint` lookups.

## 4. Core runtime mechanisms

### Native objects, views, and execution ownership
- `UnrealObject` is a typed view carrying a World scope, native handle, and generation lease. `Wrap<T>`, `As<T>`, and `IsA<T>` validate actual native class/interface identity.
- Receiver identity and execution host (`UFinareComponent`) are decoupled so ordinary `AActor`, `UActorComponent`, and `UObject` subclasses can host managed behavior without colliding or leaking Ticks.
- Script Class reflected state uses `partial` C# properties backed by generated native accessors after activation; normal container getters return values while `PropertyNative` views perform live path-based operations and synchronous zero-copy numeric `Span` borrowing.

### Native construction (`OnConstruct`)
- `UnrealConstructionFingerprint` computes a token-independent SHA-256 IL+call-graph digest (`ctor-v1:<64-hex>`) normalizing owner-assembly types to `<self>`, so unrelated edits do not invalidate saved CDOs.
- `FFinareNativeBridgeContext` pins construction scopes to the executing thread (safe on both Game Thread and Async Loading Thread), with lazy `TUniquePtr<FFinareNativeObjectRegistry>` allocated only on the Game Thread.
- `StaticLoadClass` fallback runs on the Game Thread; `FFinareBlueprintCompilerContext` snapshots `PreviousManagedConstructionDefaults` in its constructor so child/recompiled CDOs preserve unedited inherited defaults.

### Widened UHT reflection fallback
- `UnrealBindingCoverage` and `UnrealApiLibrary` allow reflection fallback for public non-`NativeInterfaceCall` `UInterface` methods (preserving pure native/private exclusions), reflected `Latent` (`FLatentActionInfo`) functions, and accessible struct fields (`Readable` and not `Private`/`Protected`).
- `LoadObjectAsync<T>` performs native-validated `UnrealObject.Wrap<T>` conversion.

### Onboarding, Blueprint materialization, and Win64 packaging
- `finare adopt` installs the source plugin, bundled CLI/tools/templates/docs, and managed runtime DLLs transactionally (with deterministic no-op reruns and rollback that safely allows product-regenerated `generated-source` markers while rejecting manual edits).
- `setup-unreal-project.ps1` orchestrates the dependency-aware BuildGraph: native bootstrap → reflection export → bindings/thunks → managed build → `.uschunk` emit → final Editor/Game build → `FinareSyncAssets` (writes `compiledChunkPath` + hydrates persistent class identity from declaration JSON) → `FinareSyncClasses` (auto-creates missing `UFinareBlueprint` shell assets such as `BP_FirstScript`) → determinism check → `Finare.Unreal.ProjectSetup` startup Automation.
- Packaged Win64 builds stage `Plugins/Finare/Binaries/ThirdParty/DotNet/10.0/win-x64` (`hostfxr.dll`, `coreclr.dll`, shared framework) as `NonUFS` dependencies alongside managed DLLs and `.uschunk` outputs.

## 5. Visual C# & HIR pipeline

Methods marked `[Visual]` satisfy the [Visual C# profile](VISUAL_CSHARP_PROFILE.md)
and round-trip losslessly through:
Roslyn syntax/semantics → Declaration IR + identity-stable HIR (`.usids` sidecar) → bound semantic side tables → Graph projection / Authoring Surface → localized Roslyn syntax patching (`Finare.CSharp/Visual/Patching/`) → deterministic PE/PDB/source-map emit.

Historical v1.x component specs (loops, expressions, patch plans, legacy ABI v3/v4/v5) are retained under [docs/archive/v1/](archive/v1/README.md).
