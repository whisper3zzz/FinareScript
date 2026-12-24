# Capabilities and limits

This summary reflects Finare v2.0 as verified on **Unreal Engine 5.8.4 / Win64 / .NET 10** through the v2.0 refactoring and product feature completion steps (see [2026-12-10-v2-architecture-refactor.md](plans/2026-12-10-v2-architecture-refactor.md)). Use [ROADMAP.md](ROADMAP.md) for upcoming work and [TESTING.md](TESTING.md) for runnable verification commands.

## Platform and release identity

- **Engine / Platform / Runtime**: Unreal Engine **5.8.4**, **Win64**, **.NET 10** (`net10.0`).
- **Release manifest**: `release/finare.release.json` declares `verifiedEngineVersion: "5.8.4"` and retains version `1.0.0-rc.1` until a dedicated 2.0 RC cut.
- **Scopes remain separate**: Editor Automation, cooked Win64 Game execution, physical UI interaction, and cross-project comparative benchmarks are verified independently.

## Verified v2.0 capabilities

| Area | Implemented and verified | Remaining boundary |
| --- | --- | --- |
| Dual-plane architecture & ABI v2.0 | 9-project C# solution with zero Roslyn/Visual/Codegen leaks into runtime closure; 4-module UE plugin (`FinareRuntime`/`FinareEditor`/`FinareVisualEditor`/`FinareTests`); unified `FFinareHostApiV2` + `FFinareManagedEntryApiV2`; zero test fixtures in shipping modules | WindowsServer / non-Win64 targets remain unverified |
| Native `OnConstruct` | Per-type `ctor-v1` SHA-256 IL+call-graph fingerprint (unrelated edits do not invalidate CDOs), ALT+GT thread-pinned construction scope with `StaticLoadClass` GT fallback, cross-hierarchy CDO default override preservation | Dynamic live replacement of CDO constructors still requires stopping and rebuilding the class |
| UHT reflection surface | Full API library generation; reflection fallback for public Blueprint/reflected `UInterface` methods, reflected `Latent` (`FLatentActionInfo`) functions, accessible struct fields (`Readable`, non-`Private`/non-`Protected`); typed `LoadObjectAsync<T>` | Pure native/private `UInterface` calls remain excluded from reflection fallback; direct nested UHT containers and interface Set/Map keys remain unsupported |
| Script Classes & Blueprint materialization | `UObject`, `Actor`, `ActorComponent`, `FunctionLibrary` proxies; `partial` `[Expose]` reflected properties; `FinareSyncAssets` writes `compiledChunkPath` and hydrates persistent class identity; `FinareSyncClasses` auto-creates missing `UFinareBlueprint` shells (`BP_FirstScript`) | Arbitrary user asset layouts and general multiple-inheritance C++ classes are not promised |
| SDK distribution & adoption | Deterministic SDK archive (`package-finare-sdk.ps1`), `install-finare-sdk.ps1` with ABI v2.0 + `Finare.Runtime.dll` validation, `finare adopt` / `doctor` / `diagnostics-bundle` / no-op rerun / safe rollback (accepting product-regenerated `generated-source` markers while rejecting manual edits) | Broader engine patch versions and third-party plugin layouts need consumer evidence |
| Win64 Development packaging & runtime | Clean external Blueprint-only `.uproject` → onboarding Apply (12 phases) → incremental zero-change skip (11 skipped) → `ValidateOnly` → Win64 Development `BuildCookRun` (IoStore/Pak) → standalone packaged `.exe` CoreCLR + `.uschunk` + `BP_FirstScript_C` execution with poisoned external `DOTNET_ROOT`/`FINARE_DOTNET_ROOT` | Win64 Shipping target, physical rendering/audio checks, and packaged Lyra gameplay remain open |
| Visual C# authoring | Lossless round-trip profile ([VISUAL_CSHARP_PROFILE.md](VISUAL_CSHARP_PROFILE.md)), isolated in `Finare.Visual.Core` and `FinareVisualEditor` | Only `[Visual]` methods within the documented profile are graph-editable; full interactive Editor round-trip suite is queued for M14.2 |
| Deterministic codegen | 6 shipping artifacts verified byte-identical via `tools/run-deterministic-generation-gate.ps1` (`schema-fingerprint=0xADC8F8D40068A6C4`) | External game-specific plugins need their own reflection export runs |

## Retained API families (from v1.x foundation)

- Reflected values, `Array`/`Set`/`Map`, interface-bearing structs, `PropertyNative` live views, synchronous zero-copy numeric `Span`/`ReadOnlySpan` borrowing.
- Subsystems (`World`/`GameInstance`/`LocalPlayer`), Enhanced Input, reflected delegate callbacks, weak `std::function` endpoints for registered ordinary C++ objects.
- Replication (`RepNotify`, supported mixed RPC payloads) in Editor-connected Worlds; packaged `WindowsServer` remains unverified.
- Legacy ABI v3/v4/v5 specifications and retired demo notes are archived in [docs/archive/v1/](archive/v1/README.md).

## Open items & external comparisons

- **Lyra health/HUD pilot**: historical Editor sequences passed prior to v2.0; asset/async failure coverage and packaged Win64 gameplay remain open (tracked under M14.1 in [ROADMAP.md](ROADMAP.md)).
- **BlockBreaker / Puerts comparison suite**: `comparison/` scripts target an external checkout (`D:\Project\UEUnifiedScriptComparison`) not present in this environment. ABI v2.0 now ships an in-repo UE 5.8.4 microbenchmark (`Finare.Benchmark.AbiV2.DispatchAndManagedEntry`) documented in [ABI_V2.md](ABI_V2.md); full BlockBreaker/Puerts re-benchmarking requires migrating and running that external checkout.
