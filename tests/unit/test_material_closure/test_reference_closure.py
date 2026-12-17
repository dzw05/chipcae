"""Black-box acceptance tests for offline material reference closure."""

from collections import Counter
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


TOOL_PATH = Path("material/tools/check_material_closure.py")
TOOL = Path(__file__).resolve().parents[3] / TOOL_PATH
IDS = ["core", "树脂", "copper", "via", "mask", "fill", "pad", "bond", "lid", "cu"]
CATEGORIES = ("layer", "region", "second_phase", "map_target", "assembly_part")
PHASES = {"planar": 1, "vertical": 1, "opening": 1}
POLYGON = "/layers/1/copper/polygons/file"
EXTERNAL = "/external_refs/0/path"

# Expected occurrences are independent of the input builders and the CLI.
STACK_FIELDS = [
    ("/layers/0/material", "core", "layer"),
    ("/layers/0/regions/0/material", "pad", "region"),
    ("/layers/0/copper/metal", "copper", "second_phase"),
    ("/layers/1/regions/0/material", "树脂", "region"),
    ("/layers/1/copper/metal", "via", "second_phase"),
    ("/layers/2/material", "mask", "layer"),
    ("/layers/2/copper/metal", "fill", "second_phase"),
]
MAP_FIELDS = [
    ("/Resin~0~1α", "bond", "map_target"),
    ("/layer:Top", "copper", "map_target"),
    ("/copper_base", "core", "map_target"),
    ("/copper_base@Top", "core", "map_target"),
    ("/soldermask_opening", "fill", "map_target"),
]
PART_FIELDS = [("/parts/0/material", "lid", "assembly_part")]


def write_json(path, obj):
    path.write_text(json.dumps(obj, ensure_ascii=False), encoding="utf-8")


def library(ids):
    return {"schema": "chipcae.material_library/1", "materials": [{"id": i} for i in ids]}


def stack_fixture(path, payload):
    path.parent.mkdir()
    (path.parent / "art.polyset").write_bytes(payload)
    box = {"box": [0, 0, 1, 1]}
    layer = {"thickness": 1e-5, "kind": "Patterned", "n_elem_min": 1, "grading": 1}
    stack = {
        "id": "synthetic", "unit": "m", "outline": box, "package_type": "test",
        "symmetry": "none",
        "layers": [
            {**layer, "name": "Top", "material": "core",
             "regions": [{"name": "island", "material": "pad", "footprint": box}],
             "copper": {"metal": "copper", "fraction": 0.25}},
            {**layer, "name": "Middle",
             "regions": [{"name": "base", "material": "树脂", "footprint": box}],
             "copper": {"metal": "via", "role": "metal", "orientation": "vertical",
                        "polygons": {"file": "art.polyset", "layer": "Middle"}}},
            {**layer, "name": "Bottom", "material": "mask",
             "copper": {"metal": "fill", "role": "opening", "fraction": 0.5}},
        ],
        "external_refs": [{"path": "art.polyset", "sha256": hashlib.sha256(payload).hexdigest()}],
    }
    write_json(path, stack)
    return stack


def snapshot(root):
    """Include directory entries, dangling links and the exact text of link targets."""
    result = {}
    for path in root.rglob("*"):
        if path.is_symlink():
            value = os.readlink(path)
        elif path.is_file():
            value = path.read_bytes()
        else:
            value = None
        result[path.relative_to(root)] = value
    return result


def records(obj):
    return [(r["source"], r["field_path"], r["raw_id"], r["category"])
            for r in obj["references"]]


def at(path, fields):
    return [(str(path.resolve(strict=True)), *field) for field in fields]


def invalid_paths(root, name):
    (root / "dir").mkdir()
    (root / "broken").symlink_to("absent")
    foreign = ["file://" + name, "C:/" + name, "dir\\" + name]
    if os.name == "posix":
        # A native path join would find valid bytes for all three spellings.
        for raw in foreign:
            path = root / raw
            path.parent.mkdir(exist_ok=True)
            path.write_bytes((root / name).read_bytes())
    return [str(root / name), "dir/../" + name, "missing", "broken", "dir", *foreign]


# Observe file opens in the child, including pathlib and os.open. Permission bits
# alone cannot simulate an unreadable file under a privileged test runner.
WATCH_OPEN = r"""
import os, runpy, sys
target, mode = sys.argv[1:3]
del sys.argv[:3]
sys.path[0] = os.path.dirname(sys.argv[0])

def audit(event, args):
    if event == "open" and isinstance(args[0], (str, bytes)):
        if os.path.realpath(os.fsdecode(args[0])) == target:
            os.write(2, b"[watched open]\n")
            if mode == "deny":
                raise PermissionError("synthetic read failure")

sys.addaudithook(audit)
runpy.run_path(sys.argv[0], run_name="__main__")
"""


