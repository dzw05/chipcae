"""Read-only documentation acceptance; never starts a numerical solver."""

import hashlib
import json
import math
from pathlib import Path
import re
import shlex
import sys
import unittest
from unittest.mock import patch


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def read_object(path):
    require(path.is_file(), f"missing command input or reference: {path}")
    document = json.loads(path.read_text(encoding="utf-8"))
    require(isinstance(document, dict), f"{path}: expected a JSON object")
    return document


def check_case(case_file, case):
    inputs = {}
    for kind in ("stack", "materials"):
        reference = case.get(kind)
        require(isinstance(reference, dict), f"{case_file}: missing {kind} reference")
        ref = reference.get("ref")
        require(isinstance(ref, str) and ref, f"{case_file}: invalid {kind} ref")
        require(not Path(ref).is_absolute(), f"{case_file}: {kind} ref must be relative: {ref}")
        inputs[f"{kind}_path"] = (case_file.parent / ref).resolve()
        inputs[kind] = read_object(inputs[f"{kind}_path"])
    materials = inputs["materials"].get("materials")
    label = f"{case_file}: {case['materials']['ref']}"
    require(isinstance(materials, list) and materials, f"{label}: empty materials")
    for material in materials:
        require(isinstance(material, dict), f"{label}: material must be an object")
    layers = inputs["stack"].get("layers")
    require(isinstance(layers, list) and layers,
            f"{case_file}: {case['stack']['ref']}: layers must be a nonempty list")
    referenced = set()
    for layer in layers:
        require(isinstance(layer, dict), f"{case_file}: layer must be an object")
        regions = layer.get("regions", [])
        require(isinstance(regions, list), f"{case_file}: regions must be a list")
        for entity in [layer] + regions:
            require(isinstance(entity, dict), f"{case_file}: region must be an object")
            identifier = entity.get("material")
            if isinstance(identifier, str):
                referenced.add(identifier)
    material_ids = {material["id"] for material in materials
                    if isinstance(material.get("id"), str)}
    require(referenced <= material_ids,
            f"{label}: missing referenced material ids: {sorted(referenced - material_ids)!r}")
    inputs["referenced_materials"] = referenced
    return inputs


