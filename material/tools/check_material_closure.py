"""Check stack, material map and assembly parts[].material references without writing inputs.

Checks file boundaries and declared hashes, without parsing geometry or evaluating material
properties. Assembly bonds and parts_from_step are outside the parts[] check.
"""

import argparse
from collections import Counter
from dataclasses import dataclass, field
import hashlib
import json
import math
from pathlib import Path
import re
import sys


CATEGORIES = ("layer", "region", "second_phase", "map_target", "assembly_part")
PHASES = ("planar", "vertical", "opening")
PLATING = "via_plating_thickness_m"
SOURCE = "via_plating_thickness_source"
OPENING = "soldermask_opening"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def nonempty(value, pointer):
    require(isinstance(value, str) and value, f"{pointer}: expected nonempty string")
    return value


def objects(value, pointer, *, allow_empty=False):
    require(isinstance(value, list), f"{pointer}: expected array")
    require(allow_empty or value, f"{pointer}: empty array")
    for index, item in enumerate(value):
        require(isinstance(item, dict), f"{pointer}/{index}: expected object")
    return value


def invalid_constant(_):
    raise ValueError("invalid JSON number")


def document(path, *, mapping=False):
    with path.open(encoding="utf-8") as stream:
        # The importer reads map numbers as doubles and distinguishes repeated reserved keys.
        value = json.load(stream, parse_constant=invalid_constant,
                          parse_int=float if mapping else int,
                          object_pairs_hook=tuple if mapping else None)
    require(isinstance(value, tuple if mapping else dict), "expected JSON object")
    return value


def read_library(path):
    cards = objects(document(path).get("materials"), "/materials")
    return Counter(nonempty(card.get("id"), f"/materials/{i}/id")
                   for i, card in enumerate(cards))


def pointer_for(key):
    return "/" + key.replace("~", "~0").replace("/", "~1")


def reference(path, pointer, value, category):
    return {"source": str(path), "field_path": pointer,
            "raw_id": nonempty(value, pointer), "category": category}


def validate_plating(key, value):
    pointer = pointer_for(key)
    require(isinstance(value, float) and 0 < value < math.inf,
            f"{pointer}: expected positive finite thickness")
    if key != PLATING:
        pair, separator, diameter = key[len(PLATING) + 1:].partition("#")
        require(re.fullmatch(r"[^|]+\|[^|]+", pair), f"{pointer}: invalid plating layer pair")
        if separator:
            number = r"(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[Ee][+-]?[0-9]+)?"
            require(re.fullmatch(number, diameter) and 0 < float(diameter) < math.inf,
                    f"{pointer}: invalid plating diameter")


def read_map(path):
    targets = {}
    has_plating = has_source = False
    for key, value in document(path, mapping=True):
        require(key, "empty material name")
        if key == PLATING or key.startswith(PLATING + "@"):
            validate_plating(key, value)
            has_plating = True
        elif key == SOURCE:
            nonempty(value, pointer_for(key))
            has_source = True
        else:
            require(key != "via_plating_standard" and not key.startswith("via_plating_standard@"),
                    "unsupported via plating standard")
            reserved = key in ("copper_base", OPENING) or key.startswith("copper_base@")
            require(reserved or key not in targets, f"{pointer_for(key)}: duplicate material name")
            targets[key] = reference(path, pointer_for(key), value, "map_target")
    require(not has_plating or has_source, f"/{SOURCE}: missing plating source")
    return targets


@dataclass
class Stack:
    path: Path
    layer_count: int
    references: list = field(default_factory=list)
    phases: Counter = field(default_factory=Counter)
    openings: list = field(default_factory=list)
    external: list = field(default_factory=list)
    polygons: list = field(default_factory=list)


def collect_phase(stack, copper, pointer):
    require(isinstance(copper, dict), f"{pointer}: expected object")
    role = copper.get("role", "metal")
    orientation = copper.get("orientation", "planar")
    require(role in ("metal", "opening"), f"{pointer}/role: invalid role")
    require(orientation in ("planar", "vertical"), f"{pointer}/orientation: invalid orientation")
    require(role != "opening" or orientation != "vertical", f"{pointer}: vertical opening")
    require(("polygons" in copper) != ("fraction" in copper),
            f"{pointer}: expected exactly one of polygons and fraction")
    if "polygons" in copper:
        poly = copper["polygons"]
        require(isinstance(poly, dict), f"{pointer}/polygons: expected object")
        nonempty(poly.get("layer"), pointer + "/polygons/layer")
        field_path = pointer + "/polygons/file"
        stack.polygons.append((field_path, nonempty(poly.get("file"), field_path)))
    else:
        fraction = copper["fraction"]
        require(type(fraction) in (int, float) and 0 <= fraction <= 1,
                f"{pointer}/fraction: expected number in [0, 1]")

    ref = reference(stack.path, pointer + "/metal", copper.get("metal"), "second_phase")
    stack.references.append(ref)
    if role == "opening":
        stack.openings.append(ref)
        stack.phases["opening"] += 1
    else:
        stack.phases[orientation] += 1


