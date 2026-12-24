#!/usr/bin/env python3
"""Validate repository structure, dependency boundaries, CI policy, and documentation."""

from __future__ import annotations

import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

from ci_policy import LANES as PLANNED_CI_LANES
from harness import load_manifest
from repository_checks.architecture import validate_architecture
from repository_checks.markdown import format_report, validate_markdown

ROOT = Path(__file__).resolve().parents[1]

PROJECTS = [
    ROOT / "src" / "Finare.Core" / "Finare.Core.csproj",
    ROOT / "src" / "Finare.Visual.Core" / "Finare.Visual.Core.csproj",
    ROOT / "src" / "Finare.CSharp" / "Finare.CSharp.csproj",
    ROOT / "src" / "Finare.Runtime" / "Finare.Runtime.csproj",
    ROOT / "src" / "Finare.Compilation" / "Finare.Compilation.csproj",
    ROOT / "src" / "Finare.Unreal" / "Finare.Unreal.csproj",
    ROOT / "src" / "Finare.Unreal.Codegen" / "Finare.Unreal.Codegen.csproj",
    ROOT / "src" / "Finare.Unreal.Generators" / "Finare.Unreal.Generators.csproj",
    ROOT / "src" / "Finare.Cli" / "Finare.Cli.csproj",
    ROOT / "samples" / "ProjectLoading" / "ProjectLoadingDemo.csproj",
    ROOT / "tests" / "Finare.Tests" / "Finare.Tests.csproj",
]

