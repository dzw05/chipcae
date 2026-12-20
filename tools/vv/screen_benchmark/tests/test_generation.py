# SPDX-License-Identifier: Apache-2.0
import copy
import hashlib
import json
import math
import struct
from collections import Counter
from fractions import Fraction
from support import Acceptance, fixture


class Generation(Acceptance):
    def test_zero_power_empty_spots_and_empty_refinement_preserve_geometry(self):
        case = fixture("synthetic.json")
        for die in case["dies"]:
            die["power_W"] = 0
        case["spots"] = []
        case["refinements"] = []
        result = self.call("normalize", case)
        self.assertEqual(result["dies"], case["dies"])
        self.assertEqual(result["layers"], case["layers"])
        self.assertEqual(result["axes_m"], case["axes_m"])
        self.assertEqual(result["spots"], [])
        self.assertEqual(result["refinements"], [])

    def test_seed_reproduces_input_bytes_and_twenty_versions(self):
        payload = {"seed": 1218, "suite": "interactive"}
        first = self.call("generate", payload)
        frozen = {p.name: p.read_bytes() for p in self.output.glob("*.json")}
        self.assertTrue(frozen, "Generator must persist replayable input files")
        second = self.call("generate", payload)
        self.assertEqual(frozen, {p.name: p.read_bytes() for p in self.output.glob("*.json")})
        self.assertEqual(first, second)
        versions = first["versions"]
        self.assertEqual(len(versions), 20)
        self.assertEqual(Counter(v["edit"] for v in versions),
                         {"initial": 1, "power": 7, "source_move": 5, "cooling": 3, "joint": 4})
        self.assertEqual(len({v["id"] for v in versions}), 20)
        for index, version in enumerate(versions):
            self.assertEqual(version["parent"], versions[index-1]["id"] if index else None)
            for field in ("expected_dependencies", "representation", "mesh", "operator", "pc", "budget"):
                self.assertIn(field, version)
        self.assertNotEqual(first, self.call("generate", {"seed": 1219, "suite": "interactive"}))

    def test_branch_undo_redo_reopen_are_separate_from_twenty_versions(self):
        result = self.call("generate", {"seed": 1218, "suite": "interactive"})
        scenarios = result["scenarios"]
        self.assertEqual(set(scenarios), {"branch_from_middle", "undo_redo", "reopen"})
        middle = result["versions"][9]["id"]
        self.assertEqual(scenarios["branch_from_middle"][0]["parent"], middle)
        undo, redo = scenarios["undo_redo"]
        self.assertEqual(redo["physical_input"], result["versions"][-1]["physical_input"])
        self.assertNotEqual(undo["physical_input"], redo["physical_input"])
        self.assertEqual(scenarios["reopen"]["physical_input"], redo["physical_input"])

    def test_required_adversarial_edits_and_terminal_commutation(self):
        result = self.call("generate", {"seed": 1218, "suite": "interactive"})
        cases = result["special_cases"]
        self.assertGreaterEqual(set(cases), {"axes_same_cell_count", "convection", "copper",
                                            "zero_power", "reactivation"})
        old, new = cases["axes_same_cell_count"]
        self.assertEqual(math.prod(old["shape"]), math.prod(new["shape"]))
        self.assertNotEqual(old["axes_m"], new["axes_m"])
        self.assertEqual(sum(d["power_W"] for d in cases["zero_power"]["dies"]), 0)
        self.assertGreater(sum(d["power_W"] for d in cases["reactivation"]["dies"]), 0)
        a, b = result["commuting_paths"]
        self.assertEqual([v["edit"] for v in a], ["copper", "source_move"])
        self.assertEqual([v["edit"] for v in b], ["source_move", "copper"])
        self.assertEqual(a[-1]["physical_input"], b[-1]["physical_input"])

    def test_non_square_all_cells_and_inverse_permutations(self):
        vector = fixture("non_square.json")
        result = self.call("index_maps", vector)
        forward, reverse = result["prototype_to_canonical"], result["canonical_to_prototype"]
        self.assertEqual(forward, vector["prototype_to_canonical"])
        self.assertEqual(reverse, vector["canonical_to_prototype"])
        self.assertEqual(sorted(forward), list(range(24)))
        self.assertEqual(sorted(reverse), list(range(24)))
        for j in range(3):
            for i in range(2):
                for k in range(4):
                    canonical = (j * 2 + i) * 4 + k
                    prototype = (i * 3 + j) * 4 + k
                    self.assertEqual(forward[prototype], canonical)
                    self.assertEqual(reverse[canonical], prototype)
                    self.assertEqual(reverse[forward[prototype]], prototype)

    def test_integer_geometry_independent_volume_power_and_moments(self):
        facts = fixture("thermal_facts.json")["rational_integration"]
        result = self.call("integrate", facts)
        self.assertEqual(Fraction(result["volume_m3"]), Fraction(1, 8))
        self.assertEqual(Fraction(result["power_W"]), Fraction(3, 2))
        self.assertEqual([Fraction(v) for v in result["moment_Wm"]], [Fraction(3, 8)] * 3)

    def test_utf8_sort_preserves_physical_orders_and_case_sensitive_ids(self):
        case = fixture("synthetic.json")
        case["materials"] += [{"id": name, "k_diag_W_mK": [1, 1, 1]} for name in ("é", "Z", "a")]
        case["connections"] = [{"id": "z", "start": "bottom", "end": "top"},
                               {"id": "a", "start": "bottom", "end": "top"}]
        result = self.call("normalize", case)
        self.assertEqual([m["id"] for m in result["materials"]], ["Z", "a", "base", "é"])
        self.assertEqual(result["layers"], case["layers"])
        self.assertEqual(result["connections"], case["connections"])
        self.assertEqual({d["id"] for d in result["dies"]}, {"Die-a", "die-a"})

    def test_canonical_and_raw_digest_are_independently_recomputed(self):
        raw = b'{ "b":2, "a":1 }\n'
        result = self.call("digests", {"raw_utf8": raw.decode(), "canonical_version": "sorted-json/1"})
        self.assertEqual(result["raw_sha256"], hashlib.sha256(raw).hexdigest())
        self.assertEqual(result["canonical_sha256"], hashlib.sha256(b'{"a":1,"b":2}').hexdigest())
        self.assertNotEqual(result["raw_sha256"], result["canonical_sha256"])

    def test_binary64_roundtrip_preserves_bits_including_negative_zero(self):
        bits = [0, 0x8000000000000000, 1, 0x0010000000000000, 0x3ff0000000000001,
                0x7fefffffffffffff, 0xbff0000000000001]
        values = [struct.unpack(">d", struct.pack(">Q", bit))[0] for bit in bits]
        result = self.call("roundtrip", {"values": values})
        self.assertEqual([struct.unpack(">Q", struct.pack(">d", v))[0] for v in result["values"]], bits)