def check(root):
    guide = root / "docs/examples/sample-readiness.md"
    require(guide.is_file(), "missing guide: docs/examples/sample-readiness.md")
    text = guide.read_text(encoding="utf-8")
    require(text.strip(), "empty guide: docs/examples/sample-readiness.md")

    blocks = re.findall(r"^```(?:sh|bash)\s*\n(.*?)^```", text, re.M | re.S)
    require(blocks, "guide must contain fenced sh/bash commands")
    commands = []
    for block in blocks:
        for line in block.replace("\\\n", " ").splitlines():
            argv = shlex.split(line, comments=True)
            if argv:
                commands.append(argv)
    s2 = ["chipcae-solve", "--case", "examples/s2_solve/case.json",
          "--profile", "examples/s2_solve/profile.json", "--out", "run-s2"]
    candidates = [argv for argv in commands if "examples/s2_solve/case.json" in argv]
    require(candidates and all(argv == s2 for argv in candidates),
            f"S2 command must equal {s2!r}; found {candidates!r}")
    o2 = ["chipcae-solve", "--case", "case.json",
          "--profile", "profile.json", "--out", "run_dir"]
    require(o2 in commands, f"missing O2 command template: {o2!r}")
    for argv in commands:
        if argv[0] == "chipcae-solve":
            require(len(argv) == 7 and argv[1::2] == ["--case", "--profile", "--out"],
                    f"solver command must use the public three-flag signature: {argv!r}")
            if argv == o2:
                continue
            profile_file = root / argv[4]
            profile = read_object(profile_file)
            require(profile.get("schema") == "chipcae.run_profile/1.0",
                    f"{profile_file}: expected run-profile schema")
            profile_schema = read_object(root / "schema/run-profile-1.0.schema.json")
            require(profile.get("backend") in profile_schema["properties"]["backend"]["enum"],
                    f"{profile_file}: invalid backend")
            for key, minimum in (("ranks", 1), ("gpus", 0)):
                require(type(profile.get(key)) is int and profile[key] >= minimum,
                        f"{profile_file}: {key} must be an integer >= {minimum}")
            case_file = root / argv[2]
            check_case(case_file, read_object(case_file))

    required_paths = {
        "apps/chipcae-solve/README.md",
        "schema/examples/fcbga_demo.case.json",
        "schema/examples/thermal.case.json",
        "examples/s2_solve/case.json", "examples/s2_solve/profile.json",
    }
    case_inputs = {}
    for case_path in ("schema/examples/fcbga_demo.case.json",
                      "schema/examples/thermal.case.json", "examples/s2_solve/case.json"):
        case_file = root / case_path
        require(case_file.is_file(), f"missing case: {case_path}")
        case = read_object(case_file)
        inputs = check_case(case_file, case)
        case_inputs[case_path] = inputs
        if case_path == "schema/examples/thermal.case.json":
            require(inputs["referenced_materials"],
                    f"{case_file}: no referenced thermal materials found")
            for material in inputs["materials"]["materials"]:
                if material.get("id") not in inputs["referenced_materials"]:
                    continue
                conductivity = material.get("conductivity")
                require(type(conductivity) in (int, float)
                        and math.isfinite(conductivity) and conductivity > 0,
                        f"{case_file}: {material['id']} must supply positive finite conductivity")
    # Scan explicit prose references in the guide's current top-level directories.
    # Case-relative inputs are checked above; they need not be listed in prose.
    documented = set(re.findall(
        r"(?<![\w/])(?:apps|schema|examples|docs)/[\w./-]+\.(?:json|md)\b", text))
    require(required_paths <= documented,
            f"guide omits required paths: {sorted(required_paths - documented)}")
    for path in sorted(documented):
        require((root / path).is_file(), f"missing documented file: {path}")

    library = read_object(root / "schema/examples/fcbga_demo.materials.json")
    materials = library.get("materials")
    require(isinstance(materials, list) and materials,
            "schema/examples/fcbga_demo.materials.json: materials must be a nonempty list")
    multi_knot = []
    referenced = case_inputs["schema/examples/fcbga_demo.case.json"]["referenced_materials"]
    for material in materials:
        if not isinstance(material, dict) or material.get("id") not in referenced:
            continue
        for kind in ("elastic", "thermal_expansion"):
            model = material.get(kind)
            if not isinstance(model, dict):
                continue
            table = model.get("table")
            if not isinstance(table, dict):
                continue
            temperatures = table.get("temperatures")
            if isinstance(temperatures, list) and len(temperatures) >= 2:
                multi_knot.append((material.get("id"), kind))
    require(multi_knot,
            "cited FCBGA stack must reference at least one multi-knot table; "
            f"referenced material ids: {sorted(referenced)!r}")
    thermal = case_inputs["schema/examples/thermal.case.json"]
    fcbga = case_inputs["schema/examples/fcbga_demo.case.json"]
    for kind in ("stack", "materials"):
        require(thermal[f"{kind}_path"] == fcbga[f"{kind}_path"],
                f"thermal sample must reference the same FCBGA {kind}: "
                f"{thermal[f'{kind}_path']} != {fcbga[f'{kind}_path']}")
    require(any(identifier in thermal["referenced_materials"]
                for identifier, _ in multi_knot),
            "shared thermal stack must reference a multi-knot FCBGA table; "
            f"material ids: {sorted(thermal['referenced_materials'])!r}")

    # Concept checks allow alternative wording and do not prescribe whole sentences.
    prose = re.sub(r"\s+", " ", text.lower())
    concepts = {
        "schema validity": r"schema.{0,100}(?:valid|合法)",
        "O2 readiness": r"o2.{0,120}(?:ready|readiness|solv|可求解|就绪)",
        "S2 cut demonstration": r"s2.{0,100}cut.{0,100}(?:demo|演示)",
        "single-knot temperature requirement": r"(?:single[- ](?:knot|temperature)|单温|单节点)",
        "E/nu/alpha tables": r"\be\b.{0,80}\bnu\b.{0,80}\balpha\b",
        "adjacent-size max_ratio meaning": r"(?:adjacent|相邻).{0,100}(?:size|尺寸).{0,120}(?:limit|exceed|限制|超过|max_ratio)",
        "max_ratio after temperature correction": r"(?:after|corrected|修正).{0,120}max_ratio",
        "no general max_ratio recommendation": r"(?:neither|not|no|不).{0,60}(?:recommend|推荐).{0,60}(?:general|通用).{0,60}max_ratio",
        "mesh evidence for loosening limits": r"(?:loosen|放宽).{0,100}(?:evidence|依据)",
        "uncut does not replace cut acceptance": r"uncut.{0,100}(?:does not|cannot|不).{0,80}(?:replace|替代).{0,80}cut[- ]cell",
        "positive conductivity": r"(?:positive.{0,50}conductivity|conductivity.{0,50}(?:positive|正))",
        "thermal sample supplies illustrative conductivity": r"(?:all|every).{0,80}referenced material.{0,80}(?:suppl|has|have).{0,80}illustrative.{0,80}conductivity",
        "steady conduction limitation": r"thermal(?:\.case\.json| sample).{0,240}(?:not ready|cannot solve|not solvable|不能求解|未就绪)",
        "checked-in FCBGA temperature-table limitation": r"(?:checked-in|original|as[- ]is|as checked in|原样).{0,220}(?:multi[- ]knot|two.{0,15}(?:temperature )?knots|多(?:温度)?节点)",
        "original sample input error": r"(?:multi[- ]knot|two.{0,15}(?:temperature )?knots).{0,180}input_invalid\s*[/ :]\s*14",
        "S2 dependencies": r"jsoncons.{0,160}yaml-cpp.{0,160}(?:mpi|hdf5|mfem)",
        "local resource requirement": r"(?:local|本地).{0,100}(?:resource|资源)",
        "fresh exclusive output": r"(?:fresh|new|新).{0,100}(?:exclusive|独占)|(?:exclusive|独占).{0,100}(?:fresh|new|新)",
        "checks do not run numerical solve": r"(?:do not|does not|did not|not run|未|不).{0,80}(?:numerical|数值)",
        "illustrative materials": r"illustrative|示意",
    }
    for concept, pattern in concepts.items():
        require(re.search(pattern, prose), f"guide must explain {concept}")


