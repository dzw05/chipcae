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
    require(case.get("schema") == "chipcae.case/1.0",
            f"{case_file}: expected case schema chipcae.case/1.0")
    inputs = {}
    for kind in ("stack", "materials"):
        reference = case.get(kind)
        require(isinstance(reference, dict), f"{case_file}: missing {kind} reference")
        ref = reference.get("ref")
        require(isinstance(ref, str) and ref, f"{case_file}: invalid {kind} ref")
        require(not Path(ref).is_absolute(), f"{case_file}: {kind} ref must be relative: {ref}")
        inputs[f"{kind}_path"] = (case_file.parent / ref).resolve()
        inputs[kind] = read_object(inputs[f"{kind}_path"])
    inputs["referenced_materials"] = check_material_references(
        inputs["stack"], inputs["materials"],
        f"{case_file}: {case['stack']['ref']}",
        f"{case_file}: {case['materials']['ref']}")
    return inputs


def check_material_references(stack, library, stack_label, label):
    """Validate parsed containers and collect both layer and region IDs."""
    materials = library.get("materials")
    require(isinstance(materials, list) and materials, f"{label}: empty materials")
    material_ids = set()
    for material in materials:
        require(isinstance(material, dict), f"{label}: material must be an object")
        identifier = material.get("id")
        require(isinstance(identifier, str) and identifier.strip(),
                f"{label}: material id must be a nonempty string: {identifier!r}")
        require(identifier not in material_ids, f"{label}: duplicate material id: {identifier!r}")
        material_ids.add(identifier)
    layers = stack.get("layers")
    require(isinstance(layers, list) and layers,
            f"{stack_label}: layers must be a nonempty list")
    referenced = set()
    for layer in layers:
        require(isinstance(layer, dict), f"{stack_label}: layer must be an object")
        regions = layer.get("regions", [])
        require(isinstance(regions, list), f"{stack_label}: regions must be a list")
        for entity in [layer] + regions:
            require(isinstance(entity, dict), f"{stack_label}: region must be an object")
            if "material" not in entity:
                continue
            identifier = entity.get("material")
            require(isinstance(identifier, str) and identifier.strip(),
                    f"{stack_label}: material reference must be a nonempty string: {identifier!r}")
            referenced.add(identifier)
    require(referenced, f"{stack_label}: no referenced material ids")
    require(referenced <= material_ids,
            f"{label}: missing referenced material ids: {sorted(referenced - material_ids)!r}")
    return referenced


def shell_commands(text):
    blocks = re.findall(r"^```(?:sh|bash)\s*\n(.*?)^```", text, re.M | re.S)
    require(blocks, "guide must contain fenced sh/bash commands")
    commands = []
    for block in blocks:
        for line in block.replace("\\\n", " ").splitlines():
            argv = shlex.split(line, comments=True)
            if argv:
                commands.append(argv)
    return commands


def check_commands(commands):
    """Check exact argv before attempting to read any command inputs."""
    s2 = ["chipcae-solve", "--case", "examples/s2_solve/case.json",
          "--profile", "examples/s2_solve/profile.json", "--out", "run-s2"]
    # Discover solver invocations, including case/path aliases; acceptance stays exact.
    candidates = [argv for argv in commands
                  if any(token.casefold().split("/")[-1] == "chipcae-solve" for token in argv)
                  and any("s2_solve" in token.casefold().split("/") for token in argv)]
    require(candidates, f"missing S2 command: {s2!r}")
    for argv in candidates:
        require(argv == s2, f"S2 command must equal {s2!r}; found {argv!r}")
    template = ["chipcae-solve", "--case", "case.json",
                "--profile", "profile.json", "--out", "run_dir"]
    require(template in commands, f"missing public command template: {template!r}")
    inputs = []
    for argv in commands:
        if argv[0] == "chipcae-solve":
            require(len(argv) == 7 and argv[1::2] == ["--case", "--profile", "--out"],
                    f"solver command must use the public three-flag signature: {argv!r}")
            if argv == template:
                continue
            inputs.append((argv[2], argv[4]))
    return inputs


def check_profile(profile, profile_schema, profile_file):
    require(profile.get("schema") == "chipcae.run_profile/1.0",
            f"{profile_file}: expected run-profile schema chipcae.run_profile/1.0")
    require(profile.get("backend") in profile_schema["properties"]["backend"]["enum"],
            f"{profile_file}: invalid backend")
    for key, minimum in (("ranks", 1), ("gpus", 0)):
        require(type(profile.get(key)) is int and profile[key] >= minimum,
                f"{profile_file}: {key} must be an integer >= {minimum}")


def check_documented_references(root, text):
    required_paths = {
        "apps/chipcae-solve/README.md",
        "schema/examples/fcbga_demo.case.json",
        "schema/examples/thermal.case.json",
        "examples/s2_solve/case.json", "examples/s2_solve/profile.json",
    }
    # Scan explicit prose references in the guide's current top-level directories.
    # Case-relative inputs are checked separately; they need not be listed in prose.
    documented = set(re.findall(
        r"(?<![\w/])(?:apps|schema|examples|docs|tests)/[\w./-]+\.(?:json|md)\b", text))
    require(required_paths <= documented,
            f"guide omits required paths: {sorted(required_paths - documented)}")
    for path in sorted(documented):
        require((root / path).is_file(), f"missing documented file: {path}")