def read_stack(path):
    data = document(path)
    layers = objects(data.get("layers"), "/layers")
    stack = Stack(path, len(layers))
    for i, layer in enumerate(layers):
        prefix = f"/layers/{i}"
        require("material" in layer or "regions" in layer, f"{prefix}: missing material or regions")
        if "material" in layer:
            ref = reference(path, prefix + "/material", layer["material"], "layer")
            stack.references.append(ref)
        if "regions" in layer:
            regions = objects(layer["regions"], prefix + "/regions")
            for j, region in enumerate(regions):
                pointer = f"{prefix}/regions/{j}/material"
                stack.references.append(reference(path, pointer, region.get("material"), "region"))
        if "copper" in layer:
            collect_phase(stack, layer["copper"], prefix + "/copper")

    external = objects(data.get("external_refs", []), "/external_refs", allow_empty=True)
    for i, item in enumerate(external):
        prefix = f"/external_refs/{i}"
        raw = nonempty(item.get("path"), prefix + "/path")
        digest = nonempty(item.get("sha256"), prefix + "/sha256")
        stack.external.append((prefix + "/path", raw, digest))
    return stack


def read_assembly(path):
    data = document(path)
    board = data.get("board")
    require(isinstance(board, dict), "/board: expected object")
    paths = {"/board/path": nonempty(board.get("path"), "/board/path"),
             "/board/material_map": nonempty(board.get("material_map"), "/board/material_map")}
    if "materials" in data:
        paths["/materials"] = nonempty(data["materials"], "/materials")
    refs = []
    for i, part in enumerate(objects(data.get("parts"), "/parts", allow_empty=True)):
        pointer = f"/parts/{i}/step"
        paths[pointer] = nonempty(part.get("step"), pointer)
        refs.append(reference(path, f"/parts/{i}/material", part.get("material"), "assembly_part"))
    return paths, refs


def diagnostic(source, pointer, reason):
    return {"source": str(source), "field_path": pointer, "reason": reason}


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


class PathChecks:
    def __init__(self):
        self.invalid = []
        self.hashes = {}

    def reject(self, source, pointer, raw, reason):
        self.invalid.append({**diagnostic(source, pointer, reason), "raw_path": raw})

    def resolve(self, source, pointer, raw, *, input_root=None):
        relative = Path(raw)
        if (not raw.strip() or relative.is_absolute() or ".." in relative.parts
                or "\\" in raw or "://" in raw or re.match(r"^[A-Za-z][A-Za-z0-9+.-]*:", raw)):
            self.reject(source, pointer, raw, "invalid_relative_path")
            return None
        try:
            target = (source.parent / relative).resolve(strict=True)
            if not target.is_relative_to(input_root or source.parent):
                reason = "outside_input_root" if input_root else "outside_stack_root"
            elif not target.is_file():
                reason = "not_regular_file"
            else:
                return target
        except FileNotFoundError:
            reason = "missing_or_broken_link"
        except (OSError, RuntimeError, ValueError):
            reason = "unresolvable_path"
        self.reject(source, pointer, raw, reason)
        return None

    def check_stack(self, stack):
        # Registration is by the literal stack key, digest caching by the actual file.
        registered = set()
        for pointer, raw, declared in stack.external:
            registered.add(raw)
            path = self.resolve(stack.path, pointer, raw)
            if path is None:
                continue
            if path not in self.hashes:
                try:
                    self.hashes[path] = sha256(path)
                except OSError:
                    self.hashes[path] = None
            if self.hashes[path] is None:
                self.reject(stack.path, pointer, raw, "unreadable")
            elif self.hashes[path] != declared.lower():
                self.reject(stack.path, pointer, raw, "sha256_mismatch")
        for pointer, raw in stack.polygons:
            path = self.resolve(stack.path, pointer, raw)
            if path is None:
                continue
            if raw not in registered:
                self.reject(stack.path, pointer, raw, "unregistered_polygon")
            elif self.hashes.get(path) is None:
                self.reject(stack.path, pointer, raw, "unreadable")

    def check_assembly(self, source, paths, root, library, maps, issues):
        assembly_map = {}
        for pointer, raw in paths.items():
            target = self.resolve(source, pointer, raw, input_root=root)
            if target is None:
                continue
            try:
                if pointer == "/board/material_map":
                    if target not in maps:
                        if maps:
                            issues.append(diagnostic(source, pointer, "different_material_map"))
                        maps[target] = read_map(target)
                    assembly_map = maps[target]
                elif pointer == "/materials":
                    if library != target:
                        issues.append(diagnostic(source, pointer, "different_material_library"))
                        read_library(target)  # Validate, but keep the explicit library for lookup.
                else:
                    with target.open("rb") as stream:
                        stream.read(1)
            except OSError:
                self.reject(source, pointer, raw, "unreadable")
            except (ValueError, RecursionError):
                self.reject(source, pointer, raw, "invalid_referenced_json")
        return assembly_map