def batch_test(count, group):
    def test(self):
        result = self.call("generate", {"seed": 1218, "suite": "batch", "count": count, "group": group})
        candidates = result["candidates"]
        self.assertEqual(len(candidates), count)
        self.assertEqual(len({v["id"] for v in candidates}), count)
        operators = {v["operator_identity"] for v in candidates}
        if group == "same_operator":
            self.assertEqual(len(operators), 1)
        elif group == "changed_operator":
            self.assertEqual(len(operators), count)
        else:
            self.assertGreater(len(operators), 1)
            self.assertLess(len(operators), count)
    return test


for _count in (32, 64):
    for _group in ("same_operator", "changed_operator", "mixed"):
        setattr(Generation, f"test_batch_{_count}_{_group}", batch_test(_count, _group))


def invalid_test(kind):
    def test(self):
        case = fixture("synthetic.json")
        if kind == "empty":
            case = {}
        elif kind.startswith("missing_"):
            del case[kind.removeprefix("missing_")]
        elif kind.startswith("empty_"):
            case[kind.removeprefix("empty_")] = []
        elif kind == "duplicate_id":
            case["dies"].append(copy.deepcopy(case["dies"][0]))
        elif kind == "bad_reference":
            case["dies"][0]["layer"] = "absent"
        elif kind == "negative_volume":
            case["dies"][0]["box"][3] = -1
        elif kind in ("nan", "inf"):
            case["dies"][0]["power_W"] = float(kind)
        elif kind == "overflow":
            case["shape"] = [2**62, 4, 4]
        elif kind == "fractional_dimension":
            case["shape"] = [2.5, 3, 4]
        elif kind == "unknown_schema":
            case["schema"] = "screen/1"
        elif kind == "unknown_key":
            case["undeclared"] = 1
        elif kind == "enum_case":
            case["boundary"]["lateral"] = "Adiabatic"
        elif kind == "duplicate_key":
            self.require_rejection("parse_case", {"raw_utf8": '{"schema":"screen-benchmark-case/1","id":"a","id":"b"}'})
            return
        self.require_rejection("validate_case", case)
    return test


