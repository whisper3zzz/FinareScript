"""Check actual project dependency closures, not architecture prose."""
from pathlib import Path
import xml.etree.ElementTree as ET


def validate_architecture(root: Path) -> list[str]:
    projects = {path.stem: path for path in (root / "src").glob("*/*.csproj")}
    edges: dict[str, set[str]] = {}
    build_edges: dict[str, set[str]] = {}
    packages: dict[str, set[str]] = {}
    issues = []
    for name, path in projects.items():
        tree = ET.parse(path)
        edges[name] = set()
        build_edges[name] = set()
        packages[name] = set()
        for element in tree.iter():
            tag = element.tag.rsplit("}", 1)[-1]
            value = element.get("Include", "")
            if tag == "ProjectReference":
                target = (path.parent / value.replace("\\", "/")).resolve()
                if not target.is_file() or target.stem not in projects:
                    issues.append(f"{name}: unresolved project reference {value}")
                build_edges[name].add(target.stem)
                reference_output = element.get("ReferenceOutputAssembly")
                if reference_output is None:
                    reference_output = next((child.text for child in element
                        if child.tag.rsplit("}", 1)[-1] == "ReferenceOutputAssembly"), None)
                if (reference_output or "true").strip().lower() != "false":
                    edges[name].add(target.stem)
            elif tag in ("PackageReference", "Reference"):
                packages[name].add(value.split(",", 1)[0])

    def closure(name: str, stack: tuple[str, ...] = (), graph=None) -> set[str]:
        graph = edges if graph is None else graph
        if name in stack:
            issues.append("dependency cycle: " + " -> ".join((*stack, name)))
            return set()
        result = {name}
        for dependency in graph.get(name, set()):
            result.update(closure(dependency, (*stack, name), graph))
        return result

    neutral = {
        "Finare.Core": set(),
        "Finare.Visual.Core": {"Finare.Core"},
    }
    for name, allowed in neutral.items():
        if extra := edges.get(name, set()) - allowed:
            issues.append(f"{name}: forbidden direct dependencies {sorted(extra)}")
    for name in projects:
        # Analyzer/build-only edges can form build cycles even though they do
        # not enter the runtime assembly dependency closure.
        closure(name, graph=build_edges)
        dependencies = closure(name)
        if name in {"Finare.Core", "Finare.Runtime", "Finare.Unreal"}:
            forbidden = dependencies & {
                "Finare.Visual.Core",
                "Finare.CSharp",
                "Finare.Compilation",
                "Finare.Cli",
                "Finare.Unreal.Codegen",
            }
            if forbidden:
                issues.append(f"{name}: visual/compiler/tooling leaked into runtime closure: {sorted(forbidden)}")
        if name in {"Finare.Runtime", "Finare.Unreal", *neutral}:
            compiler_packages = {package for dependency in dependencies for package in packages.get(dependency, set())
                                 if package.startswith("Microsoft.CodeAnalysis")}
            if compiler_packages:
                issues.append(f"{name}: transitive Roslyn dependency: {sorted(compiler_packages)}")
        if name == "Finare.CSharp" and dependencies & {"Finare.Runtime", "Finare.Unreal", "Finare.Unreal.Codegen"}:
            issues.append("Finare.CSharp: compiler depends on runtime or Unreal")
    return sorted(set(issues))
