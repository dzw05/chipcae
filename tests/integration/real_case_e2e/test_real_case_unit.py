"""V-INT-12 contracts; generated inputs need no compiled backend."""
import copy
from functools import wraps
import hashlib
import inspect
import json
import math
import os
from pathlib import Path
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
from types import ModuleType, SimpleNamespace
import unittest
from unittest.mock import patch
import zlib

import numpy as np

SOURCE = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(SOURCE))
from tools.vv import real_case_e2e as driver
from tools.vv.check_result_data_class import check_file
from test_real_case_warpage import W5Acceptance

FAKE_CHILD_TIMEOUT_S = 120
FAKE_TIMEOUT_MODE_S = 5

THERMAL_ONLY = "not solved: fvm thermal-only stage"
WARPAGE_METHOD = "FVM top-face centroids; least-squares plane removal"
QOIS = ("warpage_pv", "T_max", "U_mag_max")
DEFAULT_LOADS = [
    {"type": "fixed_temperature", "target": "face:zmin", "T": 298.15},
    {"type": "convection", "target": "face:zmax", "h": 1000, "T_inf": 348.15},
]
ENERGY = {"heat_in": 1., "heat_out": 1., "imbalance": 1e-9, "iterations": 7}
FEMVEM = "fem_vem.solid"
FEMVEM_WARPAGE = "Hex27 Q2 + prism VEM k=1 top point DOFs; least-squares plane removal"
VEM_LINEAR = {"order": 1, "reason": 2, "residual_norm": 1e-12, "rhs_norm": 1.,
              "pc_requested": "gamg", "pc_used": "gamg"}
THERMAL_LINEAR = {"field": "thermal", "pc": "gamg", "its": 7, "residual": 1.0493e-12}


def require_h5py():
    try:
        import h5py
    except ImportError:
        raise unittest.SkipTest("h5py not installed") from None
    return h5py


def hdf5_fixture(test):
    @wraps(test)
    def run(self):
        try:
            import h5py  # noqa: F401
        except ImportError:
            self.skipTest("h5py not installed")
        make_run(self.root / "template", mechanics=FEMVEM)
        return test(self)
    return run


def stage_runtime():
    # These tests stop before readback. Model only package availability so
    # parameter and stage-error coverage runs even without a numerical reader.
    return patch.dict(sys.modules, {
        "h5py": ModuleType("h5py"),
        "tools.vv.result_summary": ModuleType("tools.vv.result_summary"),
    })


def symlink_tmpdir(test):
    """Repeat the same contract with a fresh fixture below a symlinked temp root."""
    @wraps(test)
    def run(self):
        with self.subTest(tmpdir="default"):
            test(self)
        with self.subTest(tmpdir="symlink"):
            with tempfile.TemporaryDirectory(prefix="chipcae-linked-tmp-") as tmp:
                real = Path(tmp).resolve() / "real"
                real.mkdir()
                link = real.parent / "link"
                link.symlink_to(real, target_is_directory=True)
                linked = type(self)(test.__name__)
                # Use unittest's setUp/cleanup lifecycle without recursing into this wrapper.
                setattr(linked, test.__name__, lambda: test(linked))
                result = unittest.TestResult()
                # tempfile caches its root; TMPDIR also reaches any child interpreters.
                with patch.object(tempfile, "tempdir", str(link)), \
                        patch.dict(os.environ, {"TMPDIR": str(link)}):
                    linked.run(result)
                details = "\n".join(trace for _, trace in result.failures + result.errors)
                self.assertTrue(result.wasSuccessful(), details)
                for _, reason in result.skipped:
                    self.skipTest(reason)
    return run


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")
    return path


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def string(value):
    raw = value.encode("utf-8")
    return struct.pack("<I", len(raw)) + raw


def frame(kind, payload, seq=1, wall=100):
    body = struct.pack("<QqB", seq, wall, kind) + payload
    return b"CAELOG1\0" + struct.pack("<II", len(body), zlib.crc32(body)) + body


def residual_frame(points, seq=1):
    payload = struct.pack("<QdI", 0, 0., len(points))
    for solver, field, iterations, residual in points:
        payload += string(solver) + string(field)
        payload += struct.pack("<IdIII", iterations, residual, 0, iterations, 1)
    return frame(18, payload + struct.pack("<I", 0), seq)


def log_frame(message, level=1, seq=2, rank=0):
    return frame(20, struct.pack("<ii", level, rank) + string(message)
                 + string("") + struct.pack("<I", 0), seq)


def event_bytes(solid=True, energy=None, *, mechanics="fvm.solid", iterations=9,
                vem_linear=None, thermal_linear=None):
    points = [("fvm.conduction", "T", 7, 1e-13)]
    if solid:
        points.append((mechanics, "U", iterations, 2e-13))
    raw = (residual_frame(points)
           + log_frame("FVM_ENERGY " + json.dumps(ENERGY if energy is None else energy)))
    if mechanics == FEMVEM and solid:
        raw += log_frame("VEM_LINEAR " + json.dumps(
            VEM_LINEAR if vem_linear is None else vem_linear), seq=3)
        raw += log_frame("FVM_LINEAR " + json.dumps(
            THERMAL_LINEAR if thermal_linear is None else thermal_linear), seq=4)
    return raw


def decoded_fixture(solid=True, energy=None, *, mechanics="fvm.solid", iterations=9,
                    vem_linear=None, thermal_linear=None):
    points = [{"solver": "fvm.conduction", "field": "T", "iterations": 7, "residual": 1e-13}]
    if solid:
        points.append({"solver": mechanics, "field": "U", "iterations": iterations, "residual": 2e-13})
    events = points + [{"level": 1, "rank": 0,
                       "message": "FVM_ENERGY " + json.dumps(ENERGY if energy is None else energy)}]
    if mechanics == FEMVEM and solid:
        for event in events:
            event["kind"] = 18 if "solver" in event else 20
        for name, diagnostic in (("VEM_LINEAR", VEM_LINEAR if vem_linear is None else vem_linear),
                                 ("FVM_LINEAR", THERMAL_LINEAR if thermal_linear is None else thermal_linear)):
            events.append({"kind": 20, "level": 1, "rank": 0,
                           "message": name + " " + json.dumps(diagnostic)})
    return events


def make_run(root, *, thermal_only=False, endian="<", compressed=False,
             mechanics="fvm.solid", iterations=9, vem_linear=None, thermal_linear=None,
             pv=None, direction=None, zmin_u=(0., 0., 0.)):
    """Two hex control volumes, an empty cut block and valid exporter metadata."""
    h5py = require_h5py()
    root.mkdir(parents=True, exist_ok=True)
    filename = root / "out" / "step-0.vtkhdf"
    filename.parent.mkdir(exist_ok=True)
    cube = np.array([[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0],
                     [0, 0, 1], [1, 0, 1], [1, 1, 1], [0, 1, 1]], dtype=float)
    points = np.concatenate((cube, cube + [1, 0, 0]))
    displacement = np.zeros((len(points), 3), dtype="f8")
    # Perturb a non-first bottom point: W3 must inspect every constrained point.
    displacement[np.flatnonzero(points[:, 2] == 0)[-1]] = zmin_u
    if direction is not None:
        # The nearest top-center nodes have x=1; all four global corners have U_z=0.
        # This supplies a hand-constructed nonzero direction without moving the bottom.
        displacement[(points[:, 2] == 1) & (points[:, 0] == 1), 2] = direction
    with h5py.File(filename, "w") as output:
        vtk = output.create_group("VTKHDF")
        vtk.attrs["Version"] = [2, 8]
        vtk.attrs["Type"] = np.bytes_("PartitionedDataSetCollection")
        for index, name in enumerate(("hex", "cut")):
            block = vtk.create_group(name)
            block.attrs.update(Version=[2, 8], Type=np.bytes_("UnstructuredGrid"), Index=index)
            n, c = (16, 2) if name == "hex" else (0, 0)
            arrays = {
                "NumberOfPoints": np.array([n], dtype="i8"),
                "NumberOfCells": np.array([c], dtype="i8"),
                "NumberOfConnectivityIds": np.array([8 * c], dtype="i8"),
                "Points": points[:n], "Connectivity": np.arange(8 * c, dtype="i8"),
                "Offsets": np.arange(c + 1, dtype="i8") * 8,
                "Types": np.full(c, 12 if name == "hex" else 42, dtype="u1"),
                "PointData/T": np.full(n, 320., dtype="f8"),
                "PointData/U": displacement[:n],
                "CellData/T_cell": np.full(c, 320., dtype="f8"),
                "CellData/layer_id": np.ones(c, dtype="i4"),
                "CellData/material_id": np.arange(1, c + 1, dtype="i4"),
                "CellData/cell_kind": np.zeros(c, dtype="i4"),
                "CellData/elem_gid": np.arange(c, dtype="i8"),
                "CellData/volume": np.ones(c, dtype="f8"),
            }
            for path, value in arrays.items():
                value = value.astype(value.dtype.newbyteorder(endian))
                options = {"compression": "gzip", "chunks": True} if compressed and value.size else {}
                block.create_dataset(path, data=value, **options)
            for name_, values in (("material_names", ["copper", "fr4_eq"]),
                                  ("layer_names", ["board"])):
                block.create_dataset("FieldData/" + name_, data=np.array(values, dtype="S16"))
        for index, name in ((2, "eb_surface"), (3, "particles")):
            block = vtk.create_group(name)
            block.attrs.update(Version=[2, 8], Type=np.bytes_("PolyData"), Index=index)
            block.create_dataset("NumberOfPoints", data=np.array([0], dtype="i8"))
            block.create_dataset("Points", data=np.empty((0, 3), dtype="f8"))
            block.create_dataset("Polygons/NumberOfCells", data=np.array([0], dtype="i8"))
    summary = [
        {"name": "warpage_pv", "value": 0. if thermal_only else 1e-5, "unit": "m",
         "method": THERMAL_ONLY if thermal_only else WARPAGE_METHOD},
        {"name": "T_max", "value": 320., "unit": "K", "method": "FVM cell centers"},
        {"name": "U_mag_max", "value": 0. if thermal_only else 2e-5, "unit": "m",
         "method": THERMAL_ONLY if thermal_only else "FVM cell centers"},
    ]
    if mechanics == FEMVEM and not thermal_only:
        summary[0]["method"] = FEMVEM_WARPAGE
        summary[2]["method"] = "Hex27/prism point DOFs"
    if pv is not None:
        summary[0]["value"] = pv
    manifest = {"schema_version": "chipcae.results/1.0", "steps": [{"n": 0, "file": "out/step-0.vtkhdf"}],
                "summary": summary, "mesh": {"nx0": 2, "ny0": 1, "L": 0, "nz": 1,
                                            "padded_cells": 2, "mesh_sha256": "a" * 64},
                "partitions": {"per_step": [1], "solver_fixed_per_run": True}}
    write_json(root / "manifest.json", manifest)
    raw = event_bytes(solid=not thermal_only, mechanics=mechanics, iterations=iterations,
                      vem_linear=vem_linear, thermal_linear=thermal_linear)
    if thermal_only:
        if thermal_linear is not None:
            raw += log_frame("FVM_LINEAR " + json.dumps(thermal_linear), seq=3)
        raw += log_frame(THERMAL_ONLY, level=2, seq=3 if thermal_linear is None else 4)
    (root / "events.bin").write_bytes(raw)
    return root


def vtk_path(run):
    return run / read_json(run / "manifest.json")["steps"][0]["file"]


def result_fixture(data_class="synthetic"):
    # Retain a legacy v0.2 fixture to exercise backward compatibility.
    return {"schema": "chipcae.vv_result/0.2", "data_class": data_class,
            "case_id": "generated-board", "label": "实测", "date": "20261119",
            "commit": "1234567", "qoi": {"T_max": 320.}, "verdict": "pass",
            "reference": {"type": "回归", "source": "generated physical checks", "value": None},
            "notes": []}


class ContractTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="chipcae-realcase-test-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()

    @property
    def h5py(self):
        return require_h5py()

    @property
    def fixture_run(self):
        path = self.root / "run"
        if not path.exists():
            make_run(path)
        return path

    def events(self, raw=None):
        if raw is None:
            return decoded_fixture()
        path = self.root / "events.bin"
        path.write_bytes(event_bytes() if raw is None else raw)
        decoded = driver.decode_events(path)
        self.assertIsInstance(decoded, list, "decode_events must decode CAELOG1 records")
        return decoded

    def digest(self, run=None, events=None):
        result = driver.run_digest(self.fixture_run if run is None else run,
                                   self.events() if events is None else events)
        self.assertIsInstance(result, dict, "run_digest must return deterministic components")
        return result

    def edit_manifest(self, callback, run=None):
        path = (self.fixture_run if run is None else run) / "manifest.json"
        value = read_json(path)
        callback(value)
        write_json(path, value)


class PeakRssUnits(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="chipcae-peak-rss-test-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()

    @symlink_tmpdir
    def test_linux_measured_rss_preserves_kib(self):
        real_wait4 = os.wait4

        def wait4(pid, options):
            child_pid, status, _ = real_wait4(pid, options)
            return child_pid, status, SimpleNamespace(ru_maxrss=2097152)

        record = {"commands": [], "logs": []}
        with patch.object(driver.sys, "platform", "linux"), \
                patch.object(driver.os, "wait4", side_effect=wait4):
            entry = driver._measured(
                [sys.executable, "-c", "pass"], "probe", self.root, record, 60)
        self.assertIs(record["commands"][-1], entry)
        self.assertEqual(entry["exit_code"], 0)
        self.assertIs(type(entry["peak_rss_kib"]), int)
        self.assertEqual(entry["peak_rss_kib"], 2097152)

    @symlink_tmpdir
    def test_darwin_measured_rss_converts_bytes(self):
        real_wait4 = os.wait4

        def wait4(pid, options):
            child_pid, status, _ = real_wait4(pid, options)
            return child_pid, status, SimpleNamespace(ru_maxrss=1234075648)

        record = {"commands": [], "logs": []}
        with patch.object(driver.sys, "platform", "darwin"), \
                patch.object(driver.os, "wait4", side_effect=wait4):
            entry = driver._measured(
                [sys.executable, "-c", "pass"], "probe", self.root, record, 60)
        self.assertIs(record["commands"][-1], entry)
        self.assertEqual(entry["exit_code"], 0)
        self.assertIs(type(entry["peak_rss_kib"]), int)
        self.assertEqual(entry["peak_rss_kib"], 1205152)

    def test_rss_kib_platform_boundaries(self):
        for value, darwin_expected in ((0, 0), (1, 1), (1023, 1), (1024, 1), (1025, 2)):
            for platform, expected in (("darwin", darwin_expected), ("linux", value)):
                with self.subTest(ru_maxrss=value, platform=platform):
                    actual = driver._rss_kib(value, platform)
                    self.assertIs(type(actual), int)
                    self.assertEqual(actual, expected)
        for platform in ("win32", "Darwin"):
            with self.subTest(ru_maxrss=1025, platform=platform):
                actual = driver._rss_kib(1025, platform)
                self.assertIs(type(actual), int)
                self.assertEqual(actual, 1025)


class FixtureValidity(ContractTest):
    def test_generated_vtkhdf_is_accepted_by_existing_reader(self):
        require_h5py()
        from tools.vv.result_summary import summarize
        self.assertIsInstance(summarize(self.fixture_run), dict)
        path = write_json(self.root / "result.json", result_fixture())
        self.assertEqual(check_file(path), [])

    def test_femvem_thermal_only_fixture_has_no_solid_branch_linear_logs(self):
        run = make_run(self.root / "thermal-only", mechanics=FEMVEM, thermal_only=True)
        events = driver.decode_events(run / "events.bin")
        self.assertEqual([event["seq"] for event in events], [1, 2, 3])
        for fixture in (events, decoded_fixture(solid=False, mechanics=FEMVEM)):
            with self.subTest(fixture=fixture):
                self.assertFalse(any(event.get("message", "").startswith(
                    ("VEM_LINEAR ", "FVM_LINEAR ")) for event in fixture))


class DigestContracts(ContractTest):
    def test_digest_components_and_identical_arrays(self):
        first = self.digest()
        other = make_run(self.root / "other")
        self.assertEqual(first, self.digest(other))
        self.assertEqual(first["summary"], {k: float(v).hex() for k, v in
                                          zip(QOIS, (1e-5, 320., 2e-5))})
        self.assertEqual(first["iterations"], {"T": 7, "U": 9})
        self.assertEqual(first["residual"], {"T": float(1e-13).hex(), "U": float(2e-13).hex()})
        self.assertEqual(list(first["fields"]), sorted(first["fields"]))
        self.assertEqual(first["mesh_sha256"], "a" * 64)
        actual = driver.digest_sha256(first)
        self.assertIsInstance(actual, str)
        self.assertEqual(actual, driver.digest_sha256(self.digest(other)))

    def test_digest_sha256_uses_canonical_json(self):
        value = {"b": 1, "a": {"T": "0x1.4p+8"}}
        expected = hashlib.sha256(b'{"a":{"T":"0x1.4p+8"},"b":1}').hexdigest()
        self.assertEqual(driver.digest_sha256(value), expected)

    def test_one_ulp_temperature_changes_only_its_field_component(self):
        before = self.digest()
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            values = output["VTKHDF/hex/PointData/T"]
            values[0] = np.nextafter(values[0], np.inf)
        after = self.digest()
        changed = [key for key in before["fields"] if before["fields"][key] != after["fields"][key]]
        self.assertEqual(changed, ["VTKHDF/hex/PointData/T"])
        self.assertNotEqual(driver.digest_sha256(before), driver.digest_sha256(after))

    def test_counts_field_data_and_surface_topology_affect_digest(self):
        paths = (
            "hex/NumberOfCells", "hex/NumberOfPoints", "hex/NumberOfConnectivityIds",
            "hex/FieldData/layer_names", "hex/FieldData/material_names",
            "cut/NumberOfCells", "eb_surface/NumberOfPoints",
            "eb_surface/Polygons/NumberOfCells", "particles/Polygons/NumberOfCells",
        )
        for path in paths:
            with self.subTest(path=path):
                before = self.digest()
                with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
                    dataset = output["VTKHDF/" + path]
                    dataset[0] = b"changed" if dataset.dtype.kind == "S" else dataset[0] + 1
                after = self.digest()
                changed = [key for key in before["fields"]
                           if before["fields"][key] != after["fields"][key]]
                self.assertEqual(changed, ["VTKHDF/" + path])
                self.assertNotEqual(driver.digest_sha256(before), driver.digest_sha256(after))

    def test_nested_topology_arrays_use_canonical_value_bytes(self):
        paths = ("cut/FaceConnectivity", "cut/FaceOffsets", "cut/PolyhedronToFaces",
                 "cut/PolyhedronOffsets", "cut/NumberOfFaces",
                 "cut/NumberOfFaceConnectivityIds", "cut/NumberOfPolyhedronToFaceIds",
                 "eb_surface/Polygons/Connectivity", "eb_surface/Polygons/Offsets",
                 "particles/Vertices/Connectivity", "particles/Vertices/Offsets")
        before = self.digest()
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            for path in paths:
                output.create_dataset("VTKHDF/" + path, data=np.array([1, 2], dtype=">i8"),
                                      compression="gzip")
        after = self.digest()
        expected = hashlib.sha256(struct.pack("<qq", 1, 2)).hexdigest()
        self.assertEqual(set(after["fields"]) - set(before["fields"]),
                         {"VTKHDF/" + path for path in paths})
        for path in paths:
            self.assertEqual(after["fields"]["VTKHDF/" + path], expected)
        self.assertNotEqual(driver.digest_sha256(before), driver.digest_sha256(after))

    def test_empty_datasets_in_every_block_are_hashed(self):
        digest = self.digest()
        empty = hashlib.sha256(b"").hexdigest()
        for path in ("cut/Connectivity", "eb_surface/Points", "particles/Points"):
            self.assertEqual(digest["fields"]["VTKHDF/" + path], empty)

    def test_exporter_variable_length_field_data_hashes_string_values(self):
        other = make_run(self.root / "other")
        for run in (self.fixture_run, other):
            with self.h5py.File(vtk_path(run), "r+") as output:
                for block in ("hex", "cut", "eb_surface", "particles"):
                    path = "VTKHDF/" + block + "/FieldData/material_names"
                    if path in output:
                        del output[path]
                    output.create_dataset(path, data=[b"copper", b"fr4_eq"],
                                          dtype=self.h5py.string_dtype("ascii"))
                output.create_dataset("VTKHDF/particles/FieldData/layer_names", shape=(0,),
                                      dtype=self.h5py.string_dtype("ascii"))
        before = self.digest()
        self.assertEqual(before, self.digest(other))
        expected = hashlib.sha256(b"copperfr4_eq").hexdigest()
        for block in ("hex", "cut", "eb_surface", "particles"):
            self.assertEqual(before["fields"]["VTKHDF/" + block + "/FieldData/material_names"],
                             expected)
        self.assertEqual(before["fields"]["VTKHDF/particles/FieldData/layer_names"],
                         hashlib.sha256(b"").hexdigest())
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            output["VTKHDF/hex/FieldData/material_names"][0] = b"silver"
        self.assertNotEqual(driver.digest_sha256(before), driver.digest_sha256(self.digest()))

    def test_times_paths_logs_attributes_and_unlisted_qoi_are_excluded(self):
        before = self.digest()
        self.edit_manifest(lambda m: m.update(wall_s=100, peak_rss_kib=234,
                                             path="changed-path", date="changed-date"))
        self.edit_manifest(lambda m: m["summary"].append({"name": "debug", "value": 100}))
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            output["VTKHDF"].attrs["clock"] = 999
        ev = self.events(event_bytes() + log_frame("irrelevant timing/path text", seq=3))
        self.assertEqual(before, self.digest(events=ev))

    def test_endian_and_compressed_storage_normalize(self):
        other = make_run(self.root / "big-endian", endian=">", compressed=True)
        first = self.digest()
        self.assertEqual(first, self.digest(other))
        with self.h5py.File(vtk_path(self.fixture_run)) as output:
            value = output["VTKHDF/hex/PointData/T"][...]
        expected = hashlib.sha256(np.ascontiguousarray(value, dtype="<f8").tobytes()).hexdigest()
        self.assertEqual(first["fields"]["VTKHDF/hex/PointData/T"], expected)

    def test_assembly_links_and_reserved_fields_are_excluded(self):
        before = self.digest()
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            assembly = output["VTKHDF"].create_group("Assembly")
            for group, name in (("volume", "hex"), ("volume", "cut"),
                                ("boundary", "eb_surface"), ("lagrangian", "particles")):
                assembly.require_group(group)[name] = self.h5py.SoftLink("/VTKHDF/" + name)
            output.create_dataset("VTKHDF/hex/PointData/reserved", data=np.full(16, 42.))
            output.create_dataset("VTKHDF/hex/CellData/reserved", data=np.full(2, 43.))
        self.assertEqual(before, self.digest())

    def test_final_residual_is_last_event_per_field(self):
        raw = event_bytes() + residual_frame([("fvm.conduction", "T", 11, 4e-15)], seq=3)
        digest = self.digest(events=self.events(raw))
        self.assertEqual(digest["iterations"], {"T": 11, "U": 9})
        self.assertEqual(digest["residual"]["T"], float(4e-15).hex())


class EventContracts(ContractTest):
    def test_residual_batch_18_and_logline_20_decode_in_order(self):
        events = self.events(event_bytes())
        self.assertEqual([(e["solver"], e["field"], e["iterations"], e["residual"])
                          for e in events if "solver" in e],
                         [("fvm.conduction", "T", 7, 1e-13), ("fvm.solid", "U", 9, 2e-13)])
        self.assertEqual(events[-1]["level"], 1)
        self.assertTrue(events[-1]["message"].startswith("FVM_ENERGY "))

    def test_lifecycle_events_from_real_solver_do_not_interrupt_batch_decoding(self):
        hello = (string("run") + struct.pack("<I", 0) + struct.pack("<I", 1) + string("v1")
                 + string("kernel") + string("schema") + struct.pack("<I", 0)
                 + struct.pack("<III", 1, 1, 2) + struct.pack("<II", 2, 8)
                 + string("case") + string("git") + string("protocol") + struct.pack("<I", 0))
        prefix = frame(15, hello, seq=1) + frame(21, struct.pack("<BQd", 2, 0, 0.), seq=2)
        suffix = frame(19, struct.pack("<iQ", 0, 0) + string("completed"), seq=5)
        events = self.events(prefix + event_bytes() + suffix)
        self.assertEqual([e["kind"] for e in events], [15, 21, 18, 18, 20, 19])
        self.assertEqual([e["iterations"] for e in events if "solver" in e], [7, 9])
        self.assertEqual(events[-1]["exit_code"], 0)

    def test_incomplete_and_crc_invalid_tail_stop_without_losing_valid_prefix(self):
        prefix = event_bytes()
        expected = self.events(prefix)
        tail = log_frame("tail", seq=3)
        corrupt = bytearray(tail)
        corrupt[-1] ^= 1
        for suffix in (tail[:7], tail[:19], bytes(corrupt)):
            with self.subTest(suffix=suffix[:16]):
                self.assertEqual(self.events(prefix + suffix + tail), expected)


class ThermalChecks(ContractTest):
    def test_c2_accepts_required_schema_methods_and_fields(self):
        self.assertIs(driver._check_c2(self.fixture_run, self.events()), True)

    def test_c2_rejects_missing_fields_wrong_schema_and_method(self):
        require_h5py()
        for block in ("hex", "cut"):
            for name in ("PointData/T", "PointData/U", "CellData/layer_id", "CellData/material_id",
                         "CellData/cell_kind", "CellData/elem_gid", "CellData/volume"):
                with self.subTest(block=block, missing=name):
                    run = make_run(self.root / block / name.replace("/", "_"))
                    with self.h5py.File(vtk_path(run), "r+") as output:
                        del output["VTKHDF/" + block + "/" + name]
                    self.assertIs(driver._check_c2(run, self.events()), False)
        for change in (lambda m: m.update(schema_version="wrong"),
                       lambda m: m["summary"][1].update(method="FEM nodes"),
                       lambda m: m["summary"].pop(0)):
            run = make_run(self.root / "bad-manifest")
            self.edit_manifest(change, run)
            self.assertIs(driver._check_c2(run, self.events()), False)

    def test_c2_accepts_optional_absent_cell_temperature(self):
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            for block in ("hex", "cut"):
                del output["VTKHDF/" + block + "/CellData/T_cell"]
        self.assertIs(driver._check_c2(self.fixture_run, decoded_fixture()), True)

    def test_c2_thermal_only_zeros_require_matching_level_two_log(self):
        run = make_run(self.root / "thermal-only", thermal_only=True)
        base = decoded_fixture(solid=False)
        matching = base + [{"level": 2, "message": THERMAL_ONLY}]
        self.assertIs(driver._check_c2(run, matching), True)
        for events in (base, base + [{"level": 1, "message": THERMAL_ONLY}],
                       base + [{"level": 2, "message": "another message"}]):
            self.assertIs(driver._check_c2(run, events), False)
        self.edit_manifest(lambda m: m["summary"][0].update(value=1e-30), run)
        self.assertIs(driver._check_c2(run, matching), False)

    def test_c3_accepts_conduction_and_rejects_fem_or_absent_residual(self):
        self.assertIs(driver._check_c3(self.events()), True)
        self.assertIs(driver._check_c3([{"level": 1, "message": "no residual"}]), False)
        events = decoded_fixture() + [{"solver": "fem.solid", "field": "U", "iterations": 1, "residual": 0.}]
        self.assertIs(driver._check_c3(events), False)

    def test_c4_exactly_one_level_one_energy_log_with_four_keys_and_threshold(self):
        self.assertIs(driver._check_c4(self.events()), True)
        for imbalance in (-1e-9, 0., 1e-9):
            with self.subTest(accepted_imbalance=imbalance):
                self.assertIs(driver._check_c4(decoded_fixture(energy=dict(ENERGY, imbalance=imbalance))), True)
        missing = dict(ENERGY)
        del missing["iterations"]
        for events in (decoded_fixture(energy=dict(ENERGY, imbalance=2e-9)),
                       decoded_fixture(energy=dict(ENERGY, imbalance=-2e-9)),
                       decoded_fixture(energy=dict(ENERGY, imbalance=-1.)),
                       decoded_fixture(energy=missing), [],
                       decoded_fixture() + [decoded_fixture()[-1]],
                       [{"level": 2, "message": "FVM_ENERGY " + json.dumps(ENERGY)}]):
            with self.subTest(events=events):
                self.assertIs(driver._check_c4(events), False)

    def test_c5_finite_fields_summary_and_energy_pass(self):
        self.assertIs(driver._check_c5(self.fixture_run, ENERGY), True)

    def test_c5_nonfinite_point_and_cell_fields_fail(self):
        require_h5py()
        for path in ("PointData/T", "PointData/U", "CellData/volume", "CellData/T_cell"):
            for value in (np.nan, np.inf):
                with self.subTest(path=path, value=value):
                    run = make_run(self.root / "nonfinite")
                    with self.h5py.File(vtk_path(run), "r+") as output:
                        output["VTKHDF/hex/" + path][0] = value
                    self.assertIs(driver._check_c5(run, ENERGY), False)

    def test_c5_nonfinite_summary_and_energy_fail(self):
        for value in (float("nan"), float("inf")):
            self.assertIs(driver._check_c5(self.fixture_run, dict(ENERGY, heat_in=value)), False)
            self.edit_manifest(lambda m: m["summary"][1].update(value=value))
            self.assertIs(driver._check_c5(self.fixture_run, ENERGY), False)

    def test_c6_cell_min_and_summary_max_use_one_e_minus_eight_tolerance(self):
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), True)
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            output["VTKHDF/hex/CellData/T_cell"][0] = 298.15 - 1e-7
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), False)
        make_run(self.fixture_run)
        self.edit_manifest(lambda m: m["summary"][1].update(value=348.15 + 1e-8))
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), True)
        self.edit_manifest(lambda m: m["summary"][1].update(value=348.15 + 1e-7))
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), False)

    def test_c6_vertex_overshoot_is_diagnostic_and_body_source_is_null(self):
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            output["VTKHDF/hex/PointData/T"][0] = 1000.
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), True)
        loads = DEFAULT_LOADS + [{"type": "heat_source", "target": "layer:board", "q_vol": 1.}]
        self.assertIsNone(driver._check_c6(self.fixture_run, loads))

    def test_c6_without_optional_cell_temperatures_still_checks_summary_upper_bound(self):
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            for block in ("hex", "cut"):
                del output[f"VTKHDF/{block}/CellData/T_cell"]
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), True)
        self.edit_manifest(lambda m: m["summary"][1].update(value=348.15 + 1e-7))
        self.assertIs(driver._check_c6(self.fixture_run, DEFAULT_LOADS), False)


class WarpageChecks(ContractTest):
    def uniform_run(self, T_ref=298.15, mechanics="fvm.solid"):
        run = make_run(self.root / "uniform", mechanics=mechanics)
        self.edit_manifest(lambda m: [q.update(value=T_ref if q["name"] == "T_max" else 0.)
                                     for q in m["summary"]], run)
        with self.h5py.File(vtk_path(run), "r+") as output:
            for block in ("hex", "cut"):
                output[f"VTKHDF/{block}/PointData/T"][...] = T_ref
                output[f"VTKHDF/{block}/CellData/T_cell"][...] = T_ref
        return run, driver.decode_events(run / "events.bin")

    def perturb_uniform_temperature(self, run, field, value):
        if field == "summary":
            self.edit_manifest(lambda m: next(q for q in m["summary"] if q["name"] == "T_max")
                               .update(value=value), run)
        else:
            with self.h5py.File(vtk_path(run), "r+") as output:
                output["VTKHDF/hex/" + field][0] = value

    def test_w4_uniform_temperature_accepts_zero_two_and_four_ulps(self):
        for mechanics in ("fvm.solid", FEMVEM):
            for T_ref in (298.15, 256.):
                for field in ("summary", "PointData/T", "CellData/T_cell"):
                    for ulps in (0, -2, 2, -4, 4):
                        with self.subTest(mechanics=mechanics, T_ref=T_ref, field=field, ulps=ulps):
                            run, events = self.uniform_run(T_ref, mechanics)
                            self.perturb_uniform_temperature(run, field, T_ref + ulps * math.ulp(T_ref))
                            self.assertIs(driver._check_w4(run, events, T_ref, mechanics), True)

    def test_w4_uniform_temperature_rejects_five_ulps(self):
        for mechanics in ("fvm.solid", FEMVEM):
            for T_ref in (298.15, 256.):
                for field in ("summary", "PointData/T", "CellData/T_cell"):
                    for ulps in (-5, 5):
                        with self.subTest(mechanics=mechanics, T_ref=T_ref, field=field, ulps=ulps):
                            run, events = self.uniform_run(T_ref, mechanics)
                            self.perturb_uniform_temperature(run, field, T_ref + ulps * math.ulp(T_ref))
                            self.assertIs(driver._check_w4(run, events, T_ref, mechanics), False)

    def test_w4_uniform_temperature_rejects_nonfinite_values_and_reference(self):
        for value in (math.nan, math.inf, -math.inf):
            for field in ("summary", "PointData/T", "CellData/T_cell", "T_ref"):
                with self.subTest(field=field, value=value):
                    run, events = self.uniform_run()
                    T_ref = value if field == "T_ref" else 298.15
                    if field != "T_ref":
                        self.perturb_uniform_temperature(run, field, value)
                    self.assertIs(driver._check_w4(run, events, T_ref), False)

    def test_w4_with_four_ulp_temperature_still_requires_exact_zero_mechanics(self):
        for field in ("PointData/U", "warpage_pv", "U_mag_max"):
            with self.subTest(field=field):
                run, events = self.uniform_run()
                self.perturb_uniform_temperature(run, "PointData/T", 298.15 + 4 * math.ulp(298.15))
                self.assertIs(driver._check_w4(run, events, 298.15), True)
                if field == "PointData/U":
                    with self.h5py.File(vtk_path(run), "r+") as output:
                        output["VTKHDF/hex/PointData/U"][0, 2] = 1e-30
                else:
                    self.edit_manifest(lambda m: next(q for q in m["summary"] if q["name"] == field)
                                       .update(value=1e-30), run)
                self.assertIs(driver._check_w4(run, events, 298.15), False)

    def test_w1_requires_solid_residual_and_both_fvm_methods(self):
        self.assertIs(driver._check_w1(self.fixture_run, self.events()), True)
        self.assertIs(driver._check_w1(self.fixture_run, decoded_fixture(solid=False)), False)
        for index in (0, 2):
            run = make_run(self.root / "wrong-method")
            self.edit_manifest(lambda m: m["summary"][index].update(method="wrong"), run)
            self.assertIs(driver._check_w1(run, self.events()), False)

    def test_w2_accepts_finite_nonnegative_qoi_and_rejects_negative_or_nonfinite(self):
        self.assertIs(driver._check_w2(self.fixture_run), True)
        for index in (0, 2):
            run = make_run(self.root / "negative")
            self.edit_manifest(lambda m: m["summary"][index].update(value=-1e-30), run)
            self.assertIs(driver._check_w2(run), False)
        for value in (np.nan, np.inf):
            with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
                output["VTKHDF/hex/PointData/U"][0, 2] = value
            self.assertIs(driver._check_w2(self.fixture_run), False)

    def test_w3_bottom_vertices_must_be_exactly_zero(self):
        constraints = {"fixed": [{"target": "face:zmin"}]}
        self.assertIs(driver._check_w3(self.fixture_run, constraints), True)
        with self.h5py.File(vtk_path(self.fixture_run), "r+") as output:
            output["VTKHDF/hex/PointData/U"][0, 2] = 1e-30
        self.assertIs(driver._check_w3(self.fixture_run, constraints), False)

    def test_w3_rigid321_has_no_invented_tolerance(self):
        self.assertIsNone(driver._check_w3(self.root / "unused", {"rigid": "3-2-1"}))


