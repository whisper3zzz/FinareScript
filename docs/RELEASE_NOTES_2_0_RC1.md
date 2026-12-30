# Finare 2.0 RC1 release notes

Version: `2.0.0-rc.1`
Channel: release candidate
Verified target: Unreal Engine 5.8.4, Win64, .NET 10 (`net10.0`)

## Highlights

- **Dual-plane architecture & ABI v2.0**: 9-project C# solution isolating Roslyn/Visual/Codegen out of the runtime closure, 4-module Unreal plugin (`FinareRuntime`, `FinareEditor`, `FinareVisualEditor`, `FinareTests`), unified `FFinareHostApiV2` + `FFinareManagedEntryApiV2`, and zero test fixtures in shipping modules.
- **Native `OnConstruct` stability**: Per-type `ctor-v1` SHA-256 IL+call-graph fingerprint so unrelated edits do not invalidate CDOs, ALT+GT thread-pinned construction scope with `StaticLoadClass` GT fallback, and cross-hierarchy CDO default override preservation.
- **Widened UHT reflection surface & DX ergonomics**: Reflection fallback for public Blueprint/reflected `UInterface` methods, reflected `Latent` (`FLatentActionInfo`) functions, accessible struct fields, typed `LoadObjectAsync<T>`, struct default parameter projection (`Vector`, `Rotator`, `Vector2D`, `LinearColor`), `SetRootComponent`, `.Current` static services, `UnrealScriptCallScope`, and `UnrealObjectScript.Ergonomics`.
- **Visual C# L3 bidirectional round-trip verification (M14.2)**: Automated `Finare.Integration.VisualRoundTrip` (3/3) in `FinareTests` covering `FinareVisualEditor`, `Finare.Visual.Core`, and live Blueprint reload, alongside the `CSharpAuthoringWorkspace.cs` stale `IdentityPins` fix.
- **Wave 1 & Wave 2 runtime hot-path optimizations (zero ABI change)**:
  - Reflection lookup caches for struct fields (`GStructFieldsCache`), reflected function layouts (`GFunctionLayoutCache`), and scalar/object-handle fast-path dispatch through `TryInvokeByIdFastV2` without `FStructOnScope` throwaway allocations.
  - Managed `ConditionalWeakTable` caches for `[UnrealType]` paths and compiled `Expression.New` view factories (collectible hot-reload safe), bounded per-bridge object type-path cache (preserving `UnrealGenerationInvocationBridge` ownership), and direct handle fast path in `UnrealObjectInvocationAdapter` and `UnrealObject.Wrap<T>`.
  - Up to **6,959×** speedup on `ufunction.return_self` (`8,775,160.94 ns` → `1,261.02 ns`), **31.7×** on `ufunction.identity_int` (`27,355.70 ns` → `862.20 ns`), and **25.1×** on `ufunction.three_args` (`39,027.36 ns` → `1,552.24 ns`). See repository document `docs/benchmarks/v2-puerts-comparison.md` for full Wave 0 → 1 → 2 numbers, `PuertsTest-Finare` parity results (42/42), and hardware disclosure.

## Compatibility and packaging

- **Declared target**: Win64 on Unreal Engine **5.8.4** with .NET 10 (`net10.0`).
- **SDK archive**: `Finare-SDK-2.0.0-rc.1-win-x64.zip` (source-distributed native plugin, CoreCLR-compatible managed runtime closure, CLI, schemas, templates, and documentation).
- **Win64 Development**: External Blueprint-only adoption, incremental rebuild skip, `BuildCookRun`, and standalone `.exe` CoreCLR + `.uschunk` + `BP_FirstScript_C` execution verified with poisoned external `DOTNET_ROOT`/`FINARE_DOTNET_ROOT`.
- **Win64 Shipping**: `FinareHost` Win64 Shipping `BuildCookRun` (`build`, `cook`, `stage`, `pak`, `archive`) succeeded with `ExitCode=0` (`FinareHost-Win64-Shipping.exe`, `158.82 MiB`, SHA-256 `BAF6E579DED025DA1D4685D55DA677E1B8D10A0C6D6A90BB371BE75F3C0FEA1F`). Managed payload, `Finare.Unreal.runtimeconfig.json`, Pak/IoStore (`1 pak`, `2 utoc`, `2 ucas`), and plugin-local CoreCLR (`hostfxr.dll`, `coreclr.dll`, `hostpolicy.dll`, `System.Private.CoreLib.dll`) are staged; headless 5 s `-NullRHI` launch with poisoned `DOTNET_ROOT`/`FINARE_DOTNET_ROOT` ran cleanly with 0 crashes.

## Upgrade notes

- Update plugin version expectations from `1.0.0-rc.1` (`1000001`) to `2.0.0-rc.1` (`2000001`).
- Run `upgrade-plan` before replacing an existing SDK installation.
- Regenerate derived bindings/surfaces and `.uschunk` outputs together from authoritative contracts; do not patch generated outputs in place.
- Stop a live runtime before switching lifecycle ownership.

See [Versioning and upgrades](VERSIONING_AND_UPGRADES.md) and [Finare documentation](DOCUMENTATION.md) for the complete guide set.

## Known limitations

- The declared packaged runtime target is Win64 on Unreal Engine 5.8.4.
- The dedicated-server sample does not yet prove client/server replication or a packaged `WindowsServer` target.
- Puerts migration manifests do not rewrite project spawn or asset routing.
- Visual authoring supports the documented restricted C# profile rather than arbitrary C# syntax.
- Reflected struct round-trips still cross the generic property/struct serialization path (`10.3–19.3 µs/op`); zero-copy/blit struct paths remain future ABI work.
- Full clean-revision `run-finare-release-readiness.ps1` acceptance bundle and Lyra M14.1 packaged gameplay slice remain tracked separately from this RC build.