class ReferenceClosure(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.stack = self.root / "z" / "stack.json"
        # Deliberately opaque. Only registration and the digest matter here.
        self.data = stack_fixture(self.stack, b"\xffsynthetic art\x00")
        self.art = self.stack.parent / "art.polyset"
        self.inputs = self.root / "inputs"
        self.runs = self.inputs / "runs"
        self.runs.mkdir(parents=True)
        source = self.inputs / "source"
        source.mkdir()
        for name in ("board.xml", "lid.step"):
            (source / name).write_bytes(b"synthetic source")
            (self.runs / name).symlink_to("../source/" + name)
        self.lib = self.runs / "library.json"
        self.map = self.runs / "map.json"
        self.assembly = self.runs / "assembly.json"
        self.mapping = {
            "Resin~/α": "bond", "layer:Top": "copper", "copper_base": "core",
            "copper_base@Top": "core", "soldermask_opening": "fill",
            "via_plating_thickness_m": 1e-5,
            "via_plating_thickness_m@Top|Bottom#0.0002": 2e-5,
            "via_plating_thickness_source": "synthetic source, never a material",
        }
        self.package = {
            "schema": "chipcae.assembly/0.1",
            "board": {"path": "board.xml", "format": "ipc2581", "material_map": "map.json"},
            "materials": "library.json",
            "parts": [{"id": "lid", "step": "lid.step", "material": "lid",
                       "body": "entity/42", "placement": {"attach": "layer:Top@top"}}],
        }
        write_json(self.lib, library(IDS))
        write_json(self.map, self.mapping)
        write_json(self.assembly, self.package)
        self.base = ("--stack", self.stack, "--materials", self.lib)
        self.with_map = ("--material-map", self.map)
        self.with_assembly = ("--assembly", self.assembly, "--input-root", self.inputs)
        self.full = self.base + self.with_map + self.with_assembly

    def invoke(self, status, *args, watch=None, opens=None, deny=False):
        cmd = [sys.executable, "-B"]
        if watch is not None:
            self.assertTrue(TOOL.is_file(), f"Missing CLI entry point: {TOOL}")
            cmd += ["-c", WATCH_OPEN, str(watch.resolve(strict=True)), "deny" if deny else "watch"]
        before = snapshot(self.root)
        result = subprocess.run([*cmd, TOOL, *args], cwd=self.root, capture_output=True)
        self.assertEqual(snapshot(self.root), before)
        stderr = result.stderr.decode("utf-8")
        self.assertEqual(result.returncode, status, (stderr, result.stdout))
        self.assertNotIn("Traceback (most recent call last)", stderr)
        if watch is not None:
            count = stderr.count("[watched open]")
            if deny:
                self.assertGreater(count, 0)
            else:
                self.assertEqual(count, opens)
        if status == 2:
            # Python itself also exits 2 when the command file is missing.
            self.assertTrue(TOOL.is_file(), stderr)
            self.assertTrue(stderr.replace("[watched open]", "").strip())
        return result.stdout

    def assert_counts(self, obj):
        refs = records(obj)
        counts = Counter(category for _, _, _, category in refs)
        self.assertEqual(obj["category_counts"], {key: counts[key] for key in CATEGORIES})
        self.assertEqual(sum(obj["category_counts"].values()), len(refs))
        phases = obj["second_phase_counts"]
        self.assertEqual(set(phases), set(PHASES))
        self.assertEqual(sum(phases.values()), counts["second_phase"])
        for value in [*phases.values(), *obj["category_counts"].values()]:
            self.assertIs(type(value), int)
            self.assertGreaterEqual(value, 0)
        self.assertEqual(obj["referenced_ids"], sorted({raw for _, _, raw, _ in refs}))

    def report(self, status, *args, **options):
        out = self.invoke(status, *args, **options)
        report = json.loads(out.decode("utf-8"))
        self.assert_counts(report)
        for key in ("library_ids", "duplicate_ids", "missing_ids",
                    "map_missing_ids", "assembly_missing_ids"):
            self.assertEqual(report[key], sorted(set(report[key])))
        paths = [str((self.root / args[i + 1]).resolve(strict=True))
                 for i, arg in enumerate(args) if arg == "--stack"]
        self.assertEqual([s["path"] for s in report["stacks"]], paths)
        stack_refs = []
        phases = Counter()
        for stack in report["stacks"]:
            self.assert_counts(stack)
            self.assertIs(type(stack["layer_count"]), int)
            self.assertGreater(stack["layer_count"], 0)
            self.assertEqual(stack["duplicate_ids"], report["duplicate_ids"])
            self.assertEqual(stack["missing_ids"],
                             sorted(set(stack["referenced_ids"]) - set(report["library_ids"])))
            for ref in records(stack):
                self.assertEqual(ref[0], stack["path"])
                self.assertIn(ref[3], ("layer", "region", "second_phase"))
                stack_refs.append(ref)
            phases.update(stack["second_phase_counts"])
        self.assertEqual(report["second_phase_counts"], dict(phases))
        self.assertCountEqual(stack_refs, [r for r in records(report) if r[3] in CATEGORIES[:3]])
        self.assertEqual(report["missing_ids"],
                         sorted(set(report["referenced_ids"]) - set(report["library_ids"])))
        for key in ("invalid_paths", "inconsistencies"):
            self.assertIsInstance(report[key], list)
            for item in report[key]:
                self.assertTrue(Path(item["source"]).is_absolute())
                self.assertIsInstance(item["field_path"], str)
                self.assertIsInstance(item["reason"], str)
                self.assertTrue(item["reason"].strip())
                if key == "invalid_paths":
                    self.assertIsInstance(item["raw_path"], str)
        if status == 0:
            for key in ("duplicate_ids", "missing_ids", "map_missing_ids",
                        "assembly_missing_ids", "invalid_paths", "inconsistencies"):
                self.assertEqual(report[key], [], key)
        return report

    def assert_fixture(self, report, stacks, *, mapping=False, assembly=False):
        expected = []
        for path, stack in zip(stacks, report["stacks"]):
            here = at(path, STACK_FIELDS)
            self.assertEqual(stack["layer_count"], 3)
            self.assertCountEqual(records(stack), here)
            self.assertEqual(stack["category_counts"], dict(zip(CATEGORIES, (2, 2, 3, 0, 0))))
            self.assertEqual(stack["second_phase_counts"], PHASES)
            expected.extend(here)
        if mapping or assembly:
            expected.extend(at(self.map, MAP_FIELDS))
        if assembly:
            expected.extend(at(self.assembly, PART_FIELDS))
        self.assertCountEqual(records(report), expected)
        self.assertEqual(report["invalid_paths"], [])
        self.assertEqual(report["inconsistencies"], [])

    def test_stack_only(self):
        report = self.report(0, *self.base)
        self.assert_fixture(report, [self.stack])
        self.assertEqual(report["library_ids"], sorted(IDS))
        self.assertEqual(len(records(report)), 7)

    def test_package_and_repeated_stack(self):
        for extra, paths, counts in [
            ((), [self.stack], (2, 2, 3, 5, 1)),
            (("--stack", self.stack), [self.stack, self.stack], (4, 4, 6, 5, 1)),
        ]:
            with self.subTest(stacks=len(paths)):
                report = self.report(0, *self.full, *extra)
                self.assert_fixture(report, paths, assembly=True)
                self.assertEqual(report["category_counts"], dict(zip(CATEGORIES, counts)))
                self.assertEqual(len(records(report)), sum(counts))

    def test_map_alone_and_assembly_only_map(self):
        write_json(self.lib, library([i for i in IDS if i != "bond"]))
        for extra, assembly in [(self.with_map, False), (self.with_assembly, True)]:
            with self.subTest(assembly=assembly):
                report = self.report(1, *self.base, *extra)
                self.assert_fixture(report, [self.stack], mapping=True, assembly=assembly)
                self.assertEqual(report["missing_ids"], ["bond"])
                self.assertEqual(report["map_missing_ids"], ["bond"])
                self.assertEqual(report["assembly_missing_ids"], ["bond"] if assembly else [])

    def test_assembly_without_optional_library_uses_explicit_library(self):
        del self.package["materials"]
        write_json(self.assembly, self.package)
        self.assert_fixture(self.report(0, *self.full), [self.stack], assembly=True)

    def test_distinct_maps_preserve_assembly_membership(self):
        other = self.runs / "other.json"
        write_json(other, {"layer:Top": "other", "soldermask_opening": "fill"})
        self.package["board"]["material_map"] = other.name
        write_json(self.assembly, self.package)
        write_json(self.lib, library([i for i in IDS if i != "bond"]))
        report = self.report(1, *self.full)
        self.assertEqual(report["missing_ids"], ["bond", "other"])
        self.assertEqual(report["map_missing_ids"], ["bond", "other"])
        self.assertEqual(report["assembly_missing_ids"], ["other"])
        self.assertEqual(report["category_counts"]["map_target"], 7)
        self.assertIn((str(other), "/layer:Top", "other", "map_target"), records(report))
        self.assertIn((str(self.assembly), "/board/material_map"),
                      [(d["source"], d["field_path"]) for d in report["inconsistencies"]])

    def test_missing_ids_and_all_occurrences(self):
        for missing, stack, mapping, assembly in [
            (["pad"], ["pad"], [], []),
            (["树脂"], ["树脂"], [], []),
            (["via"], ["via"], [], []),
            (["mask"], ["mask"], [], []),
            (["bond"], [], ["bond"], ["bond"]),
            (["lid"], [], [], ["lid"]),
            (["fill"], ["fill"], ["fill"], ["fill"]),
            (["copper"], ["copper"], ["copper"], ["copper"]),  # cu remains in the library
            (["core", "树脂"], ["core", "树脂"], ["core"], ["core"]),
            (["copper", "fill"], ["copper", "fill"], ["copper", "fill"], ["copper", "fill"]),
        ]:
            with self.subTest(missing=missing):
                retained = [i for i in IDS if i not in missing]
                write_json(self.lib, library(retained))
                report = self.report(1, *self.full)
                self.assert_fixture(report, [self.stack], assembly=True)
                self.assertEqual(report["library_ids"], sorted(retained))
                self.assertEqual(report["duplicate_ids"], [])
                self.assertEqual(report["missing_ids"], missing)
                self.assertEqual(report["stacks"][0]["missing_ids"], stack)
                self.assertEqual(report["map_missing_ids"], mapping)
                self.assertEqual(report["assembly_missing_ids"], assembly)

    def test_stack_only_opening_failure_and_independent_roots(self):
        other = self.root / "a" / "stack.json"
        data = stack_fixture(other, b"different art, same name")
        data["layers"][2]["copper"]["metal"] = "other"
        write_json(other, data)
        write_json(self.lib, library([i for i in IDS if i != "fill"] + ["other"]))
        for extra in [(), ("--stack", other)]:
            with self.subTest(extra=extra):
                report = self.report(1, *self.base, *extra)
                self.assertEqual(report["missing_ids"], ["fill"])
                self.assertEqual(report["map_missing_ids"], [])
                self.assertEqual(report["assembly_missing_ids"], [])
                self.assertEqual(report["invalid_paths"], [])
                self.assertEqual(report["inconsistencies"], [])
                first = report["stacks"][0]
                self.assertEqual(first["missing_ids"], ["fill"])
                self.assertCountEqual(records(first), at(self.stack, STACK_FIELDS))
                if extra:
                    second = report["stacks"][1]
                    self.assertEqual(second["missing_ids"], [])
                    self.assertCountEqual(records(second), at(other, STACK_FIELDS[:-1] + [
                        ("/layers/2/copper/metal", "other", "second_phase")]))

    def test_repeated_references_and_identical_duplicate_definitions(self):
        self.package["parts"].append({**self.package["parts"][0], "id": "other"})
        write_json(self.assembly, self.package)
        args = (*self.full, "--stack", self.stack)
        for extra, status in [([], 0), (["lid", "cu", "lid"], 1)]:
            with self.subTest(extra=extra):
                write_json(self.lib, library(IDS + extra))
                report = self.report(status, *args)
                self.assertEqual(report["library_ids"], sorted(IDS))
                self.assertEqual(report["duplicate_ids"], ["cu", "lid"] if extra else [])
                self.assertEqual(report["missing_ids"], [])
                self.assertCountEqual(records(report), at(self.stack, STACK_FIELDS) * 2
                                      + at(self.map, MAP_FIELDS) + at(self.assembly, PART_FIELDS + [
                                          ("/parts/1/material", "lid", "assembly_part")]))

    def test_raw_ids_no_normalization_or_aliases(self):
        layer = self.data["layers"][0]
        layer["material"] = " core"
        layer["regions"][0]["material"] = "pad "
        layer["copper"]["metal"] = "Copper"
        write_json(self.stack, self.data)
        report = self.report(1, *self.base)
        self.assertEqual(report["missing_ids"], [" core", "Copper", "pad "])
        self.assertCountEqual(records(report), at(self.stack, [
            ("/layers/0/material", " core", "layer"),
            ("/layers/0/regions/0/material", "pad ", "region"),
            ("/layers/0/copper/metal", "Copper", "second_phase"),
            *STACK_FIELDS[3:],
        ]))
        write_json(self.lib, library(IDS + [" core", "pad ", "Copper"]))
        self.report(0, *self.base)

    def test_plain_layer_needs_no_copper_or_opening_mapping(self):
        layer = self.data["layers"][0]
        del layer["copper"]
        layer["regions"].append({**layer["regions"][0], "name": "second", "material": "core"})
        self.data["layers"] = [layer]
        del self.data["external_refs"]
        write_json(self.stack, self.data)
        write_json(self.map, {"layer:Top": "core"})
        report = self.report(0, *self.base, *self.with_map)
        self.assertEqual(report["second_phase_counts"], {"planar": 0, "vertical": 0, "opening": 0})
        self.assertCountEqual(records(report), at(self.stack, STACK_FIELDS[:2] + [
            ("/layers/0/regions/1/material", "core", "region")])
            + at(self.map, [("/layer:Top", "core", "map_target")]))

    def assert_inconsistent(self, report, *locations):
        self.assertEqual(report["missing_ids"], [])
        self.assertEqual(report["invalid_paths"], [])
        actual = {(r["source"], r["field_path"]) for r in report["inconsistencies"]}
        self.assertTrue(actual.intersection((str(p.resolve()), field) for p, field in locations),
                        report["inconsistencies"])

    def test_opening_requires_its_own_map_target(self):
        del self.mapping["soldermask_opening"]
        write_json(self.map, self.mapping)
        report = self.report(1, *self.base, *self.with_map)
        self.assert_inconsistent(report, (self.map, "/soldermask_opening"))
        self.mapping["soldermask_opening"] = "copper"
        write_json(self.map, self.mapping)
        report = self.report(1, *self.base, *self.with_assembly)
        self.assert_inconsistent(report, (self.map, "/soldermask_opening"),
                                 (self.stack, "/layers/2/copper/metal"))

    def test_check_each_opening_even_when_the_last_one_matches(self):
        other = self.root / "a" / "stack.json"
        data = stack_fixture(other, b"second stack")
        data["layers"][0]["copper"] = {
            "role": "opening", "orientation": "planar", "metal": "mask",
            "polygons": {"file": "art.polyset", "layer": "Top"},
        }
        write_json(other, data)
        for args in [(*self.full, "--stack", other), ("--stack", other, *self.full)]:
            with self.subTest(first=args[1]):
                report = self.report(1, *args)
                self.assert_inconsistent(report, (self.map, "/soldermask_opening"),
                                         (other, "/layers/0/copper/metal"))
                self.assertEqual(report["second_phase_counts"],
                                 {"planar": 1, "vertical": 2, "opening": 3})
                self.assertIn((str(other), "/layers/0/copper/metal", "mask", "second_phase"),
                              records(report))

    def test_resolved_aliases_distinct_stack_roots_and_determinism(self):
        other = self.root / "a" / "stack.json"
        stack_fixture(other, b"other art")
        for alias, target in [("stack.json", self.stack), ("alias-map", self.map),
                              ("alias-library", self.lib)]:
            (self.runs / alias).symlink_to(os.path.relpath(target, self.runs))
        args = ("--stack", "inputs/runs/stack.json", "--stack", other,
                "--materials", self.runs / "alias-library",
                "--material-map", self.runs / "alias-map", *self.with_assembly)
        report = self.report(0, *args)
        self.assert_fixture(report, [self.stack, other], assembly=True)
        self.assertEqual(self.invoke(0, *args), self.invoke(0, *args))

    def test_same_name_or_bytes_cannot_replace_explicit_inputs(self):
        alternate = self.runs / "alternate"
        alternate.mkdir()
        for original, pointer in [(self.lib, "/materials"), (self.map, "/board/material_map")]:
            for same_bytes in (True, False):
                with self.subTest(pointer=pointer, same_bytes=same_bytes):
                    copy = alternate / ("copy.json" if same_bytes else original.name)
                    if same_bytes:
                        copy.write_bytes(original.read_bytes())
                    elif original == self.lib:
                        write_json(copy, library(IDS + ["extra"]))
                    else:
                        write_json(copy, {**self.mapping, "Resin~/α": "pad"})
                    package = deepcopy(self.package)
                    if original == self.lib:
                        package["materials"] = "alternate/" + copy.name
                    else:
                        package["board"]["material_map"] = "alternate/" + copy.name
                    write_json(self.assembly, package)
                    report = self.report(1, *self.full)
                    self.assert_inconsistent(report, (self.assembly, pointer))
                    self.assertEqual(report["library_ids"], sorted(IDS))
                    for record in at(self.map, MAP_FIELDS):
                        self.assertIn(record, records(report))

    def assert_path(self, report, source, pointer, raw, reason=None):
        matches = [d for d in report["invalid_paths"]
                   if (d["source"], d["field_path"], d["raw_path"])
                   == (str(source.resolve(strict=True)), pointer, raw)]
        self.assertTrue(matches, (pointer, raw, report["invalid_paths"]))
        if reason is not None:
            self.assertIn(reason, [d["reason"] for d in matches])

    def test_nonlocal_or_unavailable_stack_paths(self):
        for raw in invalid_paths(self.stack.parent, "art.polyset") + ["../z/art.polyset"]:
            with self.subTest(path=raw):
                self.data["external_refs"][0]["path"] = raw
                self.data["layers"][1]["copper"]["polygons"]["file"] = raw
                write_json(self.stack, self.data)
                report = self.report(1, *self.base)
                for field in (EXTERNAL, POLYGON):
                    self.assert_path(report, self.stack, field, raw)

    def test_missing_stack_file_has_no_package_or_other_stack_fallback(self):
        payload = self.art.read_bytes()
        self.art.unlink()
        (self.inputs / "art.polyset").write_bytes(payload)
        other = self.root / "a" / "stack.json"
        stack_fixture(other, payload)
        report = self.report(1, *self.full, "--stack", other)
        for field in (EXTERNAL, POLYGON):
            self.assert_path(report, self.stack, field, "art.polyset")
        self.assertEqual({d["source"] for d in report["invalid_paths"]}, {str(self.stack)})

    def test_stack_escape_into_package_or_another_stack_never_opens_target(self):
        other = self.root / "a" / "stack.json"
        stack_fixture(other, b"second stack")
        # A valid second stack must not mask either of the first stack's bad links.
        for directory in [self.inputs, other.parent]:
            with self.subTest(directory=directory):
                escaped = directory / "escape.polyset"
                escaped.write_bytes(b"\xffsynthetic art\x00")
                self.art.unlink()
                self.art.symlink_to(os.path.relpath(escaped, self.stack.parent))
                report = self.report(1, *self.full, "--stack", other, watch=escaped, opens=0)
                for pointer in (EXTERNAL, POLYGON):
                    self.assert_path(report, self.stack, pointer, "art.polyset", "outside_stack_root")

    def test_unregistered_polygon_and_unreferenced_declaration(self):
        self.data["external_refs"] = []
        write_json(self.stack, self.data)
        report = self.report(1, *self.base)
        self.assert_path(report, self.stack, POLYGON, "art.polyset")
        self.data["external_refs"] = [{"path": "other", "sha256": "0" * 64}]
        (self.stack.parent / "other").write_bytes(b"other")
        write_json(self.stack, self.data)
        report = self.report(1, *self.base)
        self.assert_path(report, self.stack, POLYGON, "art.polyset")
        self.assert_path(report, self.stack, EXTERNAL, "other", "sha256_mismatch")

    def test_hash_once_but_check_every_digest(self):
        (self.stack.parent / "alias").symlink_to("art.polyset")
        ref = self.data["external_refs"][0]
        self.data["external_refs"].append({**ref, "path": "alias"})
        write_json(self.stack, self.data)
        self.report(0, *self.base, "--stack", self.stack, watch=self.art, opens=1)
        bad = {"path": "art.polyset", "sha256": "0" * 64}
        for declarations in [[bad], [ref, bad], [ref, {**bad, "path": "alias"}]]:
            with self.subTest(declarations=declarations):
                self.data["external_refs"] = declarations
                write_json(self.stack, self.data)
                report = self.report(1, *self.base)
                index = len(declarations) - 1
                self.assert_path(report, self.stack, f"/external_refs/{index}/path",
                                 declarations[index]["path"], "sha256_mismatch")

    def test_registration_uses_declared_spelling_even_for_aliases(self):
        (self.stack.parent / "alias").symlink_to(self.art.name)
        self.data["layers"][1]["copper"]["polygons"]["file"] = "alias"
        write_json(self.stack, self.data)
        report = self.report(1, *self.base, watch=self.art, opens=1)
        self.assert_path(report, self.stack, POLYGON, "alias", "unregistered_polygon")

    def test_assembly_paths_are_relative_and_must_be_available(self):
        for raw in invalid_paths(self.runs, "board.xml") + ["../source/board.xml"]:
            with self.subTest(path=raw):
                self.package["board"]["path"] = raw
                write_json(self.assembly, self.package)
                report = self.report(1, *self.full)
                self.assert_path(report, self.assembly, "/board/path", raw)

    def test_assembly_escape_never_opens_target(self):
        outside = self.root / "inputs-other"
        outside.mkdir()
        for pointer, name in [("/board/path", "board.xml"), ("/parts/0/step", "lid.step"),
                              ("/board/material_map", "map.json"), ("/materials", "library.json")]:
            with self.subTest(pointer=pointer):
                escaped = outside / name
                escaped.write_bytes((self.runs / name).read_bytes())
                link = self.runs / "escape"
                link.unlink(missing_ok=True)
                link.symlink_to(os.path.relpath(escaped, self.runs))
                package = deepcopy(self.package)
                if pointer == "/parts/0/step":
                    package["parts"][0]["step"] = "escape"
                elif pointer == "/materials":
                    package["materials"] = "escape"
                else:
                    package["board"][pointer.split("/")[-1]] = "escape"
                write_json(self.assembly, package)
                report = self.report(1, *self.full, watch=escaped, opens=0)
                self.assert_path(report, self.assembly, pointer, "escape", "outside_input_root")

    def test_assembly_itself_must_be_inside_input_root(self):
        outside = self.root / "outside.json"
        self.assembly.rename(outside)
        self.assembly.symlink_to("../../outside.json")
        report = self.report(1, *self.full, watch=outside, opens=0)
        self.assert_path(report, outside, "", str(self.assembly), "outside_input_root")

    def test_indirect_json_failures_keep_stack_results(self):
        for name, field, invalid in [
            ("map", "/board/material_map", b'{"ordinary": 42}'),
            ("library", "/materials", b'{"materials": [{}]}'),
        ]:
            path = self.runs / name
            if name == "map":
                self.package["board"]["material_map"] = name
            else:
                self.package["board"]["material_map"] = "map.json"
                self.package["materials"] = name
            write_json(self.assembly, self.package)
            for content in (None, b'{"private-fixture-text":', b"[]", invalid):
                with self.subTest(field=field, content=content):
                    if content is not None:
                        path.write_bytes(content)
                    report = self.report(1, *self.base, *self.with_assembly)
                    reason = "missing_or_broken_link" if content is None else "invalid_referenced_json"
                    self.assert_path(report, self.assembly, field, name, reason)
                    self.assertNotIn("private-fixture-text", json.dumps(report["invalid_paths"]))
                    self.assertCountEqual(records(report["stacks"][0]), at(self.stack, STACK_FIELDS))

    def test_unreadable_indirect_inputs(self):
        indirect_lib = self.runs / "indirect-library.json"
        indirect_lib.write_bytes(self.lib.read_bytes())
        for path, source, field, raw in [
            (self.art, self.stack, EXTERNAL, "art.polyset"),
            (self.map, self.assembly, "/board/material_map", "map.json"),
            (indirect_lib, self.assembly, "/materials", indirect_lib.name),
            (self.runs / "lid.step", self.assembly, "/parts/0/step", "lid.step"),
            (self.runs / "board.xml", self.assembly, "/board/path", "board.xml"),
        ]:
            with self.subTest(field=field):
                self.package["materials"] = raw if path == indirect_lib else self.lib.name
                write_json(self.assembly, self.package)
                report = self.report(1, *self.base, *self.with_assembly, watch=path, deny=True)
                self.assert_path(report, source, field, raw, "unreadable")

    def test_usage_errors(self):
        for args in [("--materials", self.lib), ("--stack", self.stack),
                     (*self.base, "--assembly", self.assembly)]:
            with self.subTest(args=args):
                self.invoke(2, *args)

    def test_direct_input_errors_take_precedence_over_indirect_references(self):
        for path in (self.stack, self.lib, self.map, self.assembly):
            original = path.read_bytes()
            for content in (None, b"{", b"[]", b"\xff"):
                with self.subTest(path=path, content=content):
                    if content is None:
                        path.unlink()
                    else:
                        path.write_bytes(content)
                    self.invoke(2, *self.full)
            path.write_bytes(original)
            with self.subTest(unreadable=path):
                self.invoke(2, *self.full, watch=path, deny=True)

    def assert_bad_fields(self, path, original, cases):
        # Mutate one field per case. Ellipsis removes a required field.
        for keys, values in cases:
            for value in values:
                with self.subTest(path=path.name, keys=keys, value=value):
                    document = deepcopy(original)
                    parent = document
                    for key in keys[:-1]:
                        parent = parent[key]
                    if value is ...:
                        del parent[keys[-1]]
                    else:
                        parent[keys[-1]] = value
                    write_json(path, document)
                    self.invoke(2, *self.full)
        write_json(path, original)

    def test_required_material_ids_and_containers(self):
        bad_id = (..., "", 42, None)
        self.assert_bad_fields(self.lib, library(IDS), [
            (("materials",), (..., {}, [])),
            (("materials", 0), (None,)),
            (("materials", 0, "id"), bad_id),
        ])
        self.assert_bad_fields(self.stack, self.data, [
            (("layers",), (..., {}, [])),
            (("layers", 0), (None,)),
            (("layers", 2, "material"), bad_id),
            (("layers", 0, "material"), ("", 42)),
            (("layers", 0, "regions"), ([],)),
            (("layers", 1, "regions"), (..., {}, [])),
            (("layers", 1, "regions", 0), (None,)),
            (("layers", 0, "regions", 0, "material"), bad_id),
            (("layers", 0, "copper"), (None, [])),
            (("layers", 0, "copper", "metal"), bad_id),
            (("external_refs",), ({},)),
            (("external_refs", 0), (None,)),
            (("external_refs", 0, "path"), (..., 1)),
            (("external_refs", 0, "sha256"), (..., None)),
        ])
        self.assert_bad_fields(self.assembly, self.package, [
            (("board",), (..., [])),
            (("board", "material_map"), (..., None)),
            (("board", "path"), (..., 1)),
            (("materials",), (1, [])),
            (("parts",), (..., {})),
            (("parts", 0), (None,)),
            (("parts", 0, "step"), (..., 1)),
            (("parts", 0, "material"), bad_id),
        ])

    def test_invalid_second_phase_classification_or_representation(self):
        copper = ("layers", 0, "copper")
        self.assert_bad_fields(self.stack, self.data, [
            ((*copper, "orientation"), ("diagonal", None)),
            ((*copper, "role"), ("mask", False)),
            (("layers", 2, "copper", "orientation"), ("vertical",)),
            ((*copper, "fraction"), (..., -0.1, 1.1, True, "0.5")),
            ((*copper, "polygons"), ({"file": "art.polyset", "layer": "Middle"},)),
            (("layers", 1, "copper", "polygons"), ([], {}, {"file": "art.polyset"},
                                                  {"layer": "Middle"}, {"file": 3, "layer": "x"})),
        ])

    def test_invalid_map_target_or_plating_configuration(self):
        self.assert_bad_fields(self.map, self.mapping, [
            (("",), ("core",)),
            (("unknown",), (1, False, None, {}, [])),
            (("layer:Top",), ("", 1)),
            (("copper_base",), (None,)),
            (("soldermask_opening",), ("", 42)),
            (("via_plating_thickness_m",), (0, -1, True, "0.001", 10**350)),
            (("via_plating_thickness_m@Top|Bottom#0.0002",), (0, "1e-5")),
            (("via_plating_thickness_source",), (..., 1, "")),
            (("via_plating_standard",), ("bond",)),
            (("via_plating_thickness_m@Top",), (1e-5,)),
            (("via_plating_thickness_m@Top|Bottom#0",), (1e-5,)),
            (("via_plating_thickness_m@Top|Bottom#01",), (1e-5,)),
        ])

    def test_duplicate_map_keys_follow_importer_rules(self):
        self.map.write_text('{"Top":"pad","Top":"core","soldermask_opening":"fill"}',
                            encoding="utf-8")
        self.invoke(2, *self.full)
        self.map.write_text('{"soldermask_opening":"unused","soldermask_opening":"fill"}',
                            encoding="utf-8")
        report = self.report(0, *self.full)
        self.assertEqual(report["category_counts"]["map_target"], 1)
        self.assertIn((str(self.map), "/soldermask_opening", "fill", "map_target"),
                      records(report))


if __name__ == "__main__":
    TOOL = Path(sys.argv.pop(1)).resolve() / TOOL_PATH
    unittest.main(verbosity=2)
