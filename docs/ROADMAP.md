# Finare product roadmap

Last reviewed: **2026-12-24**

This document owns the active product outcome, remaining work, and completion
conditions. [CAPABILITIES.md](CAPABILITIES.md) owns implemented scope and limits.
[ROADMAP_HISTORY.md](ROADMAP_HISTORY.md) and [docs/archive/v1/](archive/v1/README.md)
retain historical milestones and archived v1.x specifications.

## Product goal

Make the normal C# Unreal developer journey fast, clean, and reliable:
**install -> create a Script Class -> write gameplay -> Play -> edit/reload -> package**.
C# and Graph edit the same semantic program within the
[Visual C# profile](VISUAL_CSHARP_PROFILE.md). Supported Unreal APIs work
through the public generated surface without project-specific native facades.

## Current execution cursor

- Active milestone: **M14 — Finare v2.0 Real-Project Expansion & Release Hardening**.
- Current tranche: **M14.1** — Re-validate and close the Lyra asset/async failure
  and packaged Win64 gameplay slice on Finare v2.0.
- [x] Complete Finare v2.0 architecture refactoring (Phases 0–4): CI/CD overhaul,
  dual-plane C# isolation, 4-module UE plugin & fixture cleanup, Unified Interop
  ABI v2.0, and 15-file decomposition.
- [x] Complete Finare v2.0 functional closure (Phases 5–6): stabilized native
  `OnConstruct`, widened UHT reflection fallback + typed `LoadObjectAsync<T>`,
  end-to-end SDK packaging -> external `.uproject` adoption -> Win64 Development
  Cook/Package -> standalone `.exe` CoreCLR/`.uschunk` + `BP_FirstScript_C`
  verification, dead script cleanup, v1 doc archival, and ABI v2.0 docs +
  microbenchmark.
- Architecture record:
  [2026-12-10-v2-architecture-refactor.md](plans/2026-12-10-v2-architecture-refactor.md).

The explicit user task takes precedence over this cursor.

## Delivery order

| Tranche | User-visible outcome | Completion boundary |
| --- | --- | --- |
| **M14.1** (Current) | Run the Lyra health/HUD pilot on v2.0 and close same-project asset/async failure and packaged Win64 gameplay checks | Verified Editor + packaged Win64 sequence on an independent Lyra copy |
| **M14.2** | Rebuild clean L3 Visual C# bidirectional round-trip tests inside `FinareTests` | Automated create/edit/graph-patch/source-save/reload checks in `FinareVisualEditor` |
| **M14.3** | Cut Finare 2.0 release candidate (`2.0.0-rc.1`), Win64 Shipping verification, and external BlockBreaker/Puerts benchmark report | Updated `release/finare.release.json`, `Finare-SDK-2.0.0-rc.1-win-x64.zip`, Win64 Shipping smoke, and [benchmarks/v2-puerts-comparison.md](benchmarks/v2-puerts-comparison.md) |

## Remaining work

### M14 — Finare v2.0 Real-Project Expansion & Release Hardening

- [ ] **M14.1** Re-validate the Lyra health/HUD workflow on v2.0, including
  same-project soft reference / `LoadObjectAsync<T>` failure cleanup and Win64
  Development packaged execution (see [pilot plan](plans/2026-09-11-lyra-pilot.md)).
- [x] **M14.2** Design and implement clean, fixture-isolated Visual C#
  round-trip integration tests in `FinareTests` covering `FinareVisualEditor`,
  `Finare.Visual.Core`, and live Blueprint reload.
- [x] **M14.3** Execute Win64 Shipping target build/cook/smoke
  (`FinareHost-Win64-Shipping.exe`, `158.82 MiB`, poisoned external .NET roots,
  0 crashes), bump `release/finare.release.json` to `2.0.0-rc.1`, package
  `Finare-SDK-2.0.0-rc.1-win-x64.zip`, and publish the BlockBreaker /
  `PuertsTest-Finare` comparison and Wave 0 → 1 → 2 benchmark report in
  [benchmarks/v2-puerts-comparison.md](benchmarks/v2-puerts-comparison.md).