def ids(refs):
    return {ref["raw_id"] for ref in refs}


def summary(refs, phases, library, duplicates):
    referenced = ids(refs)
    counts = Counter(ref["category"] for ref in refs)
    return {
        "referenced_ids": sorted(referenced),
        "missing_ids": sorted(referenced - library),
        "duplicate_ids": duplicates,
        "category_counts": {key: counts[key] for key in CATEGORIES},
        "second_phase_counts": {key: phases[key] for key in PHASES},
        "references": refs,
    }


def direct(path, reader):
    try:
        require(path.is_file(), "expected regular file")
        return reader(path)
    except (OSError, ValueError, RecursionError) as exc:
        raise ValueError(f"{path}: {exc}") from exc


def check(args):
    # Direct errors take precedence, even for files also named by the assembly.
    library_path = Path(args.materials).resolve(strict=True)
    counts = direct(library_path, read_library)
    duplicates = sorted(key for key, count in counts.items() if count > 1)
    library = set(counts)
    stacks = [direct(Path(name).resolve(strict=True), read_stack) for name in args.stack]
    maps = {}
    if args.material_map is not None:
        path = Path(args.material_map).resolve(strict=True)
        maps[path] = direct(path, read_map)

    checks = PathChecks()
    issues = []
    parts = []
    assembly_map = {}
    if args.assembly is not None:
        root = Path(args.input_root).resolve(strict=True)
        require(root.is_dir(), "--input-root must be a directory")
        assembly = Path(args.assembly).resolve(strict=True)
        if not assembly.is_relative_to(root):
            checks.reject(assembly, "", args.assembly, "outside_input_root")
        else:
            paths, parts = direct(assembly, read_assembly)
            assembly_map = checks.check_assembly(assembly, paths, root, library_path, maps, issues)

    stack_reports = []
    refs = []
    phases = Counter()
    openings = []
    for stack in stacks:
        checks.check_stack(stack)
        stack_reports.append({
            "path": str(stack.path), "layer_count": stack.layer_count,
            **summary(stack.references, stack.phases, library, duplicates),
        })
        refs.extend(stack.references)
        phases.update(stack.phases)
        openings.extend(stack.openings)

    map_refs = []
    for path, targets in maps.items():
        map_refs.extend(targets.values())
        if openings and OPENING not in targets:
            issues.append(diagnostic(path, "/" + OPENING, "missing_opening_mapping"))
        elif openings:
            for ref in openings:
                if ref["raw_id"] != targets[OPENING]["raw_id"]:
                    issues.append(diagnostic(ref["source"], ref["field_path"], "opening_mismatch"))

    return {
        "library_ids": sorted(library),
        **summary(refs + map_refs + parts, phases, library, duplicates),
        "map_missing_ids": sorted(ids(map_refs) - library),
        "assembly_missing_ids": sorted((ids(parts) | ids(assembly_map.values())) - library),
        "invalid_paths": checks.invalid,
        "inconsistencies": issues,
        "stacks": stack_reports,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--stack", action="append", required=True)
    parser.add_argument("--materials", required=True, metavar="LIBRARY")
    parser.add_argument("--material-map", metavar="MAP")
    parser.add_argument("--assembly")
    parser.add_argument("--input-root", metavar="ROOT")
    args = parser.parse_args()
    if (args.assembly is None) != (args.input_root is None):
        parser.error("--assembly and --input-root must be supplied together")
    try:
        report = check(args)
    except (OSError, ValueError, RuntimeError) as exc:
        parser.error(str(exc))
    json.dump(report, sys.stdout, indent=2)
    print()
    return int(any(report[key] for key in
                   ("missing_ids", "duplicate_ids", "invalid_paths", "inconsistencies")))


if __name__ == "__main__":
    sys.exit(main())