class AssemblyChecks(ContractTest):
    def test_a1_bodies_weld_count_exit_code_and_b_tier_policy(self):
        report = {"welded_interfaces": 2, "defects": [], "parts": {"split_layers": {}}}
        stack = {"layers": [{"name": "board", "body": "board", "regions": [
            {"body": "lid", "material": "copper"}, {"body": "stiffener", "material": "copper"}]}]}
        report_path, stack_path = self.root / "import_report.json", self.root / "stack.json"

        def check(r, s, rc=0, accept=False):
            write_json(report_path, r)
            write_json(stack_path, s)
            return driver._check_a1(report_path, stack_path, rc, ["lid", "stiffener"], accept)

        self.assertIs(check(report, stack), True)
        self.assertIs(check(report, stack, rc=7), False)
        absent = copy.deepcopy(stack)
        absent["layers"][0]["regions"].pop()
        self.assertIs(check(report, absent), False)
        no_count = copy.deepcopy(report)
        del no_count["welded_interfaces"]
        self.assertIs(check(no_count, stack), False)
        report["defects"] = [{"defect_id": "lid/generated-b", "tier": "B"}]
        self.assertIs(check(report, stack), False)
        self.assertIs(check(report, stack, accept=True), True)


class OrientationGate(ContractTest):
    def test_single_board_layer_report_decides_b1(self):
        path = self.root / "import_layers.json"
        marker = ("ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=<unnamed> layers=F.Cu:INTERNAL; "
                  "source order kept, not valid for formal (RB1) acceptance")
        write_json(path, {"warnings": [marker], "layers": []})
        ok, reason = driver._check_board_orientation(path)
        self.assertIs(ok, False)
        self.assertTrue(reason.startswith("B1: board orientation unverified"), reason)
        self.assertTrue(reason.endswith(marker), reason)
        write_json(path, {"warnings": [], "layers": []})
        self.assertEqual(driver._check_board_orientation(path), (True, None))
        for name, content in (("absent.json", None), ("corrupt.json", '{"warnings": ['),
                              ("no_list.json", json.dumps({"warnings": "x"})),
                              ("no_key.json", json.dumps({"layers": []})), ("array.json", "[]"),
                              # vv N1: a non-string entry makes the warnings list invalid.
                              ("non_string.json", json.dumps({"warnings": [{"code": "x"}], "layers": []})),
                              ("mixed.json", json.dumps({"warnings": ["ok", 7], "layers": []}))):
            with self.subTest(name=name):
                target = self.root / name
                if content is not None:
                    target.write_text(content)
                ok, reason = driver._check_board_orientation(target)
                self.assertIs(ok, False)
                self.assertTrue(reason.startswith("B1: board orientation unverifiable"), reason)

    def test_defects_report_marker_decides_formal_acceptance(self):
        path = self.root / "defects.json"
        write_json(path, {"schema_version": "import-report/1.0", "code": "OK",
                          "message": "ORIENTATION_UNVERIFIED: no TOP/BOTTOM Layer/@side mark",
                          "defects": []})
        ok, reason = driver._check_orientation(path)
        self.assertIs(ok, False)
        self.assertIn("ORIENTATION_UNVERIFIED", reason)
        write_json(path, {"schema_version": "import-report/1.0", "code": "OK", "message": "",
                          "defects": []})
        self.assertEqual(driver._check_orientation(path), (True, None))
        for name, content in (("absent.json", None),
                              ("corrupt.json", '{"schema_version": "import-report/1.0"'),
                              ("not_object.json", "[]"),
                              ("schema.json", json.dumps({"schema_version": "import-report/0.9",
                                                          "code": "OK", "message": "",
                                                          "defects": []})),
                              ("code.json", json.dumps({"schema_version": "import-report/1.0",
                                                        "code": "IMPORT_REJECTED", "message": "",
                                                        "defects": []})),
                              ("message.json", json.dumps({"schema_version": "import-report/1.0",
                                                           "code": "OK", "defects": []})),
                              ("defects.json2", json.dumps({"schema_version": "import-report/1.0",
                                                            "code": "OK", "message": "",
                                                            "defects": {}}))):
            with self.subTest(name=name):
                target = self.root / name
                if content is not None:
                    target.write_text(content)
                ok, reason = driver._check_orientation(target)
                self.assertIs(ok, False)
                self.assertTrue(reason.startswith("A1: defects report"), reason)


class ReadinessAndLeaks(ContractTest):
    def ready(self, kind, source):
        result = driver.readiness(kind, source)
        self.assertIsInstance(result, tuple, "readiness must return (ready, reason)")
        self.assertEqual(len(result), 2)
        self.assertIs(type(result[0]), bool)
        self.assertIsInstance(result[1], str)
        if not result[0]:
            self.assertTrue(result[1], "unready dependencies need an explanation")
        return result[0]

    def test_readiness_requires_pipeline_elastic_and_removal_of_thermal_only_marker(self):
        source = self.root / "source"
        source.mkdir()
        self.assertFalse(self.ready("thermal", source))
        pipeline = source / "apps/chipcae-solve/src/fvm_pipeline.cpp"
        pipeline.parent.mkdir(parents=True)
        pipeline.write_text(THERMAL_ONLY)
        self.assertTrue(self.ready("thermal", source))
        self.assertFalse(self.ready("warpage", source))
        elastic = source / "solvers/fvm/elastic/include/chipcae/solvers/fvm/elastic.hpp"
        elastic.parent.mkdir(parents=True)
        elastic.touch()
        self.assertFalse(self.ready("warpage", source))
        pipeline.write_text("// elastic wiring present\n")
        self.assertTrue(self.ready("warpage", source))

    def test_assembly_uses_nearest_capability_from_resolved_import_only(self):
        source = self.root / "source"
        pipeline = source / "apps/chipcae-solve/src/fvm_pipeline.cpp"
        pipeline.parent.mkdir(parents=True)
        pipeline.touch()
        exe = self.root / "build/nested/bin/import"
        exe.parent.mkdir(parents=True)
        exe.touch(mode=0o755)
        cap = self.root / "build/import-assets/assembly-capabilities.json"
        near = exe.parent / "import-assets/assembly-capabilities.json"
        write_json(source / "import-assets/assembly-capabilities.json", {"geometry": "ON"})
        with patch.dict(os.environ, {"CHIPCAE_IMPORT_EXE": str(exe)}):
            self.assertFalse(self.ready("assembly", source))
            write_json(cap, {"geometry": "ON"})
            self.assertTrue(self.ready("assembly", source))
            write_json(near, {"geometry": "OFF"})
            self.assertFalse(self.ready("assembly", source))
            near.write_text("invalid JSON")
            self.assertFalse(self.ready("assembly", source))
            write_json(near, {"geometry": "ON"})
            self.assertTrue(self.ready("assembly", source))
        alias = self.root / "import-alias"
        alias.symlink_to(exe)
        with patch.dict(os.environ, {"CHIPCAE_IMPORT_EXE": str(alias)}):
            self.assertTrue(self.ready("assembly", source))
        with patch.dict(os.environ):
            os.environ.pop("CHIPCAE_IMPORT_EXE", None)
            self.assertFalse(self.ready("assembly", source))

    def test_leak_patterns_match_case_insensitive_substrings(self):
        self.assertEqual(driver.leak_check("+FAKE_BOARD_XYZ and Fake_Part_Abc", [
            "fake_board_xyz", "fake_part_abc", "absent"]), ["fake_board_xyz", "fake_part_abc"])
        self.assertEqual(driver.leak_check("+generated fixture", ["fake_board_xyz"]), [])

    def test_solver_return_code_classification(self):
        for rc, expected in ((0, None), (13, "CUT_UNSUPPORTED"), (14, "error"),
                             (-9, "error"), ("timeout", "error"), ("signal:15", "error")):
            with self.subTest(rc=rc):
                self.assertEqual(driver.classify_solve_rc(rc), expected)


def complete_record():
    return {
        "schema": "chipcae.vv_real_case_run/0.2", "kind": "thermal", "case_id": "generated-board",
        "data_class": "synthetic", "materials_provenance": "illustrative", "commit": "1234567",
        "date": "20261119", "host": {"nproc": 2, "mem_total_kib": 1024},
        "readiness": {"ready": True, "reason": "available"}, "needs_attention": [],
        "status_detail": None, "attempts": [], "exit_code": 0,
        "inputs": {"case.json": "a" * 64},
        "commands": [{"stage": "solve_np1_r1", "argv": ["solve"], "exit_code": 0,
                      "wall_s": .1, "peak_rss_kib": 100, "status_detail": None,
                      "bytes_in": None, "bytes_out": 0}],
        "logs": ["logs/solve.stdout.log"],
        "mesh": {"preview_cell_count": 2, "n_cells_hex": 2, "n_cells_cut": 0,
                 "nx0": 2, "ny0": 1, "L": 0, "nz": 1, "padded_cells": 2, "mesh_sha256": "a" * 64},
        "dofs": {"thermal": 2, "mech": 6,
                 "source": "derived: FVM, thermal 1 / mech 3 unknowns per control volume"},
        "solver": [{"name": "fvm.conduction", "preconditioner": "jacobi", "rtol": 1e-12,
                    "iterations": 7, "final_residual": 1e-13}],
        "energy": {k: v for k, v in ENERGY.items() if k != "iterations"},
        "summary": {"T_max": 320., "warpage_pv": 0., "U_mag_max": 0.,
                    "methods": {"T_max": "FVM cell centers", "warpage_pv": THERMAL_ONLY,
                                "U_mag_max": THERMAL_ONLY}},
        "temperature": {"T_vertex_min": 320., "T_vertex_max": 320.,
                        "T_cell_min": 320., "T_cell_max": 320.},
        "displacement": None, "assembly": None,
        "digests": {"np1_r1": "a" * 64, "np1_r2": "a" * 64},
        "file_sha256": {"manifest": "b" * 64, "vtkhdf": "c" * 64},
        "checks": {**{f"C{i}": True for i in range(1, 11)}, "C8": None},
        "missing": [], "verdict": "pass", "notes": ["MPI not requested"],
    }


def complete_assembly_record(w_ready=True):
    record = complete_record()
    record["kind"] = "assembly"
    record["assembly"] = dict(welded_interfaces=0, bodies=["lid", "stiffener"],
                              split_layers=0, b_tier_defects=[])
    record["checks"].update(A1=True, A2=True, A3=None)
    if w_ready:
        record["displacement"] = dict(U_fixed_face_max_abs=None, U_mean=[0., 0., 0.],
                                      warpage_pv_vertex_recompute=0.)
        record["notes"].append("Rigid321 displacement diagnostic")
        record["checks"].update(W1=True, W2=True, W4=True)
    return record


class RecordChecks(ContractTest):
    def test_missing_dispatches_byte_rules_by_persisted_schema(self):
        for schema, expected in (
                ("chipcae.vv_real_case_run/0.1", []),
                ("chipcae.vv_real_case_run/0.2",
                 ["commands[1].bytes_in", "commands[2].bytes_out", "commands[3].bytes_in"])):
            with self.subTest(schema=schema):
                record = complete_record()
                record["schema"] = schema
                record["commands"] = [dict(stage=stage, argv=[stage], exit_code=0,
                                            wall_s=0., peak_rss_kib=0, status_detail=None)
                                      for stage in ("preview", "import", "solve_main", "readback_main")]
                record = read_json(write_json(self.root / "run_record.json", record))
                self.assertEqual(driver._missing(record), expected)
                self.assertIs(driver._check_c9(record), not expected)
                record["energy"]["heat_in"] = None
                self.assertEqual(driver._missing(record), expected + ["energy.heat_in"])
                self.assertIs(driver._check_c9(record), False)

    def test_missing_rejects_unsupported_schema_instead_of_assuming_byte_rules(self):
        for schema in (None, "CHIPCAE.vv_real_case_run/0.2",
                       "chipcae.vv_real_case_run/0.3", "chipcae.vv_real_case_run/0.4"):
            with self.subTest(schema=schema):
                record = complete_record()
                if schema is None:
                    del record["schema"]
                else:
                    record["schema"] = schema
                with self.assertRaisesRegex(RuntimeError, "schema"):
                    driver._missing(record)

    def test_darwin_host_memory_keeps_complete_record_passing(self):
        with patch.object(sys, "platform", "darwin"), \
                patch.object(Path, "read_text", side_effect=FileNotFoundError), \
                patch.object(subprocess, "check_output", return_value="8589934592\n"):
            host = driver._host()
        self.assertEqual(host["mem_total_kib"], 8388608)
        record = complete_record()
        record["host"] = host
        folder = self.root / "darwin-record"
        (folder / "inputs").mkdir(parents=True)
        driver._finalize(record, folder, False)
        self.assertEqual(record["exit_code"], 0)
        self.assertIs(record["checks"]["C9"], True)
        self.assertEqual(record["missing"], [])
        self.assertEqual(read_json(folder / "run_record.json"), record)
        self.assertEqual(check_file(folder / "result.json"), [])

    def test_darwin_memory_probe_errors_remain_explicit_missing_data(self):
        for response in ("invalid", "0", "-1024", OSError("sysctl unavailable"),
                         subprocess.CalledProcessError(1, ["sysctl"]),
                         subprocess.TimeoutExpired(["sysctl"], 5)):
            with self.subTest(response=response):
                kwargs = {"side_effect": response} if isinstance(response, Exception) else {"return_value": response}
                with patch.object(sys, "platform", "darwin"), \
                        patch.object(subprocess, "check_output", **kwargs):
                    host = driver._host()
                self.assertIsNone(host["mem_total_kib"])
                record = complete_record()
                record["host"] = host
                self.assertIn("host.mem_total_kib", driver._missing(record))
                self.assertIs(driver._check_c9(record), False)

    def test_assembly_a3_aggregates_finalized_failures_and_required_nulls(self):
        failures = ("C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "A1", "A2", "W1", "W2", "W4")
        variants = [(key, False) for key in failures]
        variants += [("C6", None), ("W4", None), ("C10", "invalid-commit"), ("C9", "missing-data")]
        for index, (check, value) in enumerate(variants):
            with self.subTest(check=check, value=value):
                record = complete_assembly_record()
                if check == "C10":
                    record["commit"] = "invalid"
                elif check == "C9":
                    record["energy"]["heat_in"] = None
                else:
                    record["checks"][check] = value
                folder = self.root / f"assembly-aggregate-{index}"
                (folder / "inputs").mkdir(parents=True)
                driver._finalize(record, folder, False)
                self.assertIs(record["checks"]["A3"], False)
                self.assertEqual(record["exit_code"], 1)
                self.assertEqual(read_json(folder / "run_record.json"), record)
                self.assertEqual(read_json(folder / "result.json")["verdict"], "fail")
                if check == "C10":
                    self.assertIs(record["checks"]["C10"], False)
                    self.assertIs(record["checks"]["C9"], True)
                elif check == "C9" or value is None:
                    self.assertIs(record["checks"]["C9"], False)

    def test_assembly_a3_allows_explained_nulls_and_retains_dependency_null(self):
        for dependency in (False, True):
            with self.subTest(dependency=dependency):
                record = complete_assembly_record(w_ready=not dependency)
                record["checks"]["C6"] = None
                record["notes"].append("C6: custom loads / body-source bounds 待定")
                if dependency:
                    record["checks"]["C1"] = None
                    record["needs_attention"] = [{"item": "W", "reason": "elastic upstream unavailable"}]
                folder = self.root / f"assembly-allowed-null-{dependency}"
                (folder / "inputs").mkdir(parents=True)
                driver._finalize(record, folder, False)
                self.assertIs(record["checks"]["A3"], None if dependency else True)
                self.assertEqual(record["exit_code"], 77 if dependency else 0)
                self.assertIs(record["checks"]["C9"], None if dependency else True)
                self.assertEqual(read_json(folder / "run_record.json"), record)
                self.assertEqual(read_json(folder / "result.json")["verdict"], "skip" if dependency else "pass")

    def test_failure_precedes_dependency_and_result_keeps_approved_metadata(self):
        for failure, expected_exit, expected_verdict in ((False, 77, "skip"), (True, 1, "fail")):
            with self.subTest(failure=failure):
                record = complete_record()
                record["checks"] = dict.fromkeys(record["checks"])
                record["checks"]["C1"] = False if failure else None
                record["needs_attention"] = [{"item": "W", "reason": "synthetic dependency unavailable"}]
                driver._set_verdict(record, False)
                self.assertEqual(record["exit_code"], expected_exit)
                result = driver._result(record)
                self.assertEqual(result["verdict"], expected_verdict)
                self.assertIsNone(result["reference"])
                self.assertEqual(set(result["qoi"]), {"T_max"})
                self.assertTrue(any("无解析解" in note for note in result["notes"]))
                path = write_json(self.root / "result.json", result)
                self.assertEqual(check_file(path), [])
                self.assertIs(driver._check_c10(path, "synthetic"), True)

    def test_c9_complete_applicable_record_and_unexplained_null(self):
        record = complete_record()
        self.assertIs(driver._check_c9(record), True)
        record["energy"]["heat_in"] = None
        # Empty missing[] must not conceal an unexplained null in an applicable field.
        self.assertIs(driver._check_c9(record), False)

    def test_c9_check_mentions_do_not_explain_nullable_checks(self):
        for check in ("C6", "W3", "W5"):
            for index, notes in enumerate((
                    [f"{check} failed"], [f"{check}: auxiliary assertion failed"],
                    [f"{check}: failed", "unrelated bounds 待定; tolerance 待定; comparison undefined"],
                    [f"diagnostic mentions {check}; bounds 待定; tolerance 待定; comparison undefined"],
                    [f"{check}0: bounds 待定; tolerance 待定; comparison undefined"])):
                with self.subTest(check=check, notes=notes):
                    record = complete_record()
                    record["kind"] = "warpage"
                    record["displacement"] = dict(U_fixed_face_max_abs=0., U_mean=[0., 0., 0.],
                                                  warpage_pv_vertex_recompute=0.)
                    record["checks"].update(dict.fromkeys((f"W{i}" for i in range(1, 6)), True))
                    record["checks"][check] = None
                    record["notes"].extend(notes)
                    self.assertIn(f"checks.{check}", driver._missing(record))
                    self.assertIs(driver._check_c9(record), False)
                    folder = self.root / f"{check}_{index}"
                    (folder / "inputs").mkdir(parents=True)
                    driver._finalize(record, folder, False)
                    self.assertEqual(record["exit_code"], 1)
                    self.assertIs(record["checks"]["C9"], False)
                    self.assertIn(f"checks.{check}", record["missing"])
                    self.assertEqual(read_json(folder / "result.json")["verdict"], "fail")

    def test_c9_accepts_explicit_check_specific_pending_or_inapplicable_reasons(self):
        for check, note in (
                ("C6", "C6: custom loads / body-source bounds 待定; no invented temperature threshold"),
                ("W3", "W3: Rigid321 mean diagnostic only, tolerance 待定"),
                ("W5", "W5: noncut FEM comparison inapplicable to cut input"),
                ("W5", "W5: FEM comparison is a synthetic noncut assertion; real result diagnostic only")):
            with self.subTest(check=check, note=note):
                record = complete_record()
                record["kind"] = "warpage"
                record["displacement"] = dict(U_fixed_face_max_abs=0., U_mean=[0., 0., 0.],
                                              warpage_pv_vertex_recompute=0.)
                record["checks"].update(dict.fromkeys((f"W{i}" for i in range(1, 6)), True))
                record["checks"][check] = None
                record["notes"].append(note)
                if "real result" in note:
                    record["data_class"] = "real"
                self.assertNotIn(f"checks.{check}", driver._missing(record))
                self.assertIs(driver._check_c9(record), True)

        # A zero reference PV is a hard W5 failure, never a nullable comparison.
        record = complete_record()
        record["kind"] = "warpage"
        record["displacement"] = dict(U_fixed_face_max_abs=0., U_mean=[0., 0., 0.],
                                      warpage_pv_vertex_recompute=0.)
        record["checks"].update(dict.fromkeys((f"W{i}" for i in range(1, 6)), True))
        record["checks"]["W5"] = None
        record["notes"].append("W5: zero FEM warpage denominator; comparison undefined")
        self.assertIn("checks.W5", driver._missing(record))
        self.assertIs(driver._check_c9(record), False)

    def test_c9_dependency_interruption_allows_unavailable_fields(self):
        record = complete_record()
        record.update(exit_code=77, verdict="needs_attention", energy=None,
                      readiness={"ready": False, "reason": "fvm-case-e2e unavailable"},
                      needs_attention=[{"item": "T", "reason": "fvm-case-e2e unavailable"}],
                      missing=["energy"], notes=["dependency interrupted all solve stages"])
        record["checks"] = {key: None for key in record["checks"]}
        self.assertIsNone(driver._check_c9(record))

    def test_c9_requires_c10_before_completeness_can_pass(self):
        record = complete_record()
        record["checks"].update(C9=None, C10=None)
        self.assertIs(driver._check_c9(record), False)
        record["checks"]["C10"] = True
        self.assertIs(driver._check_c9(record), True)

    def test_finalized_completeness_agrees_with_missing_c10(self):
        record = complete_record()
        record["commit"] = "unknown"
        record["needs_attention"] = [{"item": "W", "reason": "upstream unavailable"}]
        record["checks"].update(C1=False, C9=None, C10=None)
        folder = self.root / "finalized"
        (folder / "inputs").mkdir(parents=True)
        driver._finalize(record, folder, False)
        self.assertIsNone(record["checks"]["C10"])
        self.assertEqual(record["missing"], ["checks.C10"])
        self.assertIs(record["checks"]["C9"], False)
        self.assertIs(driver._check_c9(record), record["checks"]["C9"])
        self.assertEqual(read_json(folder / "run_record.json"), record)
        self.assertEqual(read_json(folder / "result.json")["verdict"], "fail")

    def test_c10_synthetic_empty_and_real_exact_d03_singleton(self):
        for data_class, reasons in (("synthetic", []),
                                    ("real", ["real result must stay local (D03)"])):
            with self.subTest(data_class=data_class):
                path = write_json(self.root / "result.json", result_fixture(data_class))
                self.assertEqual(check_file(path), reasons)
                self.assertIs(driver._check_c10(path, data_class), True)
                value = result_fixture(data_class)
                value["commit"] = "invalid"
                write_json(path, value)
                self.assertIs(driver._check_c10(path, data_class), False)


class RunRecordValidation(ContractTest):
    def validator(self):
        validate = getattr(driver, "_validate_run_record", None)
        self.assertTrue(callable(validate), "missing internal run-record validation gate")
        return validate

    def malformed_records(self):
        for field in ("bytes_in", "bytes_out"):
            for label, value in (("omitted", None), ("wrong_case", None),
                                 ("true", True), ("false", False), ("fraction", 1.5),
                                 ("negative", -1), ("string", "1"),
                                 ("nan", float("nan")), ("infinity", float("inf"))):
                record = complete_record()
                record["commands"] = [copy.deepcopy(record["commands"][0]) for _ in range(3)]
                command = record["commands"][2]
                if label in ("omitted", "wrong_case"):
                    del command[field]
                    if label == "wrong_case":
                        command[field.title()] = 0
                else:
                    command[field] = value
                yield field, label, record

    def test_validator_accepts_independent_nullable_nonnegative_integer_bytes(self):
        validate = self.validator()
        for bytes_in in (None, 0, 17):
            for bytes_out in (None, 0, 29):
                with self.subTest(bytes_in=bytes_in, bytes_out=bytes_out):
                    record = complete_record()
                    record["commands"][0].update(bytes_in=bytes_in, bytes_out=bytes_out)
                    self.assertIsNone(validate(record))

    def test_validator_accepts_empty_command_list(self):
        record = complete_record()
        record["commands"] = []
        self.assertIsNone(self.validator()(record))

    def test_validator_rejects_writer_schema_other_than_exact_0_2(self):
        validate = self.validator()
        for schema in ("omitted", None, "chipcae.vv_real_case_run/0.1",
                       "CHIPCAE.vv_real_case_run/0.2", "chipcae.vv_real_case_run/0.3",
                       "chipcae.vv_real_case_run/0.4"):
            with self.subTest(schema=schema):
                record = complete_record()
                if schema == "omitted":
                    del record["schema"]
                else:
                    record["schema"] = schema
                with self.assertRaisesRegex(RuntimeError, "schema"):
                    validate(record)

    def test_validator_rejects_malformed_bytes_with_command_index_and_field(self):
        validate = self.validator()
        for field, label, record in self.malformed_records():
            with self.subTest(field=field, value=label):
                with self.assertRaises(RuntimeError) as raised:
                    validate(record)
                self.assertIn(field, str(raised.exception))
                self.assertRegex(str(raised.exception), r"\b2\b")

    def test_finalize_rejects_malformed_bytes_before_sanitization_or_persistence(self):
        for field, label, record in self.malformed_records():
            with self.subTest(field=field, value=label):
                folder = self.root / f"{field}-{label}"
                (folder / "inputs").mkdir(parents=True)
                with patch.object(driver, "_clean_json", wraps=driver._clean_json) as clean:
                    with self.assertRaises(RuntimeError):
                        driver._finalize(record, folder, False)
                clean.assert_not_called()
                self.assertFalse((folder / "run_record.json").exists())


class IOByteContracts(ContractTest):
    """N20 A: file sizes and applicability, without a numerical reader dependency."""

    def byte_helper(self, name):
        helper = getattr(driver, name, None)
        self.assertTrue(callable(helper), f"missing internal byte accounting helper: {name}")
        return helper

    def known_files(self, root):
        root.mkdir(parents=True, exist_ok=True)
        manifest = (b'{"steps":[{"n":0,"file":"results/field.vtkhdf"},'
                    b'{"n":1,"file":"out/step-1.vtkhdf"}]}\n')
        paths = [root / "manifest.json", root / "results/field.vtkhdf", root / "out/step-1.vtkhdf"]
        for path, raw in zip(paths, (manifest, b"1234567", b"abcdefghijk")):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(raw)
        return paths, len(manifest) + 18

    def test_i6_counts_all_manifest_targets_with_exact_known_sizes(self):
        paths, expected = self.known_files(self.root / "run")
        self.assertEqual(sum(os.stat(path).st_size for path in paths), expected)
        actual = self.byte_helper("_i6_bytes")(paths[0].parent)
        self.assertIs(type(actual), int)
        self.assertEqual(actual, expected)

    def test_i6_ignores_every_unlisted_artifact_and_nonstandard_target_is_included(self):
        paths, expected = self.known_files(self.root / "run")
        count = self.byte_helper("_i6_bytes")
        self.assertEqual(count(paths[0].parent), expected)
        for index, name in enumerate(("events.bin", "result.json", "sample.vv_result.json",
                "run_record.json", "run_record.md", "readback.json", "io_stats.json",
                "control.jsonl", "preview/mesh.vtkhdf", "logs/solve.log", "out/step-99.vtkhdf")):
            path = paths[0].parent / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"x" * (index + 23))
        self.assertEqual(count(paths[0].parent), expected)
        paths[1].write_bytes(b"12345678")
        self.assertEqual(count(paths[0].parent), expected + 1)

    @symlink_tmpdir
    def test_i6_deduplicates_resolved_paths_and_follows_symlink_target(self):
        target = self.root / "field.vtkhdf"
        target.write_bytes(b"1234567")
        (self.root / "alias.vtkhdf").symlink_to(target.name)
        manifest = (b'{"steps":[{"file":"field.vtkhdf"},{"file":"./field.vtkhdf"},'
                    b'{"file":"alias.vtkhdf"},{"file":"manifest.json"}]}')
        (self.root / "manifest.json").write_bytes(manifest)
        self.assertEqual(self.byte_helper("_i6_bytes")(self.root), len(manifest) + 7)
        count = self.byte_helper("_regular_file_bytes")
        self.assertEqual(count([target, self.root / "./field.vtkhdf", self.root / "alias.vtkhdf"]), 7)
        self.assertEqual(count([self.root / "alias.vtkhdf"]), os.stat(target).st_size)
        self.assertEqual(count([]), 0)

    def test_i6_empty_or_absent_steps_counts_only_manifest(self):
        count = self.byte_helper("_i6_bytes")
        for raw in (b'{}', b'{"steps":[]}'):
            with self.subTest(manifest=raw):
                path = self.root / "manifest.json"
                path.write_bytes(raw)
                self.assertEqual(count(self.root), len(raw))
                self.assertEqual(count(self.root), os.stat(path).st_size)

    def test_i6_zero_byte_target_is_an_integer_and_not_missing(self):
        path = self.root / "empty.vtkhdf"
        path.touch()
        manifest = self.root / "manifest.json"
        manifest.write_bytes(b'{"steps":[{"file":"empty.vtkhdf"}]}')
        count = self.byte_helper("_i6_bytes")
        value = count(self.root)
        self.assertIs(type(value), int)
        self.assertEqual(value, os.stat(manifest).st_size)
        zero = self.byte_helper("_regular_file_bytes")([path])
        self.assertIs(type(zero), int)
        self.assertEqual(zero, 0)
        record = complete_record()
        record["commands"][0]["bytes_out"] = value
        self.assertNotIn("commands[0].bytes_out", driver._missing(record))

    @symlink_tmpdir
    def test_i6_invalid_or_unstatable_collection_returns_no_partial_total(self):
        count = self.byte_helper("_i6_bytes")
        regular = self.byte_helper("_regular_file_bytes")
        for mode in ("manifest_missing", "target_missing", "directory", "stat_error",
                     "invalid_json", "invalid_steps", "invalid_step", "missing_file_key", "invalid_file"):
            with self.subTest(mode=mode):
                root = self.root / mode
                paths, _ = self.known_files(root)
                if mode == "manifest_missing":
                    paths[0].unlink()
                elif mode in ("target_missing", "directory"):
                    paths[2].unlink()
                    if mode == "directory":
                        paths[2].mkdir()
                elif mode == "invalid_json":
                    paths[0].write_bytes(b'{')
                elif mode == "invalid_steps":
                    paths[0].write_bytes(b'{"steps":{}}')
                elif mode == "invalid_step":
                    paths[0].write_bytes(b'{"steps":[null]}')
                elif mode == "missing_file_key":
                    paths[0].write_bytes(b'{"steps":[{}]}')
                elif mode == "invalid_file":
                    paths[0].write_bytes(b'{"steps":[{"file":17}]}')
                original_stat = os.stat
                resolving = False

                def stat(path, *args, **kwargs):
                    nonlocal resolving
                    # resolve() can call os.stat; nested calls must use the real stat.
                    if resolving:
                        return original_stat(path, *args, **kwargs)
                    resolving = True
                    try:
                        matches = mode == "stat_error" and Path(path).resolve() == paths[2].resolve()
                    finally:
                        resolving = False
                    if matches:
                        raise PermissionError("synthetic target stat failure")
                    return original_stat(path, *args, **kwargs)

                with patch.object(driver.os, "stat", side_effect=stat):
                    self.assertIsNone(count(root))
                    if mode in ("target_missing", "directory", "stat_error"):
                        self.assertIsNone(regular(paths[1:]))

    @symlink_tmpdir
    def test_regular_file_size_comes_from_following_stat_not_content_length(self):
        target = self.root / "field"
        target.write_bytes(b"1234567")
        alias = self.root / "alias"
        alias.symlink_to(target.name)
        count = self.byte_helper("_regular_file_bytes")
        original_stat = os.stat
        resolving = False

        def stat(path, *args, **kwargs):
            nonlocal resolving
            result = original_stat(path, *args, **kwargs)
            # Keep stat calls made by resolve() outside the size override.
            if resolving:
                return result
            resolving = True
            try:
                matches = Path(path).resolve() in (target.resolve(), alias.resolve())
            finally:
                resolving = False
            if matches:
                fields = list(result)
                fields[6] = 101  # st_size; a distinct oracle from the seven-byte content.
                return os.stat_result(fields)
            return result

        with patch.object(driver.os, "stat", side_effect=stat):
            self.assertEqual(count([alias]), 101)

    def test_measured_always_has_both_nullable_byte_keys_and_preserves_metrics(self):
        for stage in ("import", "preview", "solve_np1_r1", "readback_np1_r1", "unknown"):
            with self.subTest(stage=stage):
                record = {"commands": [], "logs": []}
                entry = driver._measured([sys.executable, "-c", "pass"], stage, self.root, record, 5)
                self.assertIn("bytes_in", entry)
                self.assertIn("bytes_out", entry)
                self.assertIsNone(entry["bytes_in"])
                self.assertIsNone(entry["bytes_out"])
                self.assertTrue(math.isfinite(entry["wall_s"]))
                self.assertGreaterEqual(entry["wall_s"], 0)
                self.assertIs(type(entry["peak_rss_kib"]), int)

    def test_missing_bytes_applicability_uses_actual_zero_based_command_indices(self):
        record = complete_record()
        stages = ("unknown", "preview", "import", "solve_main", "readback_main", "solve_failed")
        record["commands"] = [dict(stage=stage, argv=[stage], exit_code=14 if stage == "solve_failed" else 0,
                                    wall_s=0., peak_rss_kib=0, status_detail=None,
                                    bytes_in=None, bytes_out=None) for stage in stages]
        expected = {f"commands[{index}].{field}" for index, entry in enumerate(record["commands"])
                    for field in (("bytes_in",) if entry["stage"] == "import"
                                  or entry["stage"].startswith("readback_") else
                                  ("bytes_out",) if entry["stage"].startswith("solve_") else ())}
        self.assertEqual(set(driver._missing(record)), expected)
        for index, entry in enumerate(record["commands"]):
            if entry["stage"] == "import" or entry["stage"].startswith("readback_"):
                entry["bytes_in"] = 0
            elif entry["stage"].startswith("solve_"):
                entry["bytes_out"] = 0
        self.assertEqual(driver._missing(record), [])
        record["energy"]["heat_in"] = None
        self.assertEqual(driver._missing(record), ["energy.heat_in"])

    def solve_fixture(self):
        inputs = self.root / "inputs"
        inputs.mkdir()
        write_json(inputs / "case.json", {})
        write_json(inputs / "profile_r1.json", {"ranks": 1})
        solver = self.root / "solve"
        solver.write_text("#!" + sys.executable + "\nimport shutil,sys\nfrom pathlib import Path\n"
                          "shutil.copytree(Path(__file__).parent/'template', "
                          "Path(sys.argv[sys.argv.index('--out')+1]))\n")
        solver.chmod(0o755)
        reader = self.root / "source/tools/vv/result_summary.py"
        reader.parent.mkdir(parents=True)
        reader.write_text("import sys\nfrom pathlib import Path\n"
                          "Path(sys.argv[sys.argv.index('-o')+1]).write_text('{}')\n")
        return inputs, {"solve": str(solver)}, self.root / "source"

    @symlink_tmpdir
    def test_solve_and_started_readback_record_unavailable_i6_as_exact_missing_paths(self):
        inputs, exes, source = self.solve_fixture()
        template = self.root / "template"
        for mode in ("manifest_missing", "target_missing", "directory", "stat_error"):
            with self.subTest(mode=mode):
                shutil.rmtree(template, ignore_errors=True)
                paths, _ = self.known_files(template)
                (template / "events.bin").write_bytes(event_bytes())
                if mode == "manifest_missing":
                    paths[0].unlink()
                elif mode in ("target_missing", "directory"):
                    paths[2].unlink()
                    if mode == "directory":
                        paths[2].mkdir()
                output = self.root / mode
                original_stat = os.stat
                resolving = False

                def stat(path, *args, **kwargs):
                    nonlocal resolving
                    # resolve() can call os.stat; nested calls must use the real stat.
                    if resolving:
                        return original_stat(path, *args, **kwargs)
                    resolving = True
                    try:
                        matches = (mode == "stat_error" and Path(path).resolve()
                                   == (output / "out/step-1.vtkhdf").resolve())
                    finally:
                        resolving = False
                    if matches:
                        raise PermissionError("synthetic output stat failure")
                    return original_stat(path, *args, **kwargs)

                record = complete_record()
                # Put unrelated commands first so hard-coded command indices cannot pass.
                record["commands"] = [dict(record["commands"][0])]
                with patch.object(driver.os, "stat", side_effect=stat), \
                        patch.object(driver, "_i6_bytes", wraps=driver._i6_bytes) as sample:
                    driver._solve_run(record, self.root, inputs, output, mode, 1, exes, None, 5, source)
                missing_paths = []
                for stage, field in (("solve_" + mode, "bytes_out"), ("readback_" + mode, "bytes_in")):
                    index = next(i for i, entry in enumerate(record["commands"]) if entry["stage"] == stage)
                    entry = record["commands"][index]
                    self.assertIn(field, entry)
                    self.assertIsNone(entry[field])
                    self.assertIn(f"commands[{index}].{field}", driver._missing(record))
                    missing_paths.append(f"commands[{index}].{field}")
                driver._finalize(record, self.root, False)
                self.assertIs(record["checks"]["C9"], False)
                for path in missing_paths:
                    self.assertIn(path, record["missing"])
                    self.assertIn(path, read_json(self.root / "run_record.json")["missing"])
                sample.assert_called_once_with(output)

    def test_same_suffix_pairs_keep_each_output(self):
        inputs, exes, source = self.solve_fixture()
        paths, expected = self.known_files(self.root / "template")
        (paths[0].parent / "events.bin").write_bytes(event_bytes())
        record = complete_record()
        record["commands"] = []
        for name in ("first", "second"):
            driver._solve_run(record, self.root, inputs, self.root / name, "same", 1,
                              exes, None, 5, source)
            paths[1].write_bytes(b"123456789")
        self.assertEqual([entry["stage"] for entry in record["commands"]],
                         ["solve_same", "readback_same"] * 2)
        for offset, total in ((0, expected), (2, expected + 2)):
            solve, readback = record["commands"][offset:offset + 2]
            output = Path(solve["argv"][solve["argv"].index("--out") + 1])
            self.assertEqual(Path(readback["argv"][2]), output)
            self.assertEqual(solve.get("bytes_out"), total)
            self.assertEqual(readback.get("bytes_in"), total)
            self.assertIs(type(solve["bytes_out"]), int)
            self.assertIs(type(readback["bytes_in"]), int)

    def test_solve_and_readback_share_one_sample_and_zero_byte_targets_are_not_missing(self):
        inputs, exes, source = self.solve_fixture()
        paths, _ = self.known_files(self.root / "template")
        for path in paths[1:]:
            path.write_bytes(b"")
        (paths[0].parent / "events.bin").write_bytes(event_bytes())
        expected = os.stat(paths[0]).st_size
        output = self.root / "empty-targets"
        count = self.byte_helper("_i6_bytes")
        sampled = []

        def observe(path):
            value = count(path)
            sampled.append((Path(path), value))
            return value

        measured = driver._measured

        def observe_command(argv, stage, *args, **kwargs):
            if stage.startswith("readback_"):
                self.assertEqual(sampled, [(output, expected)],
                                 "the shared bytes must be sampled before starting readback")
            return measured(argv, stage, *args, **kwargs)

        record = complete_record()
        record["commands"] = []
        with patch.object(driver, "_i6_bytes", side_effect=observe), \
                patch.object(driver, "_measured", side_effect=observe_command):
            driver._solve_run(record, self.root, inputs, output, "empty", 1, exes, None, 5, source)
        self.assertEqual(sampled, [(output, expected)])
        solve, readback = record["commands"]
        self.assertIs(type(solve["bytes_out"]), int)
        self.assertIs(type(readback["bytes_in"]), int)
        self.assertEqual(solve["bytes_out"], expected)
        self.assertEqual(readback["bytes_in"], expected)
        self.assertEqual(driver._missing(record), [])

    def test_readback_keeps_solve_snapshot_when_target_grows_after_sampling(self):
        inputs, exes, source = self.solve_fixture()
        paths, _ = self.known_files(self.root / "template")
        (paths[0].parent / "events.bin").write_bytes(event_bytes())
        # Explicit fixture paths provide an oracle independent of _i6_bytes.
        original_total = sum(os.stat(path).st_size for path in paths)
        output = self.root / "growing-target"
        output_paths = [output / path.relative_to(paths[0].parent) for path in paths]
        sample = driver._i6_bytes
        sampled = []

        def sample_then_grow(path):
            value = sample(path)
            sampled.append((Path(path), value))
            with output_paths[1].open("ab") as target:
                target.write(b"grew after solve snapshot")
            return value

        measured = driver._measured
        readback_snapshots = []

        def observe_readback(argv, stage, *args, **kwargs):
            if stage.startswith("readback_"):
                before = [os.stat(path).st_size for path in output_paths]
                entry = measured(argv, stage, *args, **kwargs)
                after = [os.stat(path).st_size for path in output_paths]
                readback_snapshots.append((before, after))
                return entry
            return measured(argv, stage, *args, **kwargs)

        record = complete_record()
        record["commands"] = []
        with patch.object(driver, "_i6_bytes", side_effect=sample_then_grow), \
                patch.object(driver, "_measured", side_effect=observe_readback):
            driver._solve_run(record, self.root, inputs, output, "growing", 1, exes, None, 5, source)
        self.assertEqual(len(readback_snapshots), 1)
        before, after = readback_snapshots[0]
        self.assertNotEqual(sum(before), original_total, "mutation must precede readback")
        self.assertEqual(before, after, "readback must leave the I6 collection unchanged")
        solve, readback = record["commands"]
        self.assertEqual(solve["exit_code"], 0)
        self.assertEqual(readback["exit_code"], 0)
        self.assertIs(type(solve["bytes_out"]), int)
        self.assertIs(type(readback["bytes_in"]), int)
        self.assertEqual(solve["bytes_out"], original_total)
        self.assertEqual(readback["bytes_in"], original_total)
        self.assertEqual(sampled, [(output, original_total)], "one sample per solve/readback pair")