REQUIRED_DOCUMENTS = (
    ROOT / "README.md",
    ROOT / "CONTRIBUTING.md",
    ROOT / "docs" / "ARCHITECTURE.md",
    ROOT / "docs" / "ABI_V2.md",
    ROOT / "docs" / "CAPABILITIES.md",
    ROOT / "docs" / "ROADMAP.md",
    ROOT / "docs" / "TESTING.md",
    ROOT / "docs" / "CI.md",
    ROOT / "docs" / "HARNESS.md",
    ROOT / "docs" / "VISUAL_CSHARP_PROFILE.md",
    ROOT / "docs" / "UNREAL_SDK.md",
    ROOT / "docs" / "plans" / "2026-12-10-v2-architecture-refactor.md",
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    checks: list[str] = []

    # 1. Toolchain SDK pin
    global_json = ROOT / "global.json"
    sdk_config = json.loads(global_json.read_text(encoding="utf-8"))
    require(sdk_config["sdk"]["version"].startswith("10."), "The project must target .NET 10")
    checks.append("global.json selects .NET 10")

    # 2. Solution & project XML integrity
    solution_tree = ET.parse(ROOT / "Finare.slnx")
    solution_projects = {
        (ROOT / element.attrib["Path"]).resolve()
        for element in solution_tree.findall(".//Project")
    }
    require(
        solution_projects == {project.resolve() for project in PROJECTS},
        "Solution project set differs from the expected architecture",
    )
    for project in PROJECTS:
        require(project.is_file(), f"Missing project: {project}")
        ET.parse(project)
    checks.append("solution contains expected projects and all csproj XMLs are valid")

    # 3. Managed dependency closure & cycle check
    architecture_issues = validate_architecture(ROOT)
    require(not architecture_issues, "\n".join(architecture_issues))
    checks.append("runtime dependency closure excludes compiler tooling and Roslyn")

    # 4. Markdown files and local links
    document_report = validate_markdown(ROOT, REQUIRED_DOCUMENTS)
    require(document_report.passed, format_report(document_report, ROOT))
    checks.append(
        "Markdown files and local links are structurally valid "
        f"({len(document_report.files)} files, {document_report.checked_links} links)"
    )

    # 5. Live roadmap cursor contract
    current_roadmap = (ROOT / "docs" / "ROADMAP.md").read_text(encoding="utf-8")
    current_tranches = re.findall(
        r"^- Current tranche:\s*\*\*([^*\s]+)", current_roadmap, re.MULTILINE
    )
    require(
        current_roadmap.count("- Active milestone:") == 1
        and len(current_tranches) == 1
        and re.search(
            rf"^- \[ \]\s+\*\*{re.escape(current_tranches[0])}\*\*(?:\s|:)",
            current_roadmap,
            re.MULTILINE,
        )
        is not None
        and "ROADMAP_HISTORY.md" in current_roadmap,
        "The live roadmap must name one active milestone and one explicitly unfinished tranche",
    )
    checks.append("live roadmap separates active work from historical delivery evidence")

    # 6. CI workflows & policy invariants
    ci_workflow_path = ROOT / ".github" / "workflows" / "ci.yml"
    ue_ci_workflow_path = ROOT / ".github" / "workflows" / "ue-self-hosted.yml"
    ci_lane_path = ROOT / "tools" / "run-ci-lane.ps1"
    deterministic_gate_path = ROOT / "tools" / "run-deterministic-generation-gate.ps1"
    for required_file in (ci_workflow_path, ue_ci_workflow_path, ci_lane_path, deterministic_gate_path):
        require(required_file.is_file(), f"Missing CI file: {required_file}")

    ci_workflow = ci_workflow_path.read_text(encoding="utf-8")
    ue_ci_workflow = ue_ci_workflow_path.read_text(encoding="utf-8")
    ci_lane = ci_lane_path.read_text(encoding="utf-8")
    require(
        all(f"'{lane}'" in ci_lane for lane in PLANNED_CI_LANES)
        and "--mode hosted" in ci_workflow
        and "-Lane managed-tests" in ci_workflow
        and "-Lane deterministic-generation" in ci_workflow
        and "-RequireCleanTree" in ci_workflow
        and "cancel-in-progress: true" in ci_workflow
        and "name: CI acceptance" in ci_workflow
        and "tools/ci_policy.py verify" in ci_workflow
        and "tools/harness.py run" in ci_workflow
        and "--profile quick" in ci_workflow
        and "run-finare-release-readiness.ps1" in ci_workflow
        and "-PlanOnly" in ci_workflow
        and "schedule:" not in ci_workflow
        and "self-hosted" not in ci_workflow
        and "**/*.zip" not in ci_workflow
        and "workflow_dispatch:" in ue_ci_workflow
        and "cancel-in-progress: true" in ue_ci_workflow
        and "fail-fast: true" in ue_ci_workflow
        and "runs-on: [self-hosted, Windows, X64, ue-5.8.1]" in ue_ci_workflow
        and "--mode native" in ue_ci_workflow
        and "tools/ci_policy.py verify" in ue_ci_workflow
        and "schedule:" not in ue_ci_workflow
        and "**/*.zip" not in ue_ci_workflow,
        "CI workflows violate hosted/self-hosted split or anti-hang invariants",
    )
    checks.append("CI workflows enforce hosted/native split and anti-hang invariants")

    # 7. Engineering Harness manifest & test suite
    harness_manifest = load_manifest(ROOT)
    require(
        (ROOT / "tools" / "tests" / "test_harness.py").is_file()
        and "quick" in harness_manifest["profiles"],
        "Engineering Harness manifest or tests are missing",
    )
    checks.append("engineering Harness manifest and tests are valid")

    # 8. Schemas and release manifests parse as valid JSON
    json_files = sorted(
        list((ROOT / "schemas").glob("*.json")) + list((ROOT / "release").glob("*.json"))
    )
    require(bool(json_files), "No schema or release JSON files found")
    for json_path in json_files:
        json.loads(json_path.read_text(encoding="utf-8-sig"))
    checks.append(f"all {len(json_files)} schema and release manifests are valid JSON")

    # 9. v2.0 cleanliness invariants
    require(
        not (ROOT / "prototype").exists(),
        "Legacy prototype/ directory must not exist in v2.0",
    )
    puerts_cs = list((ROOT / "src").rglob("UnrealPuerts*.cs")) + list(
        (ROOT / "tests").rglob("UnrealPuerts*.cs")
    )
    require(
        not puerts_cs,
        "Removed Puerts migration files still exist: "
        + ", ".join(str(p.relative_to(ROOT)) for p in puerts_cs),
    )
    checks.append("v2.0 cleanliness invariants hold (no prototype/ or UnrealPuerts* files)")

    # 10. UE 4-module boundary invariants (Phase 2A)
    plugin_root = ROOT / "HostProject" / "Plugins" / "Finare"
    uplugin = json.loads((plugin_root / "Finare.uplugin").read_text(encoding="utf-8-sig"))
    declared_modules = {m["Name"]: m["Type"] for m in uplugin.get("Modules", [])}
    expected_modules = {
        "FinareRuntime": "Runtime",
        "FinareEditor": "Editor",
        "FinareVisualEditor": "Editor",
        "FinareTests": "Editor",
    }
    require(
        declared_modules == expected_modules,
        f"Finare.uplugin Modules must match {expected_modules}, found {declared_modules}",
    )
    require(
        not (plugin_root / "Source" / "FinareRuntime" / "Private" / "Tests").exists()
        and not (plugin_root / "Source" / "FinareEditor" / "Private" / "Tests").exists(),
        "Automation tests must live in FinareTests, not FinareRuntime or FinareEditor",
    )
    editor_build_cs = (plugin_root / "Source" / "FinareEditor" / "FinareEditor.Build.cs").read_text(
        encoding="utf-8"
    )
    require(
        '"FinareVisualEditor"' not in editor_build_cs
        and '"GraphEditor"' not in editor_build_cs,
        "FinareEditor.Build.cs must not depend on FinareVisualEditor or GraphEditor",
    )
    checks.append("UE plugin enforces 4-module isolation (FinareRuntime/FinareEditor/FinareVisualEditor/FinareTests)")

    # 11. Phase 2B fixture isolation invariants
    runtime_root = plugin_root / "Source" / "FinareRuntime"
    runtime_fixture_files = [
        p
        for p in runtime_root.rglob("*")
        if p.is_file()
        and any(
            token in p.name
            for token in ("Fixture", "Counter", "ApiDiscovery", "InteropParity")
        )
    ]
    require(
        not runtime_fixture_files,
        "FinareRuntime must contain zero test fixture files: "
        + ", ".join(str(p.relative_to(ROOT)) for p in runtime_fixture_files),
    )
    require(
        not (ROOT / "tests" / "Finare.Tests" / "Fixtures").exists()
        and not (ROOT / "samples" / "Unreal" / "Finare.Unreal.Demo").exists(),
        "Legacy test fixtures and Finare.Unreal.Demo must not exist",
    )
    checks.append("FinareRuntime and repository are free of legacy test fixtures (Phase 2B)")

    # 12. Phase 3 Unified ABI v2.0 invariants
    runtime_public = plugin_root / "Source" / "FinareRuntime" / "Public"
    native_transport_h = (runtime_public / "FinareNativeTransport.h").read_text(encoding="utf-8")
    require(
        (runtime_public / "FinareHostApiV2.h").is_file()
        and not (runtime_public / "FinareManagedFunctionAbi.h").exists()
        and "FFinareNativeTransportV1" not in native_transport_h
        and "FFinareNativeTransportV2" not in native_transport_h
        and "FFinareNativeValueV1" not in native_transport_h,
        "Phase 3 ABI v2.0 invariants failed: legacy V1/V2 transport structs or FinareManagedFunctionAbi.h remain",
    )
    checks.append("Unified Interop ABI v2.0 invariants hold (Phase 3)")

    for check in checks:
        print(f"[ok] {check}")
    print(f"Validated {len(checks)} repository invariants.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (AssertionError, KeyError, OSError, ValueError, ET.ParseError, json.JSONDecodeError) as error:
        print(f"[fail] {error}", file=sys.stderr)
        sys.exit(1)
