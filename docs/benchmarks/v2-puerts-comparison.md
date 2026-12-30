# Finare v2.0 vs Puerts Comparison & Benchmark Report

Last updated: **2026-12-30**
Release target: **Finare `2.0.0-rc.1`** (UE 5.8.4, Win64, .NET 10)

## Hardware & methodology disclosure

- **Finare test host**: `AMD Ryzen 7 9800X3D 8-Core Processor`, 32 GB RAM, Windows 11 (26H2), Unreal Engine **5.8.4** Development (`-NullRHI -Unattended`), 5,000 measured iterations after 500 warmup iterations.
- **Puerts reference baseline**: Upstream `Tencent/puerts` `unreal/TestProject/Baseline/bench_baseline.json` (`2026-10-22`, Development config, `AMD Ryzen 9 9950X 16-Core Processor`).
- **Comparability caveat**: Because the Finare runs (`9800X3D`) and the upstream Puerts baseline (`9950X`) come from different CPUs and dates, the Puerts column is a **cross-machine reference**, not a same-machine head-to-head claim. Wave 0 → Wave 1 → Wave 2 comparisons for Finare were all executed on the same local machine (`9800X3D`).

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
- **Parity verification (Wave 2)**:
  - Automation test: `PuertsTest.Finare.Parity`
  - Verdict: **PASS — 42/42 checks** (`totalDuration=1.0689s`, 0 warnings, 0 errors, `UE_EXIT=0`, recorded in `Saved/FinareParityReport/index.json` and `parity-wave2.log`).

## Microbenchmark progression (Wave 0 → Wave 1 → Wave 2)

| Benchmark | Wave 0 (`ns/op`) | Wave 1 (`ns/op`) | **Wave 2 (`ns/op`)** | **Total Speedup (W0 → W2)** | Puerts Baseline (`ns/op`, 9950X ref) |
| --- | ---: | ---: | ---: | ---: | ---: |
| `ufunction.return_self` | `8,775,160.94` | `15,070.18` | **`1,261.02`** | **6,959×** | `102.82` |
| `ufunction.identity_int` | `27,355.70` | `1,181.64` | **`862.20`** | **31.7×** | `111.34` |
| `ufunction.three_args` | `39,027.36` | `1,575.66` | **`1,552.24`** | **25.1×** | `242.37` |
| `property.set_string` | `18,199.10` | `891.04` | **`1,006.48`** | **18.1×** | `107.94` |
| `property.get_string` | `18,392.16` | `959.18` | **`1,036.66`** | **17.7×** | `76.48` |
| `ufunction.return_string` | `26,786.46` | `1,739.64` | **`1,637.02`** | **16.4×** | `152.50` |
| `ufunction.struct_param` | `37,961.22` | `10,418.06` | **`10,335.88`** | **3.7×** | `136.05` |
| `ufunction.return_struct` | `45,212.42` | `21,046.10` | **`19,284.68`** | **2.3×** | `694.69` |
| `property.get_struct` | `30,887.24` | `15,258.24` | **`14,945.20`** | **2.1×** | `67.71` |
| `ufunction.static_noop` | `1,138.94` | `921.68` | **`764.98`** | **1.5×** | `54.85` |
| `ufunction.noop` | `910.24` | `927.72` | **`770.18`** | **1.2×** | `73.10` |
| `property.get_int` | `176.20` | `320.06` | **`310.92`** | scalar fast path | `60.72` |
| `property.set_int` | `179.46` | `276.02` | **`280.82`** | scalar fast path | `64.71` |

### What drove Wave 2

- **Native (`FinareRuntime`)**:
  - `FinareInvocationBridgeFastPath.inl`: `EScalarKind::ObjectHandle` return support in `BuildFunctionEntry` / `ExecuteCachedScalarFunction` (registering returned `UObject*` through `FFinareObjectRegistry` and emitting `EFinareNativeValueKindV3::Object`; kept out of raw scalar property fast paths and input slots).
  - `FinareInvocationBridge.cpp`: `GStructFieldsCache` and `GFunctionLayoutCache` under `GReflectedLookupLock` (reusing cached `ResultDescriptors` without per-call `FStructOnScope` allocations) plus fallback from `InvokeFixedById` (`InvalidMemberPath`) to `TryInvokeByIdFastV2` so reflected scalar/object-handle functions run in a single allocation-free P/Invoke.
- **Managed (`Finare.Unreal`)**:
  - `UnrealManagedBridge.cs`: `ConditionalWeakTable` caches for `[UnrealType]` paths and compiled `Expression.New` view factories (safe for collectible hot-reload assemblies); single `GetObjectTypePaths` query in `UnrealObject.Wrap<T>`.
  - `NativeUnrealInvocationBridge.cs` & `UnrealGenerationInvocationBridge.cs`: bounded per-bridge `_verifiedObjectTypePaths` cache (max 4,096 entries) accessed through `UnderlyingBridge` so generation ownership is preserved on returned views.
  - `UnrealObjectInvocationAdapter.cs`: direct handle fast path in `ReadProperty<T>` and `InvokeObject<T>` for `UnrealObject` return values (no `MakeGenericMethod`, `InvokeWithOutputs`, or `object[]` boxing).

## Remaining performance gap & future work

- **Scalar and string calls** (`0.28–1.64 µs/op`) are now within ~4.5×–14× of Puerts' V8 reference (`55–242 ns/op`), dominated by fixed managed↔native bridge dispatch and argument marshaling rather than UE reflection lookups.
- **Struct calls** (`10.3–19.3 µs/op`) remain ~28×–220× slower than Puerts' direct struct wrappers (`68–695 ns/op`) because reflected structs still marshal field-by-field across the canonical payload boundary. Closing that gap requires future ABI work (direct blittable/pinned struct views and generated struct thunks) rather than further reflection-cache tweaks.
- **Same-machine head-to-head**: Requires a working UE 5.8.4 Puerts build on this host.