for _kind in ("empty", "missing_dies", "missing_layers", "missing_materials", "missing_boundary",
              "empty_dies", "empty_layers", "empty_materials", "duplicate_id", "bad_reference", "negative_volume", "nan", "inf", "overflow",
              "fractional_dimension", "unknown_schema", "unknown_key", "enum_case", "duplicate_key"):
    setattr(Generation, f"test_reject_{_kind}_before_allocation", invalid_test(_kind))


class BuildIntegration(Acceptance):
    def test_parent_inclusion_registers_exactly_one_test_with_required_properties(self):
        import subprocess
        from support import ROOT
        parent = self.output / "parent"
        parent.mkdir()
        (parent / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.24)\n'
            'project(benchmark_parent LANGUAGES CXX)\n'
            'enable_testing()\n'
            'add_subdirectory("${BENCHMARK_SOURCE}" benchmark)\n')
        binary = self.output / "binary"
        configured = subprocess.run(["cmake", "-S", str(parent), "-B", str(binary),
                                     f"-DBENCHMARK_SOURCE={ROOT}", "-DCHIPCAE_BUILD_TESTS=ON"],
                                    capture_output=True, text=True)
        self.assertEqual(configured.returncode, 0, configured.stdout + configured.stderr)
        listed = subprocess.run(["ctest", "--test-dir", str(binary), "--show-only=json-v1"],
                                capture_output=True, text=True)
        self.assertEqual(listed.returncode, 0, listed.stdout + listed.stderr)
        tests = json.loads(listed.stdout)["tests"]
        self.assertEqual([test["name"] for test in tests], ["screen_vv_benchmark"])
        properties = {p["name"]: p["value"] for p in tests[0]["properties"]}
        self.assertEqual(properties["TIMEOUT"], 300)
        self.assertEqual(set(properties["LABELS"]), {"screen", "INT", "numerical"})

    def test_requested_missing_production_dependency_must_fail_configuration(self):
        import subprocess
        from support import ROOT
        configured = subprocess.run([
            "cmake", "-S", str(ROOT), "-B", str(self.output / "missing-build"),
            "-DCHIPCAE_BUILD_TESTS=ON", "-DSCREEN_BENCHMARK_BACKEND=structured",
            f"-DSCREEN_BENCHMARK_ACCEPTED_BACKEND_ROOT={self.output / 'absent'}"],
            capture_output=True, text=True)
        self.assertNotEqual(configured.returncode, 0,
                            "Requested missing production backend was silently ignored:\n" +
                            configured.stdout + configured.stderr)
        self.assertIn("accepted production backend", (configured.stdout + configured.stderr).lower())