class FemvemVariantContracts(ContractTest):
    def test_femvem_variant_constructors_preserve_unrelated_fields_and_deep_copy(self):
        for order in (1, 2):
            for name in ("W3", "W5"):
                with self.subTest(order=order, variant=name):
                    case = {
                        "schema": "chipcae.case/1.0", "x-vem-order": order,
                        "physics": [
                            {"id": "heat", "solver": "fvm.conduction", "mode": "steady"},
                            {"id": "elastic", "solver": "fem_vem.solid",
                             "temp_from": "heat", "T_ref": 301.}],
                        "constraints": {"rigid": "3-2-1"},
                        "loads": [{"type": "fixed_temperature", "target": "face:zmin", "T": 310.}],
                        "mesh": {"nx": 4, "ny": 4, "levels": 0},
                        "solver": {"linear": {"preconditioner": "pmg_colagg",
                                              "rtol": 1e-12, "max_iter": 999}},
                        "output": {"format": "vtkhdf"},
                    }
                    original = copy.deepcopy(case)
                    constructor = getattr(driver, "_femvem_" + name.lower() + "_variant", None)
                    self.assertTrue(callable(constructor), name + " variant constructor is missing")
                    variant = constructor(case)
                    expected = copy.deepcopy(original)
                    if name == "W3":
                        expected["constraints"] = {"fixed": [{"target": "face:zmin"}]}
                        expected["solver"]["linear"]["preconditioner"] = "boomeramg"
                        self.assertEqual(variant["x-vem-order"], order)
                    else:
                        expected["physics"][0]["solver"] = "fem.conduction"
                        expected["physics"][1]["solver"] = "fem.solid"
                        del expected["x-vem-order"]
                        expected["solver"]["linear"]["preconditioner"] = "direct"
                        self.assertNotIn("x-vem-order", variant)
                    self.assertEqual(variant, expected)
                    self.assertEqual(case, original)
                    variant["physics"][0]["mode"] = "mutated"
                    variant["physics"][1]["temp_from"] = "mutated"
                    variant["constraints"].clear()
                    variant["loads"][0]["T"] = -1.
                    variant["mesh"]["nx"] = -1
                    variant["solver"]["linear"]["rtol"] = -1.
                    variant["output"]["format"] = "mutated"
                    self.assertEqual(case, original, "nested variant objects must be independent")

    def test_femvem_w3_checker_exact_zero_and_incomplete_volume_data(self):
        fixed = {"fixed": [{"target": "face:zmin"}]}
        for zmin_u, expected in (((0., -0., 0.), True), ((-0., 0., -0.), True),
                                 ((5e-324, 0., 0.), False), ((0., 5e-324, 0.), False),
                                 ((0., 0., 5e-324), False)):
            with self.subTest(zmin_u=zmin_u):
                run = make_run(self.root / "exact", mechanics=FEMVEM,
                               direction=1e-4, zmin_u=zmin_u)
                self.assertIs(driver._check_w3(run, fixed), expected)
        for fault in ("missing_U", "empty_points", "missing_volume_blocks"):
            with self.subTest(fault=fault):
                run = make_run(self.root / fault, mechanics=FEMVEM)
                with self.h5py.File(vtk_path(run), "r+") as output:
                    for name in ("hex", "cut"):
                        block = output["VTKHDF/" + name]
                        if fault == "missing_U":
                            del block["PointData/U"]
                        elif fault == "empty_points":
                            for field in ("Points", "PointData/U"):
                                del block[field]
                                block.create_dataset(field, data=np.empty((0, 3)))
                        else:
                            del output["VTKHDF/" + name]
                self.assertIs(driver._check_w3(run, fixed), False)

    def test_femvem_w5_comparison_uses_independent_pvs_and_boolean_gate(self):
        inside = 1.05e-4
        outside = math.nextafter(inside, math.inf)
        self.assertLessEqual(abs(inside - 1e-4) / 1e-4, 0.05)
        self.assertGreater(abs(outside - 1e-4) / 1e-4, 0.05)
        self.assertEqual(math.nextafter(inside, math.inf), outside)
        for order in (1, 2):
            for primary_pv, reference_pv, expected in (
                    (1e-4, 1e-4, True), (inside, 1e-4, True), (outside, 1e-4, False),
                    (1e-4, 2e-4, False)):
                with self.subTest(order=order, primary_pv=primary_pv, reference_pv=reference_pv):
                    primary = make_run(self.root / "primary", mechanics=FEMVEM,
                                       pv=primary_pv, direction=1e-4)
                    reference = make_run(self.root / "reference", mechanics="fem.solid",
                                         pv=reference_pv, direction=2e-4)
                    manifest = read_json(primary / "manifest.json")
                    manifest["summary"][0]["method"] = (
                        f"Hex27 Q2 + prism VEM k={order} top point DOFs; least-squares plane removal")
                    write_json(primary / "manifest.json", manifest)
                    result, diagnostic = driver._w5_comparison(primary, reference)
                    self.assertIs(type(result), bool)
                    self.assertIs(result, expected, diagnostic)
                    self.assertEqual(diagnostic["status"], "PASS" if expected else "FAIL")
                    self.assertEqual(diagnostic["fvm_direction_sign"], 1)
                    self.assertEqual(diagnostic["fem_direction_sign"], 1)
                    self.assertEqual(diagnostic["fvm_warpage_pv"], primary_pv)
                    self.assertEqual(diagnostic["fem_warpage_pv"], reference_pv)
                    self.assertEqual(diagnostic["relative_difference"],
                                     abs(primary_pv - reference_pv) / reference_pv)


# External programs provide stage fixtures. Stage-only tests also model package
# availability; numerical reader/check tests always use the actual packages.
# Driver orchestration, records and resource measurement run unchanged.
FAKE_CLI = r'''
import json, os, pathlib, shutil, signal, sys, time
root = pathlib.Path(os.environ['REALCASE_TEST_ROOT'])
args = sys.argv[1:]
name = pathlib.Path(sys.argv[0]).name
start_delay = os.environ.get('REALCASE_TEST_START_DELAY', '')
if start_delay:
    delayed_command, seconds = start_delay.split(':')
    if delayed_command == name:
        time.sleep(float(seconds))
trace = root / 'calls.jsonl'
previous = trace.read_text().splitlines() if trace.exists() else []
with trace.open('a') as stream:
    stream.write(json.dumps({'name': name, 'args': args}) + '\n')
mode = os.environ.get('REALCASE_TEST_MODE', 'ok')
def arg(flag):
    return pathlib.Path(args[args.index(flag) + 1])
def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))
if name == 'fake-mpi':
    assert args[:2] == ['-n', '2'], args
    os.execv(args[2], args[2:])
if name == 'fake-generator':
    pathlib.Path(args[0]).mkdir(parents=True, exist_ok=True)
    for part in ('lid', 'stiffener'):
        (pathlib.Path(args[0]) / (part + '.step')).write_text('generated STEP double')
elif name == 'fake-import':
    if mode == 'import7':
        sys.exit(7)
    if mode == 'import9':
        sys.exit(9)
    stack = json.loads((root / 'stack.json').read_text())
    write(arg('-o'), stack)
    report = {'welded_interfaces': 2, 'defects': [], 'parts': {'split_layers': {}}}
    if mode == 'no_weld':
        del report['welded_interfaces']
    write(arg('-o').parent / 'import_report.json', report)
    if '--report' in args:
        # Same shape as chipcae-import's defects report (write_defects_json).
        write(arg('--report'), {'schema_version': 'import-report/1.0', 'code': 'OK',
                                'message': '', 'defects': report['defects']})
    if mode == 'no_defects_report' and '--report' in args:
        arg('--report').unlink()
    if mode == 'bad_defects_json':
        arg('--report').write_text('{"schema_version": "import-report/1.0", "code": "OK"')
    if mode == 'wrong_defects_schema':
        write(arg('--report'), {'schema_version': 'import-report/0.9', 'code': 'OK',
                                'message': '', 'defects': []})
    if mode == 'wrong_defects_code':
        write(arg('--report'), {'schema_version': 'import-report/1.0', 'code': 'INPUT_INVALID',
                                'message': '', 'defects': []})
    if mode == 'orientation_unverified':
        write(arg('--report'), {'schema_version': 'import-report/1.0', 'code': 'OK',
                                'message': 'ORIENTATION_UNVERIFIED: no TOP/BOTTOM Layer/@side mark; '
                                           'source order kept, not valid for formal (RB1) acceptance',
                                'defects': []})
    if '--assembly' not in args and mode != 'no_layer_report':
        # Same place and key as chipcae-import's single-board layer report (import_layers.json).
        warnings = ([] if mode != 'board_orientation_unverified' else
                    ['ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=<unnamed> '
                     'layers=F.Cu:INTERNAL,Core:INTERNAL,B.Cu:INTERNAL; source order kept, not '
                     'valid for formal (RB1) acceptance'])
        write(arg('-o').parent / 'import_layers.json', {'warnings': warnings, 'layers': []})
        if mode == 'bad_layer_report':
            (arg('-o').parent / 'import_layers.json').write_text('{"warnings": [')
    if '--polyset' in args:
        shutil.copyfile(root / 'board.polyset', arg('--polyset'))
elif name == 'fake-preview':
    if mode == 'preview_budget':
        sys.stderr.write('cell_budget: synthetic preview exceeds its default budget\n')
        sys.exit(14)
    print(json.dumps({'stage': 'success', 'cell_count': 2}))
elif name == 'fake-solve':
    case = json.loads(arg('--case').read_text())
    profile = json.loads(arg('--profile').read_text())
    with (root / 'cases.jsonl').open('a') as stream:
        stream.write(json.dumps({'case': case, 'profile': profile, 'out': str(arg('--out'))}) + '\n')
    if mode.startswith('rc'):
        sys.exit(int(mode[2:]))
    if mode == 'leftover_i6_rc14':
        out = arg('--out')
        out.mkdir(parents=True, exist_ok=True)
        (out / 'manifest.json').write_bytes(b'{"steps":[{"file":"step.vtkhdf"}]}')
        (out / 'step.vtkhdf').write_bytes(b'12345678')
        sys.exit(14)
    if mode == 'timeout':
        time.sleep(30)
    if mode == 'signal':
        os.kill(os.getpid(), signal.SIGTERM)
    out = arg('--out')
    auxiliary = out.parent.name if out.parent.parent.name == 'auxiliary' else ''
    if auxiliary in ('W3', 'W5') and mode == 'femvem_' + auxiliary.lower() + '_product_failure':
        sys.stderr.write(auxiliary + ': synthetic product KSP/PC failure reason=-3\n')
        sys.exit(1)
    if mode == 'femvem_empty_failure':
        out.mkdir(parents=True, exist_ok=True)
        write(out / 'manifest.json', {'schema_version': 'chipcae.results/1.0',
                                      'steps': [], 'summary': []})
        shutil.copyfile(root / 'thermal-before-failure.bin', out / 'events.bin')
        sys.stderr.write('vem/solver: KSP/PC failed explicit product solver contract\n')
        sys.exit(1)
    fail_run = (out.name == os.environ.get('REALCASE_TEST_FAIL_RUN')
                and not {'attempt_2', 'auxiliary'} & set(out.parts))
    if fail_run and mode == 'fail_solve':
        if os.environ.get('REALCASE_TEST_MKDIR_BEFORE_FAIL') == '1':
            out.mkdir(parents=True, exist_ok=True)
        sys.exit(14)
    if fail_run and mode == 'fail_signal':
        os.kill(os.getpid(), signal.SIGTERM)
    template = root / 'template'
    if auxiliary in ('W3', 'W5') and (root / ('femvem-' + auxiliary)).exists():
        template = root / ('femvem-' + auxiliary)
    shutil.copytree(template, out, dirs_exist_ok=True)
    if fail_run and mode == 'fail_events':
        (out / 'events.bin').write_bytes(b'invalid event log')
    if fail_run and mode == 'femvem_gate_failure':
        shutil.copyfile(root / 'femvem-bad-events.bin', out / 'events.bin')
    manifest_path = out / 'manifest.json'
    manifest = json.loads(manifest_path.read_text())
    ranks = profile['ranks']
    manifest['partitions']['per_step'] = [ranks]
    if ranks == 2 and mode != 'parallel_partitions':
        import h5py, numpy as np
        with h5py.File(out / 'out/step-0.vtkhdf', 'r+') as f:
            changes = {
                'hex/NumberOfPoints': [8, 8], 'hex/NumberOfCells': [1, 1],
                'hex/NumberOfConnectivityIds': [8, 8], 'hex/Offsets': [0, 8, 0, 8],
                'hex/Connectivity': list(range(8)) * 2,
                'cut/NumberOfPoints': [0, 0], 'cut/NumberOfCells': [0, 0],
                'cut/NumberOfConnectivityIds': [0, 0], 'cut/Offsets': [0, 0],
                'eb_surface/NumberOfPoints': [0, 0], 'eb_surface/Polygons/NumberOfCells': [0, 0],
                'particles/NumberOfPoints': [0, 0], 'particles/Polygons/NumberOfCells': [0, 0]}
            for path, value in changes.items():
                del f['VTKHDF/' + path]
                f.create_dataset('VTKHDF/' + path, data=np.array(value, dtype='i8'))
    loads = case.get('loads', [])
    tref = next((p.get('T_ref') for p in case.get('physics', []) if p.get('id') == 'mech'), None)
    if len(loads) == 2 and all(load.get('type') == 'fixed_temperature'
                               and load.get('T') == tref for load in loads):
        import h5py
        for qoi in manifest['summary']:
            qoi['value'] = tref if qoi['name'] == 'T_max' else 0.
        with h5py.File(out / 'out/step-0.vtkhdf', 'r+') as f:
            for block in ('hex', 'cut'):
                f['VTKHDF/' + block + '/PointData/T'][...] = tref
                f['VTKHDF/' + block + '/PointData/U'][...] = 0.
                f['VTKHDF/' + block + '/CellData/T_cell'][...] = tref
        fault = os.environ.get('REALCASE_TEST_W4_FAULT', '')
        if fault in ('vertex_temperature', 'cell_temperature', 'wrong_uniform_temperature',
                     'no_cell_temperature', 'nonfinite_volume', 'displacement'):
            with h5py.File(out / 'out/step-0.vtkhdf', 'r+') as f:
                if fault == 'wrong_uniform_temperature':
                    for block in ('hex', 'cut'):
                        f['VTKHDF/' + block + '/PointData/T'][...] = tref + 1.
                        f['VTKHDF/' + block + '/CellData/T_cell'][...] = tref + 1.
                    manifest['summary'][1]['value'] = tref + 1.
                elif fault == 'no_cell_temperature':
                    for block in ('hex', 'cut'):
                        del f['VTKHDF/' + block + '/CellData/T_cell']
                elif fault == 'nonfinite_volume':
                    f['VTKHDF/hex/CellData/volume'][0] = float('nan')
                elif fault == 'displacement':
                    f['VTKHDF/hex/PointData/U'][0, 2] = 1e-30
                else:
                    field = 'PointData/T' if fault == 'vertex_temperature' else 'CellData/T_cell'
                    f['VTKHDF/hex/' + field][0] = tref + 1.
        elif fault == 'summary_temperature':
            manifest['summary'][1]['value'] = tref + 1.
        elif fault == 'energy':
            shutil.copyfile(root / 'bad-events.bin', out / 'events.bin')
        elif fault in ('missing_conduction', 'missing_solid'):
            shutil.copyfile(root / (fault + '.bin'), out / 'events.bin')
        elif fault == 'method':
            manifest['summary'][0]['method'] = 'wrong'
        elif fault == 'summary_displacement':
            manifest['summary'][2]['value'] = 1e-30
        elif fault == 'warpage':
            manifest['summary'][0]['value'] = 1e-30
    nsolve = sum(json.loads(line)['name'] == name for line in previous)
    if mode == 'repeat_energy' and nsolve == 1:
        shutil.copyfile(root / 'bad-events.bin', out / 'events.bin')
    if mode == 'repeat_qoi' and nsolve == 1:
        manifest['summary'][1]['value'] += 1e-5
    if ranks == 2 and mode == 'parallel_mesh':
        manifest['mesh']['mesh_sha256'] = 'b' * 64
    if ranks == 2 and mode == 'parallel_partitions':
        manifest['partitions']['per_step'] = [1]
    if ranks == 2 and mode == 'parallel_qoi':
        manifest['summary'][1]['value'] *= 1 + 1e-7
    write(manifest_path, manifest)
    if mode == 'bad_material':
        import h5py
        with h5py.File(out / 'out/step-0.vtkhdf', 'r+') as f:
            f['VTKHDF/hex/CellData/material_id'][...] = 2
    if fail_run and mode == 'fail_readback':
        (out / 'out/step-0.vtkhdf').unlink()
else:
    raise AssertionError('unexpected external stage: ' + name)
'''


