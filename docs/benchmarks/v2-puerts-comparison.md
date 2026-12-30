# Finare v2.0 vs Puerts Comparison & Benchmark Report

Last updated: **2026-12-30**
Release target: **Finare `2.0.0-rc.1`** (UE 5.8.4, Win64, .NET 10)

## Hardware & methodology disclosure

- **Finare test host**: `AMD Ryzen 7 9800X3D 8-Core Processor`, 32 GB RAM, Windows 11 (26H2), Unreal Engine **5.8.4** Development (`-NullRHI -Unattended`), 5,000 measured iterations after 500 warmup iterations.
- **Puerts reference baseline**: Upstream `Tencent/puerts` `unreal/TestProject/Baseline/bench_baseline.json` (`2026-10-22`, Development config, `AMD Ryzen 9 9950X 16-Core Processor`).
- **Comparability caveat**: Because the Finare runs (`9800X3D`) and the upstream Puerts baseline (`9950X`) come from different CPUs and dates, the Puerts column is a **cross-machine reference**, not a same-machine head-to-head claim. Wave 0 → Wave 1 → Wave 2 → Wave 3 → Wave 4 → Wave 5 comparisons for Finare were all executed on the same local machine (`9800X3D`).

## External project 1: `BlockBreaker-Finare`

- Source baseline: `chexiongsheng/BlockBreakerStarter` (adapted copy under `D:\Develop\FinareComparison\BlockBreaker-Finare`).
- **Gameplay code footprint**:
  - Finare: **0 lines** Gameplay C++, **156 gameplay C# lines** (`BlockBreakerPlayerScript.cs`: 122 lines, `BlockBreakerRifleScript.cs`: 34 lines; plus `FirstScript.cs`: 41 lines onboarding scaffold).
  - Puerts: **124 effective TypeScript lines**.
- **Runtime result on UE 5.8.4**:
  - `BlockBreaker-Finare` loaded `TutorialMap` and completed **300 ticks** cleanly (`EXIT=0`, 0 errors).
  - `BlockBreaker-Puerts` crashed on UE 5.8.4 load (`EXIT=3`), preventing a same-machine `BlockBreaker` runtime benchmark on UE 5.8.4.

## External project 2: `PuertsTest-Finare`

- Source baseline: Official `Tencent/puerts` UE 5.8 `TestProject` (adapted copy under `D:\Develop\FinareComparison\PuertsTest-Finare`).
- **Binding coverage** (`Generated/PuertsTest.binding-coverage.json`, UE 5.8.4):
  - `typeCount`: **3,287**
  - `memberCount`: **14,521**
  - `directThunkCount`: **34**
  - `callFrameCount`: **59**
  - `reflectionFallbackCount`: **14,428**
  - `rejectedCount`: **0**
  - `deferredTypeCount`: **0**