class ContractAcceptance(unittest.TestCase):
    """Exercise check() through a read-only, in-memory repository view."""

    guide = "docs/examples/sample-readiness.md"
    fcbga_case = "schema/examples/fcbga_demo.case.json"
    thermal_case = "schema/examples/thermal.case.json"
    fcbga_stack = "schema/examples/fcbga_demo.stack.json"
    fcbga_materials = "schema/examples/fcbga_demo.materials.json"
    s2_case = "examples/s2_solve/case.json"
    s2_profile = "examples/s2_solve/profile.json"
    s2_stack = "examples/s2_solve/stack.json"
    s2_materials = "examples/s2_solve/materials.json"
    s2_argv = ["chipcae-solve", "--case", "examples/s2_solve/case.json",
               "--profile", "examples/s2_solve/profile.json", "--out", "run-s2"]
    template = "chipcae-solve --case case.json --profile profile.json --out run_dir"

    @classmethod
    def setUpClass(cls):
        cls.snapshot = {
            cls.root / name: (cls.root / name).read_text(encoding="utf-8")
            for name in (cls.guide, cls.fcbga_case, cls.thermal_case,
                         cls.fcbga_stack, cls.fcbga_materials, cls.s2_case,
                         cls.s2_profile, cls.s2_stack, cls.s2_materials,
                         "apps/chipcae-solve/README.md",
                         "schema/run-profile-1.0.schema.json")
        }

    def setUp(self):
        self.files = self.snapshot.copy()

    def object(self, name):
        return json.loads(self.files[self.root / name])

    def put_object(self, name, value):
        self.files[self.root / name] = json.dumps(value)

    def run_contract(self, case_file=None, case=None):
        # Replace only filesystem reads. Parsing and validation remain real.
        def read_text(path, encoding=None, errors=None):
            if path not in self.files:
                raise FileNotFoundError(str(path))
            return self.files[path]

        with patch.object(Path, "is_file", lambda path: path in self.files), \
                patch.object(Path, "read_text", read_text):
            if case_file is not None:
                return check_case(self.root / case_file, case)
            return check(self.root)

    def assert_rejected(self, *diagnostic_fragments, **kwargs):
        message = f"contract accepted invalid input: {diagnostic_fragments!r}"
        with self.assertRaises(AssertionError, msg=message) as caught:
            self.run_contract(**kwargs)
        for fragment in diagnostic_fragments:
            self.assertIn(fragment, str(caught.exception))

    def test_missing_and_empty_guide(self):
        for value in (None, "", " \n"):
            with self.subTest(value=value):
                self.files = self.snapshot.copy()
                if value is None:
                    del self.files[self.root / self.guide]
                else:
                    self.files[self.root / self.guide] = value
                self.assert_rejected(self.guide)

    def test_missing_shell_command_block(self):
        self.files[self.root / self.guide] = re.sub(
            r"^```(?:sh|bash)\s*\n.*?^```", "",
            self.files[self.root / self.guide], flags=re.M | re.S)
        self.assert_rejected("command")

    def test_public_template_is_required(self):
        self.files[self.root / self.guide] = self.files[self.root / self.guide].replace(
            self.template, "")
        self.assert_rejected("template")

    def test_s2_invocation_is_required(self):
        self.files[self.root / self.guide] = self.files[self.root / self.guide].replace(
            " ".join(self.s2_argv), "")
        self.assert_rejected("S2 command")

    def test_every_s2_invocation_has_exact_case_sensitive_argv(self):
        variants = [
            self.s2_argv + ["--stack", "examples/s2_solve/stack.json"],
            self.s2_argv + ["--materials", "examples/s2_solve/materials.json"],
            self.s2_argv + ["--extra"],
            self.s2_argv + ["--case", "examples/s2_solve/case.json"],
            ["chipcae-solve", "--Case", *self.s2_argv[2:]],
            [*self.s2_argv[:2], "examples/s2_solve/Case.json", *self.s2_argv[3:]],
            [*self.s2_argv[:4], "examples/s2_solve/Profile.json", *self.s2_argv[5:]],
            [*self.s2_argv[:6], "Run-s2"],
        ]
        for argv in variants:
            with self.subTest(argv=argv):
                self.files = self.snapshot.copy()
                # Keep the valid invocation too: no malformed duplicate may hide.
                self.files[self.root / self.guide] += "\n```sh\n" + shlex.join(argv) + "\n```\n"
                self.assert_rejected(repr(argv))

    def test_shell_quotes_comments_and_continuations(self):
        command = ('chipcae-solve --case "examples/s2_solve/case.json" \\\n'
                   "  --profile examples/s2_solve/profile.json --out 'run-s2' # example")
        self.files[self.root / self.guide] = self.files[self.root / self.guide].replace(
            " ".join(self.s2_argv), command)
        self.run_contract()

    def test_each_documented_file_and_command_input_must_exist(self):
        names = ("apps/chipcae-solve/README.md", self.fcbga_case, self.thermal_case,
                 self.fcbga_stack, self.fcbga_materials, self.s2_case,
                 self.s2_profile, self.s2_stack, self.s2_materials)
        for name in names:
            with self.subTest(path=name):
                self.files = self.snapshot.copy()
                del self.files[self.root / name]
                self.assert_rejected(name)
        for name in ("docs/examples/absent.md", "examples/s2_solve/Case.json"):
            with self.subTest(path=name):
                self.files = self.snapshot.copy()
                self.files[self.root / self.guide] += f"\nSee `{name}`.\n"
                self.assert_rejected(name)

    def test_case_references_resolve_relative_to_containing_case(self):
        case = self.object(self.s2_case)
        nested = "examples/s2_solve/nested/case.json"
        for kind in ("stack", "materials"):
            case[kind]["ref"] = f"../{kind}.json"
        inputs = self.run_contract(case_file=nested, case=case)
        self.assertEqual(inputs["stack_path"], self.root / self.s2_stack)
        self.assertEqual(inputs["materials_path"], self.root / self.s2_materials)
        for kind in ("stack", "materials"):
            with self.subTest(kind=kind):
                broken = json.loads(json.dumps(case))
                broken[kind]["ref"] = f"../missing-{kind}.json"
                self.assert_rejected(f"examples/s2_solve/missing-{kind}.json",
                                     case_file=nested, case=broken)

    def test_case_and_profile_schema_identifiers(self):
        for name in (self.fcbga_case, self.thermal_case, self.s2_case, self.s2_profile):
            with self.subTest(path=name):
                self.files = self.snapshot.copy()
                document = self.object(name)
                document["schema"] = "unsupported/0"
                self.put_object(name, document)
                self.assert_rejected(name, "schema")

    def test_profile_counts_are_integers_with_minima(self):
        for key, values in (("ranks", (0, -1, True, 1.0, "1", None)),
                            ("gpus", (-1, False, 0.0, "0", None))):
            for value in values:
                with self.subTest(key=key, value=value):
                    self.files = self.snapshot.copy()
                    profile = self.object(self.s2_profile)
                    profile[key] = value
                    self.put_object(self.s2_profile, profile)
                    self.assert_rejected(self.s2_profile, key, "integer")

    def test_json_documents_must_be_objects(self):
        for name in (self.s2_case, self.s2_profile, self.s2_stack, self.s2_materials):
            with self.subTest(path=name):
                self.files = self.snapshot.copy()
                self.put_object(name, [])
                self.assert_rejected(name, "object")

    def test_material_library_and_layers_are_nonempty_lists(self):
        for name, key in ((self.s2_materials, "materials"), (self.s2_stack, "layers")):
            for value in ([], {}, None):
                with self.subTest(path=name, value=value):
                    self.files = self.snapshot.copy()
                    document = self.object(name)
                    document[key] = value
                    self.put_object(name, document)
                    self.assert_rejected(self.s2_case, Path(name).name, key)

    def test_layer_and_region_material_ids_must_exist(self):
        for entity in ("layer", "region"):
            with self.subTest(entity=entity):
                self.files = self.snapshot.copy()
                stack = self.object(self.s2_stack)
                if entity == "layer":
                    stack["layers"][0]["material"] = "unknown-layer"
                else:
                    stack["layers"][0]["regions"] = [{"material": "unknown-region"}]
                self.put_object(self.s2_stack, stack)
                self.assert_rejected(f"unknown-{entity}")

    def test_referenced_material_ids_are_nonempty_strings(self):
        for entity in ("layer", "region"):
            for identifier in ("", None, 7):
                with self.subTest(entity=entity, identifier=identifier):
                    self.files = self.snapshot.copy()
                    stack = self.object(self.s2_stack)
                    if entity == "layer":
                        stack["layers"][0]["material"] = identifier
                    else:
                        stack["layers"][0]["regions"] = [{"material": identifier}]
                    self.put_object(self.s2_stack, stack)
                    self.assert_rejected("material")

    def test_stack_must_reference_at_least_one_material(self):
        stack = self.object(self.s2_stack)
        for layer in stack["layers"]:
            layer.pop("material", None)
        self.put_object(self.s2_stack, stack)
        self.assert_rejected("material")

    def test_referenced_temperature_arrays_are_nonempty_lists(self):
        for name in (self.fcbga_materials, self.s2_materials):
            for kind in ("elastic", "thermal_expansion"):
                for value in ([], {}, None):
                    with self.subTest(path=name, table=kind, value=value):
                        self.files = self.snapshot.copy()
                        library = self.object(name)
                        material = library["materials"][0]
                        material[kind]["table"]["temperatures"] = value
                        self.put_object(name, library)
                        self.assert_rejected(material["id"], kind, "temperatures")

    def test_s2_table_containers_are_required(self):
        for kind in ("elastic", "thermal_expansion"):
            for value in (None, [], {}):
                with self.subTest(table=kind, value=value):
                    self.files = self.snapshot.copy()
                    library = self.object(self.s2_materials)
                    material = library["materials"][0]
                    material[kind]["table"] = value
                    self.put_object(self.s2_materials, library)
                    self.assert_rejected(material["id"], kind)

    def test_fcbga_witness_is_stack_referenced_and_single_knot_means_one_node(self):
        stack = self.object(self.fcbga_stack)
        referenced = {"organic_eq", "sac305_ball_eq", "underfill", "silicon"}
        # The region-only silicon ID must participate in the witness search.
        self.assertEqual(stack["layers"][2]["regions"][0]["material"], "silicon")
        for nodes in (1, 2):
            with self.subTest(nodes=nodes):
                self.files = self.snapshot.copy()
                library = self.object(self.fcbga_materials)
                for material in library["materials"]:
                    if material["id"] not in referenced:
                        continue  # Unreferenced copper keeps its multi-knot tables.
                    for kind in ("elastic", "thermal_expansion"):
                        table = material[kind]["table"]
                        count = nodes if material["id"] == "silicon" and kind == "elastic" else 1
                        table["temperatures"] = table["temperatures"][:count]
                        for key, values in table["columns"].items():
                            table["columns"][key] = values[:count]
                self.put_object(self.fcbga_materials, library)
                if nodes == 1:
                    self.assert_rejected("multi-knot")
                else:
                    self.run_contract()

    def test_s2_referenced_tables_must_have_exactly_one_node(self):
        for kind in ("elastic", "thermal_expansion"):
            with self.subTest(table=kind):
                self.files = self.snapshot.copy()
                library = self.object(self.s2_materials)
                material = library["materials"][0]
                # Reuse existing illustrative nodes/columns; no physical-value oracle.
                source = self.object(self.fcbga_materials)["materials"][0]
                material[kind]["table"] = source[kind]["table"]
                self.put_object(self.s2_materials, library)
                self.assert_rejected(material["id"], kind, "single-knot")

    def test_s2_required_columns_match_temperature_lengths(self):
        for kind, columns in (("elastic", ("E", "nu")), ("thermal_expansion", ("alpha",))):
            for column in columns:
                for size in (None, 0, 2):
                    with self.subTest(table=kind, column=column, size=size):
                        self.files = self.snapshot.copy()
                        library = self.object(self.s2_materials)
                        material = library["materials"][0]
                        values = material[kind]["table"]["columns"]
                        if size is None:
                            del values[column]
                        else:
                            values[column] = values[column] * size
                        self.put_object(self.s2_materials, library)
                        self.assert_rejected(material["id"], kind, column)

    def test_thermal_and_fcbga_resolve_to_same_files(self):
        for kind, source in (("stack", self.fcbga_stack), ("materials", self.fcbga_materials)):
            with self.subTest(kind=kind):
                self.files = self.snapshot.copy()
                duplicate = f"schema/examples/duplicate-{kind}.json"
                self.files[self.root / duplicate] = self.files[self.root / source]
                case = self.object(self.thermal_case)
                case[kind]["ref"] = f"duplicate-{kind}.json"
                self.put_object(self.thermal_case, case)
                self.assert_rejected(f"same FCBGA {kind}", duplicate)

    def test_thermal_referenced_conductivity_is_positive_and_finite(self):
        for value in (None, 0, -1, True, float("inf"), float("nan")):
            with self.subTest(conductivity=value):
                self.files = self.snapshot.copy()
                library = self.object(self.fcbga_materials)
                material = library["materials"][0]
                if value is None:
                    del material["conductivity"]
                else:
                    material["conductivity"] = value
                self.put_object(self.fcbga_materials, library)
                self.assert_rejected(self.thermal_case, material["id"], "conductivity")

    def test_structural_contract_does_not_prescribe_natural_language(self):
        text = self.files[self.root / self.guide]
        blocks = re.findall(r"^```(?:sh|bash)\s*\n.*?^```", text, re.M | re.S)
        references = ("apps/chipcae-solve/README.md", self.fcbga_case, self.thermal_case,
                      self.fcbga_stack, self.fcbga_materials, self.s2_case,
                      self.s2_profile, self.s2_stack, self.s2_materials)
        self.files[self.root / self.guide] = "\n\n".join(
            ["# Sample input references", *references, *blocks])
        self.run_contract()

    def test_repeated_real_contract_checks_leave_sample_bytes_unchanged(self):
        def hashes():
            return {path: hashlib.sha256(path.read_bytes()).hexdigest()
                    for path in self.snapshot if path.suffix == ".json"}

        before = hashes()
        first = check(self.root)
        self.assertEqual(hashes(), before)
        second = check(self.root)
        self.assertEqual(first, second)
        self.assertEqual(hashes(), before)


if __name__ == "__main__":
    try:
        root = Path(sys.argv[1]).resolve()
        check(root)
    except (AssertionError, KeyError, ValueError, OSError, IndexError, TypeError) as error:
        sys.exit(f"sampledocs contract: {error}")
    ContractAcceptance.root = root
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(ContractAcceptance)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)