class DriverControlFlow(ContractTest):
    def setUp(self):
        super().setUp()
        self.source = self.root / "source"
        self.source.mkdir()
        subprocess.run(["git", "init", "-q", str(self.source)], check=True, capture_output=True)
        subprocess.run(["git", "-C", str(self.source), "-c", "user.name=Acceptance Test",
                        "-c", "user.email=acceptance@example.invalid", "commit", "--allow-empty",
                        "-qm", "synthetic fixture"], check=True, capture_output=True)
        # Readback is the existing production summary reader, even with a temporary source tree.
        (self.source / "tools").symlink_to(SOURCE / "tools", target_is_directory=True)
        self.pipeline = self.source / "apps/chipcae-solve/src/fvm_pipeline.cpp"
        self.pipeline.parent.mkdir(parents=True)
        self.pipeline.touch()
        elastic = self.source / "solvers/fvm/elastic/include/chipcae/solvers/fvm/elastic.hpp"
        elastic.parent.mkdir(parents=True)
        elastic.touch()
        femvem_src = self.source / "solvers/fem/src/product_thermoelastic.cpp"
        femvem_src.parent.mkdir(parents=True)
        femvem_src.touch()
        (self.root / "bad-events.bin").write_bytes(event_bytes(energy=dict(ENERGY, imbalance=2e-9)))
        stack = {"id": "generated", "unit": "m", "outline": {"box": [0, 0, 2, 1]},
                 "symmetry": "none", "package_type": "FCBGA", "layers": [
                     {"name": "board", "kind": "Patterned", "material": "fr4_eq", "thickness": 1.,
                      "n_elem_min": 1, "grading": 1,
                      "copper": {"metal": "copper", "polygons": "board.polyset"},
                      "regions": [{"name": "lid", "body": "lid", "material": "copper",
                                   "box": [0, 0, 1, 1]},
                                  {"name": "ring", "body": "stiffener", "material": "copper",
                                   "box": [1, 0, 2, 1]}]}]}
        write_json(self.root / "stack.json", stack)
        (self.root / "board.polyset").write_bytes(b"synthetic sidecar retained by driver")
        self.bin = self.root / "programs with spaces/bin"
        self.bin.mkdir(parents=True)
        for name in ("import", "preview", "solve", "mpi", "generator"):
            exe = self.bin / ("fake-" + name)
            exe.write_text("#!" + sys.executable + "\n" + FAKE_CLI)
            exe.chmod(0o755)
        write_json(self.bin.parent / "import-assets/assembly-capabilities.json", {"geometry": "ON"})
        self.env = {
            "CHIPCAE_IMPORT_EXE": str(self.bin / "fake-import"),
            "CHIPCAE_PREVIEW_EXE": str(self.bin / "fake-preview"),
            "CHIPCAE_SOLVE_EXE": str(self.bin / "fake-solve"),
            "CHIPCAE_MPIEXEC": str(self.bin / "fake-mpi"),
            "SP4_FIXTURE_GENERATOR": str(self.bin / "fake-generator"),
            "REALCASE_TEST_ROOT": str(self.root), "REALCASE_TEST_MODE": "ok",
            "REALCASE_TEST_W4_FAULT": "",
        }
        env = patch.dict(os.environ, self.env)
        env.start()
        self.addCleanup(env.stop)
        self.params = {"case_id": "generated-board", "data_class": "synthetic",
                       "input": str(SOURCE / "tests/integration/ecad/data/board_4layer.xml"),
                       "material_map": str(SOURCE / "tests/integration/f1130_uncut_cli/material_map.json"),
                       "mechanics": FEMVEM, "linear": {"preconditioner": "gamg", "rtol": 1e-12},
                       "materials": None, "mesh": {"nx": 4, "ny": 4, "levels": 0,
                       "max_ratio": 100, "min_elems_per_layer": 1}, "timeout_s": FAKE_CHILD_TIMEOUT_S}
        self.out = self.root / "outputs"

    def calls(self, name=None):
        path = self.root / "calls.jsonl"
        rows = [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []
        return rows if name is None else [row for row in rows if row["name"] == "fake-" + name]

    def invoke(self, kind="thermal", params=None, nps=None, repeat=2):
        record = driver.run_item(kind, self.params if params is None else params,
                                 self.out, [1] if nps is None else nps, repeat, self.source)
        self.assertIsInstance(record, dict, "run_item must finalize and return a record")
        self.assertIn("exit_code", record)
        return record

    def persisted(self, record):
        paths = list(self.out.rglob("run_record.json"))
        self.assertTrue(paths, "every invocation must persist run_record.json")
        matches = [p for p in paths if read_json(p) == record]
        self.assertTrue(matches, "returned record must be the finalized persisted record")
        folder = matches[-1].parent
        persisted = read_json(matches[-1])
        self.assertEqual(persisted["schema"], "chipcae.vv_real_case_run/0.2")
        validate = getattr(driver, "_validate_run_record", None)
        self.assertTrue(callable(validate), "missing internal run-record validation gate")
        self.assertIsNone(validate(persisted))
        for index, entry in enumerate(persisted["commands"]):
            for field in ("bytes_in", "bytes_out"):
                self.assertIn(field, entry, f"commands[{index}].{field}")
                value = entry[field]
                self.assertTrue(value is None or (type(value) is int and value >= 0),
                                f"commands[{index}].{field}: {value!r}")
        self.assertTrue((folder / "run_record.md").is_file())
        self.assertTrue((folder / "result.json").is_file())
        return folder

    def prepare_thermal_only(self):
        (self.source / "solvers/fem/src/product_thermoelastic.cpp").unlink()
        make_run(self.root / "template", mechanics=FEMVEM, thermal_only=True,
                 thermal_linear=THERMAL_LINEAR)

    def prepare_femvem(self, *, fvm_unready=False, primary_pv=1e-4, reference_pv=1e-4,
                       primary_direction=1e-4, reference_direction=1e-4,
                       zmin_u=(0., 0., 0.)):
        make_run(self.root / "template", mechanics=FEMVEM,
                 pv=primary_pv, direction=primary_direction)
        make_run(self.root / "femvem-W3", mechanics=FEMVEM,
                 pv=1e-4, direction=primary_direction, zmin_u=zmin_u)
        reference = make_run(self.root / "femvem-W5", mechanics="fem.solid",
                             pv=reference_pv, direction=reference_direction)
        manifest = read_json(reference / "manifest.json")
        manifest["summary"][0]["method"] = "FEM top point DOFs; least-squares plane removal"
        write_json(reference / "manifest.json", manifest)
        product = self.source / "solvers/fem/src/product_thermoelastic.cpp"
        product.parent.mkdir(parents=True, exist_ok=True)
        product.touch()
        if fvm_unready:
            self.pipeline.write_text(THERMAL_ONLY)
            (self.source / "solvers/fvm/elastic/include/chipcae/solvers/fvm/elastic.hpp").unlink()
        return dict(self.params, mechanics=FEMVEM, linear={"preconditioner": "gamg"})

    def assert_femvem_evaluated_check(self, record, check, expected):
        self.assertIs(record["checks"][check], expected, record["notes"])
        self.assertFalse(any(note.startswith(check + ": not covered under fem_vem")
                             for note in record["notes"]), record["notes"])
        if expected is False:
            self.assertIn(check + " auxiliary assertion failed", record["notes"])

    def femvem_auxiliary(self, params, *, primary=True, cut=0, notes=()):
        # Use the existing fake products and real _solve_run/readback/error paths.
        # A fresh folder permits multiple table rows without copytree collisions.
        folder = Path(tempfile.mkdtemp(prefix="aux-", dir=self.root))
        inputs = folder / "inputs"
        inputs.mkdir()
        case = driver._case(params)
        write_json(inputs / "case.json", case)
        write_json(inputs / "profile_r1.json", {"ranks": 1})
        record = driver._blank_record("warpage", params, self.source, True)
        record["mesh"]["n_cells_cut"] = cut
        record["checks"]["C1"] = True
        record["notes"].extend(notes)
        driver._auxiliary(record, folder, inputs, case,
                          {"solve": str(self.bin / "fake-solve")}, None,
                          FAKE_CHILD_TIMEOUT_S, self.source,
                          self.root / "template" if primary else None)
        return record, folder

    def test_femvem_w3_auxiliary_exact_zero_and_subnormal_failures(self):
        for zmin_u, expected in (((0., -0., 0.), True), ((-0., 0., -0.), True),
                                 ((5e-324, 0., 0.), False), ((0., 5e-324, 0.), False),
                                 ((0., 0., 5e-324), False)):
            with self.subTest(zmin_u=zmin_u):
                params = self.prepare_femvem(zmin_u=zmin_u)
                retained = ("W3: independent diagnostic retained", "W5: independent diagnostic retained")
                record, _ = self.femvem_auxiliary(params, notes=retained)
                self.assert_femvem_evaluated_check(record, "W3", expected)
                self.assert_femvem_evaluated_check(record, "W5", True)
                for note in retained:
                    self.assertIn(note, record["notes"])

    def test_femvem_w3_auxiliary_missing_displacement_or_volume_is_false(self):
        for fault in ("missing_U", "empty_points", "missing_volume_blocks"):
            with self.subTest(fault=fault):
                params = self.prepare_femvem()
                with self.h5py.File(vtk_path(self.root / "femvem-W3"), "r+") as output:
                    for name in ("hex", "cut"):
                        block = output["VTKHDF/" + name]
                        if fault == "missing_U":
                            del block["PointData/U"]
                        elif fault == "empty_points":
                            for field in ("Points", "PointData/U"):
                                del block[field]
                                block.create_dataset(field, data=np.empty((0, 3)))
                        else:
                            del output["VTKHDF/" + name]
                # Readback can interrupt malformed product output before W3 evaluates.
                # The exact False result itself is covered directly above; neither path may pass.
                record, _ = self.femvem_auxiliary(params)
                self.assertIs(record["checks"]["W3"], False)
                self.assertTrue(any(entry["stage"] == "solve_W3" for entry in record["commands"]))

    def test_femvem_w5_auxiliary_positive_pvs_and_adjacent_five_percent_boundary(self):
        inside = 1.05e-4
        outside = math.nextafter(inside, math.inf)
        self.assertLessEqual(abs(inside - 1e-4) / 1e-4, 0.05)
        self.assertGreater(abs(outside - 1e-4) / 1e-4, 0.05)
        for primary_pv, reference_pv, expected in (
                (1e-4, 1e-4, True), (inside, 1e-4, True), (outside, 1e-4, False),
                (1e-4, 2e-4, False)):
            with self.subTest(primary_pv=primary_pv, reference_pv=reference_pv):
                params = self.prepare_femvem(primary_pv=primary_pv, reference_pv=reference_pv)
                record, _ = self.femvem_auxiliary(params)
                self.assert_femvem_evaluated_check(record, "W5", expected)
                diagnostic = record["diagnostic_fem_comparison"]
                self.assertIs(type(record["checks"]["W5"]), bool)
                self.assertEqual(diagnostic["fvm_warpage_pv"], primary_pv)
                self.assertEqual(diagnostic["fem_warpage_pv"], reference_pv)
                self.assertEqual(diagnostic["relative_difference"],
                                 abs(primary_pv - reference_pv) / reference_pv)
                self.assertEqual(diagnostic["fvm_direction_sign"], 1)
                self.assertEqual(diagnostic["fem_direction_sign"], 1)

    def test_femvem_w5_auxiliary_rejects_opposite_and_zero_directions(self):
        for primary_direction, reference_direction in ((1e-4, -1e-4), (0., 1e-4), (1e-4, 0.)):
            with self.subTest(primary=primary_direction, reference=reference_direction):
                params = self.prepare_femvem(primary_direction=primary_direction,
                                             reference_direction=reference_direction)
                primary, reference = self.root / "template", self.root / "femvem-W5"
                result, diagnostic = driver._w5_comparison(primary, reference)
                self.assertIs(result, False)
                self.assertIn("W5: 方向不可判 or opposite directions:", diagnostic["reason"])
                record, _ = self.femvem_auxiliary(params)
                self.assert_femvem_evaluated_check(record, "W5", False)
                self.assertIn(diagnostic["reason"], record["notes"])

    def test_femvem_w5_auxiliary_rejects_nonpositive_and_nonfinite_pvs_on_both_sides(self):
        for side in ("primary", "reference"):
            for pv in (0., -1e-4, math.nan, math.inf):
                with self.subTest(side=side, pv=pv):
                    params = self.prepare_femvem(**{side + "_pv": pv})
                    result, diagnostic = driver._w5_comparison(
                        self.root / "template", self.root / "femvem-W5")
                    self.assertIs(result, False)
                    self.assertIn("W5: finite positive manifest PV required:", diagnostic["reason"])
                    record, _ = self.femvem_auxiliary(params)
                    if side == "reference" and not math.isfinite(pv):
                        # The real reader rejects NaN/Inf before comparison. Direct comparison
                        # above still verifies the finite-positive reason for both manifests.
                        self.assertIs(record["checks"]["W5"], False)
                        self.assertIs(record["checks"]["C1"], False, record["notes"])
                        self.assertTrue(any(n.startswith("W5: not covered under fem_vem")
                                            for n in record["notes"]))
                        self.assertIn("expected finite numeric value", "\n".join(record["notes"]))
                    else:
                        self.assert_femvem_evaluated_check(record, "W5", False)
                        self.assertIn(diagnostic["reason"], record["notes"])

    def test_femvem_auxiliary_product_failures_keep_false_and_stderr_without_readback(self):
        params = self.prepare_femvem()
        for check in ("W3", "W5"):
            with self.subTest(check=check):
                os.environ["REALCASE_TEST_MODE"] = "femvem_" + check.lower() + "_product_failure"
                record, folder = self.femvem_auxiliary(params)
                self.assertIs(record["checks"][check], False)
                self.assertIs(record["checks"]["C1"], False, record["notes"])
                self.assertIn(check + ": synthetic product KSP/PC failure reason=-3",
                              "\n".join(record["notes"]))
                self.assertFalse(any(c["stage"] == "readback_" + check for c in record["commands"]))
                solve = [c for c in record["commands"] if c["stage"] == "solve_" + check]
                self.assertEqual(len(solve), 1)
                self.assertEqual(solve[0]["exit_code"], 1)
                self.assertTrue((folder / "logs" / ("solve_" + check + ".stderr.log")).is_file())
                self.assertTrue(any(note.startswith(check + ": not covered under fem_vem")
                                    for note in record["notes"]))
                if check == "W3":
                    self.assertTrue(any(note.startswith("W5: not covered under fem_vem")
                                        for note in record["notes"]))
                else:
                    self.assert_femvem_evaluated_check(record, "W3", True)

    def test_femvem_w5_skips_cut_or_missing_primary_with_existing_explanation(self):
        params = self.prepare_femvem()
        for primary, cut, note in (
                (True, 1, "W5: noncut FEM comparison inapplicable to cut input"),
                (False, 0, "W5: primary np1_r1 unavailable; FEM comparison interrupted")):
            with self.subTest(primary=primary, cut=cut):
                record, _ = self.femvem_auxiliary(params, primary=primary, cut=cut)
                self.assertFalse(any(c["stage"] == "solve_W5" for c in record["commands"]))
                self.assertIn(note, record["notes"])
                # Cut-input check value/C9 and W3 without primary need a policy ruling.
                if not primary:
                    self.assertIs(record["checks"]["W5"], False)
                    self.assertTrue(any(n.startswith("W5: not covered under fem_vem")
                                        for n in record["notes"]))

    def test_femvem_missing_primary_preserves_both_pending_checks_without_w3_w5_solves(self):
        params = self.prepare_femvem()
        record, folder = self.femvem_auxiliary(params, primary=False)
        self.assert_femvem_pending_checks(record)
        self.assertEqual([entry["stage"] for entry in record["commands"]
                          if entry["stage"].startswith("solve_")], ["solve_W4"])
        self.assertFalse((folder / "auxiliary/W3").exists())
        self.assertFalse((folder / "auxiliary/W5").exists())
        self.assertIn("W5: primary np1_r1 unavailable; FEM comparison interrupted", record["notes"])

    def test_femvem_pipeline_success_and_individual_w3_w5_failures_persist(self):
        for failed in (None, "W3", "W5"):
            with self.subTest(failed=failed):
                params = self.prepare_femvem(zmin_u=(5e-324, 0., 0.) if failed == "W3" else (0., 0., 0.),
                                             reference_direction=-1e-4 if failed == "W5" else 1e-4)
                record = self.invoke("warpage", params=params, nps=[1, 2])
                folder = self.persisted(record)
                self.assertTrue((folder / "auxiliary/W3/np1_r1/manifest.json").is_file())
                self.assertTrue((folder / "auxiliary/W5/np1_r1/manifest.json").is_file())
                for check in record["checks"]:
                    if check in ("W3", "W5"):
                        self.assert_femvem_evaluated_check(record, check, check != failed)
                    else:
                        self.assertIs(record["checks"][check], True, (check, record["notes"]))
                self.assertEqual(record["verdict"], "pass" if failed is None else "fail")
                self.assertEqual(record["exit_code"], 0 if failed is None else 1)

    def test_femvem_auxiliary_captures_literal_solver_constraints_and_order(self):
        params = self.prepare_femvem()
        params["linear"].update(preconditioner="pmg_colagg", rtol=1e-12, max_iter=999)
        case = driver._case(params)
        for order in (1, 2):
            with self.subTest(order=order):
                case["x-vem-order"] = order
                original = copy.deepcopy(case)
                folder = Path(tempfile.mkdtemp(prefix="variants-", dir=self.root))
                inputs = folder / "inputs"
                inputs.mkdir()
                write_json(inputs / "case.json", case)
                write_json(inputs / "profile_r1.json", {"ranks": 1})
                record = driver._blank_record("warpage", params, self.source, True)
                record["mesh"]["n_cells_cut"] = 0
                driver._auxiliary(record, folder, inputs, case,
                                  {"solve": str(self.bin / "fake-solve")}, None,
                                  FAKE_CHILD_TIMEOUT_S, self.source, self.root / "template")
                rows = [json.loads(line) for line in (self.root / "cases.jsonl").read_text().splitlines()
                        if Path(json.loads(line)["out"]).is_relative_to(folder)]
                self.assertEqual([Path(row["out"]).parent.name for row in rows], ["W3", "W4", "W5"])
                self.assertEqual([row["profile"]["ranks"] for row in rows], [1, 1, 1])
                w3, w4, w5 = [row["case"] for row in rows]
                self.assertEqual(w3["constraints"], {"fixed": [{"target": "face:zmin"}]})
                self.assertEqual(w3["physics"][0], {"id": "thermal", "solver": "fvm.conduction", "mode": "steady"})
                self.assertEqual(w3["physics"][1]["solver"], "fem_vem.solid")
                self.assertEqual(w3["solver"]["linear"],
                                 {"preconditioner": "boomeramg", "rtol": 1e-12, "max_iter": 999})
                self.assertEqual(w3["x-vem-order"], order)
                self.assertEqual(w4["physics"], original["physics"])
                self.assertEqual(w4["x-vem-order"], order)
                self.assertEqual(w4["solver"], original["solver"])
                self.assertEqual(w5["physics"], [
                    {"id": "thermal", "solver": "fem.conduction", "mode": "steady"},
                    {"id": "mech", "solver": "fem.solid", "temp_from": "thermal", "T_ref": 298.15}])
                self.assertNotIn("x-vem-order", w5)
                self.assertEqual(w5["solver"]["linear"],
                                 {"preconditioner": "direct", "rtol": 1e-12, "max_iter": 999})
                for variant in (w3, w5):
                    for field in ("loads", "mesh", "output"):
                        self.assertEqual(variant[field], original[field])
                self.assertEqual(w5["constraints"], {"rigid": "3-2-1"})
                self.assertEqual(case, original)

    def assert_femvem_pending_checks(self, record):
        for check in ("W3", "W5"):
            self.assertIn(check, record["checks"])
            self.assertIs(record["checks"][check], False)
            self.assertNotIn("checks." + check, record["missing"])
            self.assertTrue(any(note.startswith(check + ":")
                                and "not covered under fem_vem" in note
                                and "fem_vem 实现未补齐，另开卡补" in note
                                for note in record["notes"]), record["notes"])

    def test_femvem_pending_checks_survive_usage_error(self):
        params = self.prepare_femvem()
        record = self.invoke("warpage", params=dict(params, linear={}))
        self.assertEqual(record["exit_code"], 2)
        self.assertTrue(any("usage error" in note for note in record["notes"]))
        self.assert_femvem_pending_checks(record)
        self.assertEqual(self.calls(), [])
        self.persisted(record)

    def test_femvem_pending_checks_survive_readiness_exit(self):
        params = self.prepare_femvem()
        (self.source / "solvers/fem/src/product_thermoelastic.cpp").unlink()
        record = self.invoke("warpage", params=params)
        self.assertFalse(record["readiness"]["ready"])
        self.assertTrue(record["needs_attention"])
        self.assert_femvem_pending_checks(record)
        self.assertEqual(record["verdict"], "fail")
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(self.calls(), [])
        self.persisted(record)

    def test_femvem_pending_checks_survive_import_and_preview_exits(self):
        params = self.prepare_femvem()
        for mode, stage in (("import7", "import"), ("preview_budget", "preview")):
            with self.subTest(stage=stage):
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke("warpage", params=params)
                self.assertEqual(record["commands"][-1]["stage"], stage)
                self.assertIs(record["checks"]["C1"], False)
                self.assert_femvem_pending_checks(record)
                self.assertEqual(record["exit_code"], 1)
                self.persisted(record)

    def test_femvem_pipeline_recomputes_readiness_checks_and_mechanical_eligibility(self):
        params = self.prepare_femvem(fvm_unready=True)
        self.assertFalse(driver.readiness("warpage", self.source)[0])
        record = self.invoke("warpage", params=params, nps=[1, 2])
        with self.subTest(part="readiness and applicability"):
            self.assertTrue(record["readiness"]["ready"], record["notes"])
            self.assertEqual(set(record["checks"]),
                             {"C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10", "B1",
                              "W1", "W2", "W3", "W4", "W5"})
        with self.subTest(part="primary runs then W3 W4 W5 each once at np1"):
            outputs = [Path(c["args"][c["args"].index("--out") + 1]) for c in self.calls("solve")]
            self.assertEqual([p.name for p in outputs[:3]], ["np1_r1", "np1_r2", "np2_r1"])
            self.assertEqual([p.parent.name for p in outputs if "auxiliary" in p.parts], ["W3", "W4", "W5"])
            rows = [json.loads(line) for line in (self.root / "cases.jsonl").read_text().splitlines()]
            self.assertEqual([row["profile"]["ranks"] for row in rows], [1, 1, 2, 1, 1, 1])
            self.assertEqual([p.name for p in outputs[3:]], ["np1_r1", "np1_r1", "np1_r1"])
        with self.subTest(part="independent checks and QoI eligibility"):
            for check in ("C1", "C2", "C3", "C5", "C7", "C8", "C9", "W1", "W4"):
                self.assertIs(record["checks"][check], True, (check, record["notes"]))
            self.assertTrue(record.get("mechanical_qoi_eligible"), record["notes"])
            self.assertEqual(record["dofs"]["mech"], 48)
        self.assert_femvem_evaluated_check(record, "W3", True)
        self.assert_femvem_evaluated_check(record, "W5", True)
        self.assertEqual(record["verdict"], "pass")
        self.assertEqual(record["exit_code"], 0)
        # Evaluated W3/W5 allow success when every applicable check passes.
        otherwise_passing = copy.deepcopy(record)
        for check in otherwise_passing["checks"]:
            if check not in ("W3", "W5"):
                otherwise_passing["checks"][check] = True
        driver._set_verdict(otherwise_passing, False)
        self.assertEqual(otherwise_passing["verdict"], "pass")
        self.assertEqual(otherwise_passing["exit_code"], 0)
        self.persisted(record)

    def test_femvem_failed_gate_in_each_primary_run_survives_later_success(self):
        params = self.prepare_femvem()
        (self.root / "femvem-bad-events.bin").write_bytes(event_bytes(
            mechanics=FEMVEM, vem_linear=dict(VEM_LINEAR, reason=-3)))
        for failed in ("np1_r1", "np1_r2", "np2_r1"):
            with self.subTest(failed=failed):
                os.environ.update(REALCASE_TEST_MODE="femvem_gate_failure", REALCASE_TEST_FAIL_RUN=failed)
                record = self.invoke("warpage", params=params, nps=[1, 2])
                self.assertIs(record["checks"]["C1"], False, record["notes"])
                self.assertEqual(record["exit_code"], 1)
                self.assertTrue(any("reason" in note for note in record["notes"]), record["notes"])
                for check in ("C2", "C3", "C5", "C7", "C8", "W1", "W4"):
                    self.assertIs(record["checks"][check], True, (check, record["notes"]))
                self.assertEqual([s["preconditioner"] for s in record["solver"]], ["gamg", "gamg"])
                self.assertTrue(record.get("mechanical_qoi_eligible"))
                self.assert_femvem_evaluated_check(record, "W3", True)
                self.assert_femvem_evaluated_check(record, "W5", True)
                self.persisted(record)

    def test_femvem_nonzero_product_exit_with_empty_results_fails_closed(self):
        params = self.prepare_femvem()
        partial = (residual_frame([("fvm.conduction", "T", 7, 1e-13)])
                   + log_frame("FVM_LINEAR " + json.dumps(THERMAL_LINEAR)))
        (self.root / "thermal-before-failure.bin").write_bytes(partial)
        os.environ["REALCASE_TEST_MODE"] = "femvem_empty_failure"
        record = self.invoke("warpage", params=params, nps=[1, 2])
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(record["verdict"], "fail")
        self.assert_femvem_pending_checks(record)
        self.assertIs(record["checks"]["C1"], False)
        self.assertIs(record["checks"]["C9"], False)
        for check in ("C2", "W1", "C3", "C5", "C7", "C8"):
            self.assertIsNone(record["checks"][check], (check, record["notes"]))
        self.assertEqual(record["solver"], [])
        self.assertEqual(record["digests"], {})
        self.assertFalse(record.get("mechanical_qoi_eligible"))
        self.assertFalse(any("driver exception" in note for note in record["notes"]))
        self.assertFalse(any(c["stage"].startswith("readback_") for c in record["commands"]))
        folder = self.persisted(record)
        for name in ("np1_r1", "np1_r2", "np2_r1"):
            self.assertEqual(read_json(folder / name / "manifest.json")["steps"], [])
            self.assertTrue(any(name in note and "exit 1" in note for note in record["notes"]))

    def test_femvem_real_auxiliary_keeps_w3_w5_false_without_launching(self):
        params = self.prepare_femvem()
        case = driver._case(params)
        # Isolate _auxiliary from the case-selector feature.
        case["physics"][1]["solver"] = FEMVEM
        record = driver._blank_record("warpage", dict(params, data_class="real"), self.source, True)
        record["checks"].update(W1=True, W2=True, W4=None)
        inputs = self.root / "inputs"
        inputs.mkdir()
        driver._auxiliary(record, self.root, inputs, case, {}, None, 3, self.source,
                          self.root / "template")
        self.assertEqual(self.calls("solve"), [])
        for check, note in (
                ("W3", "W3: Rigid321 mean diagnostic only, tolerance 待定"),
                ("W5", "W5: FEM comparison is a synthetic noncut assertion; real result diagnostic only")):
            self.assertIsNone(record["checks"][check])
            self.assertIn(note, record["notes"])
            self.assertFalse(any(n.startswith(check + ": not covered under fem_vem")
                                 for n in record["notes"]), record["notes"])
            self.assertNotIn("checks." + check, driver._missing(record))

    def test_femvem_real_missing_primary_keeps_pending_checks_without_launching(self):
        params = dict(self.prepare_femvem(), data_class="real")
        record, folder = self.femvem_auxiliary(params, primary=False)
        self.assertEqual(self.calls("solve"), [])
        self.assert_femvem_pending_checks(record)
        self.assertFalse((folder / "auxiliary").exists())

    def test_femvem_real_auxiliary_preserves_unrelated_notes_and_fixed_face_result(self):
        params = dict(self.prepare_femvem(), data_class="real")
        case = driver._case(params)
        case["constraints"] = {"fixed": [{"target": "face:zmin"}]}
        for displacement, expected in (((0., -0., 0.), True), ((5e-324, 0., 0.), False)):
            with self.subTest(displacement=displacement):
                make_run(self.root / "template", mechanics=FEMVEM, zmin_u=displacement)
                record = driver._blank_record("warpage", params, self.source, True)
                retained = ["W3: independent diagnostic retained", "W5: independent diagnostic retained"]
                record["notes"].extend(retained)
                driver._auxiliary(record, self.root, self.root / "inputs", case, {}, None,
                                  3, self.source, self.root / "template")
                self.assertIs(record["checks"]["W3"], expected)
                self.assertIsNone(record["checks"]["W5"])
                for note in retained:
                    self.assertIn(note, record["notes"])
                for check in ("W3", "W5"):
                    self.assertFalse(any(n.startswith(check + ": not covered under fem_vem")
                                         for n in record["notes"]), record["notes"])
                self.assertEqual(self.calls("solve"), [])

    def test_femvem_real_pipeline_nullable_checks_validate_and_persist(self):
        params = dict(self.prepare_femvem(), data_class="real")
        record = self.invoke("warpage", params=params)
        self.assertIs(record["checks"]["C9"], True, record["missing"])
        self.assertEqual(record["verdict"], "pass", record["notes"])
        self.assertEqual(record["exit_code"], 0)
        self.assertEqual(record["missing"], [])
        for check in ("W3", "W5"):
            self.assertIsNone(record["checks"][check])
            self.assertFalse(any(n.startswith(check + ": not covered under fem_vem")
                                 for n in record["notes"]), record["notes"])
        self.assertEqual(len(self.calls("solve")), 2)
        self.persisted(record)

    def test_femvem_pipeline_initializes_checks_before_executable_dependency_exit(self):
        params = self.prepare_femvem(fvm_unready=True)
        with patch.dict(os.environ, {"CHIPCAE_SOLVE_EXE": str(self.root / "missing-solve")}):
            record = self.invoke("warpage", params=params)
        self.assertTrue(record["readiness"]["ready"], record["notes"])
        self.assertTrue(any("SOLVE_EXE" in d["reason"] for d in record["needs_attention"]),
                        record["needs_attention"])
        self.assertEqual(set(record["checks"]),
                         {"C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10", "B1",
                          "W1", "W2", "W3", "W4", "W5"})
        self.assert_femvem_pending_checks(record)
        self.assertEqual(record["verdict"], "fail")
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(self.calls(), [])
        self.persisted(record)

    def test_femvem_assembly_keeps_assembly_checks_and_recomputes_w_readiness(self):
        self.prepare_femvem(fvm_unready=True)
        params = dict(self.assembly_params(), mechanics=FEMVEM, linear={"preconditioner": "gamg"})
        record = self.invoke("assembly", params=params, repeat=1)
        self.assertEqual(set(record["checks"]),
                         {"C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10",
                          "A1", "A2", "A3", "W1", "W2", "W4"})
        self.assertTrue(record.get("mechanical_qoi_eligible"), record["notes"])
        for check in ("A1", "A2", "A3", "C1", "C9", "W1", "W4"):
            self.assertIs(record["checks"][check], True, (check, record["notes"]))
        outputs = [Path(c["args"][c["args"].index("--out") + 1]) for c in self.calls("solve")]
        self.assertEqual([p.parent.name for p in outputs if "auxiliary" in p.parts], ["W4"])
        self.persisted(record)

    def test_cli_rejects_invalid_writer_bytes_as_internal_error_without_persisting(self):
        params = write_json(self.root / "params.json", self.params)
        script = r'''
import sys
from pathlib import Path
from tools.vv import real_case_e2e as driver

def invalid_pipeline(record, *args, **kwargs):
    record["commands"].append(dict(stage="preview", argv=["injected"], exit_code=0,
                                 wall_s=0., peak_rss_kib=0, status_detail=None,
                                 bytes_in=True, bytes_out=None))

driver._pipeline = invalid_pipeline
driver._safe_temp_root = lambda: Path(sys.argv[1]) / "fallback"
raise SystemExit(driver.main(sys.argv[2:]))
'''
        result = subprocess.run([sys.executable, "-c", script, str(self.root), "thermal",
                                 "--params", str(params), "--source-root", str(self.source),
                                 "--out-root", str(self.out)], cwd=SOURCE,
                                capture_output=True, text=True, timeout=10)
        with self.subTest(check="internal-error exit"):
            self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        with self.subTest(check="validation diagnostic"):
            self.assertIn("RuntimeError", result.stderr)
            self.assertIn("bytes_in", result.stderr)
        with self.subTest(check="no malformed or fallback record"):
            self.assertEqual(list(self.root.rglob("run_record.json")), [],
                             "a driver defect must not persist a malformed or usage-error record")

    def assembly_params(self):
        inputs = self.root / "assembly inputs"
        inputs.mkdir(exist_ok=True)
        shutil.copyfile(SOURCE / "tests/integration/ecad/data/board_2layer.xml", inputs / "board.xml")
        write_json(inputs / "map.json", {"FR4": "fr4_eq", "copper": "copper"})
        # Library order deliberately differs from the material_names ID table.
        library = read_json(SOURCE / "schema/examples/fcbga_demo.materials.json")
        base = library["materials"][0]
        library["materials"] = [dict(copy.deepcopy(base), id=name) for name in ("fr4_eq", "copper")]
        write_json(inputs / "materials.json", library)
        for part in ("lid", "stiffener"):
            (inputs / (part + ".step")).write_text("generated fixture")
        document = {"schema": "chipcae.assembly/0.1",
                    "board": {"path": "board.xml", "format": "ipc2581", "material_map": "map.json"},
                    "materials": "materials.json", "parts": [
                        {"id": part, "step": part + ".step", "material": "copper",
                         "placement": {"attach": "layer:board@top"}} for part in ("lid", "stiffener")]}
        write_json(inputs / "assembly.json", document)
        params = dict(self.params, input=str(inputs / "assembly.json"), material_map=None)
        return params

    @stage_runtime()
    def test_import_bytes_count_copied_board_before_launch_and_exclude_generated_json(self):
        board = self.root / "input.xml"
        board.write_bytes(b"1234567")
        material_map = self.root / "map.json"
        material_map.write_bytes(b'{"FR4":"fr4_eq"}')
        expected = 7 + os.stat(material_map).st_size
        params = dict(self.params, input=str(board), material_map=str(material_map))
        os.environ["REALCASE_TEST_MODE"] = "import9"
        copy_inputs, measured = driver._copy_inputs, driver._measured
        snapshots = []

        def copy_and_change_sources(inputs, kind, resolved):
            copied = copy_inputs(inputs, kind, resolved)
            board.write_bytes(b"changed source is not an input copy" * 31)
            # These files are generated by the driver, never _copy_input targets.
            for name in ("case.json", "profile_r1.json", "profile_r2.json", "materials.json"):
                write_json(inputs / name, {"padding": "x" * 431})
            return copied

        def observe_launch(argv, stage, *args, **kwargs):
            if stage == "import":
                copied_board = Path(argv[1])
                copied_map = Path(argv[argv.index("--material-map") + 1])
                snapshots.append(sum(os.stat(p).st_size for p in (copied_board, copied_map)))
                # Change a copy at the subprocess boundary: the record must retain
                # the value sampled before launching import.
                copied_board.write_bytes(b"changed at import launch" * 29)
            return measured(argv, stage, *args, **kwargs)

        with patch.object(driver, "_copy_inputs", side_effect=copy_and_change_sources), \
                patch.object(driver, "_measured", side_effect=observe_launch):
            record = self.invoke(params=params)
        self.assertEqual(snapshots, [expected])
        imported = next(c for c in record["commands"] if c["stage"] == "import")
        self.assertIn("bytes_in", imported)
        self.assertIs(type(imported["bytes_in"]), int)
        self.assertEqual(imported["bytes_in"], expected)
        self.assertIsNone(imported["bytes_out"])
        self.assertEqual(imported["exit_code"], 9)
        self.persisted(record)

    @stage_runtime()
    def test_import_directory_bytes_recurse_over_only_copied_regular_files(self):
        board = self.root / "board-directory"
        (board / "nested/empty-directory").mkdir(parents=True)
        (board / "header").write_bytes(b"1234567")
        (board / "nested/layer").write_bytes(b"abcdefghijk")
        (board / "nested/empty").touch()
        material_map = write_json(self.root / "map.json", {"FR4": "fr4_eq"})
        os.environ["REALCASE_TEST_MODE"] = "import9"
        record = self.invoke(params=dict(self.params, input=str(board), material_map=str(material_map)))
        imported = next(c for c in record["commands"] if c["stage"] == "import")
        self.assertIn("bytes_in", imported)
        self.assertEqual(imported["bytes_in"], 18 + os.stat(material_map).st_size)
        self.assertIs(type(imported["bytes_in"]), int)
        self.persisted(record)

    def test_copy_inputs_returns_only_actual_unique_target_files_for_board_and_assembly(self):
        for kind in ("thermal", "assembly"):
            with self.subTest(kind=kind):
                params = self.assembly_params() if kind == "assembly" else self.params
                if kind == "assembly":
                    document_path = Path(params["input"])
                    document = read_json(document_path)
                    document["parts"][1]["step"] = document["parts"][0]["step"]
                    write_json(document_path, document)
                resolved = driver._validate(kind, params, self.out, [1], 2)
                inputs = self.root / (kind + "-copied")
                inputs.mkdir()
                (inputs / "unrelated").write_bytes(b"must not count this preexisting file")
                copied = driver._copy_inputs(inputs, kind, resolved)
                self.assertIsNotNone(copied, "_copy_inputs must expose this invocation's copied targets")
                expected = ({inputs / "dependencies" / name for name in
                             ("board.xml", "map.json", "materials.json", "lid.step")}
                            if kind == "assembly" else
                            {inputs / ("board" + "".join(resolved["input"].suffixes)), inputs / "material_map.json"})
                self.assertEqual({Path(path).resolve() for path in copied}, {p.resolve() for p in expected})

    @stage_runtime()
    def test_assembly_import_bytes_count_only_unique_copied_dependencies(self):
        params = self.assembly_params()
        document_path = Path(params["input"])
        document = read_json(document_path)
        document["parts"][1]["step"] = "lid.step"
        write_json(document_path, document)
        dependencies = [document_path.parent / name for name in
                        ("board.xml", "map.json", "materials.json", "lid.step")]
        expected = sum(os.stat(path).st_size for path in dependencies)
        os.environ["REALCASE_TEST_MODE"] = "import9"
        measured = driver._measured
        snapshots = []

        def observe(argv, stage, *args, **kwargs):
            if stage == "import":
                inputs = Path(argv[argv.index("--assembly") + 1]).parent
                targets = [inputs / "dependencies" / path.name for path in dependencies]
                snapshots.append(sum(os.stat(path).st_size for path in targets))
            return measured(argv, stage, *args, **kwargs)

        with patch.object(driver, "_measured", side_effect=observe):
            record = self.invoke("assembly", params=params)
        self.assertEqual(snapshots, [expected])
        imported = next(c for c in record["commands"] if c["stage"] == "import")
        self.assertIn("bytes_in", imported)
        self.assertEqual(imported["bytes_in"], expected)
        self.assertIsNone(imported["bytes_out"])
        folder = self.persisted(record)
        self.assertFalse((folder / "inputs/dependencies/stiffener.step").exists())
        self.assertGreater(os.stat(folder / "inputs/assembly.json").st_size, 0)
        self.assertGreater(os.stat(folder / "inputs/materials.json").st_size, 0)

    @stage_runtime()
    def test_failed_solve_keeps_missing_bytes_out_and_does_not_invent_readback(self):
        os.environ["REALCASE_TEST_MODE"] = "rc14"
        record = self.invoke(repeat=1)
        self.assertEqual(record["exit_code"], 1)
        index = next(i for i, entry in enumerate(record["commands"])
                     if entry["stage"] == "solve_np1_r1")
        solve = record["commands"][index]
        self.assertEqual(solve["exit_code"], 14)
        self.assertIn("bytes_out", solve)
        self.assertIsNone(solve["bytes_out"])
        self.assertIn(f"commands[{index}].bytes_out", record["missing"])
        self.assertFalse(any(entry["stage"] == "readback_np1_r1" for entry in record["commands"]))
        self.assertTrue(math.isfinite(solve["wall_s"]))
        self.assertGreaterEqual(solve["wall_s"], 0)
        self.assertIs(type(solve["peak_rss_kib"]), int)
        self.persisted(record)

    @stage_runtime()
    def test_failed_solve_with_leftover_i6_keeps_bytes_out_null(self):
        # Specification: residual total is 42 bytes; it must not populate bytes_out.
        # Timeout, signal termination and assembly exit 13 share _solve_run's
        # failure early return with this nonzero solve exit.
        os.environ["REALCASE_TEST_MODE"] = "leftover_i6_rc14"
        with patch.object(driver, "_i6_bytes", wraps=driver._i6_bytes) as i6_bytes:
            record = self.invoke(repeat=1)
        self.assertEqual(record["exit_code"], 1)
        solves = [(index, entry) for index, entry in enumerate(record["commands"])
                  if entry["stage"] == "solve_np1_r1"]
        self.assertEqual(len(solves), 1)
        index, solve = solves[0]
        self.assertEqual(solve["exit_code"], 14)
        output = Path(solve["argv"][solve["argv"].index("--out") + 1])
        calls = self.calls("solve")
        self.assertEqual(len(calls), 1)
        args = calls[0]["args"]
        self.assertEqual(Path(args[args.index("--out") + 1]), output)
        manifest, step = output / "manifest.json", output / "step.vtkhdf"
        self.assertTrue(manifest.is_file())
        self.assertTrue(step.is_file())
        self.assertEqual(manifest.read_bytes(), b'{"steps":[{"file":"step.vtkhdf"}]}')
        self.assertEqual(step.read_bytes(), b'12345678')
        self.assertEqual(manifest.stat().st_size, 34)
        self.assertEqual(step.stat().st_size, 8)
        self.assertEqual(read_json(manifest), {"steps": [{"file": "step.vtkhdf"}]})
        self.assertIn("bytes_out", solve)
        self.assertIsNone(solve["bytes_out"])
        self.assertNotEqual(solve["bytes_out"], 42)
        self.assertIn(f"commands[{index}].bytes_out", record["missing"])
        i6_bytes.assert_not_called()
        self.assertFalse(any(entry["stage"] == "readback_np1_r1" for entry in record["commands"]))

        folder = self.persisted(record)
        persisted = read_json(folder / "run_record.json")
        persisted_solves = [(i, entry) for i, entry in enumerate(persisted["commands"])
                            if entry["stage"] == "solve_np1_r1"]
        self.assertEqual(len(persisted_solves), 1)
        persisted_index, persisted_solve = persisted_solves[0]
        self.assertEqual(persisted_index, index)
        self.assertEqual(persisted_solve["exit_code"], 14)
        self.assertIn("bytes_out", persisted_solve)
        self.assertIsNone(persisted_solve["bytes_out"])
        self.assertNotEqual(persisted_solve["bytes_out"], 42)
        self.assertFalse(any(entry["stage"] == "readback_np1_r1" for entry in persisted["commands"]))
        self.assertIn(f"commands[{persisted_index}].bytes_out", persisted["missing"])

    @hdf5_fixture
    def test_success_bytes_pair_primary_repeat_parallel_and_auxiliary_outputs_without_modifying_i6(self):
        # The generic fixture has zero U. Give W5 an unambiguous positive
        # center-versus-corners direction while keeping W3's bottom fixed.
        with self.h5py.File(vtk_path(self.root / "template"), "r+") as output:
            u = np.zeros((16, 3))
            u[[5, 6, 12, 15], 2] = 1e-5
            output["VTKHDF/hex/PointData/U"][...] = u
        measured = driver._measured
        snapshots = []

        def sizes(output):
            # Independent oracle: all explicit manifest targets, no production
            # accounting helper, no glob and no readback-generated artifacts.
            manifest = output / "manifest.json"
            paths = {manifest, *(output / step["file"] for step in read_json(manifest)["steps"])}
            return {str(path): os.stat(path).st_size for path in paths}

        def observe(argv, stage, *args, **kwargs):
            before = sizes(Path(argv[2])) if stage.startswith("readback_") else None
            entry = measured(argv, stage, *args, **kwargs)
            if before is not None:
                snapshots.append((stage, before, sizes(Path(argv[2]))))
            return entry

        with patch.object(driver, "_measured", side_effect=observe):
            record = self.invoke("warpage", nps=[1, 2])
        self.assertEqual(record["exit_code"], 0, record["notes"])
        self.assertTrue(snapshots)
        for stage, before, after in snapshots:
            self.assertEqual(before, after, stage + " changed I6 file sizes")
        stages = {entry["stage"] for entry in record["commands"]}
        self.assertTrue({"solve_np1_r1", "solve_np1_r2", "solve_np2_r1"}.issubset(stages))
        self.assertTrue(any(stage.startswith("solve_") and "np" not in stage for stage in stages))
        pending = None
        pairs = []
        for index, entry in enumerate(record["commands"]):
            with self.subTest(stage=entry["stage"], index=index):
                for field in ("bytes_in", "bytes_out"):
                    self.assertIn(field, entry)
                self.assertTrue(math.isfinite(entry["wall_s"]))
                self.assertGreaterEqual(entry["wall_s"], 0)
                self.assertIs(type(entry["peak_rss_kib"]), int)
                applicable = ("bytes_in" if entry["stage"] == "import" or entry["stage"].startswith("readback_")
                              else "bytes_out" if entry["stage"].startswith("solve_") else None)
                for field in ("bytes_in", "bytes_out"):
                    if field != applicable:
                        self.assertIsNone(entry[field])
                        self.assertNotIn(f"commands[{index}].{field}", record["missing"])
                    else:
                        self.assertIs(type(entry[field]), int)
                        self.assertGreaterEqual(entry[field], 0)
                if entry["stage"].startswith("solve_"):
                    self.assertIsNone(pending)
                    pending = entry
                elif entry["stage"].startswith("readback_"):
                    self.assertIsNotNone(pending)
                    self.assertEqual(pending["stage"][6:], entry["stage"][9:])
                    output = Path(pending["argv"][pending["argv"].index("--out") + 1])
                    self.assertEqual(Path(entry["argv"][2]), output)
                    expected = sum(sizes(output).values())
                    self.assertEqual(pending["bytes_out"], expected)
                    self.assertEqual(entry["bytes_in"], expected)
                    pairs.append(entry["stage"])
                    pending = None
        self.assertIsNone(pending)
        self.assertEqual(len(pairs), len(snapshots))
        self.assertEqual(record["missing"], [])
        self.persisted(record)

    def test_copied_assembly_resolves_all_dependencies_without_source_tree(self):
        params = self.assembly_params()
        document_path = Path(params["input"])
        original = read_json(document_path)
        document = copy.deepcopy(original)
        nested = document_path.parent / "nested"
        nested.mkdir()
        document["board"]["path"] = "../board.xml"
        document["board"]["material_map"] = "../map.json"
        document["materials"] = "../materials.json"
        for part in document["parts"]:
            part["step"] = str((document_path.parent / part["step"]).resolve())
        document["parts_from_step"] = dict(step="../lid.step", frame="step", origin=[0, 0, 0],
                                            bodies={"generated": dict(id="extra", material="copper")})
        nested_path = write_json(nested / "assembly.json", document)
        params["input"] = str(nested_path)
        resolved = driver._validate("assembly", params, self.out, [1], 2)
        inputs = self.root / "relocated-inputs"
        driver._copy_inputs(inputs, "assembly", resolved)
        self.assertEqual(read_json(nested_path), document)
        shutil.rmtree(document_path.parent)
        copied = read_json(inputs / "assembly.json")
        refs = [copied["board"]["path"], copied["board"]["material_map"], copied["materials"],
                *(part["step"] for part in copied["parts"]), copied["parts_from_step"]["step"]]
        for ref in refs:
            self.assertFalse(Path(ref).is_absolute())
            target = (inputs / ref).resolve()
            self.assertTrue(target.is_relative_to(inputs.resolve()))
            self.assertTrue(target.is_file(), ref)
        self.assertEqual(read_json(inputs / copied["materials"]), read_json(inputs / "materials.json"))
        self.assertEqual(read_json(inputs / copied["board"]["material_map"]),
                         {"FR4": "fr4_eq", "copper": "copper"})
        self.assertTrue(all((inputs / ref).read_text() == "generated fixture" for ref in refs[3:]))

    @hdf5_fixture
    def test_external_fixtures_round_trip_through_existing_reader(self):
        from tools.vv.result_summary import summarize
        # This passing smoke test rules out malformed fixtures as the cause of red contracts.
        stack = self.root / "fixture.stack.json"
        imported = subprocess.run([self.env["CHIPCAE_IMPORT_EXE"], self.params["input"],
                                   "-o", str(stack), "--polyset", str(self.root / "fixture.polyset")],
                                  capture_output=True, text=True, timeout=5)
        self.assertEqual(imported.returncode, 0, imported.stderr)
        preview = subprocess.run([self.env["CHIPCAE_PREVIEW_EXE"], str(stack), "-o",
                                  str(self.root / "preview"), "--nx", "4", "--ny", "4",
                                  "--levels", "0", "--max-ratio", "100"],
                                 capture_output=True, text=True, timeout=5)
        self.assertEqual(preview.returncode, 0, preview.stderr)
        self.assertEqual(json.loads(preview.stdout)["cell_count"], 2)
        case = write_json(self.root / "fixture.case.json", {"schema": "chipcae.case/1.0"})
        profile = write_json(self.root / "fixture.profile.json", {
            "schema": "chipcae.run_profile/1.0", "backend": "cpu", "ranks": 1, "gpus": 0})
        out = self.root / "fixture-out"
        solved = subprocess.run([self.env["CHIPCAE_SOLVE_EXE"], "--case", str(case),
                                 "--profile", str(profile), "--out", str(out)],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(solved.returncode, 0, solved.stderr)
        self.assertIsInstance(summarize(out), dict)
        self.assertEqual(len(self.calls("solve")), 1)
        write_json(profile, {"schema": "chipcae.run_profile/1.0", "backend": "cpu", "ranks": 2, "gpus": 0})
        out2 = self.root / "fixture-np2"
        parallel = subprocess.run([self.env["CHIPCAE_MPIEXEC"], "-n", "2", self.env["CHIPCAE_SOLVE_EXE"],
                                  "--case", str(case), "--profile", str(profile), "--out", str(out2)],
                                 capture_output=True, text=True, timeout=5)
        self.assertEqual(parallel.returncode, 0, parallel.stderr)
        self.assertIsInstance(summarize(out2), dict)

    @stage_runtime()
    def test_cell_budget_transmission_and_preview_rejection_need_no_hdf5(self):
        os.environ["REALCASE_TEST_MODE"] = "preview_budget"
        for budget in (100000, None):
            with self.subTest(budget=budget):
                (self.root / "calls.jsonl").unlink(missing_ok=True)
                params = copy.deepcopy(self.params)
                if budget is not None:
                    params["mesh"]["cell_budget"] = budget
                record = self.invoke(params=params, repeat=1)
                self.assertEqual(record["exit_code"], 1)
                self.assertEqual(record["needs_attention"], [])
                self.assertIs(record["checks"]["C1"], False)
                self.assertIs(record["checks"]["C10"], True)
                self.assertEqual([c["name"] for c in self.calls()], ["fake-import", "fake-preview"])
                self.assertEqual([c["exit_code"] for c in record["commands"]], [0, 14])
                self.assertTrue(any("cell_budget" in note for note in record["notes"]))
                for check in ("C2", "C3", "C4", "C5", "C6", "C7", "C8"):
                    self.assertIsNone(record["checks"][check])
                case = read_json(self.persisted(record) / "inputs/case.json")
                if budget is None:
                    self.assertNotIn("cell_budget", case["mesh"])
                else:
                    self.assertIs(type(case["mesh"]["cell_budget"]), int)
                    self.assertEqual(case["mesh"]["cell_budget"], 100000)
        for budget in (0, -1, 1.5, True):
            with self.subTest(invalid_budget=budget):
                (self.root / "calls.jsonl").unlink(missing_ok=True)
                params = copy.deepcopy(self.params)
                params["mesh"]["cell_budget"] = budget
                record = self.invoke(params=params)
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(self.calls(), [])
                self.assertFalse((self.persisted(record) / "inputs/case.json").exists())

    @hdf5_fixture
    def test_cell_budget_is_preserved_or_omitted_and_invalid_values_start_no_stages(self):
        for budget in (100000, None):
            with self.subTest(budget=budget):
                params = copy.deepcopy(self.params)
                if budget is not None:
                    params["mesh"]["cell_budget"] = budget
                record = self.invoke(params=params, repeat=1)
                self.assertEqual(record["exit_code"], 0, {k: record[k] for k in ("checks", "missing", "notes")})
                case = read_json(self.persisted(record) / "inputs/case.json")
                if budget is None:
                    self.assertNotIn("cell_budget", case["mesh"])
                else:
                    self.assertIs(type(case["mesh"]["cell_budget"]), int)
                    self.assertEqual(case["mesh"]["cell_budget"], 100000)
        (self.root / "calls.jsonl").unlink()
        for budget in (0, -1, 1.5, True):
            with self.subTest(invalid_budget=budget):
                params = copy.deepcopy(self.params)
                params["mesh"]["cell_budget"] = budget
                record = self.invoke(params=params)
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(self.calls(), [])
                self.assertFalse((self.persisted(record) / "inputs/case.json").exists())

    def test_missing_required_params_writes_usage_record_without_stages(self):
        for missing in ("case_id", "data_class", "input", "material_map", "materials", "mesh"):
            with self.subTest(missing=missing):
                params = copy.deepcopy(self.params)
                del params[missing]
                record = self.invoke(params=params)
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C10"], True)
                self.assertTrue(all(value is None for key, value in record["checks"].items()
                                    if key != "C10"))
                self.assertEqual(record["needs_attention"], [])
                self.assertTrue(record["notes"])
                self.assertEqual(self.calls(), [])
                folder = self.persisted(record)
                self.assertEqual(check_file(folder / "result.json"), [])
                self.assertNotIn("checks.C10", record["missing"])

    def test_usage_c10_checks_real_data_gate_and_invalid_source_commit(self):
        params = dict(self.params, data_class="real", mesh={})
        record = self.invoke(params=params)
        self.assertEqual(record["exit_code"], 2)
        self.assertIs(record["checks"]["C10"], True)
        self.assertTrue(all(value is None for key, value in record["checks"].items()
                            if key != "C10"))
        folder = self.persisted(record)
        self.assertEqual(check_file(folder / "result.json"), ["real result must stay local (D03)"])
        shutil.rmtree(self.source / ".git")
        invalid = self.invoke(params=params)
        self.assertEqual(invalid["exit_code"], 2)
        self.assertIs(invalid["checks"]["C10"], False)
        self.assertEqual(check_file(self.persisted(invalid) / "result.json"),
                         ["real result must stay local (D03)", "invalid commit"])
        self.assertEqual(self.calls(), [])

    def test_invalid_mesh_types_ranks_repeat_timeout_and_nonfinite_values_start_no_stages(self):
        for key, bad in (("nx", 0), ("ny", -1), ("levels", -1), ("nx", True),
                         ("max_ratio", float("nan")), ("min_elems_per_layer", 0)):
            with self.subTest(key=key, bad=bad):
                params = copy.deepcopy(self.params)
                params["mesh"][key] = bad
                self.assertEqual(self.invoke(params=params)["exit_code"], 2)
                self.assertEqual(self.calls(), [])
        for nps, repeat in (([3], 2), ([1], 0), ([1], -1)):
            self.assertEqual(self.invoke(nps=nps, repeat=repeat)["exit_code"], 2)
        for key, bad in (("timeout_s", 0), ("timeout_s", float("inf")),
                         ("T_ref", float("nan")), ("accept_b_tier", "yes")):
            self.assertEqual(self.invoke(params=dict(self.params, **{key: bad}))["exit_code"], 2)
        self.assertEqual(self.calls(), [])

    def test_bad_numeric_load_values_are_usage_before_import(self):
        for field, value in (("T", "hot"), ("T", True), ("T_inf", "warm"), ("h", [])):
            with self.subTest(field=field):
                loads = copy.deepcopy(DEFAULT_LOADS)
                loads[0 if field == "T" else 1][field] = value
                record = self.invoke(params=dict(self.params, loads=loads))
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(self.calls(), [])
                self.persisted(record)

    def test_orientation_unverified_board_fails_formal_acceptance(self):
        # A board imported without TOP/BOTTOM marks exits 0 with code OK; the formal
        # acceptance gate must still reject it, with the reason recorded.
        self.prepare_thermal_only()
        os.environ["REALCASE_TEST_MODE"] = "orientation_unverified"
        record = self.invoke("assembly", params=self.assembly_params())
        self.assertEqual(record["exit_code"], 1)
        self.assertIs(record["checks"]["A1"], False)
        self.assertTrue(any("ORIENTATION_UNVERIFIED" in note for note in record["notes"]),
                        record["notes"])
        self.persisted(record)
        # The same assembly with a directed board keeps A1.
        os.environ["REALCASE_TEST_MODE"] = "ok"
        record = self.invoke("assembly", params=self.assembly_params())
        self.assertIs(record["checks"]["A1"], True)
        self.assertFalse(any("ORIENTATION_UNVERIFIED" in note for note in record["notes"]))
        self.persisted(record)

    def test_formal_assembly_requires_a_valid_ok_defects_report(self):
        # The run passes --report explicitly; a missing, corrupt, wrong-schema or
        # non-OK defects report must not let A1 pass.
        self.prepare_thermal_only()
        for mode in ("no_defects_report", "bad_defects_json", "wrong_defects_schema",
                     "wrong_defects_code"):
            with self.subTest(mode=mode):
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke("assembly", params=self.assembly_params())
                self.assertIs(record["checks"]["A1"], False, record["notes"])
                self.assertEqual(record["exit_code"], 1)
                self.assertTrue(any(note.startswith("A1: defects report") for note in record["notes"]),
                                record["notes"])
                self.persisted(record)

    def test_formal_single_board_requires_verified_orientation_b1(self):
        # B1: only a verified board orientation passes; unverified, missing or corrupt fail,
        # with a readable reason in the record and vv_result notes.
        self.prepare_thermal_only()
        for mode, start in (("board_orientation_unverified", "B1: board orientation unverified"),
                            ("no_layer_report", "B1: board orientation unverifiable"),
                            ("bad_layer_report", "B1: board orientation unverifiable")):
            with self.subTest(mode=mode):
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke("thermal")
                self.assertIs(record["checks"]["B1"], False, record["notes"])
                self.assertEqual(record["verdict"], "fail")
                self.assertEqual(record["exit_code"], 1)
                self.assertTrue(any(note.startswith(start) for note in record["notes"]), record["notes"])
                self.persisted(record)
        os.environ["REALCASE_TEST_MODE"] = "ok"
        record = self.invoke("thermal")
        self.assertIs(record["checks"]["B1"], True, record["notes"])
        self.assertFalse(any(note.startswith("B1:") for note in record["notes"]), record["notes"])
        self.persisted(record)

    def test_missing_weld_count_is_failure_even_if_assembly_w_is_unready(self):
        self.prepare_thermal_only()
        os.environ["REALCASE_TEST_MODE"] = "no_weld"
        record = self.invoke("assembly", params=self.assembly_params())
        self.assertEqual(record["exit_code"], 1)
        self.assertIs(record["checks"]["A1"], False)
        self.assertIsNone(record["assembly"]["welded_interfaces"])
        self.assertIsNone(record["checks"]["C1"])
        self.assertTrue(record["needs_attention"])
        self.persisted(record)

    def test_invalid_kind_and_required_field_types_are_usage_without_stages(self):
        self.assertEqual(self.invoke(kind="unsupported")["exit_code"], 2)
        for key, bad in (("case_id", 12), ("data_class", "public"), ("input", []),
                         ("materials", True), ("mesh", []), ("material_map", 42)):
            with self.subTest(key=key):
                self.assertEqual(self.invoke(params=dict(self.params, **{key: bad}))["exit_code"], 2)
                self.assertEqual(self.calls(), [])

    def test_real_output_inside_git_worktree_and_symlink_alias_is_usage(self):
        params = dict(self.params, data_class="real")
        forbidden = self.source / "forbidden-output"
        alias = self.root / "source-alias"
        alias.symlink_to(self.source, target_is_directory=True)
        for target in (forbidden, alias / "forbidden-output"):
            with self.subTest(target=target):
                record = driver.run_item("thermal", params, target, [1], 2, self.source)
                self.assertIsInstance(record, dict)
                self.assertEqual(record.get("exit_code"), 2)
                self.assertEqual(record.get("verdict"), "fail")
                self.assertEqual(self.calls(), [])
                self.assertFalse(forbidden.exists(), "rejected real outputs must not enter Git worktrees")

    def test_assembly_material_mismatch_is_usage_before_import(self):
        params = self.assembly_params()
        other = read_json(Path(params["input"]).parent / "materials.json")
        other["materials"][0]["density"] += 1
        params["materials"] = str(write_json(self.root / "other-materials.json", other))
        record = self.invoke("assembly", params=params)
        self.assertEqual(record["exit_code"], 2)
        self.assertEqual(record["verdict"], "fail")
        self.assertEqual(self.calls(), [])
        self.persisted(record)

    @hdf5_fixture
    def test_assembly_material_map_accepts_null_or_path_and_rejects_other_types(self):
        params = self.assembly_params()
        for value in (42, True, False, [], {}, ["map.json"]):
            with self.subTest(material_map=value):
                record = self.invoke("assembly", params=dict(params, material_map=value))
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(record["verdict"], "fail")
                self.assertIsNone(record["checks"]["C1"])
                self.assertIs(record["checks"]["C10"], True)
                self.assertEqual(record["needs_attention"], [])
                self.assertTrue(any("assembly material_map" in note for note in record["notes"]))
                self.assertFalse((self.persisted(record) / "inputs/case.json").exists())
                self.assertEqual(self.calls(), [])
        for value in (None, str(Path(params["input"]).parent / "map.json")):
            with self.subTest(valid_material_map=value):
                resolved = driver._validate("assembly", dict(params, material_map=value),
                                            self.out, [1], 2)
                self.assertEqual(resolved["document"]["board"]["material_map"], "map.json")

    def test_dependency_alone_is_77_with_reason_and_no_stages(self):
        self.pipeline.unlink()
        record = self.invoke()
        self.assertEqual(record["exit_code"], 77)
        self.assertEqual(record["verdict"], "needs_attention")
        self.assertTrue(record["needs_attention"])
        self.assertTrue(record["needs_attention"][0]["reason"])
        self.assertIsNone(record["checks"]["C1"])
        self.assertIsNone(record["checks"]["C9"])
        self.assertEqual(self.calls(), [])
        self.persisted(record)

    def test_missing_executable_is_dependency_without_running_stages(self):
        os.environ["CHIPCAE_SOLVE_EXE"] = str(self.root / "nonexistent-solve")
        record = self.invoke()
        self.assertEqual(record["exit_code"], 77)
        self.assertTrue(record["needs_attention"])
        self.assertEqual(self.calls(), [])
        self.persisted(record)

    @hdf5_fixture
    def test_result_preserves_dependency_verdict(self):
        self.pipeline.unlink()
        record = self.invoke()
        self.assertEqual(record["exit_code"], 77)
        self.assertEqual(record["verdict"], "needs_attention")
        self.assertTrue(record["needs_attention"])
        result_path = self.persisted(record) / "result.json"
        result = read_json(result_path)
        self.assertEqual(result["verdict"], "skip")
        self.assertEqual(result["schema"], "chipcae.vv_result/0.2")
        self.assertTrue(any("needs_attention" in note for note in result["notes"]))
        self.assertTrue(any(record["needs_attention"][0]["reason"] in note for note in result["notes"]))
        self.assertEqual(check_file(result_path), [])
        self.assertIs(record["checks"]["C10"], True)
        self.assert_exportable_metadata(result)

    @hdf5_fixture
    def test_result_identifies_physical_check_reference(self):
        record = self.invoke()
        self.assertEqual(record["exit_code"], 0)
        result_path = self.persisted(record) / "result.json"
        result = read_json(result_path)
        self.assertIsNone(result["reference"])
        self.assertTrue(any("无解析解（物理合理性检查）" in note for note in result["notes"]))
        self.assertEqual(result["schema"], "chipcae.vv_result/0.2")
        self.assertEqual(result["verdict"], "pass")
        self.assertEqual(check_file(result_path), [])
        self.assert_exportable_metadata(result)

    def assert_exportable_metadata(self, result):
        require_h5py()
        from tools.vv.result_summary import summarize
        from tools.vv.result_summary_result import result_json_from_summary
        metadata = {key: result[key] for key in ("case_id", "data_class", "label", "date", "commit",
                                               "verdict", "reference", "tolerance", "notes")}
        exported = result_json_from_summary(summarize(self.root / "template"), **metadata)
        self.assertEqual(exported["schema"], "chipcae.vv_result/0.2")
        for key, value in metadata.items():
            self.assertEqual(exported.get(key), value)

    @hdf5_fixture
    def test_result_checker_still_rejects_unversioned_contract_extensions(self):
        record = self.invoke()
        result = read_json(self.persisted(record) / "result.json")
        legacy = dict(result, schema="chipcae.vv_result/0.2", verdict="pass", reference=None)
        for fields, expected in (({"schema": "chipcae.vv_result/0.3"}, ["invalid schema"]),
                                 ({"verdict": "needs_attention"}, ["invalid verdict"]),
                                 ({"reference": {"value": None, "type": "无解析解（物理合理性检查）",
                                                 "source": "C/W/A acceptance checks"}}, ["invalid reference.type"])):
            with self.subTest(fields=fields):
                path = write_json(self.root / "invalid-result.json", dict(legacy, **fields))
                self.assertEqual(check_file(path), expected)

    @hdf5_fixture
    def test_real_record_keeps_output_location_out_of_persisted_fields(self):
        record = self.invoke(params=dict(self.params, data_class="real"))
        self.assertEqual(record["exit_code"], 0)
        folder = self.persisted(record)
        self.assertNotIn("record_directory", record)
        self.assertNotIn(str(folder), read_json(folder / "run_record.json").values())
        self.assertNotIn('"record_directory"', (folder / "run_record.md").read_text())
        self.assertTrue(record["inputs"])
        self.assertTrue(all(not Path(name).is_absolute() and ".." not in Path(name).parts
                            for name in record["inputs"]))

    def test_assembly_temperature_runs_when_only_w_is_unready(self):
        self.prepare_thermal_only()
        record = self.invoke("assembly", params=self.assembly_params())
        self.assertEqual(record["exit_code"], 77)
        self.assertTrue(record["readiness"]["ready"])
        self.assertTrue(any(item["item"] == "W" for item in record["needs_attention"]))
        self.assertTrue(self.calls("solve"))
        self.assertIs(record["checks"]["A2"], True)
        self.assertIsNone(record["checks"]["A3"])
        self.assertFalse({"W1", "W2", "W3", "W4", "W5"} & set(record["checks"]))
        self.persisted(record)

    def test_thermal_only_runs_keep_required_physics_and_omit_mechanical_results(self):
        self.prepare_thermal_only()
        for kind, exit_code in (("thermal", 0), ("assembly", 77)):
            with self.subTest(kind=kind):
                params = self.assembly_params() if kind == "assembly" else self.params
                record = self.invoke(kind, params=params)
                folder = self.persisted(record)
                self.assertEqual(record["exit_code"], exit_code, record["notes"])
                case = read_json(folder / "inputs/case.json")
                self.assertEqual([(p["id"], p["solver"]) for p in case["physics"]],
                                 [("thermal", "fvm.conduction"), ("mech", FEMVEM)])
                self.assertEqual(case["physics"][1]["temp_from"], "thermal")
                self.assertIs(record["checks"]["C2"], True)
                self.assertEqual([s["name"] for s in record["solver"]], ["fvm.conduction"])
                self.assertEqual(record["solver"][0]["preconditioner"], "gamg")
                self.assertFalse(any(key.startswith("solver[") for key in record["missing"]))
                self.assertIsNone(record["displacement"])
                self.assertEqual(set(read_json(folder / "result.json")["qoi"]), {"T_max"})
                self.assertFalse({"W1", "W2", "W3", "W4", "W5"} & set(record["checks"]))
                self.assertEqual(len([c for c in record["commands"]
                                      if c["stage"].startswith("solve_")]), 2)

    def test_thermal_only_requires_thermal_diagnostics_and_unready_mechanics(self):
        run = self.root / "template"
        product = self.source / "solvers/fem/src/product_thermoelastic.cpp"
        for fault in ("ready", "missing_pc", "wrong_pc", "unexpected_mech"):
            with self.subTest(fault=fault):
                if fault == "ready":
                    product.touch()
                else:
                    product.unlink(missing_ok=True)
                thermal = None if fault == "missing_pc" else dict(THERMAL_LINEAR)
                if fault == "wrong_pc":
                    thermal["pc"] = "jacobi"
                make_run(run, mechanics=FEMVEM, thermal_only=True, thermal_linear=thermal)
                if fault == "unexpected_mech":
                    with (run / "events.bin").open("ab") as stream:
                        stream.write(residual_frame([(FEMVEM, "U", 9, 2e-13)], seq=5))
                record = self.invoke(repeat=1)
                self.assertEqual(record["exit_code"], 1)
                self.assertIs(record["checks"]["C1"], False)
                if fault == "missing_pc":
                    self.assertIn("solver[0].preconditioner", record["missing"])

    @stage_runtime()
    def test_assembly_w_dependency_does_not_hide_solver_error_or_replace_a_readiness(self):
        (self.source / "solvers/fem/src/product_thermoelastic.cpp").unlink()
        os.environ["REALCASE_TEST_MODE"] = "rc14"
        record = self.invoke("assembly", params=self.assembly_params())
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(record["verdict"], "fail")
        self.assertTrue(record["readiness"]["ready"])
        self.assertTrue(any(item["item"] == "W" for item in record["needs_attention"]))
        self.assertIs(record["checks"]["C1"], False)
        self.persisted(record)

    @stage_runtime()
    def test_rc13_only_assembly_is_dependency_with_a2_null(self):
        os.environ["REALCASE_TEST_MODE"] = "rc13"
        for kind in ("thermal", "warpage", "assembly"):
            with self.subTest(kind=kind):
                params = self.assembly_params() if kind == "assembly" else self.params
                record = self.invoke(kind, params=params)
                self.assertEqual(record["exit_code"], 77 if kind == "assembly" else 1)
                if kind == "assembly":
                    self.assertIsNone(record["checks"]["A2"])
                    self.assertIsNone(record["checks"]["A3"])
                    self.assertTrue(any(item["item"] == "A" for item in record["needs_attention"]))
                else:
                    self.assertIs(record["checks"]["C1"], False)
                self.persisted(record)

    @hdf5_fixture
    def test_repeated_digest_mismatch_fails_c7_and_names_changed_component(self):
        os.environ["REALCASE_TEST_MODE"] = "repeat_qoi"
        record = self.invoke()
        self.assertEqual(record["exit_code"], 1)
        self.assertIs(record["checks"]["C7"], False)
        self.assertIn("T_max", " ".join(record["notes"]))
        self.assertEqual(len(self.calls("solve")), 2)

    @hdf5_fixture
    def test_failure_in_any_primary_run_fails_even_when_digests_match(self):
        os.environ["REALCASE_TEST_MODE"] = "repeat_energy"
        record = self.invoke()
        self.assertEqual(record["exit_code"], 1)
        self.assertIs(record["checks"]["C4"], False)
        self.assertIs(record["checks"]["C7"], True)
        self.assertEqual(len(self.calls("solve")), 2)

    @hdf5_fixture
    def test_primary_interruptions_continue_other_runs_and_applicable_checks(self):
        for mode in ("fail_solve", "fail_readback", "fail_events"):
            for failed_run in ("np1_r1", "np1_r2", "np2_r1"):
                with self.subTest(mode=mode, failed_run=failed_run):
                    (self.root / "calls.jsonl").unlink(missing_ok=True)
                    os.environ.update(REALCASE_TEST_MODE=mode, REALCASE_TEST_FAIL_RUN=failed_run)
                    record = self.invoke(nps=[1, 2])
                    self.assertEqual(record["exit_code"], 1)
                    self.assertEqual(len(self.calls("solve")), 3)
                    self.assertIs(record["checks"]["C1"], False)
                    self.assertTrue(any(failed_run in note for note in record["notes"]))
                    for check in ("C2", "C3", "C4", "C5", "C6", "C10"):
                        self.assertIs(record["checks"][check], True, (check, record["notes"]))
                    if mode == "fail_readback":
                        failed = [c for c in record["commands"] if c["stage"] == "readback_" + failed_run]
                        self.assertEqual(len(failed), 1)
                        self.assertNotEqual(failed[0]["exit_code"], 0)
                    self.assertEqual(set(record["digests"]), {"np1_r1", "np1_r2", "np2_r1"} - {failed_run})
                    if failed_run == "np2_r1":
                        self.assertIs(record["checks"]["C7"], True)
                        self.assertIsNone(record["checks"]["C8"])
                    else:
                        self.assertIsNone(record["checks"]["C7"])
                        self.assertIs(record["checks"]["C8"], True)
                    if failed_run == "np1_r1":
                        self.assertIsNone(record["summary"]["T_max"])
                    else:
                        self.assertAlmostEqual(record["summary"]["T_max"], 320., delta=1e-10)
                    self.persisted(record)

    @hdf5_fixture
    def test_failed_readback_leaves_its_output_checks_and_digests_unevaluated(self):
        (self.source / "tools").unlink()
        readback = self.source / "tools/vv/result_summary.py"
        readback.parent.mkdir(parents=True)
        readback.write_text("import sys\nsys.stderr.write('readback unavailable\\n')\nraise SystemExit(14)\n")
        record = self.invoke()
        self.assertEqual(record["exit_code"], 1)
        self.assertIs(record["checks"]["C1"], False)
        self.assertIs(record["checks"]["C10"], True)
        for check in ("C2", "C3", "C4", "C5", "C6", "C7", "C8"):
            self.assertIsNone(record["checks"][check], check)
        self.assertEqual(record["digests"], {})
        self.assertEqual(len(self.calls("solve")), 2)
        folder = self.persisted(record)
        for name in ("np1_r1", "np1_r2"):
            self.assertTrue(vtk_path(folder / name).is_file())
            self.assertTrue(any("readback_" + name in note for note in record["notes"]))

    @hdf5_fixture
    def test_primary_interruption_leaves_independent_warpage_auxiliaries_evaluable(self):
        os.environ.update(REALCASE_TEST_MODE="fail_solve", REALCASE_TEST_FAIL_RUN="np1_r1")
        record = self.invoke("warpage")
        self.assertEqual(record["exit_code"], 1)
        self.assertIs(record["checks"]["W1"], True)
        self.assertIs(record["checks"]["W2"], True)
        self.assert_femvem_evaluated_check(record, "W3", True)
        self.assertIs(record["checks"]["W4"], True)
        # W5 requires np1_r1. FEM/VEM keeps its pending failure until a comparison is made.
        self.assertIs(record["checks"]["W5"], False)
        self.assertTrue(any(n.startswith("W5: not covered under fem_vem") for n in record["notes"]))
        self.assertIn("W5: primary np1_r1 unavailable; FEM comparison interrupted", record["notes"])
        self.assertIs(record["checks"]["C1"], False)
        self.assertEqual(set(record["digests"]), {"np1_r2"})
        self.assertEqual([c["stage"] for c in record["commands"] if c["stage"].startswith("solve_")],
                         ["solve_np1_r1", "solve_np1_r2", "solve_W3", "solve_W4"])
        self.assertEqual(len(self.calls("solve")), 4)
        self.persisted(record)

    @hdf5_fixture
    def test_w4_requires_uniform_reference_temperature_in_fields_and_summary(self):
        for fault in ("vertex_temperature", "cell_temperature", "wrong_uniform_temperature",
                      "summary_temperature"):
            with self.subTest(fault=fault):
                os.environ["REALCASE_TEST_W4_FAULT"] = fault
                record = self.invoke("warpage", params=dict(self.params, T_ref=300.), repeat=1)
                readbacks = [c for c in record["commands"] if c["stage"].startswith("readback_")]
                self.assertEqual([c["exit_code"] for c in readbacks], [0, 0, 0, 0], record["notes"])
                self.assertIs(record["checks"]["W4"], False)
                self.assertEqual(record["exit_code"], 1)
                self.assertIs(record["checks"]["C10"], True)
                self.persisted(record)

    @hdf5_fixture
    def test_w4_requires_auxiliary_physics_checks_despite_zero_displacement(self):
        (self.root / "missing_solid.bin").write_bytes(event_bytes(solid=False))
        (self.root / "missing_conduction.bin").write_bytes(
            residual_frame([("fvm.solid", "U", 9, 2e-13)])
            + log_frame("FVM_ENERGY " + json.dumps(ENERGY)))
        params = self.assembly_params()
        for fault in ("energy", "missing_conduction", "missing_solid", "method", "nonfinite_volume",
                      "summary_displacement", "displacement", "warpage"):
            with self.subTest(fault=fault):
                os.environ["REALCASE_TEST_W4_FAULT"] = fault
                record = self.invoke("assembly", params=params, repeat=1)
                self.assertEqual([c["exit_code"] for c in record["commands"]], [0, 0, 0, 0, 0, 0])
                for check in ("C2", "C3", "C4", "C5", "W1", "W2"):
                    self.assertIs(record["checks"][check], True, check)
                self.assertIs(record["checks"]["W4"], False)
                self.assertEqual(record["exit_code"], 1)
                self.persisted(record)

    @hdf5_fixture
    def test_w4_uniform_reference_temperature_allows_optional_t_cell_absence(self):
        os.environ["REALCASE_TEST_W4_FAULT"] = "no_cell_temperature"
        record = self.invoke("assembly", params=self.assembly_params(), repeat=1)
        self.assertEqual(record["exit_code"], 0, record["notes"])
        self.assertIs(record["checks"]["W4"], True)
        self.persisted(record)

    @hdf5_fixture
    def test_assembly_primary_interruption_continues_material_and_auxiliary_checks(self):
        os.environ.update(REALCASE_TEST_MODE="fail_readback", REALCASE_TEST_FAIL_RUN="np1_r1")
        record = self.invoke("assembly", params=self.assembly_params())
        self.assertEqual(record["exit_code"], 1)
        for check in ("A1", "A2", "W1", "W2", "W4"):
            self.assertIs(record["checks"][check], True, (check, record["notes"]))
        self.assertIs(record["checks"]["A3"], False)
        self.assertIsNone(record["checks"]["C7"])
        self.assertIsNone(record["summary"]["T_max"])
        self.assertEqual(len(self.calls("solve")), 3)
        self.persisted(record)

    @hdf5_fixture
    def test_markdown_has_readable_metric_tables_and_preserves_complete_record(self):
        for usage in (False, True):
            with self.subTest(usage=usage):
                record = self.invoke(params={} if usage else self.params)
                folder = self.persisted(record)
                markdown = (folder / "run_record.md").read_text(encoding="utf-8")
                human, embedded = markdown.split("```json\n", 1)
                self.assertEqual(json.loads(embedded.rsplit("```", 1)[0]), record)
                tables = {}
                for section in human.split("\n## ")[1:]:
                    title, body = section.split("\n", 1)
                    self.assertIn("|---", body, title)
                    tables[title] = body
                for title in ("Inputs", "Mesh", "Solver", "Energy", "Summary / QoIs", "Digests"):
                    self.assertIn(title, tables)
                if usage:
                    self.assertIn("null", tables["Energy"])
                    self.assertIn("null", tables["Summary / QoIs"])
                else:
                    self.assertIn("stack.json", tables["Inputs"])
                    self.assertIn(record["inputs"]["stack.json"], tables["Inputs"])
                    self.assertIn("n_cells_hex | 2", tables["Mesh"])
                    self.assertIn("fvm.conduction | gamg | 1e-12 | 7 | 1e-13", tables["Solver"])
                    self.assertIn("heat_in | 1.0", tables["Energy"])
                    self.assertIn("imbalance | 1e-09", tables["Energy"])
                    self.assertIn("T_max | 320.0 | K | FVM cell centers", tables["Summary / QoIs"])
                    self.assertIn(record["digests"]["np1_r1"], tables["Digests"])
                    self.assertIn(record["file_sha256"]["vtkhdf"], tables["Digests"])

    @hdf5_fixture
    def test_parallel_mesh_partition_and_qoi_mismatch_each_fail_c8(self):
        for mode in ("parallel_mesh", "parallel_partitions", "parallel_qoi"):
            with self.subTest(mode=mode):
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke(nps=[1, 2])
                readbacks = [c for c in record["commands"] if c["stage"].startswith("readback_")]
                self.assertEqual([c["exit_code"] for c in readbacks], [0, 0, 0])
                self.assertIs(record["checks"]["C8"], False)
                self.assertEqual(record["exit_code"], 1)

    @hdf5_fixture
    def test_absent_mpi_leaves_c8_null_without_failure(self):
        os.environ.pop("CHIPCAE_MPIEXEC", None)
        actual_which = shutil.which
        with patch("shutil.which", side_effect=lambda name, *a, **kw:
                   None if name in ("mpiexec", "mpirun") else actual_which(name, *a, **kw)):
            record = self.invoke(nps=[1, 2])
        self.assertEqual(record["exit_code"], 0, {k: record[k] for k in ("checks", "missing", "notes")})
        self.assertIsNone(record["checks"]["C8"])
        self.assertTrue(any("mpi" in note.lower() for note in record["notes"]))
        self.assertEqual(len(self.calls("solve")), 2)

    @hdf5_fixture
    def test_success_pipeline_retains_sidecar_settings_logs_metrics_and_repeat_counts(self):
        self.params.update(loads=DEFAULT_LOADS, constraints={"rigid": "3-2-1"},
                           mechanics=FEMVEM, linear={"preconditioner": "gamg", "rtol": 1e-10}, T_ref=300.)
        original = copy.deepcopy(self.params)
        record = self.invoke(nps=[1, 2])
        self.assertEqual(record["exit_code"], 0, {k: record[k] for k in ("checks", "missing", "notes")})
        self.assertEqual(record["verdict"], "pass")
        self.assertEqual(self.params, original)
        self.assertEqual(record["needs_attention"], [])
        self.assertEqual(record["missing"], [])
        self.assertIs(record["checks"]["C7"], True)
        self.assertIs(record["checks"]["C8"], True)
        folder = self.persisted(record)
        self.assertEqual(len(self.calls("import")), 1)
        self.assertEqual(len(self.calls("preview")), 1)
        self.assertEqual(len(self.calls("solve")), 3)
        names = [call["name"] for call in self.calls()]
        self.assertLess(names.index("fake-import"), names.index("fake-preview"))
        self.assertLess(names.index("fake-preview"), names.index("fake-solve"))
        cases = [json.loads(line) for line in (self.root / "cases.jsonl").read_text().splitlines()]
        self.assertEqual([row["profile"]["ranks"] for row in cases], [1, 1, 2])
        case = cases[0]["case"]
        self.assertEqual([p["solver"] for p in case["physics"]], ["fvm.conduction", FEMVEM])
        self.assertEqual(case["physics"][1]["temp_from"], "thermal")
        self.assertEqual(case["physics"][1]["T_ref"], 300.)
        self.assertEqual(case["loads"], DEFAULT_LOADS)
        self.assertEqual(case["solver"]["linear"], self.params["linear"])
        stack = read_json(folder / "inputs/stack.json")
        self.assertIn("polygons", stack["layers"][0]["copper"])
        self.assertNotIn("fraction", stack["layers"][0]["copper"])
        self.assertTrue(list((folder / "inputs").rglob("*.polyset")))
        self.assertEqual(record["dofs"]["thermal"], 2)
        self.assertEqual(record["dofs"]["mech"], 48)
        self.assertEqual(record["materials_provenance"], "illustrative")
        self.assertEqual(record["temperature"]["T_cell_min"], 320.)
        self.assertEqual(record["temperature"]["T_vertex_min"], 320.)
        readbacks = [c for c in record["commands"] if c["stage"].startswith("readback")]
        self.assertEqual(len(readbacks), 3)
        command_text = (folder / "cmd.txt").read_text()
        for command in record["commands"]:
            self.assertIsInstance(command["argv"], list)
            self.assertIn(shlex.join(command["argv"]), command_text)
            self.assertGreaterEqual(command["wall_s"], 0)
            self.assertGreater(command["peak_rss_kib"], 0)
        self.assertGreaterEqual(len(list((folder / "logs").glob("*.stdout.log"))), 6)
        self.assertGreaterEqual(len(list((folder / "logs").glob("*.stderr.log"))), 6)
        self.assertEqual(check_file(folder / "result.json"), [])

    @hdf5_fixture
    def test_void_exported_cells_do_not_count_as_fvm_unknowns(self):
        with self.h5py.File(vtk_path(self.root / "template"), "r+") as output:
            output["VTKHDF/hex/CellData/cell_kind"][0] = 2
        record = self.invoke(repeat=1)
        self.assertEqual(record["exit_code"], 0, record["notes"])
        self.assertEqual(record["mesh"]["n_cells_hex"], 2)
        self.assertEqual(record["dofs"]["thermal"], 1)
        self.assertEqual(record["dofs"]["mech"], 48)

    def test_thermal_only_result_never_reports_zero_mechanical_qoi(self):
        self.prepare_thermal_only()
        record = self.invoke()
        self.assertEqual(record["exit_code"], 0, {k: record[k] for k in ("checks", "missing", "notes")})
        folder = self.persisted(record)
        qoi = read_json(folder / "result.json")["qoi"]
        self.assertIn("T_max", qoi)
        self.assertNotIn("warpage_pv", qoi)
        self.assertNotIn("U_mag_max", qoi)

    @hdf5_fixture
    def test_assembly_material_names_not_library_order_and_applicable_check_policy(self):
        params = self.assembly_params()
        record = self.invoke("assembly", params=params)
        self.assertEqual(record["exit_code"], 0, {k: record[k] for k in ("checks", "missing", "notes")})
        self.assertIs(record["checks"]["A2"], True)
        self.assertIs(record["checks"]["A3"], True)
        self.assertTrue({"W1", "W2", "W4"} <= set(record["checks"]))
        self.assertFalse({"W3", "W5"} & set(record["checks"]))
        folder = self.persisted(record)
        document = read_json(folder / "inputs/assembly.json")
        for ref in (document["board"]["path"], document["board"]["material_map"],
                    document["materials"], *(p["step"] for p in document["parts"])):
            self.assertTrue((folder / "inputs" / ref).is_file(), ref)
        imported = [c for c in self.calls("import") if "--assembly" in c["args"]]
        self.assertTrue(imported)
        self.assertTrue(all("--material-map" not in c["args"] for c in imported))
        import_document = Path(imported[-1]["args"][imported[-1]["args"].index("--assembly") + 1])
        import_library = read_json(import_document.parent / read_json(import_document)["materials"])
        for command in record["commands"]:
            argv = command["argv"]
            if "--case" in argv:
                case_path = Path(argv[argv.index("--case") + 1])
                case = read_json(case_path)
                self.assertEqual(read_json(case_path.parent / case["materials"]["ref"]), import_library)
        os.environ["REALCASE_TEST_MODE"] = "bad_material"
        bad = self.invoke("assembly", params=params)
        self.assertEqual(bad["exit_code"], 1)
        self.assertIs(bad["checks"]["A2"], False)

    @hdf5_fixture
    def test_assembly_equal_material_content_is_accepted_and_approximation_is_illustrative(self):
        params = self.assembly_params()
        document_path = Path(params["input"])
        library = read_json(document_path.parent / "materials.json")
        params["materials"] = str(write_json(self.root / "same-materials.json", library))
        document = read_json(document_path)
        document["parts"][0]["material_approx"] = True
        write_json(document_path, document)
        record = self.invoke("assembly", params=params)
        self.assertNotEqual(record["exit_code"], 2)
        self.assertEqual(record["materials_provenance"], "illustrative")
        self.assertTrue(self.calls("import"))

    @hdf5_fixture
    def test_parts_from_step_approximation_controls_provenance(self):
        params = self.assembly_params()
        document_path = Path(params["input"])
        library = read_json(document_path.parent / "materials.json")
        params["materials"] = str(write_json(self.root / "same-materials.json", library))
        record = self.invoke("assembly", params=params)
        self.assertEqual(record["materials_provenance"], "provided")
        document = read_json(document_path)
        document["parts"] = []
        document["parts_from_step"] = {"step": "lid.step", "frame": "step", "origin": [0, 0, 0],
            "bodies": {"lid": {"id": "lid", "material": "copper", "material_approx": True}}}
        write_json(document_path, document)
        record = self.invoke("assembly", params=params)
        self.assertNotEqual(record["exit_code"], 2)
        self.assertEqual(record["materials_provenance"], "illustrative")

    @stage_runtime()
    def test_import_error_is_fail_with_record(self):
        for mode in ("import7", "import9"):
            with self.subTest(mode=mode):
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke()
                self.assertEqual(record["exit_code"], 1)
                self.assertIs(record["checks"]["C1"], False)
                self.persisted(record)

    @stage_runtime()
    def test_assembly_import_failure_without_outputs_preserves_import_diagnostics(self):
        for mode, import_rc in (("import7", 7), ("import9", 9)):
            with self.subTest(mode=mode):
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke("assembly", params=self.assembly_params())
                folder = self.persisted(record)
                self.assertFalse((folder / "inputs/import_report.json").exists())
                self.assertFalse((folder / "inputs/stack.json").exists())
                self.assertEqual(record["exit_code"], 1)
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C1"], False)
                self.assertIs(record["checks"]["A1"], False)
                self.assertIs(record["checks"]["C10"], True)
                self.assertIsNone(record["checks"]["A2"])
                self.assertIsNone(record["assembly"]["welded_interfaces"])
                self.assertIsNone(record["assembly"]["bodies"])
                self.assertIn("assembly.welded_interfaces", record["missing"])
                self.assertIn("assembly.bodies", record["missing"])
                self.assertEqual([(c["stage"], c["exit_code"]) for c in record["commands"]],
                                 [("import", import_rc)])
                self.assertTrue(any("import" in note and str(import_rc) in note
                                    for note in record["notes"]))
                self.assertFalse(any("driver exception" in note for note in record["notes"]))

    @hdf5_fixture
    def test_colliding_invocations_preserve_previous_artifacts(self):
        first = self.invoke()
        folder = self.persisted(first)
        marker = folder / "retain.txt"
        marker.write_text("first invocation")
        snapshot = (folder / "run_record.json").read_bytes()
        self.invoke()
        self.assertEqual(marker.read_text(), "first invocation")
        self.assertEqual((folder / "run_record.json").read_bytes(), snapshot)
        self.assertEqual(len(list(self.out.rglob("run_record.json"))), 2)

    @stage_runtime()
    def test_timeout_and_signal_record_metrics_and_synthetic_has_no_retry(self):
        for mode, detail in (("timeout", "timeout"), ("signal", f"signal:{signal.SIGTERM}")):
            with self.subTest(mode=mode):
                (self.root / "calls.jsonl").unlink(missing_ok=True)
                os.environ["REALCASE_TEST_MODE"] = mode
                record = self.invoke(params=dict(self.params, timeout_s=FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S), repeat=1)
                self.assertEqual(record["exit_code"], 1)
                self.assertEqual(record["status_detail"], detail)
                self.assertEqual(record["attempts"], [])
                self.assertEqual(len(self.calls("solve")), 1)
                failed = [c for c in record["commands"] if c["stage"].startswith("solve")]
                self.assertTrue(failed)
                self.assertGreater(failed[0]["wall_s"], 0)
                self.assertGreater(failed[0]["peak_rss_kib"], 0)
                self.persisted(record)

    @hdf5_fixture
    def test_real_warpage_explained_auxiliary_nulls_do_not_fail_record_completeness(self):
        record = self.invoke("warpage", params=dict(self.params, data_class="real"))
        self.assertEqual(record["exit_code"], 0, {k: record[k] for k in ("checks", "missing", "notes")})
        self.assertIs(record["checks"]["C9"], True)
        self.assertEqual(record["missing"], [])
        for name in ("W3", "W4", "W5"):
            self.assertIsNone(record["checks"][name])
            self.assertTrue(any(name in note for note in record["notes"]))
        self.assertEqual(len(self.calls("solve")), 2)
        folder = self.persisted(record)
        self.assertEqual(check_file(folder / "result.json"), ["real result must stay local (D03)"])

    @stage_runtime()
    def test_real_timeout_and_signal_retry_once_with_halved_mesh_and_still_fail(self):
        for mode in ("timeout", "signal"):
            with self.subTest(mode=mode):
                (self.root / "calls.jsonl").unlink(missing_ok=True)
                (self.root / "cases.jsonl").unlink(missing_ok=True)
                os.environ["REALCASE_TEST_MODE"] = mode
                params = dict(self.params, data_class="real", timeout_s=FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S)
                record = self.invoke(params=params, repeat=1)
                self.assertEqual(record["exit_code"], 1)
                self.assertEqual(record["verdict"], "fail")
                self.assertEqual(len(self.calls("solve")), 2)
                self.assertEqual(len(record["attempts"]), 2)
                self.assertEqual([(a["mesh"]["nx"], a["mesh"]["ny"])
                                  for a in record["attempts"]], [(4, 4), (2, 2)])
                cases = [json.loads(line) for line in (self.root / "cases.jsonl").read_text().splitlines()]
                self.assertEqual([(r["case"]["mesh"]["nx"], r["case"]["mesh"]["ny"])
                                  for r in cases], [(4, 4), (2, 2)])
                self.assertNotEqual(cases[0]["out"], cases[1]["out"])
                self.persisted(record)

    @hdf5_fixture
    def test_real_resource_retry_preserves_failure_and_continues_primary_runs(self):
        os.environ.update(REALCASE_TEST_MODE="fail_signal", REALCASE_TEST_FAIL_RUN="np1_r1")
        record = self.invoke(params=dict(self.params, data_class="real"), nps=[1, 2])
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(record["status_detail"], f"signal:{signal.SIGTERM}")
        self.assertEqual([a["exit_code"] for a in record["attempts"]], [-signal.SIGTERM, 0])
        self.assertEqual([a["mesh"]["nx"] for a in record["attempts"]], [4, 2])
        self.assertEqual(record["attempts"][0]["output"], "np1_r1")
        self.assertEqual(record["attempts"][1]["output"], "attempt_2/np1_r1")
        self.assertEqual(len(self.calls("solve")), 4)
        self.assertEqual(set(record["digests"]), {"np1_r2", "np2_r1"})
        self.assertIs(record["checks"]["C1"], False)
        self.assertIs(record["checks"]["C4"], True)
        self.assertIsNone(record["checks"]["C7"])
        self.assertIs(record["checks"]["C8"], True)
        self.persisted(record)

    @stage_runtime()
    def test_repeated_real_resource_failures_do_not_repeat_retry_or_abort_primary_runs(self):
        os.environ["REALCASE_TEST_MODE"] = "signal"
        record = self.invoke(params=dict(self.params, data_class="real"), nps=[1, 2])
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(len(self.calls("solve")), 4)
        self.assertEqual(len(record["attempts"]), 2)
        self.assertEqual([a["exit_code"] for a in record["attempts"]], [-signal.SIGTERM] * 2)
        failed = [c["stage"] for c in record["commands"] if c["exit_code"] == -signal.SIGTERM]
        self.assertEqual(failed, ["solve_np1_r1", "solve_attempt_2", "solve_np1_r2", "solve_np2_r1"])
        for check in ("C2", "C3", "C4", "C5", "C6", "C7", "C8"):
            self.assertIsNone(record["checks"][check])
        self.assertFalse(any("driver exception" in note for note in record["notes"]))
        self.persisted(record)


    def test_cli_usage_and_dependency_exits_propagate_with_records(self):
        params_path = write_json(self.root / "params.json", self.params)
        for usage in (True, False):
            with self.subTest(usage=usage):
                value = copy.deepcopy(self.params)
                if usage:
                    del value["case_id"]
                else:
                    self.pipeline.unlink(missing_ok=True)
                write_json(params_path, value)
                out = self.root / ("cli-usage" if usage else "cli-dependency")
                result = subprocess.run([sys.executable, str(SOURCE / "tools/vv/real_case_e2e.py"),
                                         "thermal", "--params", str(params_path), "--source-root",
                                         str(self.source), "--out-root", str(out)],
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 2 if usage else 77, result.stderr)
                paths = list(out.rglob("run_record.json"))
                self.assertEqual(len(paths), 1)
                self.assertEqual(read_json(paths[0])["exit_code"], result.returncode)
                self.assertEqual(self.calls(), [])

    @symlink_tmpdir
    def test_malformed_cli_allocates_exactly_one_usage_record(self):
        params_path = self.root / "params.json"
        variants = (("{", []), ("[]", []), (json.dumps(self.params), ["--unknown"]),
                    (json.dumps(self.params), ["--np", "invalid"]))
        for index, (content, extra) in enumerate(variants):
            with self.subTest(content=content, extra=extra):
                params_path.write_text(content)
                out = self.root / f"malformed-cli-{index}"
                result = subprocess.run([sys.executable, str(SOURCE / "tools/vv/real_case_e2e.py"),
                                         "thermal", "--params", str(params_path), "--source-root",
                                         str(self.source), "--out-root", str(out), *extra],
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 2, result.stderr)
                paths = list(out.rglob("run_record.json"))
                self.assertEqual(len(paths), 1)
                record = read_json(paths[0])
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(record["verdict"], "fail")
                self.assertTrue(any("CLI usage error" in note for note in record["notes"]))
                self.assertEqual(result.stdout.strip(), f"fail: {paths[0].parent}")
                self.assertEqual(list(out.glob("*/*/inputs")), [paths[0].parent / "inputs"])
                self.assertEqual(self.calls(), [])

    def test_missing_params_option_and_unreadable_parameter_files_write_usage_records(self):
        missing = self.root / "absent-params.json"
        invalid = self.root / "invalid-encoding.json"
        invalid.write_bytes(b"\xff")
        variants = ([], ["--params"], ["--params", str(missing)], ["--params", str(invalid)])
        for index, options in enumerate(variants):
            with self.subTest(options=options):
                out = self.root / f"missing-params-{index}"
                result = subprocess.run([sys.executable, str(SOURCE / "tools/vv/real_case_e2e.py"),
                                         "thermal", "--source-root", str(self.source), "--out-root", str(out),
                                         *options], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 2, result.stderr)
                paths = list(out.rglob("run_record.json"))
                self.assertEqual(len(paths), 1)
                record = read_json(paths[0])
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C10"], True)
                self.assertTrue(all(value is None for key, value in record["checks"].items() if key != "C10"))
                self.assertEqual(record["needs_attention"], [])
                self.assertTrue(any("CLI usage error" in note for note in record["notes"]))
                self.assertEqual(read_json(paths[0].parent / "result.json")["verdict"], "fail")
                self.assertEqual(check_file(paths[0].parent / "result.json"), [])
                self.assertEqual(self.calls(), [])

    @symlink_tmpdir
    def test_malformed_cli_finalizes_once_with_usage_diagnostics(self):
        params_path = self.root / "params.json"
        variants = (("{", []), ("[]", []), (json.dumps(self.params), ["--unknown"]),
                    (json.dumps(self.params), ["--np", "invalid"]))
        write = driver._write_json
        for index, (content, extra) in enumerate(variants):
            with self.subTest(content=content, extra=extra):
                params_path.write_text(content)
                out = self.root / f"single-finalize-{index}"
                persisted = []

                def observe_write(path, value):
                    write(path, value)
                    if path.name == "run_record.json":
                        persisted.append(read_json(path))

                with patch.object(driver, "_write_json", side_effect=observe_write), \
                        patch("builtins.print") as printed:
                    rc = driver.main(["thermal", "--params", str(params_path), "--source-root",
                                      str(self.source), "--out-root", str(out), *extra])
                self.assertEqual(rc, 2)
                self.assertEqual(len(persisted), 1)
                paths = list(out.rglob("run_record.json"))
                self.assertEqual(len(paths), 1)
                record = read_json(paths[0])
                self.assertEqual(persisted[0], record)
                self.assertEqual(record["exit_code"], 2)
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C10"], True)
                self.assertTrue(all(value is None for key, value in record["checks"].items()
                                    if key != "C10"))
                self.assertIn("checks.C9", record["missing"])
                self.assertNotIn("checks.C10", record["missing"])
                self.assertEqual(record["needs_attention"], [])
                diagnostic = next(note for note in record["notes"] if "CLI usage error" in note)
                result_path = paths[0].parent / "result.json"
                self.assertIn(diagnostic, read_json(result_path)["notes"])
                self.assertIn(diagnostic, (paths[0].parent / "run_record.md").read_text())
                self.assertEqual(check_file(result_path), [])
                printed.assert_called_once_with(f"fail: {paths[0].parent}")
                self.assertFalse((paths[0].parent / "inputs/case.json").exists())
                self.assertEqual(self.calls(), [])

    def test_malformed_cli_recovers_equals_and_last_output_and_source_options(self):
        params_path = self.root / "params.json"
        variants = (("{", []), (json.dumps(self.params), ["--unknown"]),
                    (json.dumps(self.params), ["--np", "invalid"]))
        for index, (content, extra) in enumerate(variants):
            params_path.write_text(content)
            for style in ("equals", "repeated"):
                with self.subTest(content=content, extra=extra, style=style):
                    out = self.root / f"recovered-{index}-{style}"
                    options = [f"--source-root={self.source}", f"--out-root={out}"]
                    if style == "repeated":
                        options = ["--source-root", str(self.root / "unused-source"),
                                   "--out-root", str(self.root / "unused-output"),
                                   "--source-root", str(self.source), "--out-root", str(out)]
                    # Keep a failed recovery's fallback artifacts inside this test.
                    with patch.object(driver, "_safe_temp_root", return_value=self.root / "fallback"), \
                            patch("builtins.print"):
                        rc = driver.main(["thermal", "--params", str(params_path), *extra, *options])
                    self.assertEqual(rc, 2)
                    paths = list(out.rglob("run_record.json"))
                    self.assertEqual(len(paths), 1)
                    record = read_json(paths[0])
                    self.assertEqual(record["exit_code"], 2)
                    self.assertEqual(record["verdict"], "fail")
                    self.assertIs(record["checks"]["C10"], True)
                    self.assertEqual(record["commit"], subprocess.check_output(
                        ["git", "-C", str(self.source), "rev-parse", "HEAD"], text=True).strip())
                    self.assertEqual(self.calls(), [])

    def test_missing_numeric_dependency_is_77_and_import_remains_lazy(self):
        params_path = write_json(self.root / "params.json", self.params)
        for missing in ("numpy", "h5py"):
            with self.subTest(missing=missing):
                script = ("import sys,importlib.abc,json; from pathlib import Path\n"
                          "class Block(importlib.abc.MetaPathFinder):\n"
                          " def find_spec(self, fullname, path=None, target=None):\n"
                          "  if fullname.split('.')[0] == sys.argv[1]: raise ImportError(fullname)\n"
                          "sys.meta_path.insert(0, Block())\n"
                          "from tools.vv.real_case_e2e import run_item\n"
                          "p=json.loads(Path(sys.argv[2]).read_text())\n"
                          "r=run_item('thermal',p,Path(sys.argv[3]),[1],2,Path(sys.argv[4]))\n"
                          "print(json.dumps(r))\n")
                out = self.root / ("missing-" + missing)
                result = subprocess.run([sys.executable, "-c", script, missing, str(params_path),
                                         str(out), str(self.source)], cwd=SOURCE,
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)
                record = json.loads(result.stdout.splitlines()[-1])
                self.assertIsInstance(record, dict)
                self.assertEqual(record["exit_code"], 77)
                self.assertTrue(record["needs_attention"])
                self.assertEqual(self.calls(), [])
                self.assertTrue(list(out.rglob("run_record.json")))


    @hdf5_fixture
    def test_delayed_mpi_start_preserves_primary_solve_calls_and_applicable_checks(self):
        with patch.dict(os.environ, {
                "REALCASE_TEST_START_DELAY": "fake-mpi:3.5",
                "REALCASE_TEST_MODE": "fail_solve",
                "REALCASE_TEST_FAIL_RUN": "np2_r1"}):
            record = self.invoke("thermal", nps=[1, 2])
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(len(self.calls("solve")), 3)
        self.assertIs(record["checks"]["C1"], False)
        self.assertTrue(any("np2_r1" in note for note in record["notes"]))
        for check in ("C2", "C3", "C4", "C5", "C6", "C10"):
            self.assertIs(record["checks"][check], True, (check, record["notes"]))
        self.assertEqual(set(record["digests"]), {"np1_r1", "np1_r2"})
        self.assertIs(record["checks"]["C7"], True)
        self.assertIsNone(record["checks"]["C8"])
        self.assertAlmostEqual(record["summary"]["T_max"], 320., delta=1e-10)
        self.persisted(record)

    def test_delayed_signal_start_preserves_signal_detail_and_solve_call(self):
        invoke = self.invoke

        def invoke_with_delay(*args, **kwargs):
            delay = "fake-solve:0.35" if os.environ["REALCASE_TEST_MODE"] == "signal" else ""
            with patch.dict(os.environ, {"REALCASE_TEST_START_DELAY": delay}):
                return invoke(*args, **kwargs)

        with patch.object(self, "invoke", side_effect=invoke_with_delay):
            self.test_timeout_and_signal_record_metrics_and_synthetic_has_no_retry()

    def test_delayed_timeout_start_records_solve_call_before_watchdog(self):
        invoke = self.invoke

        def invoke_with_delay(*args, **kwargs):
            delay = "fake-solve:0.35" if os.environ["REALCASE_TEST_MODE"] == "timeout" else ""
            with patch.dict(os.environ, {"REALCASE_TEST_START_DELAY": delay}):
                return invoke(*args, **kwargs)

        with patch.object(self, "invoke", side_effect=invoke_with_delay):
            self.test_timeout_and_signal_record_metrics_and_synthetic_has_no_retry()


    def reset_resource_retry_trace(self, name):
        for filename in ("calls.jsonl", "cases.jsonl"):
            (self.root / filename).unlink(missing_ok=True)
        self.out = self.root / ("resource-retry-" + name)

    def invoke_resource_retry_cli(self, params, *, expected_exit, extra=(), nps=(1, 2), repeat=2):
        params_path = write_json(self.root / "resource-retry-params.json", params)
        with patch("builtins.print"):
            exit_code = driver.main([
                "thermal", "--params", str(params_path), "--source-root", str(self.source),
                "--out-root", str(self.out), "--np", *(str(n) for n in nps),
                "--repeat", str(repeat), *extra])
        paths = list(self.out.rglob("run_record.json"))
        self.assertEqual(len(paths), 1)
        record = read_json(paths[0])
        self.assertEqual(record["exit_code"], exit_code)
        self.persisted(record)
        self.assertEqual(exit_code, expected_exit, record["notes"])
        return record

    def resource_retry_meshes(self):
        cases = [json.loads(line) for line in (self.root / "cases.jsonl").read_text().splitlines()]
        return [(row["case"]["mesh"]["nx"], row["case"]["mesh"]["ny"]) for row in cases]

    def assert_first_fault_persisted(self, record):
        folder = self.persisted(record)
        markdown = (folder / "run_record.md").read_text(encoding="utf-8")
        embedded = json.loads(markdown.split("\n```json\n", 1)[1].split("\n```", 1)[0])
        self.assertEqual(embedded, record)
        return folder

    def first_fault_success(self):
        self.reset_resource_retry_trace("first-fault-ok")
        with patch.dict(os.environ, {"REALCASE_TEST_MODE": "ok"}):
            record = self.invoke_resource_retry_cli(
                dict(self.params, data_class="real"), expected_exit=0,
                extra=("--no-resource-retry",))
        self.assertIs(type(record["exit_code"]), int)
        self.assertEqual(record["verdict"], "pass")
        self.assertIs(record["checks"]["C1"], True)
        self.assertEqual(record["resource_retry"], "disabled")
        self.assertIsNone(record["stop_reason"])
        self.assertEqual(record["attempts"], [])
        self.assertEqual([c["stage"] for c in record["commands"]
                          if c["stage"].startswith("solve_")],
                         ["solve_np1_r1", "solve_np1_r2", "solve_np2_r1"])
        self.assertEqual(len(self.calls("solve")), 3)
        self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * 3)
        self.assertEqual(set(record["digests"]), {"np1_r1", "np1_r2", "np2_r1"})
        self.assert_first_fault_persisted(record)
        return record

    def assert_first_fault_stop(self, record, failed_run, failed_stage, exit_code, detail,
                                successful, auxiliary):
        runs = ["np1_r1", "np1_r2", "np2_r1"]
        index = runs.index(failed_run)
        prefix = runs[:index + 1]
        self.assertEqual(record["stop_reason"], {
            "stage": failed_stage, "exit_code": exit_code, "status_detail": detail},
            f"executed stages: {[c['stage'] for c in record['commands']]}")
        self.assertIs(type(record["stop_reason"]["exit_code"]), type(exit_code))
        self.assertIs(type(record["exit_code"]), int)
        self.assertEqual(record["exit_code"], 1)
        self.assertEqual(record["verdict"], "fail")
        self.assertIs(record["checks"]["C1"], False)
        self.assertEqual(record["attempts"], [])
        self.assertEqual(record["resource_retry"], "disabled")
        self.assertEqual(len(self.calls("solve")), len(prefix))
        self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * len(prefix))
        expected_stages = ["import", "preview"]
        for name in prefix:
            expected_stages.append("solve_" + name)
            if name != failed_run or failed_stage.startswith("readback_"):
                expected_stages.append("readback_" + name)
        self.assertEqual([c["stage"] for c in record["commands"]], expected_stages)
        for command in record["commands"][:-1]:
            self.assertIs(type(command["exit_code"]), int, command["stage"])
            self.assertEqual(command["exit_code"], 0, command["stage"])
        stopped = record["commands"][-1]
        self.assertIs(type(stopped["exit_code"]), type(exit_code))
        self.assertEqual({key: stopped[key] for key in ("stage", "exit_code", "status_detail")},
                         record["stop_reason"])
        self.assertEqual(record["digests"], {name: successful["digests"][name]
                                             for name in runs[:index]})
        self.assertEqual(auxiliary.call_count, 0)
        folder = self.assert_first_fault_persisted(record)
        self.assertFalse((folder / "attempt_2").exists())
        self.assertFalse((folder / "auxiliary").exists())
        for name in runs:
            self.assertEqual((folder / name).is_dir(), name in prefix, name)
        self.assertEqual(read_json(folder / "inputs/case.json")["mesh"],
                         dict(type="aligned_cartesian_cut", **self.params["mesh"]))

    @hdf5_fixture
    def test_no_resource_retry_stops_on_plain_nonzero_exit(self):
        successful = self.first_fault_success()
        runs = ("np1_r1", "np1_r2", "np2_r1")
        for failed_run in runs:
            for detail in (None, "", "ordinary solver failure"):
                with self.subTest(failed_run=failed_run, detail=detail):
                    self.reset_resource_retry_trace("plain-" + failed_run + "-" + str(detail))
                    measured = driver._measured

                    def nonresource_detail(argv, stage, *args, **kwargs):
                        entry = measured(argv, stage, *args, **kwargs)
                        if stage == "solve_" + failed_run:
                            entry["status_detail"] = detail
                        return entry

                    with patch.object(driver, "_measured", side_effect=nonresource_detail), \
                            self.resource_retry_stage_failures({"solve_" + failed_run: "fail_solve"}), \
                            patch.dict(os.environ, {"REALCASE_TEST_MKDIR_BEFORE_FAIL": "1"}), \
                            patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                        record = self.invoke_resource_retry_cli(
                            dict(self.params, data_class="real"), expected_exit=1,
                            extra=("--no-resource-retry",))
                    failed = next(c for c in record["commands"] if c["stage"] == "solve_" + failed_run)
                    self.assertIs(type(failed["exit_code"]), int)
                    self.assertEqual(failed["exit_code"], 14)
                    self.assertEqual(failed["status_detail"], detail)
                    self.assert_first_fault_stop(record, failed_run, "solve_" + failed_run,
                                                 14, detail, successful, auxiliary)

        with self.subTest(failures="every scheduled primary solve"):
            self.reset_resource_retry_trace("plain-repeated")
            with self.resource_retry_stage_failures({"solve_" + name: "fail_solve" for name in runs}), \
                    patch.dict(os.environ, {"REALCASE_TEST_MKDIR_BEFORE_FAIL": "1"}), \
                    patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                record = self.invoke_resource_retry_cli(
                    dict(self.params, data_class="real"), expected_exit=1,
                    extra=("--no-resource-retry",))
            self.assert_first_fault_stop(record, "np1_r1", "solve_np1_r1", 14, None,
                                         successful, auxiliary)

    @hdf5_fixture
    def test_no_resource_retry_stops_on_readback_failure(self):
        successful = self.first_fault_success()
        runs = ("np1_r1", "np1_r2", "np2_r1")
        cases = (("fail_readback", 12, None), ("timeout", "timeout", "timeout"),
                 ("signal", -15, "signal:15"))
        for mode, failed_exit, detail in cases:
            for failed_run in runs:
                with self.subTest(mode=mode, failed_run=failed_run):
                    self.reset_resource_retry_trace("readback-" + mode + "-" + failed_run)
                    # Missing VTK exercises the real reader; resource failures reuse #493's child.
                    stage = ("solve_" if mode == "fail_readback" else "readback_") + failed_run
                    with self.resource_retry_stage_failures({stage: mode}), \
                            patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                        record = self.invoke_resource_retry_cli(
                            dict(self.params, data_class="real", timeout_s=(
                                FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S)),
                            expected_exit=1, extra=("--no-resource-retry",))
                    solve = next(c for c in record["commands"] if c["stage"] == "solve_" + failed_run)
                    self.assertIs(type(solve["exit_code"]), int)
                    self.assertEqual(solve["exit_code"], 0)
                    self.assertIsNone(solve["status_detail"])
                    readback = next(c for c in record["commands"] if c["stage"] == "readback_" + failed_run)
                    self.assertIs(type(readback["exit_code"]), type(failed_exit))
                    self.assertEqual(readback["exit_code"], failed_exit)
                    self.assertEqual(readback["status_detail"], detail)
                    self.assert_first_fault_stop(record, failed_run, "readback_" + failed_run,
                                                 failed_exit, detail, successful, auxiliary)

            with self.subTest(mode=mode, failures="every scheduled primary readback"):
                self.reset_resource_retry_trace("readback-repeated-" + mode)
                prefix = "solve_" if mode == "fail_readback" else "readback_"
                with self.resource_retry_stage_failures({prefix + name: mode for name in runs}), \
                        patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                    record = self.invoke_resource_retry_cli(
                        dict(self.params, data_class="real", timeout_s=(
                            FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S)),
                        expected_exit=1, extra=("--no-resource-retry",))
                self.assert_first_fault_stop(record, "np1_r1", "readback_np1_r1", failed_exit,
                                             detail, successful, auxiliary)

    @hdf5_fixture
    def test_default_continues_on_plain_nonzero_and_readback_failure(self):
        runs = ("np1_r1", "np1_r2", "np2_r1")
        for mode in ("fail_solve", "fail_readback"):
            for failed_run in runs:
                with self.subTest(mode=mode, failed_run=failed_run):
                    self.reset_resource_retry_trace("default-" + mode + "-" + failed_run)
                    with self.resource_retry_stage_failures({"solve_" + failed_run: mode}), \
                            patch.dict(os.environ, {"REALCASE_TEST_MKDIR_BEFORE_FAIL": "1"}), \
                            patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                        record = self.invoke_resource_retry_cli(
                            dict(self.params, data_class="real"), expected_exit=1)
                    self.assertIs(type(record["exit_code"]), int)
                    self.assertEqual(record["exit_code"], 1)
                    self.assertEqual([c["stage"] for c in record["commands"]
                                      if c["stage"].startswith("solve_")], ["solve_" + name for name in runs])
                    self.assertEqual(len(self.calls("solve")), 3)
                    self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * 3)
                    self.assertEqual(record["attempts"], [])
                    self.assertNotIn("resource_retry", record)
                    self.assertNotIn("stop_reason", record)
                    self.assertEqual(record["verdict"], "fail")
                    self.assertIs(record["checks"]["C1"], False)
                    self.assertEqual(set(record["digests"]), set(runs) - {failed_run})
                    self.assertEqual(auxiliary.call_count, 1)
                    folder = self.assert_first_fault_persisted(record)
                    self.assertFalse((folder / "attempt_2").exists())
                    for name in runs:
                        self.assertTrue((folder / name).is_dir(), name)

    def first_fault_comparable(self, value, out_root):
        if isinstance(value, dict):
            return {key: self.first_fault_comparable(item, out_root) for key, item in value.items()
                    if key not in ("wall_s", "peak_rss_kib")}
        if isinstance(value, list):
            return [self.first_fault_comparable(item, out_root) for item in value]
        if isinstance(value, str):
            return value.replace(str(out_root), "<OUT>")
        return value

    @hdf5_fixture
    def test_no_resource_retry_nonreal_unchanged(self):
        for mode in ("timeout", "signal", "rc14", "fail_readback", "ok"):
            with self.subTest(mode=mode):
                paired = []
                fixed_date = driver.datetime.now()
                for enabled in (False, True):
                    self.reset_resource_retry_trace("nonreal-" + mode + "-" + str(enabled))
                    with patch.dict(os.environ, {"REALCASE_TEST_MODE": mode,
                                                 "REALCASE_TEST_FAIL_RUN": "np1_r1"}), \
                            patch.object(driver, "datetime", SimpleNamespace(now=lambda: fixed_date)):
                        record = self.invoke_resource_retry_cli(
                            dict(self.params, timeout_s=(FAKE_TIMEOUT_MODE_S if mode == "timeout"
                                                         else FAKE_CHILD_TIMEOUT_S)),
                            expected_exit=0 if mode == "ok" else 1,
                            extra=("--no-resource-retry",) if enabled else ())
                    self.assertIs(type(record["exit_code"]), int)
                    self.assertEqual(record["exit_code"], 0 if mode == "ok" else 1)
                    self.assertEqual([c["stage"] for c in record["commands"]
                                      if c["stage"].startswith("solve_")],
                                     ["solve_np1_r1", "solve_np1_r2", "solve_np2_r1"])
                    self.assertEqual(len(self.calls("solve")), 3)
                    self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * 3)
                    self.assertEqual(record["attempts"], [])
                    folder = self.assert_first_fault_persisted(record)
                    self.assertFalse((folder / "attempt_2").exists())
                    comparable = copy.deepcopy(record)
                    if enabled:
                        self.assertEqual(comparable.pop("resource_retry"), "disabled")
                        self.assertIsNone(comparable.pop("stop_reason"))
                    else:
                        self.assertNotIn("resource_retry", comparable)
                        self.assertNotIn("stop_reason", comparable)
                    paired.append(self.first_fault_comparable(comparable, folder))
                # Retain dates, commits, checks, outcomes, notes, hashes and all other fields.
                self.assertEqual(*paired)

    @hdf5_fixture
    def test_no_resource_retry_stops_real_timeout_and_signal_at_first_failed_solve(self):
        cases = (
            ("timeout", "np1_r1", "timeout", "timeout", ["solve_np1_r1"]),
            ("signal", "np1_r1", -15, "signal:15", ["solve_np1_r1"]),
            ("fail_signal", "np1_r2", -15, "signal:15", ["solve_np1_r1", "solve_np1_r2"]),
            ("fail_signal", "np2_r1", -15, "signal:15",
             ["solve_np1_r1", "solve_np1_r2", "solve_np2_r1"]),
        )
        for mode, failed_run, failed_exit, detail, stages in cases:
            with self.subTest(mode=mode, failed_run=failed_run):
                self.reset_resource_retry_trace(mode + "-" + failed_run)
                params = dict(self.params, data_class="real", timeout_s=(
                    FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S))
                original_mesh = copy.deepcopy(params["mesh"])
                with patch.dict(os.environ, {"REALCASE_TEST_MODE": mode,
                                             "REALCASE_TEST_FAIL_RUN": failed_run}), \
                        patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                    record = self.invoke_resource_retry_cli(
                        params, expected_exit=1, extra=("--no-resource-retry",))
                self.assertEqual(len(self.calls("solve")), len(stages))
                self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * len(stages))
                self.assertEqual(params["mesh"], original_mesh)
                self.assertEqual(self.params["mesh"], original_mesh)
                self.assertEqual(record["attempts"], [])
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C1"], False)
                self.assertEqual(record["status_detail"], detail)
                self.assertEqual(record["resource_retry"], "disabled")
                self.assertEqual(record["stop_reason"], {
                    "stage": "solve_" + failed_run, "exit_code": failed_exit,
                    "status_detail": detail})
                self.assertEqual([c["stage"] for c in record["commands"]
                                  if c["stage"].startswith("solve_")], stages)
                stopped = next(c for c in record["commands"] if c["stage"] == stages[-1])
                self.assertEqual({key: stopped[key] for key in ("stage", "exit_code", "status_detail")},
                                 record["stop_reason"])
                self.assertEqual(auxiliary.call_count, 0)
                folder = self.persisted(record)
                self.assertFalse((folder / "attempt_2").exists())
                self.assertEqual(read_json(folder / "inputs/case.json")["mesh"],
                                 dict(type="aligned_cartesian_cut", **original_mesh))

        for later_signal in ("np1_r2", "np2_r1"):
            with self.subTest(earlier_error="solve_np1_r1", later_signal=later_signal):
                self.reset_resource_retry_trace("earlier-error-" + later_signal)
                with self.resource_retry_stage_failures({
                        "solve_np1_r1": "fail_solve", "solve_" + later_signal: "fail_signal"}), \
                        patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                    record = self.invoke_resource_retry_cli(
                        dict(self.params, data_class="real"), expected_exit=1,
                        extra=("--no-resource-retry",))
                stages = ["solve_np1_r1"]
                self.assertEqual(len(self.calls("solve")), len(stages))
                self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * len(stages))
                self.assertEqual([c["stage"] for c in record["commands"]
                                  if c["stage"].startswith("solve_")], stages)
                self.assertEqual(record["status_detail"], "error")
                self.assertEqual(record["resource_retry"], "disabled")
                self.assertEqual(record["stop_reason"], {
                    "stage": "solve_np1_r1", "exit_code": 14, "status_detail": None})
                first = next(c for c in record["commands"] if c["stage"] == "solve_np1_r1")
                self.assertEqual(first["exit_code"], 14)
                self.assertIsNone(first["status_detail"])
                stopped = record["commands"][-1]
                self.assertEqual({key: stopped[key] for key in ("stage", "exit_code", "status_detail")},
                                 record["stop_reason"])
                self.assertEqual(record["digests"], {})
                self.assertEqual(record["attempts"], [])
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C1"], False)
                self.assertEqual(auxiliary.call_count, 0)
                self.assertFalse((self.persisted(record) / "attempt_2").exists())

    @stage_runtime()
    def test_default_resource_retry_keeps_halved_mesh_attempts_and_primary_runs(self):
        cases = (
            ("timeout", [1], 1, [(4, 4), (2, 2)], ["solve_np1_r1", "solve_attempt_2"]),
            ("signal", [1], 1, [(4, 4), (2, 2)], ["solve_np1_r1", "solve_attempt_2"]),
            ("signal", [1, 2], 2, [(4, 4), (2, 2), (4, 4), (4, 4)],
             ["solve_np1_r1", "solve_attempt_2", "solve_np1_r2", "solve_np2_r1"]),
        )
        for index, (mode, nps, repeat, meshes, stages) in enumerate(cases):
            with self.subTest(mode=mode, nps=nps, repeat=repeat):
                self.reset_resource_retry_trace("default-" + str(index))
                params = dict(self.params, data_class="real", timeout_s=(
                    FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S))
                with patch.dict(os.environ, {"REALCASE_TEST_MODE": mode}):
                    record = self.invoke(params=params, nps=nps, repeat=repeat)
                self.assertEqual(record["exit_code"], 1)
                self.assertEqual(record["verdict"], "fail")
                self.assertEqual(len(self.calls("solve")), len(meshes))
                self.assertEqual(self.resource_retry_meshes(), meshes)
                self.assertEqual(len(record["attempts"]), 2)
                self.assertEqual([(a["mesh"]["nx"], a["mesh"]["ny"])
                                  for a in record["attempts"]], [(4, 4), (2, 2)])
                self.assertEqual([c["stage"] for c in record["commands"]
                                  if c["stage"].startswith("solve_")], stages)
                self.assertNotIn("resource_retry", record)
                self.assertNotIn("stop_reason", record)
                self.persisted(record)

    @hdf5_fixture
    def test_no_resource_retry_preserves_runs_without_a_real_solve_resource_failure(self):
        stages = ["solve_np1_r1", "solve_np1_r2", "solve_np2_r1"]
        params = dict(self.params, data_class="real")
        with self.subTest(mode="ok"):
            paired = []
            for enabled in (False, True):
                self.reset_resource_retry_trace("ok-" + str(enabled))
                with patch.dict(os.environ, {"REALCASE_TEST_MODE": "ok"}), \
                        self.controlled_resource_retry_measurements():
                    record = self.invoke_resource_retry_cli(
                        params, expected_exit=0,
                        extra=("--no-resource-retry",) if enabled else ())
                self.assertEqual(len(self.calls("solve")), 3)
                self.assertEqual([c["stage"] for c in record["commands"]
                                  if c["stage"].startswith("solve_")], stages)
                self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * 3)
                self.assertEqual(record["attempts"], [])
                paired.append((record, self.persisted(record)))
            (default, default_folder), (enabled, enabled_folder) = paired
            self.assertNotIn("resource_retry", default)
            self.assertNotIn("stop_reason", default)
            self.assertEqual(enabled["resource_retry"], "disabled")
            self.assertIsNone(enabled["stop_reason"])
            comparable = []
            for record, folder in ((default, default_folder), (enabled, enabled_folder)):
                normalized = copy.deepcopy(record)
                normalized.pop("date")
                if record is enabled:
                    normalized.pop("resource_retry")
                    normalized.pop("stop_reason")
                for entry in normalized["commands"]:
                    entry["argv"] = [arg.replace(str(folder), "<OUT>") for arg in entry["argv"]]
                    entry["command"] = entry["command"].replace(str(folder), "<OUT>")
                # Retain metrics, relative logs, hashes, checks, notes and all other fields.
                comparable.append(normalized)
            self.assertEqual(comparable[0], comparable[1])

        cases = (("real", "rc14"), ("real", "fail_readback"), ("synthetic", "signal"))
        for data_class, mode in cases:
            with self.subTest(data_class=data_class, mode=mode):
                self.reset_resource_retry_trace(data_class + "-" + mode)
                with patch.dict(os.environ, {"REALCASE_TEST_MODE": mode,
                                             "REALCASE_TEST_FAIL_RUN": "np1_r1"}):
                    record = self.invoke_resource_retry_cli(
                        dict(self.params, data_class=data_class), expected_exit=1,
                        extra=("--no-resource-retry",))
                expected_stages = stages[:1] if data_class == "real" else stages
                self.assertEqual(len(self.calls("solve")), len(expected_stages))
                self.assertEqual([c["stage"] for c in record["commands"]
                                  if c["stage"].startswith("solve_")], expected_stages)
                self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * len(expected_stages))
                self.assertEqual(record["attempts"], [])
                self.assertEqual(record["verdict"], "fail")
                self.assertIs(record["checks"]["C1"], False)
                self.assertEqual(record["resource_retry"], "disabled")
                if data_class == "real":
                    failed_stage, failed_exit = (("solve_np1_r1", 14) if mode == "rc14"
                                                 else ("readback_np1_r1", 12))
                    self.assertEqual(record["stop_reason"], {
                        "stage": failed_stage, "exit_code": failed_exit, "status_detail": None})
                    stopped = record["commands"][-1]
                    self.assertEqual({key: stopped[key] for key in ("stage", "exit_code", "status_detail")},
                                     record["stop_reason"])
                    self.assertEqual(record["digests"], {})
                else:
                    self.assertIsNone(record["stop_reason"])
                folder = self.persisted(record)
                self.assertFalse((folder / "attempt_2").exists())
                if mode == "fail_readback":
                    self.assertEqual(record["status_detail"], "error")
                    self.assertEqual(record["commands"][2]["exit_code"], 0)
                    self.assertIsNone(record["commands"][2]["status_detail"])
                    self.assertEqual(record["commands"][3]["stage"], "readback_np1_r1")
                    self.assertNotEqual(record["commands"][3]["exit_code"], 0)

        for mode, failed_exit, detail in (("timeout", "timeout", "timeout"),
                                          ("signal", -15, "signal:15")):
            for enabled in (False, True):
                with self.subTest(readback=mode, enabled=enabled):
                    self.reset_resource_retry_trace("readback-" + mode + "-" + str(enabled))
                    with self.resource_retry_stage_failures({"readback_np1_r1": mode}), \
                            patch.object(driver, "_auxiliary", wraps=driver._auxiliary) as auxiliary:
                        record = self.invoke_resource_retry_cli(
                            dict(params, timeout_s=(FAKE_TIMEOUT_MODE_S if mode == "timeout"
                                                   else FAKE_CHILD_TIMEOUT_S)), expected_exit=1,
                            extra=("--no-resource-retry",) if enabled else ())
                    expected_stages = stages[:1] if enabled else stages
                    self.assertEqual(len(self.calls("solve")), len(expected_stages))
                    self.assertEqual(self.resource_retry_meshes(), [(4, 4)] * len(expected_stages))
                    self.assertEqual([c["stage"] for c in record["commands"]
                                      if c["stage"].startswith("solve_")], expected_stages)
                    solve = next(c for c in record["commands"] if c["stage"] == "solve_np1_r1")
                    self.assertEqual(solve["exit_code"], 0)
                    self.assertIsNone(solve["status_detail"])
                    readback = next(c for c in record["commands"]
                                    if c["stage"] == "readback_np1_r1")
                    self.assertEqual(readback["exit_code"], failed_exit)
                    self.assertEqual(readback["status_detail"], detail)
                    self.assertEqual(record["status_detail"], detail)
                    self.assertEqual(record["attempts"], [])
                    self.assertEqual(record["verdict"], "fail")
                    self.assertIs(record["checks"]["C1"], False)
                    self.assertNotIn("np1_r1", record["digests"])
                    if enabled:
                        self.assertEqual(auxiliary.call_count, 0)
                        self.assertEqual(record["digests"], {})
                        self.assertEqual(record["resource_retry"], "disabled")
                        self.assertEqual(record["stop_reason"], {
                            "stage": "readback_np1_r1", "exit_code": failed_exit, "status_detail": detail})
                        self.assertIs(record["commands"][-1], readback)
                    else:
                        self.assertEqual(auxiliary.call_count, 1)
                        self.assertEqual(set(record["digests"]), {"np1_r2", "np2_r1"})
                        self.assertNotIn("resource_retry", record)
                        self.assertNotIn("stop_reason", record)
                    self.assertFalse((self.persisted(record) / "attempt_2").exists())

        with self.subTest(option="--no-resource-retrry"):
            self.reset_resource_retry_trace("misspelled-option")
            record = self.invoke_resource_retry_cli(
                params, expected_exit=2, extra=("--no-resource-retrry",))
            self.assertEqual(record["verdict"], "fail")
            self.assertEqual(self.calls(), [])
            self.assertEqual(record["commands"], [])
            self.assertTrue(any("unrecognized arguments: --no-resource-retrry" in note
                                for note in record["notes"]))

    def controlled_resource_retry_measurements(self):
        measured = driver._measured

        def controlled(argv, stage, folder, record, timeout_s, **kwargs):
            # Control only measurement sources for whole-record equality. The child,
            # wait4, logs, watchdog (threading's own clock) and classification stay real.
            clock = SimpleNamespace(monotonic=iter((100., 100.25)).__next__)
            with patch.object(driver, "time", clock), \
                    patch.object(driver, "_rss_kib", return_value=1024):
                return measured(argv, stage, folder, record, timeout_s, **kwargs)

        return patch.object(driver, "_measured", side_effect=controlled)

    def resource_retry_stage_failures(self, failures):
        measured = driver._measured

        def failing_child(argv, stage, folder, record, timeout_s, **kwargs):
            if stage not in failures:
                return measured(argv, stage, folder, record, timeout_s, **kwargs)
            env = {"REALCASE_TEST_MODE": failures[stage],
                   "REALCASE_TEST_FAIL_RUN": stage.removeprefix("solve_")}
            if stage.startswith("readback_"):
                # Reuse the timeout/signal fake child for this readback only. Its
                # separate trace keeps primary solve counts and mesh evidence intact.
                trace_root = self.root / "readback-resource-children"
                trace_root.mkdir(exist_ok=True)
                env["REALCASE_TEST_ROOT"] = str(trace_root)
                solve_stage = "solve_" + stage.removeprefix("readback_")
                argv = next(c["argv"] for c in record["commands"] if c["stage"] == solve_stage)
            with patch.dict(os.environ, env):
                return measured(argv, stage, folder, record, timeout_s, **kwargs)

        return patch.object(driver, "_measured", side_effect=failing_child)