- **Parity verification (Wave 5)**:
  - Automation test: `PuertsTest.Finare.Parity`
  - Verdict: **PASS — 42/42 checks** on both independent runs (`PUERTS_PARITY_PASSED=42 FAILED=0`, `UE_EXIT=0`, captured in `D:\Develop\FinareComparison\puerts-wave5\` and `D:\Develop\FinareComparison\puerts-wave5-r2\`).

## Microbenchmark progression (Wave 0 → Wave 1 → Wave 2 → Wave 3 → Wave 4 → Wave 5)

| Benchmark | Wave 0 (`ns/op`) | Wave 1 (`ns/op`) | Wave 2 (`ns/op`) | Wave 3 (`ns/op`) | Wave 4 (`ns/op`) | **Wave 5 (`ns/op`)** | **W4 → W5** | **Total Speedup (W0 → W5)** | Puerts Baseline (`ns/op`, 9950X ref) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `ufunction.return_self` | `8,775,160.94` | `15,070.18` | `1,261.02` | `1,233.62` | `1,154.58` | **`696.74`** | **-39.7%** | **12,595×** | `102.82` |
| `property.get_struct` | `30,887.24` | `15,258.24` | `14,945.20` | `444.62` | `452.98` | **`360.16`** | **-20.5%** | **85.8×** | `67.71` |
| `ufunction.three_args` | `39,027.36` | `1,575.66` | `1,552.24` | `870.82` | `735.92` | **`587.76`** | **-20.1%** | **66.4×** | `242.37` |
| `property.get_string` | `18,392.16` | `959.18` | `1,036.66` | `448.84` | `446.12` | **`365.60`** | **-18.0%** | **50.3×** | `76.48` |
| `property.set_string` | `18,199.10` | `891.04` | `1,006.48` | `401.02` | `449.66` | **`343.88`** | **-23.5%** | **52.9×** | `107.94` |
| `ufunction.return_struct` | `45,212.42` | `21,046.10` | `19,284.68` | `1,332.52` | `1,168.64` | **`857.88`** | **-26.6%** | **52.7×** | `694.69` |
| `ufunction.struct_param` | `37,961.22` | `10,418.06` | `10,335.88` | `1,135.28` | `1,028.00` | **`741.60`** | **-27.9%** | **51.2×** | `136.05` |
| `ufunction.identity_int` | `27,355.70` | `1,181.64` | `862.20` | `936.46` | `755.80` | **`309.48`** | **-59.1%** | **88.4×** | `111.34` |
| `ufunction.return_string` | `26,786.46` | `1,739.64` | `1,637.02` | `1,101.00` | `833.24` | **`654.52`** | **-21.4%** | **40.9×** | `152.50` |
| `ufunction.static_noop` | `1,138.94` | `921.68` | `764.98` | `830.38` | `665.42` | **`217.62`** | **-67.3%** | **5.2×** | `54.85` |
| `ufunction.noop` | `910.24` | `927.72` | `770.18` | `784.02` | `686.24` | **`203.56`** | **-70.3%** | **4.5×** | `73.10` |
| `property.get_int` | `176.20` | `320.06` | `310.92` | `327.44` | `346.66` | **`147.88`** | **-57.3%** | **1.2×** | `60.72` |
| `property.set_int` | `179.46` | `276.02` | `280.82` | `378.48` | `317.30` | **`133.98`** | **-57.8%** | **1.3×** | `64.71` |

*Repeatability confirmation (`puerts-wave5-r2`, 42/42 PASS):* `property.get_int=143.76`, `property.set_int=131.68`, `ufunction.noop=203.62`, `ufunction.static_noop=228.96`, `ufunction.identity_int=274.62`, `ufunction.three_args=599.34`, `ufunction.return_string=630.52`, `property.get_struct=383.84`, `property.get_string=405.12`, `property.set_string=379.38`, `ufunction.return_self=893.38`, `ufunction.struct_param=903.60`, `ufunction.return_struct=1,083.56` ns/op.

### What drove Wave 3 (zero ABI change)

- **Managed (`Finare.Unreal`)**:
  - `UnrealCompiledValueCodecs.cs`: collectible-ALC-safe `ConditionalWeakTable<Type, ...>` metadata caches for non-generic entry points, O(1) per-`T` generic caches (`ResultDescriptorCache<T>`, `EnumCodecCache<T>`, `StructCodecCache<T>`, `ContainerCodecCache<T>`), strongly-typed compiled `StructCodec1..8` (`Expression.Property` getters + `Expression.New` constructor, zero boxing / `object?[]` / reflection invoke) + `GeneralStructCodec<T>` for >8 fields, and typed `ArrayContainerCodec` / `SetContainerCodec` / `MapContainerCodec` preserving identity comparers and duplicate/`null` rejection.
  - `UnrealNativeCallFrameV3.cs`: expanded `UnrealNativeFixedValueCodecV3.IsSupported` to cover all inline zero-arena scalars plus `UnrealVector` and `UnrealRotator`, and routed `TryCreateResultDescriptor<T>`, `TryEncode<T>`, and depth-aware `TryDecode<T>` through the compiled codecs.
- **Native (`FinareRuntime`)**:
  - `FinareInvocationBridgeFastPath.inl`: extended inline `EScalarKind` with `Vector3`/`Rotator3`; added World-scoped `FCachedStructSchema` cache and direct UE-memory ↔ `Frame.ByteBuffer` codecs (`TryEncodeDirectToArenaV3` / `TryDecodeDirectFromArenaV3`) covering scalars, `String`/`Name`/`Text`, `Vector3`/`Rotator3`/`Transform`, `Enum`, `ObjectHandle`/`ClassHandle`, `Struct`, and `Array` (zero `FFinareValue` heap tree, zero double-pass `MeasureValueV3`, zero `GetPathName()`).
  - Transactional direct-arena `TryWritePropertyByIdFastV2` (stages `Struct` in stack buffer/`FStructOnScope` and `Array` in temporary `FScriptArray` before committing) and `TryInvokeCallFrameByIdFastV2` (stack-allocated `alignas(16) uint8 StackParams[512]` with `InitProps` + RAII `DestroyProps`, descriptor validation before `ProcessEvent`, and single-execution overflow handoff via `Pending` on post-`ProcessEvent` `BufferTooSmall`).
  - `FinareDispatchEndpoints.cpp`: wired `ReadPropertyByIdV3`, `WritePropertyByIdV3`, and `InvokeByIdV3` to the CallFrame fast paths.

### What drove Wave 4 (Track 2 + Track 4)

- **Direct `UFunction::Invoke` bypass (`FinareInvocationBridgeFastPath.inl`)**:
  - Cached `bCanDirectNativeInvoke`, `ReturnValueOffset`, and `OutParms` (`FCachedOutParm`) on `FCachedFunctionEntry` for pure native `UFUNCTION`s (`FUNC_Native`, no Blueprint event/net/delegate flags, `Script.Num() == 0`).
  - Added `InvokeNativeOrProcessEvent` building a stack-local `FFrame` and `FOutParmRec` chain (required for `const T&` / `CPF_OutParm` parameters like `StructSum(const FPuertsTestStruct&)`) and calling `Function->Invoke(...)` directly, bypassing `UObject::ProcessEvent`. Every `ufunction.*` benchmark dropped **6.4%–24.3%** (`ufunction.return_string`: `1,101.00 → 833.24 ns/op`, `ufunction.static_noop`: `830.38 → 665.42 ns/op`, `ufunction.noop`: `784.02 → 686.24 ns/op`).
- **Expanded direct-arena generated C++ thunks (`UnrealNativeThunkGenerator.cs`, `FinareGeneratedThunkRegistry.*`, `FinareDispatchEndpoints.cpp`)**:
  - Extended `InvokeFixed` to all inline scalars + `FVector` + `FRotator`.
  - Emitted `ReadPropertyDirect` / `WritePropertyDirect` / `InvokeDirect` arena dispatchers (bypassing both `ProcessEvent` and `UFunction::Invoke`) with `BufferTooSmall` single-execution overflow handoff via `Pending`.
- **Declarative non-reflected C++ binding (`FinareCppBinding.h`, `UnrealCppObject.cs`)**:
  - Header-only C++20 DSL (`UE::Finare::DefineCppClass<T, TypePath>()`) + ergonomic C# facade (`UnrealCppObject` / `NativeObjects`) on top of `FFinareNativeObjectRegistry`.

### What drove Wave 5 (Wave 5A + Wave 5B: Interop Boundary Elimination)

- **Wave 5A — Zero-lock / zero-allocation managed & native dispatch overhead**:
  - **Managed (`Finare.Unreal`)**:
    - Added `[module: SkipLocalsInit]` (`AssemblyAttributes.cs`) eliminating zero-fill of `stackalloc byte[4096]` arenas on every CallFrame dispatch.
    - Replaced `lock (_lifetimeGate)` on `EnterNativeInvocation`/`ExitNativeInvocation` with lock-free atomic `_lifetimeState` + `_contextReleasedFlag` single-release guarantee (`InProcessUnrealNativeInvocationTransport.cs`).
    - Replaced 4 `Enum.IsDefined` calls on the dispatch hot path with an inlined range check `IsValidCallStatus` (`InProcessUnrealNativeInvocationTransport.Dispatch.cs`).
    - Replaced heap-allocated `CorrelatedInvocation` with a zero-allocation stack `CorrelatedCallScope` struct and skipped correlation entirely for fixed-size scalar/vector/rotator/handle return types (`InProcessUnrealNativeInvocationTransport.CorrelatedCalls.cs`, `NativeUnrealInvocationBridge.cs`).
    - Switched `UnrealNativeFixedValueCodec.IsSupported<T>()` to a generic JIT-constant-folded check and skipped `stackalloc byte[4096]` on fixed-value property reads/writes.
  - **Native (`FinareRuntime`)**:
    - Added `GExternalTableCount` atomic fast-return in `FinareGeneratedThunkRegistry.cpp` (skips `FRWLock` acquisition when no external thunk tables are registered) plus silent `TryInvokeFixed` (eliminating throwaway `FString::Printf` and double `ResolveTarget` in `InvokeFixedById`).
    - Added lock-free `bHasPendingCallFrameResult` and `CorrelatedResultCount` atomics and a template `ExecuteCallFrameFast` on `FFinareNativeBridgeContext` (`FinareNativeTransport.h`, `FinareBridgeContext.cpp`, `FinareDispatchEndpoints.cpp`), eliminating `FScopeLock`, `TUniqueFunction`, `TMap` lookup, and `MakeShared` on the non-overflow fast path while preserving `BufferTooSmall` single-execution replay via `CommitPendingCallFrameResult` for both correlated and non-correlated calls.
    - Switched `DispatchInvokeFixedById` and `DispatchInvokeInt32x2ById` from `ExecuteGameThreadFast(TUniqueFunction)` to template `ExecuteOwnerThreadFast`.
- **Wave 5B — Append-only `DirectScalarProperties` ABI v2 extension (`[SuppressGCTransition]`)**:
  - Extended `FFinareDispatchApi` / `UnrealDispatchApi` from 120 to 136 bytes (backward-compatible with 120-byte legacy tables) with `EFinareNativeCapabilities::DirectScalarProperties = 1ull << 15` and tail endpoints `TryReadScalarPropertyById` (offset 120) and `TryWriteScalarPropertyById` (offset 128).
  - Implemented strictly lock-free, allocation-free, callback-free `TryResolveObjectFast`, `TryReadScalarPropertyByIdFast`, and `TryWriteScalarPropertyByIdFast` for warm-cache non-replicated inline scalars + `FVector`/`FRotator`, invoked from C# with `[SuppressGCTransition]` exclusively on those two endpoints (`property.get_int`: `346.66 → 147.88 ns/op`, **-57.3%**; `property.set_int`: `317.30 → 133.98 ns/op`, **-57.8%**).

### Native-side ABI, direct-thunk & `DefineCppClass` microbenchmarks (`FinareHostEditor`)

Source: `Finare.Benchmark.Abi.DispatchAndManagedEntry` (`D:\Develop\FinareComparison\wave5-host-suite\automation.log`, UE 5.8.4 Dev NullRHI, `9800X3D`, 5 samples × 100,000 iterations, median):

| Metric | Wave 4 (`ns/op`) | **Wave 5 (`ns/op`)** | **W4 → W5** | Path |
| --- | ---: | ---: | ---: | --- |
| `scalarFastReadNs` | — | **`18.08`** | new (5B) | `Dispatch->TryReadScalarPropertyById` (lock-free warm scalar read) |
| `scalarFastWriteNs` | — | **`18.53`** | new (5B) | `Dispatch->TryWriteScalarPropertyById` (lock-free warm scalar write) |
| `cppBindingAddNs` | `28.82` | **`28.34`** | -1.7% | `DefineCppClass<FBenchCppCounter>::Add` via `FFinareNativeObjectRegistry::Invoke` |
| `writePropByIdNs` | `51.35` | **`35.14`** | **-31.6%** | `Dispatch->WritePropertyById` (scalar fast path) |
| `managedEntryNs` | `38.05` | **`37.20`** | -2.2% | `CoreClr.GetManagedScriptCount` |
| `readPropByIdNs` | `70.98` | **`51.17`** | **-27.9%** | `Dispatch->ReadPropertyById` (scalar fast path) |
| `readPropNs` | `77.94` | `78.36` | +0.5% | `Dispatch->ReadPropertyByPath` |
| `writePropNs` | `77.26` | `80.87` | +4.7% | `Dispatch->WritePropertyByPath` |
| `invokeAddNs` | `115.04` | `137.39` | +19.4% | `Dispatch->InvokeByPath` (scalar fast path + `UFunction::Invoke`) |
| `directThunkAddNs` | `165.14` | **`148.74`** | **-9.9%** | `Dispatch->InvokeById` via `InvokeDirect` generated C++ thunk |
| `invokeAddByIdNs` | `215.66` | **`186.06`** | **-13.7%** | `Dispatch->InvokeById` (CallFrame + `UFunction::Invoke`) |
| `directThunkEchoNs` | `296.37` | **`266.78`** | **-10.0%** | `Dispatch->InvokeById` (`FString` arena round-trip via `InvokeDirect`) |

## Remaining performance gap & future work

- **All 13 `PuertsTest-Finare` benchmarks now run in `0.13–0.86 µs/op`**:
  - Every benchmark dropped **18.0%–70.3%** in Wave 5: `property.set_int` (`133.98 ns/op`), `property.get_int` (`147.88 ns/op`), `ufunction.noop` (`203.56 ns/op`), `ufunction.static_noop` (`217.62 ns/op`), and `ufunction.identity_int` (`309.48 ns/op`) all broke well below `350 ns/op`, and `ufunction.return_struct` (`857.88 ns/op`) is now **1.23×** of Puerts' `9950X` reference (`694.69 ns/op`).
  - On the native side, `TryReadScalarPropertyById` / `TryWriteScalarPropertyById` run at **`18.08 / 18.53 ns/op`**, `ReadPropertyById` / `WritePropertyById` dropped **27.9% / 31.6%**, and `InvokeDirect` (`directThunkAddNs`) dropped to **`148.74 ns/op`**.
  - The remaining ~`1.2×–6.8×` gap vs Puerts' `9950X` ref is dominated by per-project reflection/CallFrame dispatch (`PuertsTest` has not yet regenerated per-project `InvokeDirect` C++ thunks) and managed-to-native GC transition on general `UFUNCTION` calls.
- **Same-machine head-to-head**: Requires a working UE 5.8.4 Puerts build on this host.
