"""Opening acceptance: real CLI outputs and independent source IDs.

--generate creates the CTest fixture even when opening assertions are still red.
It checks execution infrastructure; the consumer tests own feature assertions.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(os.environ.get("CHIPCAE_SOURCE_DIR", Path(__file__).resolve().parents[3]))
DATA = ROOT / "tests/integration/ecad/data"
BASE = {"FR4": "core_eq", "copper": "cu", "SOLDERMASK": "mask_eq"}
ENABLED = {**BASE, "soldermask_opening": "air_opening_reg"}
ARTIFACTS = ("stack.json", "board.polyset", "import_layers.json", "import_report.json",
             "defects.json", "import_report.csv")
NOTICE = "solder mask modeled as patterned layer with openings: "
FULL = "solder mask modeled as full-coverage homogenized layer: "
# The generated boards carry no Layer/@side TOP/BOTTOM mark, so single-board IPC import keeps the
# source order and, after a successful import only, appends the shared ORIENTATION_UNVERIFIED
# warning line to stderr. The soldermask notices before it are unchanged.
ORIENTATION_WARNING = ("Warning: ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=<unnamed> "
                       "layers=F.Mask:MISSING,F.Cu:MISSING,Core:MISSING,B.Cu:MISSING,B.Mask:MISSING; "
                       "source order kept, not valid for formal (RB1) acceptance\n")


def executable():
    value = os.environ.get("CHIPCAE_IMPORT_EXE")
    if not value or not Path(value).is_file() or not os.access(value, os.X_OK):
        raise RuntimeError("CHIPCAE_IMPORT_EXE must name an executable importer")
    return str(Path(value).resolve())


def pad(refs=("C",), x=5, y=5, labels=("F1",), with_padstack=True):
    attr = ' padstackDefRef="PS"' if with_padstack else ""
    lines = [f"<Pad{attr}>", f'<Location x="{x:.12g}" y="{y:.12g}"/>']
    for ref, label in zip(refs, labels):
        tag = "UserPrimitiveRef" if ref == "USER" else "StandardPrimitiveRef"
        lines.append(f'<{tag} id="{ref}"/><!-- {label} -->')
    return "\n".join([*lines, "</Pad>"])


def board(front=None, back="", radius_um=100, late="", mask_material="SOLDERMASK"):
    """Self-authored five-layer, 10 x 10 mm board; each SPR has its own line."""
    if front is None:
        front = pad()
    layers = (("F.Mask", "SOLDERMASK", "0.010", mask_material),
              ("F.Cu", "CONDUCTOR", "0.035", "copper"),
              ("Core", "DIELCORE", "1.6", "FR4"),
              ("B.Cu", "CONDUCTOR", "0.035", "copper"),
              ("B.Mask", "SOLDERMASK", "0.010", mask_material))
    lines = ['<IPC-2581>', '<CadHeader units="MILLIMETER"/>', '<DictionaryStandard>',
             f'<EntryStandard id="C"><Circle diameter="{2 * radius_um / 1000:.12g}"/></EntryStandard>',
             '<EntryStandard id="O"><Oval width="0.2" height="0.1"/></EntryStandard>',
             '</DictionaryStandard>', '<CadData>']
    lines += [f'<Layer name="{n}" layerFunction="{f}"/>' for n, f, _, _ in layers]
    lines.append('<Stackup><StackupGroup>')
    lines += [f'<StackupLayer layerOrGroupRef="{n}" thickness="{t}" matDes="{m}"/>'
              for n, _, t, m in layers]
    lines += ['</StackupGroup></Stackup>', '<Step name="board">', '<Datum x="0" y="0"/>',
              '<Profile><Polygon><PolyBegin x="0" y="0"/>',
              '<PolyStepSegment x="10" y="0"/><PolyStepSegment x="10" y="10"/>',
              '<PolyStepSegment x="0" y="10"/></Polygon></Profile>',
              '<LayerFeature layerRef="F.Mask"><Set>', front, '</Set></LayerFeature>',
              '<LayerFeature layerRef="F.Cu"><Set>',
              pad(x=1, y=1, labels=("copper-front",)), '</Set></LayerFeature>',
              '<LayerFeature layerRef="B.Cu"><Set>',
              pad(x=9, y=9, labels=("copper-back",)), '</Set></LayerFeature>',
              '<LayerFeature layerRef="B.Mask"><Set>', back, '</Set></LayerFeature>',
              late, '</Step></CadData></IPC-2581>']
    return "\n".join(lines) + "\n"


def source_ids(xml, labels):
    # Expected IDs come from explicitly named source references, never the report.
    result = []
    for label in labels:
        hits = [i for i, line in enumerate(xml.splitlines(), 1) if f"<!-- {label} -->" in line]
        if len(hits) != 1:
            raise AssertionError(f"source marker {label}: expected one line, got {hits}")
        result.append(f"board/StandardPrimitiveRef/{hits[0]}")
    return result


def invoke(exe, source, out, mapping=ENABLED, accept=True):
    out.mkdir(parents=True)
    (out / "map.json").write_text(mapping if isinstance(mapping, str) else json.dumps(mapping),
                                  encoding="utf-8")
    command = [exe, str(source), "-o", str(out / "stack.json"), "--polyset",
               str(out / "board.polyset"), "--report", str(out / "defects.json"),
               "--material-map", str(out / "map.json")]
    if accept:
        command.append("--accept-b-tier")
    p = subprocess.run(command, capture_output=True, timeout=45)
    (out / "stderr.txt").write_bytes(p.stderr)
    (out / "exit.txt").write_text(str(p.returncode), encoding="utf-8")
    if p.returncode < 0:
        raise RuntimeError(f"importer terminated by signal: {p.returncode}: {p.stderr!r}")
    return out


def document(out, name):
    return json.loads((out / name).read_bytes())


def opening_file(out):
    return next(out / layer["copper"]["polygons"]["file"]
                for layer in document(out, "stack.json")["layers"]
                if layer.get("copper", {}).get("role") == "opening")


def products(out):
    return {name: (out / name).read_bytes() if (out / name).exists() else None
            for name in ARTIFACTS}


def polyset(path):
    """Independent reader for public CCPOLY01 framing, preserving layer order."""
    data = path.read_bytes()
    if data[:8] != b"CCPOLY01":
        raise AssertionError("missing CCPOLY01 magic")
    dbu, count = struct.unpack_from("<dI", data, 8)
    offset, layers = 20, {}
    for _ in range(count):
        size, = struct.unpack_from("<I", data, offset)
        offset += 4
        name = data[offset:offset + size].decode("utf-8")
        offset += size
        rings, = struct.unpack_from("<I", data, offset)
        offset += 4
        indices = struct.unpack_from(f"<{rings + 1}q", data, offset)
        offset += 8 * (rings + 1)
        coords = struct.unpack_from(f"<{2 * indices[-1]}q", data, offset)
        offset += 16 * indices[-1]
        if name in layers:
            raise AssertionError(f"duplicate polyset layer {name}")
        points = list(zip(coords[::2], coords[1::2]))
        layers[name] = [points[a:b] for a, b in zip(indices, indices[1:])]
    if offset != len(data):
        raise AssertionError("trailing polyset bytes")
    return dbu, layers


def generate(directory, exe):
    directory.mkdir(parents=True, exist_ok=True)
    cases = []

    def add(name, xml, circles=(), labels=(), mode="union", mapping=ENABLED):
        source = directory / f"{name}.xml"
        source.write_text(xml, encoding="utf-8")
        invoke(exe, source, directory / name, mapping)
        cases.append({"name": name, "circles": circles, "mode": mode,
                      "removed_ids": source_ids(xml, labels)})
        return source

    single = board()
    source = add("single", single, [(5, 5, .1)], ("F1",))
    invoke(exe, source, directory / "single-disabled", BASE)
    invoke(exe, source, directory / "single-unconfirmed", ENABLED, False)
    add("half", board(pad(x=0)), [(0, 5, .1)], ("F1",), "half")
    add("outside", board(pad(x=-1)), labels=())
    add("no-pad", board(""))
    add("no-padstack", board(pad(with_padstack=False)))
    add("unsupported", board(pad(("O", "missing", "USER"), labels=("oval", "missing", "user"))))
    add("contour", board('<Contour><Polygon><PolyBegin x="4" y="4"/>'
                         '<PolyStepSegment x="6" y="4"/><PolyStepSegment x="5" y="6"/>'
                         '</Polygon></Contour>'))
    late = '<DictionaryStandard><EntryStandard id="later"><Circle diameter="0.2"/>' \
           '</EntryStandard></DictionaryStandard>'
    add("forward", board(pad(("later",), labels=("forward",)), late=late))
    add("mixed", board(pad(("C", "O", "missing"), labels=("circle", "oval", "missing"))),
        [(5, 5, .1)], ("circle",))
    add("multi-circle-pad", board(pad(("C", "C"), labels=("F1", "F2"))),
        [(5, 5, .1)], ("F1", "F2"))
    add("two-faces", board(back=pad(x=7, labels=("B1",))), [(5, 5, .1)], ("F1", "B1"))
    one_face = {k: v for k, v in ENABLED.items() if k != "SOLDERMASK"}
    add("one-face", board(back=pad(x=7, labels=("B1",))), [(5, 5, .1)], ("F1",),
        mapping={**one_face, "layer:F.Mask": "mask_eq"})
    # Surviving B.Mask SPR must not be removed by an enabled F.Mask.
    add("no-restore", single, mapping={k: v for k, v in ENABLED.items() if k != "SOLDERMASK"})
    add("unknown-fill", single, [(5, 5, .1)], ("F1",),
        mapping={**BASE, "soldermask_opening": "valid_unregistered_fill"})
    add("invalid-fill", single, mapping={**BASE, "soldermask_opening": "bad/id"})
    add("empty-fill", single, mapping={**BASE, "soldermask_opening": ""})
    add("invalid-mask", single, mapping={**ENABLED, "SOLDERMASK": "mask_plain"})
    duplicate = json.dumps(BASE)[:-1] + ',"soldermask_opening":"first_fill",' \
                '"soldermask_opening":"air_opening_reg"}'
    add("duplicate-key", single, [(5, 5, .1)], ("F1",), mapping=duplicate)
    add("reserved-source", board(mask_material="soldermask_opening"), mapping=ENABLED)
    unequal = board(pad(labels=("F1",)) + "\n" + pad(("R",), x=5.2, labels=("F2",)))
    unequal = unequal.replace('</DictionaryStandard>',
        '<EntryStandard id="R"><Circle diameter="0.4"/></EntryStandard></DictionaryStandard>', 1)
    add("unequal-radii", unequal, [(5, 5, .1), (5.2, 5, .2)], ("F1", "F2"))
    for radius in (10, 100, 1000):
        for ratio in (0, 1, 1.5, 2, 3):
            r = radius / 1000
            distance = ratio * r
            circles = [(3, 5, r), (3 + distance, 5, r)]
            front = pad(x=3, labels=("F1",)) + "\n" + pad(x=3 + distance, labels=("F2",))
            add(f"scan-{radius}-{ratio:g}", board(front, radius_um=radius), circles, ("F1", "F2"))
    add("back-only", board("", back="\n\n" + pad(x=7, labels=("B1",))),
        mapping={**BASE, "soldermask_opening": "other_fill"})
    add("fine-center", board(pad(x=3.00005)), [(3.00005, 5, .1)], ("F1",))
    for side, x in (("left", .0004), ("right", 10.0004)):
        xml = board(pad(x=x))
        start, end = xml.index('<Profile>'), xml.index('</Profile>')
        profile = xml[start:end].replace('x="0"', 'x="0.0004"').replace('x="10"', 'x="10.0004"')
        add(f"fine-profile-{side}", xml[:start] + profile + xml[end:], labels=("F1",))
        clockwise = ('<Profile><Polygon><PolyBegin x="0.0004" y="0"/>\n'
                     '<PolyStepSegment x="0.0004" y="10"/>'
                     '<PolyStepSegment x="10.0004" y="10"/>\n'
                     '<PolyStepSegment x="10.0004" y="0"/></Polygon>')
        add(f"fine-profile-{side}-clockwise", xml[:start] + clockwise + xml[end:], labels=("F1",))
    for other in ("O", "HUGE", "missing"):
        for reverse in (False, True):
            refs = (other, "C") if reverse else ("C", other)
            labels = ("other", "circle") if reverse else ("circle", "other")
            xml = board(pad(refs, labels=labels))
            xml = xml.replace(f'<!-- {labels[0]} -->\n', f'<!-- {labels[0]} -->')
            xml = xml.replace('</DictionaryStandard>',
                              '<EntryStandard id="HUGE"><Circle diameter="1e300"/>'
                              '</EntryStandard></DictionaryStandard>', 1)
            add(f"same-line-{other}" + ("-reversed" if reverse else ""), xml, [(5, 5, .1)])
    xml = board(pad(("C", "O", "C", "missing"),
                    labels=("circle", "oval", "circle2", "missing")))
    for label in ("circle", "oval", "circle2"):
        xml = xml.replace(f'<!-- {label} -->\n', f'<!-- {label} -->')
    add("same-line-multiple", xml, [(5, 5, .1)])
    xml = board(back=pad(x=7, labels=("B1",)))
    start, end = xml.index('<LayerFeature'), xml.rindex('</LayerFeature>')
    xml = xml[:start] + xml[start:end].replace('\n', ' ') + xml[end:]
    add("same-line-masks", xml, [(5, 5, .1)])
    add("same-line-one-face", xml, [(5, 5, .1)],
        mapping={"FR4": "core_eq", "copper": "cu", "layer:F.Mask": "mask_eq",
                 "soldermask_opening": "air_opening_reg"})
    # Four pairwise overlaps surrounding a hole exercise NonZero ring orientation.
    centers = ((4, 5), (5, 4), (6, 5), (5, 6))
    add("hole", board("\n".join(pad(x=x, y=y, labels=(f"H{i}",))
                                for i, (x, y) in enumerate(centers)), radius_um=800),
        [(x, y, .8) for x, y in centers], tuple(f"H{i}" for i in range(4)), "hole")
    # Same-source comparisons, generated by this process and executable only.
    for name in ("outside", "no-pad", "no-padstack", "unsupported", "contour", "forward",
                 "mixed", "multi-circle-pad", "two-faces", "one-face", "no-restore", "reserved-source",
                 "same-line-O", "same-line-HUGE", "same-line-missing", "same-line-O-reversed",
                 "same-line-HUGE-reversed", "same-line-missing-reversed", "same-line-multiple", "same-line-masks",
                 "same-line-one-face"):
        mapping = BASE
        if name in ("one-face", "same-line-one-face"):
            mapping = {"FR4": "core_eq", "copper": "cu", "layer:F.Mask": "mask_eq"}
        if name in ("no-restore", "reserved-source"):
            mapping = {"FR4": "core_eq", "copper": "cu"}
        invoke(exe, directory / f"{name}.xml", directory / f"{name}-disabled", mapping)
    (directory / "manifest.json").write_text(json.dumps(cases, indent=2), encoding="utf-8")


class SoldermaskOpeningConfiguration(unittest.TestCase):
    def test_stack_dependency_is_required_only_for_enabled_acceptance(self):
        with tempfile.TemporaryDirectory(prefix="soldermask-opening-cmake-") as directory:
            source = Path(directory)
            (source / "CMakeLists.txt").write_text('''
cmake_minimum_required(VERSION 3.20)
project(OpeningDependencyProbe LANGUAGES NONE)
if(PROBE_IMPORTER)
    add_executable(chipcae-import IMPORTED)
endif()
include("${OPENING_CMAKE}")
''', encoding="utf-8")
            cases = (("OFF", "ON", "ON", True),
                     ("ON", "OFF", "ON", True),
                     ("ON", "ON", "OFF", True),
                     ("ON", "ON", "ON", False))
            for ecad, jsoncons, importer, success in cases:
                with self.subTest(ecad=ecad, jsoncons=jsoncons, importer=importer):
                    process = subprocess.run(
                        ["cmake", "-S", str(source), "-B",
                         str(source / f"build-{ecad}-{jsoncons}-{importer}"),
                         f"-DCHIPCAE_ENABLE_ECAD={ecad}",
                         f"-DCHIPCAE_ENABLE_JSONCONS={jsoncons}",
                         f"-DPROBE_IMPORTER={importer}",
                         f"-DOPENING_CMAKE={Path(__file__).with_name('CMakeLists.txt').resolve()}"],
                        capture_output=True, text=True)
                    output = process.stdout + process.stderr
                    if success:
                        self.assertEqual(process.returncode, 0, output)
                    else:
                        self.assertNotEqual(process.returncode, 0, output)
                        self.assertIn("acceptance requires chipcae_stack", output)

    def test_cli_selection_includes_generator_fixture(self):
        # Locate the configured build from its importer, independent of build-dir name.
        build = next(parent for parent in Path(executable()).parents
                     if (parent / "CMakeCache.txt").is_file())
        process = subprocess.run(
            ["ctest", "--test-dir", str(build), "-N", "-R", "^import_soldermask_opening_cli$"],
            capture_output=True, text=True, timeout=90)
        self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
        self.assertIn("import_soldermask_opening_generate", process.stdout,
                      "CLI-only selection must automatically include its generation fixture")

    def test_missing_shared_products_fail_without_skip(self):
        with tempfile.TemporaryDirectory(prefix="opening-products-missing-") as directory:
            empty = Path(directory)
            for value in (None, str(empty / "absent"), str(empty)):
                with self.subTest(products=value):
                    env = dict(os.environ)
                    env.pop("CHIPCAE_SOLDERMASK_OPENING_PRODUCTS", None)
                    if value is not None:
                        env["CHIPCAE_SOLDERMASK_OPENING_PRODUCTS"] = value
                    process = subprocess.run(
                        [sys.executable, str(Path(__file__).resolve()),
                         "SoldermaskOpeningCLI.test_consumed_circle_needs_no_b_confirmation"],
                        env=env, capture_output=True, timeout=90)
                    self.assertNotEqual(process.returncode, 0,
                                        "missing shared products must fail, not regenerate")
                    self.assertNotEqual(process.returncode, 77, process.stderr)
                    self.assertIn(b"setUpClass", process.stderr)


class SoldermaskOpeningCLI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.exe = executable()
        value = os.environ.get("CHIPCAE_SOLDERMASK_OPENING_PRODUCTS")
        if not value:
            raise RuntimeError("CHIPCAE_SOLDERMASK_OPENING_PRODUCTS must name generated products")
        cls.directory = Path(value)
        if not cls.directory.is_dir() or not (cls.directory / "manifest.json").is_file():
            raise RuntimeError("Generated products directory and manifest.json are required")
        cls.cases = {c["name"]: c for c in document(cls.directory, "manifest.json")}

    def success(self, name):
        out = self.directory / name
        self.assertEqual((out / "exit.txt").read_text(), "0", (out / "stderr.txt").read_text())
        return out

    def test_shared_generated_products_are_used(self):
        value = os.environ.get("CHIPCAE_SOLDERMASK_OPENING_PRODUCTS")
        self.assertTrue(value, "CTest must provide the generated products directory")
        self.assertEqual(self.directory.resolve(), Path(value).resolve(),
                         "setUpClass must consume the fixture instead of regenerating it")
        self.assertIn("unequal-radii", self.cases)

    def test_same_line_mixed_valid_invalid_surviving_ids_do_not_drift(self):
        name = "same-line-multiple"
        xml = (self.directory / f"{name}.xml").read_text()
        base, = source_ids(xml, ("circle",))
        line = xml.splitlines()[int(base.rsplit("/", 1)[1]) - 1]
        self.assertEqual(re.findall(r'<StandardPrimitiveRef id="([^"]+)"', line),
                         ["C", "O", "C", "missing"])
        ids = [base, base + "/1", base + "/2", base + "/3"]
        removed = {ids[0], ids[2]}
        for filename in ("import_report.json", "defects.json"):
            with self.subTest(filename=filename):
                old = document(self.success(name + "-disabled"), filename)
                new = document(self.success(name), filename)
                if filename == "import_report.json":
                    self.assertEqual([d["defect_id"] for d in old["defects"]
                                      if d["defect_id"] in ids], ids)
                    self.assertEqual([d["defect_id"] for d in new["defects"]
                                      if d["defect_id"] in ids], [ids[1], ids[3]])
                expected = {**old, "defects": [d for d in old["defects"]
                                              if d["defect_id"] not in removed]}
                if filename == "import_report.json":
                    expected["tier_counts"] = {**old["tier_counts"],
                                               "B": old["tier_counts"]["B"] - 2}
                # Full records compare all eleven fields and their original order.
                self.assertEqual(new, expected)

    def test_same_line_circles_are_modeled_and_other_diagnostics_preserved(self):
        for name in ("same-line-O", "same-line-HUGE", "same-line-missing",
                     "same-line-O-reversed", "same-line-HUGE-reversed", "same-line-missing-reversed",
                     "same-line-multiple",
                     "same-line-masks", "same-line-one-face"):
            with self.subTest(name=name):
                out = self.success(name)
                disabled = self.success(name + "-disabled")
                old = document(disabled, "import_report.json")
                new = document(out, "import_report.json")
                xml = (self.directory / f"{name}.xml").read_text()
                if name in ("same-line-masks", "same-line-one-face"):
                    line, = [i for i, text in enumerate(xml.splitlines(), 1)
                             if "<!-- F1 -->" in text and "<!-- B1 -->" in text]
                    # Both copper SPRs are modeled in the baseline. The two mask
                    # SPRs occupy the remaining source-order occurrences on this line.
                    base_id = f"board/StandardPrimitiveRef/{line}"
                    removed = {base_id, base_id + "/1"} if name == "same-line-masks" else {base_id}
                else:
                    line, = [i for i, text in enumerate(xml.splitlines(), 1)
                             if "<!-- circle -->" in text]
                    base_id = f"board/StandardPrimitiveRef/{line}"
                    removed = {base_id + "/1"} if name.endswith("-reversed") else {base_id}
                    if name == "same-line-multiple":
                        removed.add(base_id + "/2")
                self.assertTrue(removed <= {d["defect_id"] for d in old["defects"]})
                self.assertEqual(new, {**old,
                    "defects": [d for d in old["defects"] if d["defect_id"] not in removed],
                    "tier_counts": {**old["tier_counts"], "B": old["tier_counts"]["B"] - len(removed)}})
                old_report = document(disabled, "defects.json")
                self.assertEqual(document(out, "defects.json"), {**old_report,
                    "defects": [d for d in old_report["defects"] if d["defect_id"] not in removed]})
                layers = document(out, "stack.json")["layers"]
                faces = ("F.Mask", "B.Mask") if name == "same-line-masks" else ("F.Mask",)
                _, polygons = polyset(opening_file(out))
                for face in faces:
                    mask = next(layer for layer in layers if layer["name"] == face)
                    self.assertEqual(mask["kind"], "Patterned")
                    self.assertEqual(mask["copper"]["role"], "opening")
                    self.assertTrue(polygons[face + "#opening"])

    def test_fine_dbu_and_same_process_compatibility(self):
        for name in ("single", "fine-center", "half", "hole"):
            out = self.success(name)
            self.assertAlmostEqual(polyset(out / "board.polyset")[0], 1e-7, delta=1e-19)
            self.assertAlmostEqual(polyset(opening_file(out))[0], 1e-7, delta=1e-19)
        for name in ("single", "outside"):
            out, disabled = self.success(name), self.success(name + "-disabled")
            self.assertAlmostEqual(polyset(disabled / "board.polyset")[0], 1e-6, delta=1e-18)
            if name == "outside":
                self.assertEqual((out / "board.polyset").read_bytes(),
                                 (disabled / "board.polyset").read_bytes())
                self.assertEqual(products(out), products(disabled))

    def test_same_line_identity_after_copper_reports_are_removed(self):
        # Copper SPRs disappear before the classifier numbers surviving SPRs.
        # Exercise copper before, between and after mask references on one line.
        references = {"front": ("F.Mask", "C"), "back": ("B.Mask", "C"),
                      "unknown": ("F.Mask", "missing"),
                      "copper-front": ("F.Cu", "C"), "copper-back": ("B.Cu", "C")}
        orders = (("copper-front", "front", "unknown", "back", "copper-back"),
                  ("unknown", "copper-back", "back", "copper-front", "front"),
                  ("back", "unknown", "copper-front", "front", "copper-back"),
                  ("front", "copper-front", "back", "copper-back", "unknown"))
        for index, order in enumerate(orders):
            for both_faces in (False, True):
                with self.subTest(order=order, both_faces=both_faces):
                    xml = board("")
                    start = xml.index('<LayerFeature')
                    end = xml.rindex('</LayerFeature>') + len('</LayerFeature>')
                    features = []
                    for label in order:
                        layer, ref = references[label]
                        features.append(f'<LayerFeature layerRef="{layer}"><Set>'
                                        + pad((ref,), labels=(label,)).replace('\n', ' ')
                                        + '</Set></LayerFeature>')
                    xml = xml[:start] + ''.join(features) + xml[end:]
                    source = self.directory / f"interleaved-{index}-{both_faces}.xml"
                    source.write_text(xml, encoding="utf-8")
                    line = xml[:start].count('\n') + 1
                    base_id = f"board/StandardPrimitiveRef/{line}"
                    survivors = [label for label in order if not label.startswith("copper-")]
                    ids = {label: base_id + (f"/{i}" if i else "")
                           for i, label in enumerate(survivors)}
                    mapping = BASE if both_faces else {
                        "FR4": "core_eq", "copper": "cu", "layer:F.Mask": "mask_eq"}
                    disabled = invoke(self.exe, source, source.with_suffix(".disabled"), mapping)
                    enabled = invoke(self.exe, source, source.with_suffix(".enabled"),
                                     {**mapping, "soldermask_opening": "air_opening_reg"})
                    for out in (disabled, enabled):
                        self.assertEqual((out / "exit.txt").read_text(), "0",
                                         (out / "stderr.txt").read_text())
                    old = document(disabled, "import_report.json")
                    self.assertEqual([d["defect_id"] for d in old["defects"]
                                      if d["defect_id"].startswith(base_id)],
                                     [ids[label] for label in survivors])
                    removed = {ids["front"]}
                    if both_faces:
                        removed.add(ids["back"])
                    self.assertEqual(document(enabled, "import_report.json"), {**old,
                        "defects": [d for d in old["defects"] if d["defect_id"] not in removed],
                        "tier_counts": {**old["tier_counts"],
                                        "B": old["tier_counts"]["B"] - len(removed)}})
                    old_report = document(disabled, "defects.json")
                    self.assertEqual(document(enabled, "defects.json"), {**old_report,
                        "defects": [d for d in old_report["defects"]
                                    if d["defect_id"] not in removed]})

    def test_single_patterned_contract_and_exact_notice(self):
        out = self.success("single")
        layers = document(out, "stack.json")["layers"]
        self.assertEqual([l["name"] for l in layers], ["F.Mask", "F.Cu", "Core", "B.Cu", "B.Mask"])
        mask = layers[0]
        self.assertEqual(mask["kind"], "Patterned", "Circle opening still written Homogenized")
        self.assertEqual(mask["material"], "mask_eq")
        self.assertAlmostEqual(mask["thickness"], 1e-5, delta=1e-15)
        self.assertEqual(mask["copper"], {"metal": "air_opening_reg", "role": "opening",
                                       "polygons": {"file": "board.polyset", "layer": "F.Mask#opening"}})
        self.assertEqual((out / "stderr.txt").read_text(), NOTICE + "F.Mask\n" + FULL + "B.Mask\n" + ORIENTATION_WARNING)
        metadata = document(out, "import_layers.json")["layers"]
        for row in metadata:
            if row["name"].endswith(".Mask"):
                self.assertIs(row["copper"], False)

    def test_only_source_circle_ids_removed_and_other_eleven_fields_and_order_preserved(self):
        for name in ("single", "mixed", "multi-circle-pad", "two-faces", "one-face"):
            with self.subTest(name=name):
                out = self.success(name)
                old = document(self.directory / f"{name}-disabled", "import_report.json")
                new = document(out, "import_report.json")
                removed = set(self.cases[name]["removed_ids"])
                before = {d["defect_id"]: d for d in old["defects"]}
                self.assertTrue(removed <= before.keys(), f"source-derived IDs missing: {removed}")
                for identifier in removed:
                    self.assertEqual(before[identifier]["tier"], "B")
                expected = {**old,
                            "defects": [d for d in old["defects"] if d["defect_id"] not in removed],
                            "tier_counts": {**old["tier_counts"], "B": old["tier_counts"]["B"] - len(removed)}}
                self.assertEqual(new, expected, "only explicitly listed source IDs may disappear")
                # CLI --report is also required to omit every consumed ID.
                self.assertTrue(removed.isdisjoint({d["defect_id"] for d in document(out, "defects.json")["defects"]}))

    def test_no_opening_no_restore_and_unsupported_remain_byte_identical(self):
        for name in ("outside", "no-pad", "no-padstack", "unsupported", "contour", "forward",
                     "no-restore", "reserved-source"):
            with self.subTest(name=name):
                out, disabled = self.directory / name, self.directory / f"{name}-disabled"
                self.assertEqual((out / "exit.txt").read_bytes(), (disabled / "exit.txt").read_bytes())
                self.assertEqual(products(out), products(disabled))
                self.assertEqual((out / "stderr.txt").read_bytes(), (disabled / "stderr.txt").read_bytes())
                if (out / "stack.json").exists():
                    _, polys = polyset(out / "board.polyset")
                    self.assertFalse(any(n.endswith("#opening") for n in polys))
                    self.assertFalse((out / "board.openings.polyset").exists())
                xml = (self.directory / f"{name}.xml").read_text()
                references = [(i, tag) for i, line in enumerate(xml.splitlines(), 1)
                              for tag in ("StandardPrimitiveRef", "UserPrimitiveRef")
                              if tag in line and "copper-" not in line]
                report = document(out, "import_report.json")
                indexed = {d["defect_id"]: d for d in report["defects"]}
                for line, tag in references:
                    # Preserve existing classification: UserPrimitiveRef is unsupported geometry C.
                    self.assertEqual(indexed[f"board/{tag}/{line}"]["tier"],
                                     "C" if tag == "UserPrimitiveRef" else "B")

    def test_copper_bases_and_nonmask_layers_stay_unchanged(self):
        coarse_dbu, coarse = polyset(self.success("single-disabled") / "board.polyset")
        fine_dbu, fine = polyset(self.success("single") / "board.polyset")
        self.assertAlmostEqual(coarse_dbu / fine_dbu, 10, delta=1e-12)
        for name, rings in coarse.items():
            self.assertEqual(fine[name], [[(10 * x, 10 * y) for x, y in ring] for ring in rings],
                             "legacy coordinates must convert exactly to the common fine grid")
        old = document(self.directory / "single-disabled", "stack.json")["layers"]
        new = document(self.success("single"), "stack.json")["layers"]
        self.assertEqual(new[1:], old[1:])
        self.assertEqual([l["material"] for l in new if l["name"] in ("F.Cu", "B.Cu")],
                         [l["material"] for l in old if l["name"] in ("F.Cu", "B.Cu")])
        self.assertEqual(document(self.directory / "single", "import_layers.json"),
                         document(self.directory / "single-disabled", "import_layers.json"))

    def test_missing_key_keeps_homogenized_mask_and_b_tier_reference(self):
        out = self.success("single-disabled")
        mask = document(out, "stack.json")["layers"][0]
        self.assertEqual(mask["name"], "F.Mask")
        self.assertEqual(mask["kind"], "Homogenized")
        self.assertNotIn("copper", mask)
        _, polygons = polyset(out / "board.polyset")
        self.assertEqual(polygons["F.Mask"], [])
        self.assertNotIn("F.Mask#opening", polygons)
        report = document(out, "import_report.json")
        indexed = {d["defect_id"]: d for d in report["defects"]}
        for identifier in self.cases["single"]["removed_ids"]:
            self.assertEqual(indexed[identifier]["tier"], "B")
        self.assertEqual((out / "stderr.txt").read_text(), FULL + "F.Mask\n" + FULL + "B.Mask\n" + ORIENTATION_WARNING)

    def test_only_restored_faces_get_patterned_layers_and_sidecar_entries(self):
        for name, faces in (("two-faces", ("F.Mask", "B.Mask")), ("one-face", ("F.Mask",))):
            with self.subTest(name=name):
                out = self.success(name)
                layers = document(out, "stack.json")["layers"]
                self.assertEqual([l["name"] for l in layers if l["name"].endswith(".Mask")], list(faces))
                _, polygons = polyset(out / "board.polyset")
                for layer in layers:
                    if layer["name"] in faces:
                        self.assertEqual(layer["kind"], "Patterned")
                        self.assertEqual(layer["copper"]["role"], "opening")
                self.assertEqual(list(polygons), [name for layer in layers
                    for name in ([layer["name"], layer["name"] + "#opening"]
                                 if layer["name"] in faces else [layer["name"]])])
                for face in faces:
                    self.assertEqual(polygons[face], [])
                    self.assertTrue(polygons[face + "#opening"])

    def test_fill_id_validation_no_library_lookup_and_last_reserved_key_wins(self):
        for name, fill in (("unknown-fill", "valid_unregistered_fill"),
                           ("duplicate-key", "air_opening_reg")):
            with self.subTest(name=name):
                mask = document(self.success(name), "stack.json")["layers"][0]
                self.assertIn("copper", mask, "opening fill never reached stack writer")
                self.assertEqual(mask["copper"]["metal"], fill)
                self.assertEqual(mask["copper"]["role"], "opening")
        for name in ("invalid-fill", "empty-fill", "invalid-mask"):
            with self.subTest(name=name):
                out = self.directory / name
                self.assertEqual((out / "exit.txt").read_text(), "7")
                self.assertFalse((out / "stack.json").exists())
                self.assertFalse((out / "board.polyset").exists())
        self.assertIn("invalid material map: material names and IDs must be nonempty strings",
                      (self.directory / "empty-fill/stderr.txt").read_text())

    def test_consumed_circle_needs_no_b_confirmation(self):
        out = self.success("single-unconfirmed")
        self.assertEqual(document(out, "import_report.json")["tier_counts"]["B"], 0)

    def test_sidecar_order_and_real_byte_digest(self):
        out = self.success("single")
        _, layers = polyset(out / "board.polyset")
        self.assertEqual(list(layers), ["F.Mask", "F.Mask#opening", "F.Cu", "Core", "B.Cu", "B.Mask"])
        self.assertEqual(layers["F.Mask"], [])
        _, openings = polyset(opening_file(out))
        self.assertEqual(list(openings), list(layers))
        self.assertTrue(openings["F.Mask#opening"])
        self.assertEqual(opening_file(out), out / "board.polyset")
        self.assertEqual(sorted(p.name for p in out.glob("*.polyset")), ["board.polyset"])
        self.assertEqual(document(out, "stack.json")["external_refs"],
                         [{"path": name, "sha256": hashlib.sha256((out / name).read_bytes()).hexdigest()}
                          for name in ("board.polyset",)])
        blocked = self.directory / "blocked-publication"
        blocked.mkdir()
        (blocked / "import_layers.json").mkdir()
        for name in ("stack.json", "board.polyset"):
            (blocked / name).write_bytes((out / name).read_bytes())
        process = subprocess.run(
            [self.exe, str(self.directory / "single.xml"), "-o", str(blocked / "stack.json"),
             "--polyset", str(blocked / "board.polyset"), "--material-map", str(out / "map.json"),
             "--accept-b-tier"], capture_output=True, timeout=45)
        self.assertEqual(process.returncode, 7, process.stderr)
        for name in ("stack.json", "board.polyset"):
            self.assertEqual((blocked / name).read_bytes(), (out / name).read_bytes(),
                             "failed opening publication must restore previous outputs")
        self.assertTrue((blocked / "import_layers.json").is_dir())

    def test_kicad_same_process_byte_compatibility_with_and_without_ovals(self):
        original = DATA / "odbpp/kicad4l.ipc2581.xml"
        text, count = re.subn(r"<Oval\b[^>]*/>", lambda m: " " * len(m[0]), original.read_text())
        self.assertGreater(count, 0)
        stripped = self.directory / "kicad-no-ovals.xml"
        stripped.write_text(text, encoding="utf-8")
        for source, wanted in ((stripped, "0"), (original, "0")):
            with self.subTest(source=source.name):
                out = [invoke(self.exe, source, self.directory / f"kicad-{source.stem}-{i}", m)
                       for i, m in enumerate((BASE, ENABLED))]
                for path in out:
                    self.assertEqual((path / "exit.txt").read_text(), wanted, (path / "stderr.txt").read_text())
                self.assertEqual((out[0] / "import_report.json").read_bytes(),
                                 (out[1] / "import_report.json").read_bytes())
                if wanted == "0":
                    self.assertAlmostEqual(polyset(out[1] / "board.polyset")[0], 1e-6, delta=1e-18)
                    self.assertEqual(products(out[0]), products(out[1]))
                    self.assertEqual((out[0] / "stderr.txt").read_bytes(), (out[1] / "stderr.txt").read_bytes())
                    masks = [l for l in document(out[1], "stack.json")["layers"] if l["name"].endswith(".Mask")]
                    self.assertEqual(len(masks), 2)
                    self.assertTrue(all(l["kind"] == "Homogenized" for l in masks))
                    report = document(out[1], "import_report.json")
                    self.assertTrue(any(d["defect_id"].startswith("board/StandardPrimitiveRef/") and d["tier"] == "B"
                                        for d in report["defects"]))

    def test_cli_binary_missing_or_not_executable_fails_without_skip(self):
        file = self.directory / "not-executable"
        file.write_text("test input, not an executable", encoding="utf-8")
        file.chmod(0o644)
        for value in (None, str(file)):
            with self.subTest(executable=value):
                env = dict(os.environ)
                env.pop("CHIPCAE_IMPORT_EXE", None)
                if value is not None:
                    env["CHIPCAE_IMPORT_EXE"] = value
                process = subprocess.run([sys.executable, str(Path(__file__).resolve())],
                                         env=env, capture_output=True, timeout=10)
                self.assertEqual(process.returncode, 1)
                self.assertIn(b"CHIPCAE_IMPORT_EXE must name an executable importer", process.stderr)

    def test_existing_mask_fixture_without_pads_is_byte_identical(self):
        mapping = {"layer:DIELECTRIC_1": "core_eq", "layer:B.Mask": "mask_eq"}
        original = DATA / "kicad_like/soldermask_b.xml"
        out = [invoke(self.exe, original, self.directory / f"mask-without-pad-{i}", m)
               for i, m in enumerate((mapping, {**mapping, "soldermask_opening": "air_opening_reg"}))]
        for path in out:
            self.assertEqual((path / "exit.txt").read_text(), "0", (path / "stderr.txt").read_text())
        self.assertAlmostEqual(polyset(out[1] / "board.polyset")[0], 1e-6, delta=1e-18)
        self.assertEqual(products(out[0]), products(out[1]))
        self.assertEqual((out[0] / "stderr.txt").read_bytes(), (out[1] / "stderr.txt").read_bytes())
        mask = document(out[1], "stack.json")["layers"][-1]
        self.assertEqual(mask["name"], "B.Mask")
        self.assertEqual(mask["kind"], "Homogenized")
        _, polygons = polyset(out[1] / "board.polyset")
        self.assertNotIn("B.Mask#opening", polygons)


if __name__ == "__main__":
    try:
        exe = executable()
    except RuntimeError as error:
        print(error, file=sys.stderr)
        sys.exit(1)
    if len(sys.argv) == 3 and sys.argv[1] == "--generate":
        target = Path(sys.argv[2])
        if target.exists():
            shutil.rmtree(target)
        generate(target, exe)
        print(f"Generated real CLI products in {target}; feature assertions run in consumers")
    else:
        # chipcae_auto_tests supplies the source root as its first argument.
        arguments = sys.argv[1:]
        if arguments and Path(arguments[0]).resolve() == ROOT.resolve():
            arguments = arguments[1:]
        unittest.main(argv=[sys.argv[0], *arguments], verbosity=2)