from test_real_case_assembly import assert_parts_are_boxes


class AssemblyPartsAreBoxes(unittest.TestCase):
    def setUp(self):
        stack = {"layers": [{"regions": [
            {"name": "lid", "material": "copper", "body": "lid",
             "footprint": {"box": [0, 0, 2, 2]}},
            {"name": "stiffener", "material": "copper", "body": "stiffener",
             "footprint": {"box": [0, 0, 1, 2]}},
        ]}]}
        regions = [region for layer in stack["layers"] for region in layer.get("regions", [])]
        self.parts = [region for region in regions if region.get("body") in ("lid", "stiffener")]

    def test_assembly_parts_are_boxes_valid(self):
        self.assertIsNone(assert_parts_are_boxes(self.parts))

    def test_assembly_parts_are_boxes_polygon(self):
        self.parts[1]["footprint"]["polygon"] = [[0, 0], [1, 0], [0, 1]]
        with self.assertRaises(AssertionError) as raised:
            assert_parts_are_boxes(self.parts)
        self.assertEqual(raised.exception.args, (self.parts,))

    def test_assembly_parts_are_boxes_missing_footprint(self):
        del self.parts[1]["footprint"]
        with self.assertRaises(KeyError) as raised:
            assert_parts_are_boxes(self.parts)
        self.assertEqual(raised.exception.args, ("footprint",))

    def test_assembly_parts_are_boxes_legacy_top_level_box(self):
        self.parts[1]["box"] = self.parts[1].pop("footprint")["box"]
        with self.assertRaises(KeyError) as raised:
            assert_parts_are_boxes(self.parts)
        self.assertEqual(raised.exception.args, ("footprint",))


