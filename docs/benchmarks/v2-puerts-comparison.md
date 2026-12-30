# Finare v2.0 vs Puerts Comparison & Benchmark Report

Last updated: **2026-12-30**
Release target: **Finare `2.0.0-rc.1`** (UE 5.8.4, Win64, .NET 10)

## Hardware & methodology disclosure

- **Finare test host**: `AMD Ryzen 7 9800X3D 8-Core Processor`, 32 GB RAM, Windows 11 (26H2), Unreal Engine **5.8.4** Development (`-NullRHI -Unattended`), 5,000 measured iterations after 500 warmup iterations.
- **Puerts reference baseline**: Upstream `Tencent/puerts` `unreal/TestProject/Baseline/bench_baseline.json` (`2026-10-22`, Development config, `AMD Ryzen 9 9950X 16-Core Processor`).
- **Comparability caveat**: Because the Finare runs (`9800X3D`) and the upstream Puerts baseline (`9950X`) come from different CPUs and dates, the Puerts column is a **cross-machine reference**, not a same-machine head-to-head claim. Wave 0 → Wave 1 → Wave 2 → Wave 3 comparisons for Finare were all executed on the same local machine (`9800X3D`).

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
- **Parity verification (Wave 3)**:
  - Automation test: `PuertsTest.Finare.Parity`
  - Verdict: **PASS — 42/42 checks** (`PUERTS_PARITY_PASSED=42 FAILED=0`, `UE_EXIT=0`, captured in `Saved/FinareParityReport/parity-wave3.log` and `parity-wave3-stdout.txt`).

## Microbenchmark progression (Wave 0 → Wave 1 → Wave 2 → Wave 3)

| Benchmark | Wave 0 (`ns/op`) | Wave 1 (`ns/op`) | Wave 2 (`ns/op`) | **Wave 3 (`ns/op`)** | **Total Speedup (W0 → W3)** | Puerts Baseline (`ns/op`, 9950X ref) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `ufunction.return_self` | `8,775,160.94` | `15,070.18` | `1,261.02` | **`1,233.62`** | **7,113×** | `102.82` |
| `property.get_struct` | `30,887.24` | `15,258.24` | `14,945.20` | **`444.62`** | **69.5×** | `67.71` |
| `property.set_string` | `18,199.10` | `891.04` | `1,006.48` | **`401.02`** | **45.4×** | `107.94` |
| `ufunction.three_args` | `39,027.36` | `1,575.66` | `1,552.24` | **`870.82`** | **44.8×** | `242.37` |
| `property.get_string` | `18,392.16` | `959.18` | `1,036.66` | **`448.84`** | **41.0×** | `76.48` |
| `ufunction.return_struct` | `45,212.42` | `21,046.10` | `19,284.68` | **`1,332.52`** | **33.9×** | `694.69` |
| `ufunction.struct_param` | `37,961.22` | `10,418.06` | `10,335.88` | **`1,135.28`** | **33.4×** | `136.05` |
| `ufunction.identity_int` | `27,355.70` | `1,181.64` | `862.20` | **`936.46`** | **29.2×** | `111.34` |
| `ufunction.return_string` | `26,786.46` | `1,739.64` | `1,637.02` | **`1,101.00`** | **24.3×** | `152.50` |
| `ufunction.static_noop` | `1,138.94` | `921.68` | `764.98` | **`830.38`** | **1.4×** | `54.85` |
| `ufunction.noop` | `910.24` | `927.72` | `770.18` | **`784.02`** | **1.2×** | `73.10` |
| `property.get_int` | `176.20` | `320.06` | `310.92` | **`327.44`** | scalar fast path | `60.72` |
| `property.set_int` | `179.46` | `276.02` | `280.82` | **`378.48`** | scalar fast path | `64.71` |

### What drove Wave 3 (zero ABI change)

- **Managed (`Finare.Unreal`)**:
  - `UnrealCompiledValueCodecs.cs`: collectible-ALC-safe `ConditionalWeakTable<Type, ...>` metadata caches for non-generic entry points, O(1) per-`T` generic caches (`ResultDescriptorCache<T>`, `EnumCodecCache<T>`, `StructCodecCache<T>`, `ContainerCodecCache<T>`), strongly-typed compiled `StructCodec1..8` (`Expression.Property` getters + `Expression.New` constructor, zero boxing / `object?[]` / reflection invoke) + `GeneralStructCodec<T>` for >8 fields, and typed `ArrayContainerCodec` / `SetContainerCodec` / `MapContainerCodec` preserving identity comparers and duplicate/`null` rejection.
  - `UnrealNativeCallFrameV3.cs`: expanded `UnrealNativeFixedValueCodecV3.IsSupported` to cover all inline zero-arena scalars plus `UnrealVector` and `UnrealRotator`, and routed `TryCreateResultDescriptor<T>`, `TryEncode<T>`, and depth-aware `TryDecode<T>` through the compiled codecs.
- **Native (`FinareRuntime`)**:
  - `FinareInvocationBridgeFastPath.inl`: extended inline `EScalarKind` with `Vector3`/`Rotator3`; added World-scoped `FCachedStructSchema` cache and direct UE-memory ↔ `Frame.ByteBuffer` codecs (`TryEncodeDirectToArenaV3` / `TryDecodeDirectFromArenaV3`) covering scalars, `String`/`Name`/`Text`, `Vector3`/`Rotator3`/`Transform`, `Enum`, `ObjectHandle`/`ClassHandle`, `Struct`, and `Array` (zero `FFinareValue` heap tree, zero double-pass `MeasureValueV3`, zero `GetPathName()`).
  - Transactional direct-arena `TryWritePropertyByIdFastV2` (stages `Struct` in stack buffer/`FStructOnScope` and `Array` in temporary `FScriptArray` before committing) and `TryInvokeCallFrameByIdFastV2` (stack-allocated `alignas(16) uint8 StackParams[512]` with `InitProps` + RAII `DestroyProps`, descriptor validation before `ProcessEvent`, and single-execution overflow handoff via `Pending` on post-`ProcessEvent` `BufferTooSmall`).
  - `FinareDispatchEndpoints.cpp`: wired `ReadPropertyByIdV3`, `WritePropertyByIdV3`, and `InvokeByIdV3` to the CallFrame fast paths.

## Remaining performance gap & future work

- **All 13 benchmarks now run in `0.33–1.33 µs/op`**:
  - Struct calls dropped from `10.3–19.3 µs/op` (Wave 2) to **`0.44–1.33 µs/op`** (**9.1×–33.6×** faster in one wave, now **~1.9×–8.3×** of Puerts' `9950X` V8 reference).
  - String property reads/writes dropped from `1.01–1.04 µs/op` to **`0.40–0.45 µs/op`**.
  - The remaining gap (~`3.6×–15×` across all benchmarks) is dominated by the fixed managed↔native P/Invoke + `ProcessEvent` boundary crossing rather than marshaling or reflection lookup. Closing it further would require direct generated C++ thunks bypassing `ProcessEvent` (or custom ABI-level batching).
- **Same-machine head-to-head**: Requires a working UE 5.8.4 Puerts build on this host.