def classify_table(table, label):
    require(isinstance(table, dict), f"{label}: table must be an object")
    temperatures = table.get("temperatures")
    require(isinstance(temperatures, list) and temperatures,
            f"{label}: temperatures must be a nonempty list")
    return "single-knot" if len(temperatures) == 1 else "multi-knot"


def check_tables(library, referenced, material_file, single_knot=False):
    """Inspect referenced tables structurally, without judging physical values."""
    multi_knot = []
    for material in library["materials"]:
        if material["id"] not in referenced:
            continue
        for kind, required_columns in (("elastic", ("E", "nu")),
                                       ("thermal_expansion", ("alpha",))):
            label = f"{material_file}: material {material['id']} {kind}"
            model = material.get(kind)
            require(isinstance(model, dict), f"{label}: expected a model object")
            table = model.get("table")
            classification = classify_table(table, label)
            if classification == "multi-knot":
                multi_knot.append((material["id"], kind))
            if single_knot:
                require(classification == "single-knot", f"{label}: expected a single-knot table")
                columns = table.get("columns")
                require(isinstance(columns, dict), f"{label}: columns must be an object")
                for key in required_columns:
                    values = columns.get(key)
                    require(isinstance(values, list) and len(values) == len(table["temperatures"]),
                            f"{label}: column {key} must match temperatures length")
    return multi_knot


def check(root):
    guide = root / "docs/examples/sample-readiness.md"
    require(guide.is_file(), "missing guide: docs/examples/sample-readiness.md")
    text = guide.read_text(encoding="utf-8")
    require(text.strip(), "empty guide: docs/examples/sample-readiness.md")

    commands = check_commands(shell_commands(text))
    check_documented_references(root, text)
    case_inputs = {}
    for case_path in ("schema/examples/fcbga_demo.case.json",
                      "schema/examples/thermal.case.json", "examples/s2_solve/case.json"):
        case_file = root / case_path
        case_inputs[case_path] = check_case(case_file, read_object(case_file))
    for case_path, profile_path in commands:
        profile_file = root / profile_path
        check_profile(read_object(profile_file),
                      read_object(root / "schema/run-profile-1.0.schema.json"), profile_file)
        if case_path not in case_inputs:
            case_file = root / case_path
            case_inputs[case_path] = check_case(case_file, read_object(case_file))

    fcbga = case_inputs["schema/examples/fcbga_demo.case.json"]
    referenced = fcbga["referenced_materials"]
    multi_knot = check_tables(fcbga["materials"], referenced, fcbga["materials_path"])
    require(multi_knot,
            "cited FCBGA stack must reference at least one multi-knot table; "
            f"referenced material ids: {sorted(referenced)!r}")
    thermal = case_inputs["schema/examples/thermal.case.json"]
    for kind in ("stack", "materials"):
        require(thermal[f"{kind}_path"] == fcbga[f"{kind}_path"],
                f"thermal sample must reference the same FCBGA {kind}: "
                f"{thermal[f'{kind}_path']} != {fcbga[f'{kind}_path']}")
    for material in thermal["materials"]["materials"]:
        if material["id"] not in thermal["referenced_materials"]:
            continue
        conductivity = material.get("conductivity")
        require(type(conductivity) in (int, float)
                and math.isfinite(conductivity) and conductivity > 0,
                f"schema/examples/thermal.case.json: {material['id']} "
                "must supply positive finite conductivity")
    s2 = case_inputs["examples/s2_solve/case.json"]
    check_tables(s2["materials"], s2["referenced_materials"],
                 s2["materials_path"], single_knot=True)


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
                         "tests/solve/o3-sample-run.md",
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
            ["env", *self.s2_argv],
            ["Chipcae-solve", *self.s2_argv[1:]],
            ["./chipcae-solve", *self.s2_argv[1:]],
            self.s2_argv + ["--stack", "examples/s2_solve/stack.json"],
            self.s2_argv + ["--materials", "examples/s2_solve/materials.json"],
            self.s2_argv + ["--extra"],
            self.s2_argv + ["--case", "examples/s2_solve/case.json"],
            ["chipcae-solve", "--Case", *self.s2_argv[2:]],
            [*self.s2_argv[:2], "examples/s2_solve/Case.json", *self.s2_argv[3:]],
            [*self.s2_argv[:4], "examples/s2_solve/Profile.json", *self.s2_argv[5:]],
            [*self.s2_argv[:6], "Run-s2"],
            ["chipcae-solve", "--case", "./examples/s2_solve/case.json",
             "--profile", "./examples/s2_solve/profile.json", "--out", "run-s2"],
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

    def test_unrelated_shell_commands_are_not_s2_invocations(self):
        self.files[self.root / self.guide] += (
            "\n```sh\nprintf '%s\\n' examples/s2_solve\n```\n")
        self.run_contract()

    def test_each_documented_file_and_command_input_must_exist(self):
        names = ("apps/chipcae-solve/README.md", "tests/solve/o3-sample-run.md",
                 self.fcbga_case, self.thermal_case,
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

    def test_profile_counts_accept_integer_minima(self):
        profile = self.object(self.s2_profile)
        profile.update(ranks=1, gpus=0)
        self.put_object(self.s2_profile, profile)
        self.run_contract()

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
        check(self.root)
        self.assertEqual(hashes(), before)
        check(self.root)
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