import test_real_case_assembly as assembly_fixture


def assembly_single_temperature_material(material):
    """Expected fixture content, derived from the input library, not generated output."""
    expected = copy.deepcopy(material)
    for section in ("elastic", "thermal_expansion"):
        table = material[section]["table"]
        expected[section]["table"] = {
            **table, "temperatures": [table["temperatures"][0]],
            "columns": {key: [values[0]] for key, values in table["columns"].items()},
            "interpolation": "constant", "extrapolation": "clamp",
        }
    return expected


class AssemblyFixtureAcceptance(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="assembly-fixture-unit-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / "source"
        self.fixture = self.root / "fixture"
        self.fixture.mkdir()
        self.library_path = self.source / "schema/examples/fcbga_demo.materials.json"
        self.library = read_json(SOURCE / "schema/examples/fcbga_demo.materials.json")
        write_json(self.library_path, self.library)
        board = self.source / "tests/integration/ecad/data/board_2layer.xml"
        board.parent.mkdir(parents=True)
        shutil.copyfile(SOURCE / "tests/integration/ecad/data/board_2layer.xml", board)
        self.generator = self.root / "step-generator"
        self.importer = self.root / "board-importer"
        self.generator.touch()
        self.importer.touch()

    def make_params(self):
        # Only external CAD generation/import is replaced. All fixture JSON and
        # library transformations run through the real assembly_params function.
        def generate_or_import(argv, **kwargs):
            if argv[0] == str(self.generator):
                for part in ("lid", "stiffener"):
                    (Path(argv[1]) / (part + ".step")).write_text("synthetic STEP placeholder")
            elif argv[0] == str(self.importer):
                write_json(Path(argv[argv.index("-o") + 1]),
                           {"layers": [{"name": "bottom"}, {"name": "top"}]})
            else:
                raise AssertionError(f"unexpected fixture subprocess: {argv}")
            return subprocess.CompletedProcess(argv, 0)

        with patch.dict(os.environ, {"SP4_FIXTURE_GENERATOR": str(self.generator),
                                     "CHIPCAE_IMPORT_EXE": str(self.importer)}), \
                patch.object(assembly_fixture.subprocess, "run", side_effect=generate_or_import):
            params = assembly_fixture.assembly_params(self.fixture, self.source)
        self.assertIsInstance(params, dict)
        return params

    def test_demo_library_adds_only_missing_fr4_eq(self):
        self.make_params()
        materials = read_json(self.fixture / "materials.json")["materials"]
        ids = [material["id"] for material in materials]
        self.assertEqual(ids, [material["id"] for material in self.library["materials"]] + ["fr4_eq"])
        self.assertEqual(ids.count("copper"), 1)
        self.assertEqual(ids.count("fr4_eq"), 1)
        expected_fr4 = assembly_single_temperature_material(self.library["materials"][0])
        expected_fr4["id"] = "fr4_eq"
        self.assertEqual(materials[-1], expected_fr4)

    def test_demo_copper_preserves_original_content_after_temperature_truncation(self):
        original = next(material for material in self.library["materials"]
                        if material["id"] == "copper")
        expected = assembly_single_temperature_material(original)
        self.make_params()
        copper = [material for material in read_json(self.fixture / "materials.json")["materials"]
                  if material["id"] == "copper"]
        self.assertEqual(copper, [expected])

    def test_existing_fr4_eq_and_copper_keep_order_count_and_all_content(self):
        fr4 = copy.deepcopy(self.library["materials"][0])
        fr4.update(id="fr4_eq", density=1810, conductivity=0.42)
        copper = copy.deepcopy(self.library["materials"][-1])
        copper.update(density=8900, conductivity=390)
        self.library["materials"] = [fr4, copper]
        write_json(self.library_path, self.library)
        expected = [assembly_single_temperature_material(material) for material in (fr4, copper)]
        self.make_params()
        actual = read_json(self.fixture / "materials.json")["materials"]
        self.assertEqual(len(actual), 2)
        self.assertEqual([material["id"] for material in actual], ["fr4_eq", "copper"])
        self.assertEqual(actual, expected)

    def test_material_id_matching_is_case_sensitive(self):
        self.library["materials"][-1]["id"] = "Copper"
        write_json(self.library_path, self.library)
        self.make_params()
        ids = [material["id"] for material in read_json(self.fixture / "materials.json")["materials"]]
        self.assertEqual(ids, [material["id"] for material in self.library["materials"]]
                         + ["fr4_eq", "copper"])
        self.assertEqual(ids.count("Copper"), 1)
        self.assertEqual(ids.count("copper"), 1)

    def test_linear_is_exact_gamg_contract_without_iteration_override(self):
        params = self.make_params()
        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
        self.assertNotIn("max_iter", params["linear"])

    def test_generated_assembly_params_validate_with_np1_np2_and_repeat(self):
        params = self.make_params()
        resolved = driver._validate("assembly", params, self.root / "outputs", [1, 2], 2)
        self.assertEqual(resolved["input"], (self.fixture / "assembly.json").resolve())
        self.assertEqual(resolved["materials"], (self.fixture / "materials.json").resolve())
        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})


