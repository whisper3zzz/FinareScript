# Finare

Finare is a C# gameplay system for Unreal Engine built around a dual-plane v2.0
architecture: a lean, compiler-free **CoreCLR execution runtime** and an
isolated **Roslyn + Visual C# authoring, codegen, and Editor toolchain**.

Ordinary C# compiles directly via Roslyn and executes inside an embedded
CoreCLR host with full Unreal reflection bindings. Graph editing is optional
and decoupled: only methods marked `[Visual]` under the published
[Visual C# profile](docs/VISUAL_CSHARP_PROFILE.md) require lossless graph
projection.

## Current status (v2.0)

- **Validated platform**: **Unreal Engine 5.8.4 / Win64 / .NET 10**.
- **Architecture**: Completed Phases 0–6 of the
  [v2.0 architecture refactoring blueprint](docs/plans/2026-12-10-v2-architecture-refactor.md):
  - Dual-plane C# solution (9 projects, zero Roslyn/Visual/Codegen leaks into runtime closure).
  - 4-module UE plugin (`FinareRuntime`, `FinareEditor`, `FinareVisualEditor`, `FinareTests`) with zero test fixtures in shipping modules.
  - [Unified Interop ABI v2.0](docs/ABI_V2.md) (`FFinareHostApiV2` + `FFinareManagedEntryApiV2`).
  - Decomposed runtime/editor/visual/CLI modules (15 former God files split).
  - Stabilized native `OnConstruct` (`ctor-v1` IL+call-graph fingerprint, ALT/GT thread-pinned scope, cross-hierarchy CDO defaults).
  - Widened UHT reflection fallback (public Blueprint/reflected `UInterface`, Latent calls, accessible struct fields, typed `LoadObjectAsync<T>`).
  - Verified SDK packaging, clean external `.uproject` adoption (with auto-materialized `SA_FirstScript` `.uschunk` + `BP_FirstScript` Blueprint), Win64 Development `BuildCookRun`, and standalone packaged `.exe` execution using the plugin-local CoreCLR runtime.
- **SDK version**: `release/finare.release.json` retains `1.0.0-rc.1` pending a dedicated 2.0 release candidate cut. See [capabilities and limits](docs/CAPABILITIES.md) for exact boundaries and open items.

## Use Finare in an Unreal project

Start with a packaged SDK archive and follow the
[first-project guide](docs/UNREAL_FIRST_PROJECT.md) for adoption, project-local
onboarding, Blueprint materialization, first Play, and Win64 packaging.

Continue with [gameplay recipes](docs/UNREAL_GAMEPLAY_RECIPES.md) and
[Unreal SDK distribution](docs/UNREAL_SDK.md).

## Build and test from source

Use the .NET 10 SDK (system install or UE's bundled
`Engine\Binaries\ThirdParty\DotNet\10.0\win-x64`) and Python 3.10+:

```powershell
dotnet build Finare.slnx
dotnet test tests/Finare.Tests/Finare.Tests.csproj -c Debug
python -B tools/validate_project.py
python -B tools/run-tool-tests.py
```

See the [testing guide](docs/TESTING.md) for UE 5.8.4 NullRHI Automation,
deterministic codegen verification, SDK packaging, and packaged Win64 smoke
commands.

## Documentation

| Need | Start here |
| --- | --- |
| Install and write gameplay | [Product documentation](docs/DOCUMENTATION.md) |
| Architecture & module boundaries | [Architecture](docs/ARCHITECTURE.md), [Contributing](CONTRIBUTING.md) |
| Native-managed interop contract | [Unified ABI v2.0](docs/ABI_V2.md) |
| Supported scope & limits | [Capabilities and limits](docs/CAPABILITIES.md) |
| Next milestones | [Roadmap](docs/ROADMAP.md) |
| Verification commands | [Testing guide](docs/TESTING.md), [CI lanes](docs/CI.md), [Harness](docs/HARNESS.md) |
| v1.x historical specifications | [v1 archive](docs/archive/v1/README.md), [History index](docs/history/README.md) |

## Repository layout

| Path | Purpose |
| --- | --- |
| `src/Finare.Core`, `Finare.Runtime`, `Finare.Unreal`, `Finare.Unreal.Generators` | **Execution plane** (shipping runtime closure + incremental source generator) |
| `src/Finare.Visual.Core`, `Finare.CSharp`, `Finare.Compilation`, `Finare.Unreal.Codegen`, `Finare.Cli` | **Compilation, Visual C#, Codegen & CLI plane** (non-shipping) |
| `HostProject/Plugins/Finare` | 4-module UE plugin: `FinareRuntime`, `FinareEditor`, `FinareVisualEditor`, `FinareTests` |
| `tests/Finare.Tests`, `tools/tests` | Managed xUnit suites and Python tooling tests |
| `samples`, `templates`, `comparison`, `benchmarks` | Examples, consumer scaffolds, comparison scripts, and budget definitions |
| `docs`, `schemas`, `release` | v2.0 documentation, versioned contracts, release manifest, and `docs/archive/v1/` |

Generated outputs must be updated through their generators. Repository work
follows [AGENTS.md](AGENTS.md) and [CONTRIBUTING.md](CONTRIBUTING.md).
