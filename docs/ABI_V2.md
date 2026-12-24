# Unified Interop ABI v2.0

Finare v2.0 consolidates legacy ABI V1/V2/V3/V4/V5 and 9 optional transport
tables into two symmetric, fixed-size binary tables shared between
`FinareRuntime` ([FinareHostApiV2.h](../HostProject/Plugins/Finare/Source/FinareRuntime/Public/FinareHostApiV2.h))
and `Finare.Unreal` ([UnrealHostApiV2.cs](../src/Finare.Unreal/UnrealHostApiV2.cs)).

Historical v1 ABI specifications are archived in:
- [UNREAL_ABI_V3.md](archive/v1/UNREAL_ABI_V3.md)
- [UNREAL_SHARED_DATA_ABI_V4.md](archive/v1/UNREAL_SHARED_DATA_ABI_V4.md)
- [UNREAL_GAMEPLAY_DATA_ABI_V4.md](archive/v1/UNREAL_GAMEPLAY_DATA_ABI_V4.md)
- [UNREAL_ASYNC_SERVICE_ABI_V5.md](archive/v1/UNREAL_ASYNC_SERVICE_ABI_V5.md)

## 1. Native-to-Managed & Managed-to-Native Tables

### Root Native Table: `FFinareHostApiV2` (`AbiVersion = 2`, 72 bytes)

Exported from `FinareRuntime` via `Finare_GetHostApiV2()`. Holds `AbiVersion`,
`StructSize`, `Capabilities`, single `RetainContext`/`ReleaseContext` lifetime
hooks, and 4 orthogonal sub-tables:

| Sub-table | Struct size | Responsibility |
| --- | --- | --- |
| `FFinareDispatchApiV2` | 120 bytes | Unified `ByPath` and `ById` dispatch using 72-byte `FFinareCallFrameV2` + 48-byte `FFinareValueV2` and caller-borrowed arena buffers; live `NativeData` path operations; synchronous zero-copy numeric `Span` borrowing |
| `FFinareObjectApiV2` | 128 bytes | UObject reference scopes (`OpenScope`/`CloseScope`/`Retain`/`Release`, `IsA`/`Cast`) and non-UObject native C++ object registry (scopes, text lane, memory borrow) |
| `FFinareCallbackApiV2` | 64 bytes | Reflected delegate subscriptions and callback scopes (including weak `std::function` endpoints) |
| `FFinareServiceApiV2` | 32 bytes | Shared World snapshot views, gameplay command/event ring, and async/latent service |

### Managed Entry Table: `FFinareManagedEntryApiV2` (280 bytes)

Fetched once during CoreCLR bootstrap via `GetManagedEntryApiV2` (replacing 32
separate `LoadEntryPoint` lookups). Exposes **33** `[UnmanagedCallersOnly]`
function pointers covering:

- World lifecycle (`CreateWorld`, `DestroyWorld`, `GetWorldCount`, `CollectRetiredLoadContexts`)
- Script instance lifecycle (`CreateScript`, `CreateScriptWithBlueprintContract`, `TickScript`, `DispatchEvent`, `InvokeScriptFunctionV2`, `DestroyScript`, `GetScriptCount`)
- Reload transactions (`ReloadScript`, `Prepare/Commit/Abort/FinalizeScriptReload`, `Prepare/Commit/Abort/FinalizeStaticLibraryReload`, `GetScriptReloadState`)
- Debug & profiling (`ConfigureScriptDebug`, `BeginScriptDebugTick`, `GetScriptDebugState`, `ControlScriptDebug`, `DisableScriptDebug`, `IsScriptDebugActive`, `SetScriptProfilerEnabled`, `GetScriptProfilerTrace`)
- Diagnostics & construction (`GetInvocationMetrics`, `GetLastError`, `HasConstruction`, `ConstructScript`)

## 2. Thread-Pinned Construction Scope & Fingerprinting

- `HasConstruction` returns a token-independent SHA-256 IL+call-graph digest
  (`ctor-v1:<64-hex>`) computed by `UnrealConstructionFingerprint` (owner-assembly
  types normalized to `<self>`), keeping the 280-byte ABI v2.0 struct unchanged.