class AssemblyExpectedMaterialsAcceptance(unittest.TestCase):
    def test_region_only_layer_with_default_board_body(self):
        stack = {"layers": [{"regions": [{"material": "fr4_eq"}, {"material": "copper"}]}]}
        self.assertEqual(driver._expected_materials(stack, []), {"fr4_eq", "copper"})

    def test_explicit_board_regions_deduplicate_materials(self):
        stack = {"layers": [{"body": "board", "regions": [
            {"material": "copper"}, {"material": "fr4_eq"}, {"material": "copper"}]}]}
        self.assertEqual(driver._expected_materials(stack, []), {"fr4_eq", "copper"})

    def test_layer_material_takes_precedence_over_regions(self):
        stack = {"layers": [{"material": "board_mat", "regions": [{"material": "region_mat"}]}]}
        self.assertEqual(driver._expected_materials(stack, []), {"board_mat"})

    def test_non_board_layers_are_excluded_but_requested_parts_are_included(self):
        stack = {"layers": [
            {"body": "lid", "material": "excluded_layer"},
            {"body": "stiffener", "regions": [{"material": "excluded_region"}]},
            {"material": "board_mat"},
        ]}
        parts = [{"material": "part_mat"}, {"material": "part_mat"}]
        self.assertEqual(driver._expected_materials(stack, parts), {"board_mat", "part_mat"})


class FemVemContracts(ContractTest):
    """Handwritten product methods and diagnostic boundaries from the LS brief."""

    def params(self, **updates):
        return {"case_id": "generated-board", "data_class": "synthetic",
                "input": str(SOURCE / "tests/integration/ecad/data/board_4layer.xml"),
                "material_map": str(SOURCE / "tests/integration/f1130_uncut_cli/material_map.json"),
                "materials": None, "mesh": {"nx": 4, "ny": 4, "levels": 0,
                "max_ratio": 100, "min_elems_per_layer": 1}, **updates}

    def fem_case(self, pc="gamg"):
        # Supply the requested case independently of the still-unimplemented selector.
        return {"schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
                "materials": {"ref": "materials.json"},
                "mesh": {"type": "aligned_cartesian_cut", "nx": 4, "ny": 4, "levels": 0,
                         "max_ratio": 100, "min_elems_per_layer": 1},
                "physics": [{"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                            {"id": "mech", "solver": "fem_vem.solid", "temp_from": "thermal",
                             "T_ref": 298.15}],
                "loads": copy.deepcopy(DEFAULT_LOADS), "constraints": {"rigid": "3-2-1"},
                "solver": {"linear": {"preconditioner": pc, "rtol": 1e-12}},
                "output": {"format": "vtkhdf"}}

    def mechanics_call(self, name, *args):
        function = getattr(driver, name)
        self.assertIn("mechanics", inspect.signature(function).parameters,
                      name + " must accept the optional mechanics selector")
        return function(*args, mechanics=FEMVEM)

    def gate(self, events, pc="gamg"):
        function = getattr(driver, "_check_femvem_linear", None)
        self.assertTrue(callable(function), "missing FEM/VEM linear convergence gate")
        result = function(events, pc)
        self.assertIsInstance(result, tuple)
        self.assertEqual(len(result), 3)
        self.assertIs(type(result[0]), bool)
        self.assertIsInstance(result[1], list)
        self.assertIsInstance(result[2], dict)
        return result

    def log(self, events, prefix):
        return next(e for e in events if e.get("message", "").startswith(prefix + " "))

    def record(self):
        record = complete_record()
        record.update(kind="warpage")
        record["checks"].update(C1=None, W1=None, W2=None, W4=True)
        return record

    def test_default_case_matches_complete_handwritten_legacy_case(self):
        legacy = {
            "schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"},
            "mesh": {"type": "aligned_cartesian_cut", "nx": 4, "ny": 4, "levels": 0,
                     "max_ratio": 100, "min_elems_per_layer": 1},
            "physics": [{"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                        {"id": "mech", "solver": FEMVEM, "temp_from": "thermal", "T_ref": 298.15}],
            "loads": [{"type": "fixed_temperature", "target": "face:zmin", "T": 298.15},
                      {"type": "convection", "target": "face:zmax", "h": 1000, "T_inf": 348.15}],
            "constraints": {"rigid": "3-2-1"},
            "solver": {"linear": {"preconditioner": "gamg", "rtol": 1e-12}},
            "output": {"format": "vtkhdf"}}
        self.assertEqual(driver._case(self.params()), legacy)
        self.assertEqual(driver._case(self.params(mechanics=FEMVEM)), legacy)

    def test_femvem_case_selects_literal_physics_and_copies_other_fields(self):
        params = self.params(mechanics=FEMVEM, T_ref=300., loads=copy.deepcopy(DEFAULT_LOADS),
                             constraints={"rigid": "3-2-1"},
                             linear={"preconditioner": "boomeramg", "rtol": 1e-7, "max_iter": 12})
        before = copy.deepcopy(params)
        case = driver._case(params)
        with self.subTest(part="physics"):
            self.assertEqual(case["physics"], [
                {"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                {"id": "mech", "solver": "fem_vem.solid", "temp_from": "thermal", "T_ref": 300.}])
        for key, actual in (("mesh", case["mesh"]), ("loads", case["loads"]),
                            ("constraints", case["constraints"]), ("linear", case["solver"]["linear"])):
            with self.subTest(part=key):
                expected = dict(type="aligned_cartesian_cut", **before[key]) if key == "mesh" else before[key]
                self.assertEqual(actual, expected)
                self.assertIsNot(actual, params[key])
                if key == "loads":
                    actual[0]["T"] = 100.
                    self.assertEqual(params[key], before[key])
                actual.clear()
                self.assertEqual(params[key], before[key])

    def test_default_and_explicit_femvem_validate_identically(self):
        params = self.params()
        with self.assertRaises(driver._UsageError) as default:
            driver._validate("warpage", params, self.root, [1], 2)
        with self.assertRaises(driver._UsageError) as explicit:
            driver._validate("warpage", dict(params, mechanics=FEMVEM), self.root, [1], 2)
        self.assertEqual(str(default.exception), str(explicit.exception))
        self.assertEqual(str(default.exception),
                         "fem_vem.solid requires explicit linear.preconditioner: pmg_colagg, gamg or boomeramg")

    def test_explicit_fvm_solid_is_rejected(self):
        params = self.params(mechanics="fvm.solid", linear={"preconditioner": "gamg", "rtol": 1e-12})
        with self.assertRaisesRegex(driver._UsageError, "mechanics") as error:
            driver._validate("warpage", params, self.root, [1], 2)
        self.assertIn("fvm.solid", str(error.exception))

    def test_invalid_mechanics_is_usage_error(self):
        for mechanics in (None, "", "fem.solid", "FEM_VEM.solid", 1, [], {}):
            with self.subTest(mechanics=mechanics):
                with self.assertRaisesRegex(driver._UsageError, "mechanics"):
                    driver._validate("warpage", self.params(mechanics=mechanics), self.root, [1], 2)

    def test_femvem_requires_explicit_supported_preconditioner(self):
        for linear in (None, {}, {"rtol": 1e-12}, *({"preconditioner": pc}
                        for pc in ("jacobi", "direct", "none", "", "hypre", None))):
            params = self.params(mechanics=FEMVEM)
            if linear is not None:
                params["linear"] = linear
            with self.subTest(linear=linear):
                with self.assertRaisesRegex(driver._UsageError, "preconditioner"):
                    driver._validate("warpage", params, self.root, [1], 2)

    def test_femvem_accepts_all_three_preconditioners(self):
        for pc in ("pmg_colagg", "gamg", "boomeramg"):
            with self.subTest(pc=pc):
                try:
                    resolved = driver._validate("warpage", self.params(
                        mechanics=FEMVEM, linear={"preconditioner": pc}), self.root, [1], 2)
                except driver._UsageError as exc:
                    self.fail(f"FEM/VEM must accept explicit {pc}: {exc}")
                self.assertEqual(resolved["input"], Path(self.params()["input"]).resolve())

    def test_femvem_rejects_fixed_or_absent_rigid_constraints(self):
        for constraints in ({"fixed": [{"target": "face:zmin"}]}, {}, {"rigid": "other"}):
            with self.subTest(constraints=constraints):
                with self.assertRaisesRegex(driver._UsageError, "rigid|3-2-1|fixed"):
                    driver._validate("warpage", self.params(mechanics=FEMVEM,
                        constraints=constraints, linear={"preconditioner": "gamg"}), self.root, [1], 2)

    def test_femvem_still_validates_declared_positive_tolerance_and_iteration_limit(self):
        for key, value in (("rtol", 0), ("rtol", -1.), ("rtol", True), ("rtol", math.inf),
                           ("max_iter", 0), ("max_iter", -1), ("max_iter", 1.5), ("max_iter", True)):
            with self.subTest(key=key, value=value):
                with self.assertRaisesRegex(driver._UsageError, key):
                    driver._validate("warpage", self.params(mechanics=FEMVEM,
                        linear={"preconditioner": "gamg", key: value}), self.root, [1], 2)

    def test_valid_methods_and_decoded_events_pass_c2_w1_c3(self):
        run = make_run(self.root / "fem", mechanics=FEMVEM)
        events = driver.decode_events(run / "events.bin")
        for name in ("_check_c2", "_check_w1"):
            with self.subTest(check=name):
                self.assertTrue(self.mechanics_call(name, run, events))
        self.assertTrue(driver._check_c3(events))
        for order in ("2", "12"):
            self.edit_manifest(lambda m: m["summary"][0].update(
                method=f"Hex27 Q2 + prism VEM k={order} top point DOFs; least-squares plane removal"), run)
            with self.subTest(order=order):
                self.assertTrue(self.mechanics_call("_check_c2", run, events))
                self.assertTrue(self.mechanics_call("_check_w1", run, events))

    def test_methods_reject_independent_corruption_suffix_and_newline(self):
        methods = {"T_max": "FVM cell centers", "warpage_pv": FEMVEM_WARPAGE,
                   "U_mag_max": "Hex27/prism point DOFs"}
        for key, method in methods.items():
            corruptions = [method + " suffix", method + "\n", "wrong"]
            if key == "warpage_pv":
                corruptions += [method.replace("top ", ""), method.replace("k=1", "k=x")]
            if key == "U_mag_max":
                corruptions.append("FVM cell centers")
            for corrupt in corruptions:
                with self.subTest(qoi=key, method=corrupt):
                    run = make_run(self.root / "corrupt", mechanics=FEMVEM)
                    self.edit_manifest(lambda m: next(q for q in m["summary"] if q["name"] == key)
                                       .update(method=corrupt), run)
                    events = driver.decode_events(run / "events.bin")
                    self.assertFalse(self.mechanics_call("_check_c2", run, events))
                    if key != "T_max":
                        self.assertFalse(self.mechanics_call("_check_w1", run, events))

    def test_c2_retains_schema_qoi_thermal_only_and_dataset_requirements(self):
        for fault in ("schema", "qoi", "thermal_only", "thermal_only_event", "thermal_only_value",
                      "PointData/T", "PointData/U", "CellData/layer_id", "CellData/material_id",
                      "CellData/cell_kind", "CellData/elem_gid", "CellData/volume"):
            with self.subTest(fault=fault):
                thermal = fault.startswith("thermal_only")
                run = make_run(self.root / "required", mechanics=FEMVEM, thermal_only=thermal)
                events = driver.decode_events(run / "events.bin")
                if fault == "schema":
                    self.edit_manifest(lambda m: m.update(schema_version="wrong"), run)
                elif fault == "qoi":
                    self.edit_manifest(lambda m: m["summary"].pop(), run)
                elif fault == "thermal_only":
                    self.assertTrue(self.mechanics_call("_check_c2", run, events))
                    continue
                elif fault == "thermal_only_event":
                    events = [e for e in events if e.get("message") != THERMAL_ONLY]
                elif fault == "thermal_only_value":
                    self.edit_manifest(lambda m: m["summary"][0].update(value=1.), run)
                else:
                    with self.h5py.File(vtk_path(run), "r+") as output:
                        del output["VTKHDF/cut/" + fault]
                self.assertFalse(self.mechanics_call("_check_c2", run, events))

    def test_w1_and_c1_require_explicit_kind18_femvem_event(self):
        run = make_run(self.root / "events", mechanics=FEMVEM)
        for fault in ("missing", "fvm.solid", "kind11", "no_kind"):
            with self.subTest(fault=fault):
                events = decoded_fixture(mechanics=FEMVEM)
                mechanical = next(e for e in events if e.get("solver") == FEMVEM)
                if fault == "missing":
                    events.remove(mechanical)
                elif fault == "fvm.solid":
                    mechanical["solver"] = fault
                elif fault == "kind11":
                    mechanical["kind"] = 11
                else:
                    del mechanical["kind"]
                # C2's contract covers methods/datasets; event-only corruption belongs to W1/C1.
                self.assertTrue(self.mechanics_call("_check_c2", run, events))
                self.assertFalse(self.mechanics_call("_check_w1", run, events))
                record = self.record()
                driver._primary_checks(record, run, events, self.fem_case(), True, set())
                self.assertIs(record["checks"]["C1"], False)
                self.assertRegex(" ".join(record["notes"]), "fem_vem|iterations|event")

    def test_fvm_fixture_cannot_satisfy_femvem_methods_or_w1(self):
        run = self.fixture_run
        events = driver.decode_events(run / "events.bin")
        for name in ("_check_c2", "_check_w1"):
            with self.subTest(check=name):
                self.assertFalse(self.mechanics_call(name, run, events))

    def test_linear_gate_inclusive_boundaries_and_zero_iterations(self):
        for iterations in (0, 500):
            with self.subTest(iterations=iterations):
                passed, notes, _ = self.gate(decoded_fixture(mechanics=FEMVEM, iterations=iterations))
                self.assertTrue(passed, notes)

    def test_linear_gate_rejects_outside_boundaries_with_specific_notes(self):
        cases = [("residual_norm", math.nextafter(1e-12, 1.), "residual"),
                 ("reason", 0, "reason"), ("reason", -3, "reason"),
                 ("rhs_norm", 0., "零右端|zero.*[Rr][Hh][Ss]"),
                 ("pc_requested", "boomeramg", "pc_requested|requested"),
                 *(("pc_used", pc, "pc_used|preconditioner") for pc in ("boomeramg", "none", "direct", ""))]
        for key, value, note in cases:
            with self.subTest(key=key, value=value):
                passed, notes, _ = self.gate(decoded_fixture(
                    mechanics=FEMVEM, vem_linear=dict(VEM_LINEAR, **{key: value})))
                self.assertFalse(passed)
                self.assertRegex(" ".join(notes), note)
        passed, notes, _ = self.gate(decoded_fixture(mechanics=FEMVEM, iterations=501))
        self.assertFalse(passed)
        self.assertRegex(" ".join(notes), "iterations|500")

    def test_linear_gate_rejects_missing_duplicate_malformed_and_nonobject_logs(self):
        for fault in ("missing", "duplicate", "{broken", "[]", "null", "42", '"string"'):
            with self.subTest(fault=fault):
                events = decoded_fixture(mechanics=FEMVEM)
                log = self.log(events, "VEM_LINEAR")
                if fault == "missing":
                    events.remove(log)
                elif fault == "duplicate":
                    events.append(copy.deepcopy(log))
                else:
                    log["message"] = "VEM_LINEAR " + fault
                passed, notes, _ = self.gate(events)
                self.assertFalse(passed)
                self.assertRegex(" ".join(notes), "VEM_LINEAR")

    def test_linear_gate_rejects_each_missing_required_key(self):
        for key in ("reason", "residual_norm", "rhs_norm", "pc_requested", "pc_used"):
            with self.subTest(key=key):
                diagnostic = dict(VEM_LINEAR)
                del diagnostic[key]
                passed, notes, _ = self.gate(decoded_fixture(mechanics=FEMVEM, vem_linear=diagnostic))
                self.assertFalse(passed)
                self.assertIn(key, " ".join(notes))

    def test_linear_gate_rejects_wrong_numeric_types_and_nonfinite_values(self):
        for key in ("reason", "rhs_norm", "residual_norm"):
            for value in ("1", True, None, [], {}, math.nan, math.inf, -math.inf):
                with self.subTest(key=key, value=value):
                    passed, notes, _ = self.gate(decoded_fixture(mechanics=FEMVEM,
                        vem_linear=dict(VEM_LINEAR, **{key: value})))
                    self.assertFalse(passed)
                    self.assertIn(key, " ".join(notes))
        for key in ("pc_requested", "pc_used"):
            for value in (None, True, 1, [], {}):
                with self.subTest(key=key, value=value):
                    passed, notes, _ = self.gate(decoded_fixture(mechanics=FEMVEM,
                        vem_linear=dict(VEM_LINEAR, **{key: value})))
                    self.assertFalse(passed)
                    self.assertIn(key, " ".join(notes))

    def test_linear_gate_only_consumes_rank_zero_level_one_kind20_logs(self):
        for key, value in (("rank", 1), ("level", 2), ("kind", 10)):
            with self.subTest(key=key, value=value):
                events = decoded_fixture(mechanics=FEMVEM)
                extra = dict(self.log(events, "VEM_LINEAR"), **{key: value})
                extra["message"] = "VEM_LINEAR {broken"
                events.append(extra)
                self.assertTrue(self.gate(events)[0], "unrelated log must not count as duplicate")
                events.remove(self.log(events, "VEM_LINEAR"))
                passed, notes, _ = self.gate(events)
                self.assertFalse(passed, "wrong rank/level/kind cannot replace the required log")
                self.assertIn("VEM_LINEAR", " ".join(notes))

    def test_thermal_diagnostic_residual_does_not_apply_mechanical_threshold(self):
        events = decoded_fixture(mechanics=FEMVEM)
        passed, notes, _ = self.gate(events)
        self.assertTrue(passed, notes)
        run = make_run(self.root / "thermal-diagnostic", mechanics=FEMVEM)
        record = self.record()
        driver._primary_checks(record, run, events, self.fem_case(), True, set())
        self.assertIs(record["checks"]["C1"], True, record["notes"])

    def test_thermal_requires_one_gamg_log_and_residual_event(self):
        for fault in ("hypre", "missing", "duplicate", "event", "wrong_kind", "malformed"):
            with self.subTest(fault=fault):
                events = decoded_fixture(mechanics=FEMVEM)
                log = self.log(events, "FVM_LINEAR")
                if fault == "hypre":
                    log["message"] = "FVM_LINEAR " + json.dumps(dict(THERMAL_LINEAR, pc="hypre"))
                elif fault == "missing":
                    events.remove(log)
                elif fault == "duplicate":
                    events.append(copy.deepcopy(log))
                elif fault == "event":
                    events = [e for e in events if e.get("solver") != "fvm.conduction"]
                elif fault == "wrong_kind":
                    next(e for e in events if e.get("solver") == "fvm.conduction")["kind"] = 11
                else:
                    log["message"] = "FVM_LINEAR {broken"
                passed, notes, _ = self.gate(events)
                self.assertFalse(passed)
                self.assertRegex(" ".join(notes), "thermal|fvm.conduction|FVM_LINEAR")

    def test_thermal_ignores_unrelated_elastic_log(self):
        events = decoded_fixture(mechanics=FEMVEM)
        events.append({"kind": 20, "level": 1, "rank": 0,
                       "message": 'FVM_LINEAR {"field":"elastic","pc":"jacobi","its":9,"residual":0.1}'})
        passed, notes, _ = self.gate(events)
        self.assertTrue(passed, notes)

    def test_all_supported_effective_pcs_can_pass_gate(self):
        for pc in ("gamg", "boomeramg", "pmg_colagg"):
            with self.subTest(pc=pc):
                passed, notes, _ = self.gate(decoded_fixture(mechanics=FEMVEM,
                    vem_linear=dict(VEM_LINEAR, pc_requested=pc, pc_used=pc)), pc)
                self.assertTrue(passed, notes)

    def test_collect_records_effective_pcs_event_iterations_and_true_norm_ratio(self):
        diagnostic = dict(VEM_LINEAR, pc_requested="boomeramg", residual_norm=2e-12, rhs_norm=4.)
        run = make_run(self.root / "effective", mechanics=FEMVEM, iterations=13,
                       vem_linear=diagnostic, thermal_linear=dict(THERMAL_LINEAR, its=70))
        events = driver.decode_events(run / "events.bin")
        case, record = self.fem_case("boomeramg"), self.record()
        case["solver"]["linear"]["rtol"] = 1e-7
        driver._collect_primary(record, run, events, case, True)
        solvers = record["solver"]
        with self.subTest(part="effective PCs and physics order"):
            self.assertEqual([(s["name"], s["preconditioner"], s["iterations"]) for s in solvers],
                             [("fvm.conduction", "gamg", 7), ("fem_vem.solid", "gamg", 13)])
        with self.subTest(part="record schema and residual semantics"):
            for solver, residual in zip(solvers, (1e-13, 5e-13)):
                self.assertEqual(set(solver), {"name", "preconditioner", "rtol", "iterations", "final_residual"})
                self.assertTrue(math.isclose(solver["rtol"], 1e-7, rel_tol=1e-14, abs_tol=0.))
                self.assertTrue(math.isclose(solver["final_residual"], residual, rel_tol=1e-14, abs_tol=0.))
        driver._primary_checks(record, run, events, case, True, set())
        self.assertIs(record["checks"]["C1"], False, "effective/requested PC disagreement must fail C1")
        self.assertRegex(" ".join(record["notes"]), "pc_used|preconditioner")

    def test_missing_effective_pc_never_falls_back_and_other_pc_remains_available(self):
        run = make_run(self.root / "missing-pc", mechanics=FEMVEM)
        for absent in ("VEM_LINEAR", "FVM_LINEAR"):
            with self.subTest(absent=absent):
                events = decoded_fixture(mechanics=FEMVEM)
                events.remove(self.log(events, absent))
                record = self.record()
                driver._collect_primary(record, run, events, self.fem_case("boomeramg"), True)
                by_name = {s["name"]: s for s in record["solver"]}
                missing, available = ((FEMVEM, "fvm.conduction") if absent == "VEM_LINEAR"
                                      else ("fvm.conduction", FEMVEM))
                self.assertIsNone(by_name[missing].get("preconditioner"))
                self.assertEqual(by_name[available]["preconditioner"], "gamg")
                self.assertTrue(any(p.startswith("solver[") for p in driver._missing(record)))
                driver._primary_checks(record, run, events, self.fem_case("boomeramg"), True, set())
                self.assertIs(record["checks"]["C1"], False)
                record["missing"] = []
                self.assertIs(driver._check_c9(record), False)

    def test_missing_residual_events_do_not_substitute_log_iterations(self):
        run = make_run(self.root / "missing-event", mechanics=FEMVEM)
        for solver in ("fvm.conduction", FEMVEM):
            with self.subTest(solver=solver):
                events = [e for e in decoded_fixture(mechanics=FEMVEM) if e.get("solver") != solver]
                record = self.record()
                driver._collect_primary(record, run, events, self.fem_case(), True)
                entry = next(s for s in record["solver"] if s["name"] == solver)
                self.assertIsNone(entry["iterations"])
                self.assertEqual(entry["preconditioner"], "gamg")
                if solver == "fvm.conduction":
                    self.assertIsNone(entry["final_residual"])
                driver._primary_checks(record, run, events, self.fem_case(), True, set())
                self.assertIs(record["checks"]["C1"], False)
                self.assertIs(driver._check_c9(record), False)

    def test_bad_reason_or_norm_preserves_independently_available_effective_pc(self):
        run = make_run(self.root / "independent", mechanics=FEMVEM)
        for key, value in (("reason", -3), ("residual_norm", math.nan), ("rhs_norm", 0.)):
            with self.subTest(key=key):
                events = decoded_fixture(mechanics=FEMVEM, vem_linear=dict(VEM_LINEAR, **{key: value}))
                record = self.record()
                driver._collect_primary(record, run, events, self.fem_case(), True)
                self.assertEqual([s["preconditioner"] for s in record["solver"]], ["gamg", "gamg"])
                driver._primary_checks(record, run, events, self.fem_case(), True, set())
                self.assertIs(record["checks"]["C1"], False)

    def test_femvem_output_point_dofs_complete_record_and_finalized_c9(self):
        run = make_run(self.root / "complete", mechanics=FEMVEM)
        events = driver.decode_events(run / "events.bin")
        record = self.record()
        driver._collect_primary(record, run, events, self.fem_case(), True)
        driver._primary_checks(record, run, events, self.fem_case(), True, set())
        with self.subTest(part="output points"):
            self.assertEqual(record["dofs"]["mech"], 48)  # 16 hex U rows + 0 cut U rows, times 3.
            self.assertEqual(record["dofs"]["thermal"], 2)
            self.assertNotEqual(record["dofs"]["source"],
                                "derived: FVM, thermal 1 / mech 3 unknowns per control volume")
            self.assertIn("不是产品内部自由度数", " ".join(record["notes"]))
        with self.subTest(part="missing paths"):
            self.assertFalse([p for p in driver._missing(record) if p.startswith(("solver", "dofs"))])
        folder = self.root / "finalized"
        folder.mkdir()
        finalized = driver._finalize(record, folder, False)
        with self.subTest(part="finalized C9"):
            self.assertIs(finalized["checks"]["C9"], True, finalized["missing"])

    def test_legacy_fvm_collect_preserves_declared_pcs_solver_keys_and_cell_dofs(self):
        record = self.record()
        case = driver._case(self.params(mechanics="fvm.solid", linear={"preconditioner": "gamg", "rtol": 1e-9}))
        driver._collect_primary(record, self.fixture_run, self.events(), case, True)
        self.assertEqual(record["solver"], [
            {"name": "fvm.conduction", "preconditioner": "gamg", "rtol": 1e-9,
             "iterations": 7, "final_residual": 1e-13},
            {"name": "fvm.solid", "preconditioner": "gamg", "rtol": 1e-9,
             "iterations": 9, "final_residual": 2e-13}])
        self.assertEqual(record["dofs"], {"thermal": 2, "mech": 6,
            "source": "derived: FVM, thermal 1 / mech 3 unknowns per control volume"})

    def test_femvem_dofs_include_cut_output_points_and_preserve_thermal_uncertainty(self):
        run = make_run(self.root / "with-cut", mechanics=FEMVEM)
        with self.h5py.File(vtk_path(run), "r+") as output:
            del output["VTKHDF/cut"]
            output.copy("VTKHDF/hex", "VTKHDF/cut")
            output["VTKHDF/cut"].attrs["Index"] = 1
            output["VTKHDF/cut/CellData/cell_kind"][...] = 1
        record = self.record()
        record["dofs"].update(thermal=None, mech=None)
        driver._collect_primary(record, run, driver.decode_events(run / "events.bin"), self.fem_case(), True)
        self.assertEqual(record["dofs"]["mech"], 96)  # (16 hex + 16 cut) output U rows times 3.
        self.assertIsNone(record["dofs"]["thermal"], "cut counts do not prove FVM independent unknowns")
        self.assertTrue(any("cut-case" in note for note in record["notes"]), record["notes"])

    def test_primary_gate_ignores_case_tolerances_and_keeps_failure_sticky(self):
        run = make_run(self.root / "sticky", mechanics=FEMVEM)
        case, record = self.fem_case(), self.record()
        case["solver"]["linear"].update(rtol=.5, max_iter=1)
        bad = decoded_fixture(mechanics=FEMVEM, vem_linear=dict(VEM_LINEAR, residual_norm=2e-12))
        driver._primary_checks(record, run, bad, case, True, set())
        self.assertIs(record["checks"]["C1"], False, "case rtol must not weaken the true-residual gate")
        driver._primary_checks(record, run, decoded_fixture(mechanics=FEMVEM), case, True, set())
        self.assertIs(record["checks"]["C1"], False, "later success must not erase an earlier gate failure")
        notes = " ".join(record["notes"])
        self.assertRegex(notes, "rtol.*max_iter")
        self.assertIn("product_thermoelastic.cpp:61-62", notes)
        fresh = self.record()
        driver._primary_checks(fresh, run, decoded_fixture(mechanics=FEMVEM, iterations=500), case, True, set())
        self.assertIs(fresh["checks"]["C1"], True, "case max_iter=1 must not replace the 500-iteration gate")

    def test_femvem_readiness_requires_product_source_and_bypasses_fvm_only_markers(self):
        source = self.root / "source"
        pipeline = source / "apps/chipcae-solve/src/fvm_pipeline.cpp"
        product = source / "solvers/fem/src/product_thermoelastic.cpp"
        self.assertFalse(self.mechanics_call("readiness", "warpage", source)[0])
        pipeline.parent.mkdir(parents=True)
        pipeline.write_text(THERMAL_ONLY)
        state = self.mechanics_call("readiness", "warpage", source)
        self.assertFalse(state[0])
        self.assertIn("product_thermoelastic.cpp", state[1])
        product.parent.mkdir(parents=True)
        product.touch()
        self.assertTrue(self.mechanics_call("readiness", "warpage", source)[0])
        self.assertFalse(driver.readiness("warpage", source)[0])
        pipeline.unlink()
        self.assertFalse(self.mechanics_call("readiness", "warpage", source)[0])

    def test_femvem_check_applicability_preserves_assembly_rule(self):
        common = ["C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10"]
        for kind, ready, extra in (("thermal", False, ["B1"]),
                                   ("warpage", False, ["B1", "W1", "W2", "W3", "W4", "W5"]),
                                   ("warpage", True, ["B1", "W1", "W2", "W3", "W4", "W5"]),
                                   ("assembly", False, ["A1", "A2", "A3"]),
                                   ("assembly", True, ["A1", "A2", "A3", "W1", "W2", "W4"])):
            with self.subTest(kind=kind, ready=ready):
                self.assertEqual(self.mechanics_call("_check_names", kind, ready), common + extra)
                self.assertEqual(self.mechanics_call("_check_names", kind, ready),
                                 driver._check_names(kind, ready))

    def test_femvem_pending_checks_force_finalized_failure_with_other_checks_passing(self):
        for null_check in (None, "W3", "W5"):
            with self.subTest(null_check=null_check):
                initial = driver._blank_record("warpage", self.params(mechanics=FEMVEM), SOURCE, True)
                record = complete_record()
                record.update(kind="warpage", checks=initial["checks"], notes=initial["notes"],
                              displacement=dict(U_fixed_face_max_abs=0., U_mean=[0., 0., 0.],
                                                warpage_pv_vertex_recompute=0.))
                for check in record["checks"]:
                    if check not in ("W3", "W5"):
                        record["checks"][check] = True
                if null_check:
                    record["checks"][null_check] = None
                folder = self.root / (null_check or "false-checks")
                folder.mkdir()
                finalized = driver._finalize(record, folder, False)
                self.assertEqual(finalized["verdict"], "fail")
                self.assertEqual(finalized["exit_code"], 1)
                persisted = read_json(folder / "run_record.json")
                self.assertEqual(persisted, finalized)
                self.assertEqual(read_json(folder / "result.json")["verdict"], "fail")
                self.assertEqual(persisted["schema"], "chipcae.vv_real_case_run/0.2")
                for check in ("W3", "W5"):
                    self.assertIn(check, persisted["checks"])
                    if check == null_check:
                        self.assertIsNone(persisted["checks"][check])
                        self.assertIn("checks." + check, persisted["missing"])
                    else:
                        self.assertIs(persisted["checks"][check], False)
                        self.assertNotIn("checks." + check, persisted["missing"])
                if null_check is None:
                    self.assertIs(persisted["checks"]["C9"], True, persisted["missing"])
                    self.assertTrue(all(value is True for check, value in persisted["checks"].items()
                                        if check not in ("W3", "W5")))

    def test_w4_zero_rhs_does_not_use_primary_linear_gate_and_retains_exact_assertions(self):
        self.assertTrue(callable(getattr(driver, "_check_femvem_linear", None)),
                        "missing FEM/VEM linear convergence gate")
        for fault in (None, "vertex_T", "cell_T", "U", "summary_T", "summary_U", "warpage"):
            with self.subTest(fault=fault):
                run = make_run(self.root / "uniform", mechanics=FEMVEM,
                               vem_linear=dict(VEM_LINEAR, rhs_norm=0., residual_norm=0.))
                self.edit_manifest(lambda m: [q.update(value=298.15 if q["name"] == "T_max" else 0.)
                                             for q in m["summary"]], run)
                with self.h5py.File(vtk_path(run), "r+") as output:
                    for block in ("hex", "cut"):
                        output[f"VTKHDF/{block}/PointData/T"][...] = 298.15
                        output[f"VTKHDF/{block}/CellData/T_cell"][...] = 298.15
                    if fault in ("vertex_T", "cell_T", "U"):
                        path = {"vertex_T": "PointData/T", "cell_T": "CellData/T_cell", "U": "PointData/U"}[fault]
                        data = output["VTKHDF/hex/" + path]
                        if fault == "U":
                            data[0, 2] = 1e-30
                        else:
                            data[0] = 298.15 + 5 * math.ulp(298.15)
                if fault in ("summary_T", "summary_U", "warpage"):
                    key = {"summary_T": "T_max", "summary_U": "U_mag_max", "warpage": "warpage_pv"}[fault]
                    self.edit_manifest(lambda m: next(q for q in m["summary"] if q["name"] == key)
                                       .update(value=298.15 + 5 * math.ulp(298.15) if key == "T_max" else 1e-30), run)
                events = driver.decode_events(run / "events.bin")
                with patch.object(driver, "_check_femvem_linear", side_effect=AssertionError(
                        "W4 zero RHS is outside the primary convergence gate")):
                    self.assertIs(self.mechanics_call("_check_w4", run, events, 298.15), fault is None)


if __name__ == "__main__":
    # Keep passing counts and dependency skips within CTest's 1024-byte CI output limit.
    unittest.main(argv=[sys.argv[0]], verbosity=1)