- `FFinareNativeBridgeContext` pins construction scopes to the executing thread
  so `OnConstruct` works safely on both the Game Thread and the Async Loading
  Thread (with `NativeObjects` lazily allocated as `TUniquePtr` only on the Game
  Thread).

## 3. SDK Compatibility Declaration

`tools/package-finare-sdk.ps1` emits the following `compatibility.abi` fields in
`sdk-manifest.json`, enforced by `tools/install-finare-sdk.ps1`:

- `hostApi = 2`
- `managedEntryApi = 2`
- `bootstrap = 2`, `fastMember = 2`, `callFrame = 3`, `event = 4`, `sharedData = 4`, `gameplayData = 4` (retained for legacy manifest schema compatibility)

## 4. UE 5.8.4 Microbenchmark Results

Iteration 1 adds zero-ABI-change hot-path acceleration in `FinareRuntime`:
- `FFinareNativeBridgeContext::ExecuteOwnerThreadFast` bypasses heavyweight
  owner-thread dispatch wrappers on the direct Game Thread path.
- `FFinareInvocationBridge::FHotPathCache`
  ([FinareInvocationBridgeFastPath.inl](../HostProject/Plugins/Finare/Source/FinareRuntime/Private/FinareInvocationBridgeFastPath.inl))
  caches World-scoped UTF-8 path and reflected `ById` scalar POD metadata
  (FNV-1a hash + exact byte check, stale-class / interface / `finare-class/` /
  RPC exclusions, bitfield-safe `FBoolProperty` helpers, replicated authority
  checks + `MARK_PROPERTY_DIRTY`, and 256 B stack `ProcessEvent` params).

Measured via `Finare.Benchmark.AbiV2.DispatchAndManagedEntry`
([FinareAbiV2BenchmarkTests.cpp](../HostProject/Plugins/Finare/Source/FinareTests/Private/Runtime/FinareAbiV2BenchmarkTests.cpp))
on **UE 5.8.4 Win64 Development Editor (NullRHI)** with 4,096 warmup calls and
**5 samples × 100,000 iterations** (median reported, `UFinareTestObject`):

| Operation | Path / Entry | Baseline (v2.0) | Fast-Path (Iter 1) | Speedup |
| --- | --- | --- | --- | --- |
| `ReadPropertyByPath` (`Int32`) | `Dispatch->ReadPropertyByPath` (`FFinareCallFrameV2`) | 1,356.45 ns/call | **78.47 ns/call** | **17.3×** |
| `WritePropertyByPath` (`Int32`) | `Dispatch->WritePropertyByPath` (`FFinareCallFrameV2`) | 1,208.33 ns/call | **79.12 ns/call** | **15.3×** |
| `InvokeByPath` (`Add(int32, int32)`) | `Dispatch->InvokeByPath` (`FFinareCallFrameV2`) | 2,072.19 ns/call | **290.20 ns/call** | **7.1×** |
| `ReadPropertyById` (`Int32`, reflected) | `Dispatch->ReadPropertyById` (`FFinareCallFrameV2`) | — | **69.14 ns/call** | — |
| `WritePropertyById` (`Int32`, reflected) | `Dispatch->WritePropertyById` (`FFinareCallFrameV2`) | — | **56.16 ns/call** | — |
| `InvokeById` (`Add(int32, int32)`, reflected) | `Dispatch->InvokeById` (`FFinareCallFrameV2`) | — | **280.30 ns/call** | — |
| `GetScriptCount` (native → CoreCLR) | `FFinareManagedEntryApiV2` (`[UnmanagedCallersOnly]`) | 33.80 ns/call | **32.57 ns/call** | ~1.0× |

Note: The cross-project `comparison/` BlockBreaker/Puerts suite targets an
external checkout (`D:\Project\UEUnifiedScriptComparison`) not present in this
workspace; rerunning full BlockBreaker/Puerts numbers on ABI v2.0 is tracked
under **M14.3** in [ROADMAP.md](ROADMAP.md).
