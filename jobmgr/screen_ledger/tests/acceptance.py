"""I25@3.2 functional acceptance. Adapter actions are private test controls, not wire keys."""
import argparse
import copy
import hashlib
import importlib.util
import json
import math
import resource
import selectors
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).parent
spec = importlib.util.spec_from_file_location("fixtures", HERE.parent / "fixtures/generate.py")
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)
CASES = {}
WINDOW = 930


def case(name):
    def register(fn):
        if name in CASES:
            raise RuntimeError("duplicate case: " + name)
        CASES[name] = fn
        return fn
    return register


def equal(actual, expected, context):
    if actual != expected:
        raise AssertionError(f"{context}: expected {expected!r}, got {actual!r}")


def subset(actual, expected, context):
    for key, value in expected.items():
        if key not in actual:
            raise AssertionError(f"{context}.{key}: expected {value!r}; got {actual!r}")
        equal(actual[key], value, context + "." + key)


class Observation(dict):
    def __missing__(self, key):
        raise AssertionError(f"required production observation {key!r} absent: {dict(self)!r}")


class Subject:
    def __init__(self, executable, root):
        self.root = Path(root)
        self.trace = []
        self.bytes = 0
        self.p = subprocess.Popen([executable], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=(self.root / "subject.stderr").open("w"), text=True,
                                  bufsize=1)
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.p.stdout, selectors.EVENT_READ)

    def rpc(self, action, **payload):
        request = json.dumps(dict(action=action, **payload), ensure_ascii=False, allow_nan=False)
        self.bytes += len(request.encode()) + 1
        self.p.stdin.write(request + "\n")
        self.p.stdin.flush()
        if not self.selector.select(WINDOW):
            raise AssertionError("adapter timed out: " + action)
        line = self.p.stdout.readline()
        self.bytes += len(line.encode())
        reply = json.loads(line, object_hook=Observation)
        self.trace.append(dict(action=action, input=payload, output=reply))
        return reply

    def setup(self, **controls):
        # Controls install synthetic read-only verifier/clock/fault hooks only. Never grant
        # production execution rights to the C1/a/b fixture capabilities.
        controls.setdefault("signed_fixture", "independent-test-double")
        self.rpc("open", root=str(self.root / "ledger"), test_executor=True, **controls)

    def cmd(self, command):
        return self.rpc("handle", raw=json.dumps(command, ensure_ascii=False))

    def event(self, name, **fields):
        return self.rpc("poll", evidence=name, **fields)

    def observe(self, **want):
        subset(self.rpc("observe"), want, "ledger observation")

    def reopen(self):
        before = self.rpc("observe")
        self.rpc("close")
        self.rpc("open", root=str(self.root / "ledger"), recover_only=True)
        after = self.rpc("observe")
        for key in ("dispatches", "real_entries"):
            equal(after[key], before[key], "reopen adds zero " + key)
        return after

    def close(self):
        self.p.stdin.close()
        try:
            rc = self.p.wait(timeout=5)
            equal(rc, 0, "adapter exit")
        finally:
            if self.p.poll() is None:
                self.p.kill()
                self.p.wait()
            self.selector.close()
            self.p.stdout.close()
            (self.root / "trace.json").write_text(json.dumps(self.trace, ensure_ascii=False,
                                                           indent=2) + "\n")


def error(reply, code, kind, ident, field):
    expected = dict(code=code, affected_object={"type": kind, "id": ident}, field=field)
    subset(reply, expected, "structured rejection")
    if not reply.get("errors"):
        raise AssertionError("missing errors[]")
    subset(reply["errors"][0], expected, "primary error")
    for key in ("reason", "next_action", "scope"):
        if not reply.get(key):
            raise AssertionError("missing diagnostic " + key)


def target(op, request="C1"):
    return dict(schema="screen/1", project_id="P", request_id=request, op=op,
                task_id="T", attempt_id="A1", generation="G1")


@case("requests/idempotent-conflict-before-busy")
def request_identity(s):
    s.setup()
    command = fixtures.command()
    first = s.cmd(command)
    subset(first, dict(status="accepted", attempt_no=1), "first submit")
    equal(s.cmd(command), first, "same request returns original attempt")
    s.observe(dispatches=1, real_entries=1)
    command["budget"]["mesh_cells"] += 1
    error(s.cmd(command), "REQUEST_CONFLICT", "request", "Q1", "/request_id")
    s.observe(dispatches=1, real_entries=1, reserved=1, published=0)


@case("requests/status-first-reply-durable")
def status_first_reply(s):
    s.setup()
    s.cmd(fixtures.command())
    command = target("status", "S1")
    first = s.cmd(command)
    subset(first, {"status": "accepted"}, "initial status")
    s.cmd(target("cancel", "C1"))
    equal(s.cmd(command), first, "status replay after cancellation")
    s.reopen()
    equal(s.cmd(command), first, "status replay after reopen")
    changed = dict(command, generation="G2")
    error(s.cmd(changed), "REQUEST_CONFLICT", "request", "S1", "/request_id")
    s.observe(dispatches=1, real_entries=1, stop_requests=1)


@case("vectors/uncached-nondefault-preview")
def uncached_preview(s):
    s.setup()
    s.rpc("set_selection", selection_pc="GMG-z-B")
    command = fixtures.command()
    snapshot = copy.deepcopy(json.loads((HERE.parent / "fixtures/vectors.json").read_text())["preview_snapshot"])
    snapshot["selection"]["settings"]["pc"] = "GMG-z-B"
    raw = (HERE.parent / "fixtures/case-v3.json").read_text()
    hashes = s.rpc("canonical", case_bytes=raw, snapshot=snapshot, command=command)
    command["preview_sha256"] = hashes["preview_sha256"]
    subset(s.cmd(command), {"status": "accepted"}, "valid uncached nondefault preview")
    s.observe(dispatches=1, real_entries=1, reserved=1)


@case("requests/concurrent-durable-busy")
def concurrent(s):
    s.setup()
    replies = s.rpc("concurrent_handles", commands=[fixtures.command(request_id="Q1"),
                                                    fixtures.command(request_id="Q2")])
    equal(sorted(x["status"] for x in replies["replies"]), ["accepted", "rejected"],
          "exactly one concurrent winner")
    loser = next(x for x in replies["replies"] if x["status"] == "rejected")
    error(loser, "BUSY", "task", "T", "/op")
    s.event("complete-and-release")
    s.reopen()
    equal(s.cmd(fixtures.command(request_id=loser["request_id"])), loser, "durable BUSY")
    s.observe(dispatches=1, real_entries=1, queued=0)


@case("requests/reads-and-cancel-while-busy")
def reads(s):
    s.setup()
    s.cmd(fixtures.command())
    s.cmd(target("status", "S1"))
    s.cmd(dict(schema="screen/1", project_id="P", request_id="O1", op="reopen"))
    cancel = target("cancel")
    subset(s.cmd(cancel), {"status": "cancelling"}, "cancel bypasses BUSY")
    s.cmd(cancel)
    s.cmd(target("cancel", "C2"))
    s.observe(dispatches=1, real_entries=1, stop_requests=1, publication_barrier=True)


@case("ledger/alias-strategy-reopen-no-credit")
def aliases(s):
    s.setup(aliases={"alias-T": "T"})
    s.cmd(fixtures.command())
    s.event("valid-start-and-confirmation")
    s.event("failed-exit-clean-tree")
    s.reopen()
    command = fixtures.command(request_id="Q2")
    command.update(task_id="alias-T")
    command["budget"]["heat_solves"] = 10
    error(s.cmd(command), "BUDGET_EXCEEDED", "task", "T", "/budget/heat_solves")
    s.observe(dispatches=1, real_entries=1, spent=1)


@case("ledger/formal-revokes-before-budget-preview-preserves")
def revoke(s):
    s.setup(published_previous=True, server_heat_solves=0)
    preview = fixtures.command("preview", "P0")
    s.cmd(preview)
    s.observe(previous_active=True)
    command = fixtures.command()
    command.update(design_id="V2", design_parent_id="V1")
    error(s.cmd(command), "BUDGET_EXCEEDED", "task", "T", "/budget/heat_solves")
    s.observe(previous_active=False, dispatches=0, real_entries=0, reserved=0)


# Each row is a clean original task. Counts are independent observer facts, never C self-report.
FAULT_ROWS = [
    ("cancel-before-intent", "NOT_CALLED", 0, 0, 0, 0),
    ("crash-after-reserve", "CALL_UNKNOWN", 1, None, 0, 0),
    ("intent-only", "CALL_UNKNOWN", 1, None, 0, 0),
    ("spawn-fails", "CALL_UNKNOWN", 1, None, 1, 0),
    ("entry-interrupted", "CALL_UNKNOWN", 1, None, 1, 0),
    ("start-half-write", "CALL_UNKNOWN", 1, None, 1, 1),
    ("start-install-fails", "CALL_UNKNOWN", 1, None, 1, 1),
    ("start-file-sync-fails", "CALL_UNKNOWN", 1, None, 1, 1),
    ("start-dir-sync-fails", "CALL_UNKNOWN", 1, None, 1, 1),
    ("confirmation-missing", "CALL_UNKNOWN", 1, None, 1, 1),
    ("start-missing", "CALL_UNKNOWN", 1, None, 1, 1),
    ("confirmation-unsynced", "CALL_UNKNOWN", 1, None, 1, 1),
    ("wrong-pid", "CALL_UNKNOWN", 1, None, 1, 1),
    ("wrong-instance", "CALL_UNKNOWN", 1, None, 1, 1),
    ("wrong-binding", "CALL_UNKNOWN", 1, None, 1, 1),
    ("wrong-original-digest", "CALL_UNKNOWN", 1, None, 1, 1),
    ("valid-start-kill", "CALLED", 0, 1, 1, 1),
    ("valid-start-solve-fails", "CALLED", 0, 1, 1, 1),
    ("valid-start-timeout", "CALLED", 0, 1, 1, 1),
    ("valid-start-cancel", "CALLED", 0, 1, 1, 1),
    ("valid-start-verification-fails", "CALLED", 0, 1, 1, 1),
    ("receipt-abnormal-exit", "CALLED", 0, 1, 1, 1),
    ("receipt-descendant-alive", "CALLED", 0, 1, 1, 1),
    ("receipt-lock-unknown", "CALLED", 0, 1, 1, 1),
    ("receipt-before-index-crash", "CALLED", 0, 1, 1, 1),
]
for row in FAULT_ROWS:
    @case("fault/" + row[0])
    def fault(s, row=row):
        name, state, reserved, spent, dispatches, entries = row
        s.setup(fault=name)
        s.cmd(fixtures.command())
        s.event("drive-to-injection")
        s.observe(call_state=state, reserved=reserved, spent=spent, dispatches=dispatches,
                  real_entries=entries, published=0, result_id=None,
                  reserved_cells=24 if reserved else 0, spent_cells=24 if spent else spent)
        before = s.rpc("observe")
        after = s.reopen()
        for key in ("sequence", "reserved", "spent", "reserved_cells", "spent_cells",
                    "published", "attempt_no"):
            equal(after[key], before[key], "recovery preserves " + key)
        if state == "CALL_UNKNOWN":
            s.cmd(fixtures.command(request_id="Q2"))
            s.observe(dispatches=dispatches, real_entries=entries, reserved=1)


@case("evidence/failed-consumption-settles-once")
def consumption(s):
    s.setup(fault="consumption-commit")
    s.cmd(fixtures.command())
    s.event("valid-start-and-confirmation")
    s.observe(reserved=1, spent=None, published=0)
    s.reopen()
    s.event("valid-start-and-confirmation")
    s.event("valid-start-and-confirmation")
    s.observe(reserved=0, spent=1, debit_transactions=1, real_entries=1, dispatches=1)


@case("evidence/late-original-not-new-generation")
def late(s):
    s.setup(fault="confirmation-missing")
    s.cmd(fixtures.command())
    s.event("freeze-and-switch-generation", generation="G2")
    s.event("late-original-start-and-confirmation", generation="G1")
    s.event("late-original-receipt", generation="G1")
    s.observe(reserved=0, spent=1, generation="G2", published=0, dispatches=1, real_entries=1)
    error(s.cmd(dict(schema="screen/1", project_id="P", request_id="R", op="read",
                     result_id="old-result", field={"generation": "G1"})),
          "STALE_FIELD", "result", "old-result", "/field/generation")


BOUNDARIES = ["mkdir-parent-sync", "request-decision", "reservation", "intent",
              "start", "confirmation", "consumption", "sealed-copy", "result-index",
              "cancellation-barrier"]
for boundary in BOUNDARIES:
    for failure in ("short-write", "file-sync", "close", "exclusive-install", "directory-sync",
                    "process-death"):
        @case(f"durability/{boundary}/{failure}")
        def persistence(s, boundary=boundary, failure=failure):
            s.setup(fault={"boundary": boundary, "failure": failure})
            reply = s.cmd(fixtures.command())
            if reply.get("status") == "rejected":
                # A rejected first reply must not leave an active reservation behind.
                s.observe(reserved=0, busy=False)
            s.event("drive-to-injection")
            before = s.rpc("observe")
            subset(before, {"published": 0, "result_id": None}, "no partial publication")
            if boundary in ("mkdir-parent-sync", "request-decision", "reservation", "intent"):
                subset(before, {"dispatches": 0, "real_entries": 0}, "intent before handoff")
            s.reopen()
            s.observe(dispatches=before["dispatches"], real_entries=before["real_entries"])
            s.event("repeat-evidence")
            after = s.rpc("observe")
            if after.get("spent") == 1:
                subset(after, {"debit_transactions": 1}, "exactly once debit")


def _decision(reply):
    return (reply.get("status"), reply.get("attempt_id"), reply.get("code"))


# Failures after the reservation is durable but before handoff is authorised: the attempt
# provably never reached the executor, so the reservation is returned in the same
# transaction that records the rejected reply.
for boundary in ("input-snapshot", "intent", "execution-request"):
    for failure in ("short-write", "file-sync", "exclusive-install"):
        @case(f"reply-consistency/pre-handoff/{boundary}/{failure}")
        def pre_handoff(s, boundary=boundary, failure=failure):
            s.setup(fault={"boundary": boundary, "failure": failure})
            first = s.cmd(fixtures.command())
            subset(first, {"status": "rejected", "code": "PERSISTENCE_FAILED"}, "first reply")
            empty = dict(reserved=0, reserved_cells=0, busy=False, call_state="NOT_CALLED",
                         dispatches=0, real_entries=0, spent_total=0, debit_transactions=0)
            s.observe(**empty)
            equal(_decision(s.cmd(fixtures.command())), _decision(first), "same request replay")
            s.reopen()
            s.observe(**empty)
            equal(_decision(s.cmd(fixtures.command())), _decision(first),
                  "same request replay after restart")
            s.observe(**empty)
            later = s.cmd(fixtures.command(request_id="Q2"))
            subset(later, {"status": "accepted"}, "later legal request")
            s.observe(reserved=1, busy=True, dispatches=1)


# An installation that linked but could not sync its directory leaves the store uncertain
# until reopen, so the return transaction cannot be written. The durable reservation then
# stays frozen as CALL_UNKNOWN (README durability rule) and every answer must say so.
for boundary in ("input-snapshot", "intent", "execution-request"):
    @case(f"reply-consistency/pre-handoff-uncertain/{boundary}/directory-sync")
    def pre_handoff_uncertain(s, boundary=boundary):
        s.setup(fault={"boundary": boundary, "failure": "directory-sync"})
        first = s.cmd(fixtures.command())
        if first.get("status") == "rejected" or not first.get("attempt_id"):
            raise AssertionError("durable reservation answered as rejected: %r" % (first,))
        frozen = dict(reserved=1, busy=True, call_state="CALL_UNKNOWN", dispatches=0,
                      real_entries=0, spent_total=0, debit_transactions=0)
        s.observe(**frozen)
        equal(_decision(s.cmd(fixtures.command())), _decision(first), "same request replay")
        s.reopen()
        s.observe(**frozen)
        equal(_decision(s.cmd(fixtures.command())), _decision(first),
              "same request replay after restart")
        subset(s.cmd(fixtures.command(request_id="Q2")), {"status": "rejected", "code": "BUSY"},
               "later request while frozen")
        s.observe(**frozen)


# Failures once handoff may have reached the executor: execution is uncertain, so the
# reservation stays frozen and no reply may claim rejection or release it.
for boundary in ("handoff", "process-identity"):
    for failure in ("short-write", "directory-sync"):
        @case(f"reply-consistency/post-handoff/{boundary}/{failure}")
        def post_handoff(s, boundary=boundary, failure=failure):
            s.setup(fault={"boundary": boundary, "failure": failure})
            first = s.cmd(fixtures.command())
            if first.get("status") == "rejected" or not first.get("attempt_id"):
                raise AssertionError("uncertain execution answered as rejected: %r" % (first,))
            s.observe(reserved=1, busy=True, call_state="CALL_UNKNOWN")
            equal(_decision(s.cmd(fixtures.command())), _decision(first), "same request replay")
            before = s.rpc("observe")
            # A handoff record that linked before its directory sync failed is durable, so a
            # restart may see it; it must never add a launch or release the reservation.
            s.rpc("close")
            s.rpc("open", root=str(s.root / "ledger"), recover_only=True)
            after = s.rpc("observe")
            if after["dispatches"] > 1 or after["real_entries"] != before["real_entries"]:
                raise AssertionError("restart added execution: %r -> %r" % (before, after))
            subset(after, {"reserved": 1, "busy": True, "call_state": "CALL_UNKNOWN"},
                   "frozen after restart")
            equal(_decision(s.cmd(fixtures.command())), _decision(first),
                  "same request replay after restart")
            subset(s.cmd(fixtures.command(request_id="Q2")), {"status": "rejected", "code": "BUSY"},
                   "later request while frozen")
            s.observe(reserved=1, dispatches=after["dispatches"])


for winner in ("cancel", "publish"):
    @case("publication/race-" + winner)
    def publication_race(s, winner=winner):
        s.setup(pause_before="publication-commit")
        s.cmd(fixtures.command())
        s.event("valid-start-and-confirmation")
        s.event("verified-receipt-normal-exit-clean-tree-unlocked")
        if winner == "cancel":
            s.cmd(target("cancel"))
        committed = s.event("release-publication")
        result = s.cmd(target("cancel", "C2"))
        if winner == "publish":
            subset(result, {"status": "completed"}, "publish-first cancellation")
            equal(result["result_id"], committed["result_id"], "same result")
        else:
            s.observe(published=0, result_id=None, stop_requests=1)
        s.observe(reserved=0, spent=1, real_entries=1, dispatches=1)


for failure in ("pre-commit", "lost-response", "corrupt-readback", "receipt-and-failure",
                "replaced-attachment", "swapped-mesh", "missing-die", "wrong-signature"):
    @case("publication/" + failure)
    def publish_failure(s, failure=failure):
        s.setup(fault="publication-" + failure)
        s.cmd(fixtures.command())
        s.event("valid-start-and-confirmation")
        s.event("verified-receipt-normal-exit-clean-tree-unlocked")
        first = s.rpc("observe")
        s.reopen()
        retry = s.cmd(fixtures.command())
        if failure == "lost-response":
            equal(retry["result_id"], first["result_id"], "committed ID survives lost response")
            s.observe(published=1, result_readbacks=1)
        else:
            s.observe(published=0, queryable=False)
            if failure == "corrupt-readback":
                error(s.cmd(dict(schema="screen/1", project_id="P", request_id="R", op="read",
                                 result_id=first["result_id"])),
                      "RESULT_UNAVAILABLE", "result", first["result_id"], "/result_id")
        s.observe(spent=1, reserved=0, dispatches=1, real_entries=1, eligible=False)


for dimension, values in {
    "versions": [(1, True), (32, True), (33, False)],
    "input_bytes": [(1048576, True), (1048577, False)],
    "structured_cells": [(1000000, True), (1000001, False)],
    "hmm_cells": [(53000, True), (53001, False)],
    "cumulative_cells": [(0, False)],
    "checked_product": [(9007199254740992, False)],
    "server_heat_solves": [(0, False)],
    "resource_cells": [(23, False)],
}.items():
    for value, permitted in values:
        @case(f"limits/{dimension}/{value}")
        def limits(s, dimension=dimension, value=value, permitted=permitted):
            s.setup(boundary_fixture={"dimension": dimension, "value": value})
            reply = s.cmd(fixtures.command())
            if permitted:
                subset(reply, {"status": "accepted"}, "legal boundary with all other gates met")
            else:
                error(reply, "BUDGET_EXCEEDED", "task", "T", "/budget/heat_solves"
                      if dimension == "server_heat_solves" else "/budget/mesh_cells")
                s.observe(dispatches=0, real_entries=0, reserved=0, published=0)


@case("ledger/attempts-monotone-across-versions")
def attempts(s):
    s.setup()
    ids = set()
    for version in range(1, 33):
        command = fixtures.command(request_id=f"Q{version}")
        command.update(design_id=f"V{version}", design_parent_id=f"V{version-1}" if version > 1 else None)
        reply = s.cmd(command)
        equal(reply.get("attempt_no"), version, "attempt_no never recycled")
        if reply["attempt_id"] in ids:
            raise AssertionError("attempt ID reused")
        ids.add(reply["attempt_id"])
        s.event("valid-start-and-confirmation")
        s.event("failed-exit-clean-tree")
        s.reopen()
    s.observe(dispatches=32, real_entries=32, spent_total=32)


@case("canonical/fixed-digests-trailing-lf")
def digests(s):
    raw = (fixtures.ROOT / "case-v3.json").read_bytes()
    equal(raw[-1:], b"\n", "fixture includes exact final LF")
    equal(hashlib.sha256(raw).hexdigest(),
          "d962902d4b04ecd1b182a165d296cddc836e88a73c8681355de5fdebea016b28", "source bytes")
    v = fixtures.load("vectors.json")
    got = s.rpc("canonical", case_bytes=raw.decode(), snapshot=v["preview_snapshot"],
                command=fixtures.command())
    subset(got, dict(source_hash=v["submit_without_case"]["source_hash"],
                     input_hash=v["submit_without_case"]["input_hash"],
                     physics_hash=v["submit_without_case"]["physics_hash"],
                     selection_mesh_sig=v["selection_mesh_sig"],
                     preview_sha256=v["submit_without_case"]["preview_sha256"],
                     command_hash=v["command_hash"]), "frozen §6.1 vectors")
    v["preview_snapshot"]["selection"]["settings"]["pc"] = "GMG-z-B"
    alternate = s.rpc("canonical", case_bytes=raw.decode(), snapshot=v["preview_snapshot"],
                      command=fixtures.command())
    subset(alternate, dict(preview_sha256="b58c106e8848501fd0454b80fcab0feef04cf76495956530f8d42afda4ab5336",
                           command_hash="71f6df5131e0e19efab32a5e60688c6cb5ad3c83949e8e769b8de58bf7d7ab49"), "P1 alternate")


@case("vectors/P1")
def p1(s):
    s.setup()
    p0 = fixtures.command("preview", "P0")
    first = s.cmd(p0)
    equal(first.get("preview_sha256"),
          "4176eb1f5d4f2eb1e181c05f333b90fe2336da7d0a1ddeee617689f73eb4dcc1", "P0")
    s.rpc("set_selection", selection_pc="GMG-z-B")
    second = s.cmd(fixtures.command("preview", "P1"))
    equal(second.get("preview_sha256"),
          "b58c106e8848501fd0454b80fcab0feef04cf76495956530f8d42afda4ab5336", "P1")
    command = fixtures.command()
    s.cmd(command)
    command["preview_sha256"] = second["preview_sha256"]
    error(s.cmd(command), "REQUEST_CONFLICT", "request", "Q1", "/request_id")
    s.observe(dispatches=1, real_entries=1, reserved=1)


for field, value in (("axes_m.x", [0, 0.00004, 0.00016, 0.00024, 0.00032]),
                     ("settings.pc", "GMG-z-B"), ("settings.tolerances.rtol", "changed"),
                     ("settings.transfer", []), ("settings.process.threads", 2),
                     ("settings.process.ranks", 2),
                     ("selection_constraints.resolution_mode", "inlayer_refined")):
    for phase in ("execute", "construction", "readback"):
        @case(f"vectors/P2/{phase}/{field}")
        def p2(s, field=field, value=value, phase=phase):
            s.setup(tamper={"phase": phase, "field": field, "value": value},
                    rehash_outer_files=True)
            s.cmd(fixtures.command())
            s.event("valid-start-and-confirmation")
            reply = s.event("verified-receipt-normal-exit-clean-tree-unlocked")
            equal(reply.get("code"), "INTEGRITY_FAILED", "sealed plan versus actual drift")
            s.observe(published=0, eligible=False)


@case("vectors/K1")
def k1(s):
    s.setup(method_locks={"cc_struct_tpfa/1": "a" * 64, "fvm_hmm_face/1": "b" * 64})
    for method, lock in (("cc_struct_tpfa/1", "a" * 64), ("fvm_hmm_face/1", "b" * 64)):
        reply = s.cmd(dict(schema="screen/1", project_id="P", request_id=method,
                           op="capabilities", generation="G1", method=method))
        equal(reply.get("checker_lock_sha256"), lock, "lookup uses method and version")
    for corruption in ("duplicate-method-key", "foreign-method-row", "missing-dual-signature",
                       "two-lock-digests"):
        s.rpc("replace_trusted_lock_fixture", corruption=corruption)
        reply = s.cmd(fixtures.command("preview", corruption))
        equal(reply.get("status"), "rejected", "ambiguous method locks fail closed")
    s.observe(dispatches=0, real_entries=0)


for layer in ("top", "methods", "preview", "submit", "execute", "model", "attachment",
              "receipt-check", "readback-index", "whole-chain"):
    @case("vectors/K2/" + layer)
    def k2(s, layer=layer):
        s.setup(tamper={"layer": layer, "checker_lock_sha256": "b" * 64},
                external_lock_sha256="a" * 64, rehash_outer_files=True)
        s.cmd(fixtures.command())
        reply = s.event("drive-to-injection")
        equal(reply.get("code"), "INTEGRITY_FAILED", "independent lock detects substitution")
        s.observe(published=0, eligible=False)


@case("vectors/M1")
def m1(s):
    s.setup()
    command = fixtures.command("preview", "M1")
    material = command["case"]["materials"][0]
    material["k_W_mK"] = {"kind": "diag3", "value": [12, 12, 12]}
    # The complete material evidence is supplied by the synthetic evidence factory,
    # not inferred from tensor values or a successful solve.
    s.rpc("install_material_evidence", material_id="M1", layout=None, source="synthetic-A")
    reply = s.cmd(command)
    equal(reply.get("status"), "previewed", "diag3 with complete evidence round trips")
    subset(reply["definition"], {"layout": None}, "layout provenance")
    if not reply["definition"].get("recovery"):
        raise AssertionError("material recovery evidence was dropped")
    s.rpc("remove_material_evidence", material_id="M1")
    command["request_id"] = "M1-missing"
    equal(s.cmd(command).get("code"), "INPUT_INVALID", "missing material evidence")


@case("vectors/M2")
def m2(s):
    s.setup(material_block={"block_id": 17, "layer_id": "L1", "material_id": "M2",
                            "rect_um": [80, 0, 160, 160]}, complete_material_evidence=True)
    s.cmd(fixtures.command())
    table = s.event("constructed-material-table")
    subset(table, {"block_source_ids": [0, 17, 0, 0, -1, -1, 0],
                   "block_bounds": [[0, 1, 0, 2, 0, 1], [1, 2, 0, 2, 0, 1],
                                    [2, 4, 0, 2, 0, 1], [0, 4, 2, 3, 0, 1],
                                    [0, 2, 0, 2, 1, 2], [2, 4, 0, 2, 1, 2],
                                    [0, 4, 2, 3, 1, 2]], "material_block_die_id": None}, "M2")


@case("vectors/M3")
def m3(s):
    s.setup(complete_material_evidence=True)
    command = fixtures.command("preview", "M3-A")
    s.rpc("install_material_evidence", material_id="M1", source="synthetic-A")
    first = s.cmd(command)
    s.rpc("install_material_evidence", material_id="M1", source="synthetic-B")
    command["request_id"] = "M3-B"
    second = s.cmd(command)
    for field in ("input_hash", "preview_sha256", "command_hash", "model_hash"):
        if first[field] == second[field]:
            raise AssertionError("source-only material change did not rebind " + field)
    equal(first["physics_hash"], second["physics_hash"], "same physical values")
    s.observe(dispatches=0, real_entries=0, reserved=0)


for missing in ("boundary-input", "boundary-output", "independent-log", "solver-signature",
                "verifier-signature", "matching-sha256", "predeclared-equivalence", "machine-version"):
    @case("vectors/E1/" + missing)
    def e1(s, missing=missing):
        s.setup(missing_lock_evidence=missing, signed_fixture=None)
        reply = s.cmd(dict(schema="screen/1", project_id="P", request_id="E1",
                           op="capabilities", generation="G1", method="cc_struct_tpfa/1"))
        equal(reply.get("code"), "UNSUPPORTED", "no executable capability without dual signatures")
        s.observe(executable_capabilities=[], screen_sources_pass=False, eligible=False,
                  dispatches=0, real_entries=0)


@case("canonical/non-square-empty-zero-neighbor")
def order(s):
    fixture = fixtures.load("non-square-index.json")
    got = s.rpc("ordering", fixture=fixture, case=fixtures.load("case-v3.json"))
    subset(got, {"v3_indices": list(range(24)),
                 "prototype_indices": [0, 1, 2, 3, 12, 13, 14, 15, 4, 5, 6, 7,
                                       16, 17, 18, 19, 8, 9, 10, 11, 20, 21, 22, 23],
                 "die_ids": ["D1", "D2"], "D2_power_W": 0, "D2_spots": [], "probes": []},
           "ordering and zero-power geometry preserved")


INVALID = [
    ("duplicate-key", '{"schema":"screen/1","schema":"screen/1","project_id":"P","request_id":"Q1","op":"reopen"}', "INPUT_INVALID", "/schema"),
    ("unknown-version", '{"schema":"screen/9","project_id":"P","request_id":"Q1","op":"reopen"}', "UNSUPPORTED", "/schema"),
    ("missing-schema", '{"project_id":"P","request_id":"Q1","op":"reopen"}', "INPUT_INVALID", "/schema"),
    ("unknown-op", '{"schema":"screen/1","project_id":"P","request_id":"Q1","op":"surprise"}', "UNSUPPORTED", "/op"),
    ("unknown-key", '{"schema":"screen/1","project_id":"P","request_id":"Q1","op":"reopen","surprise":1}', "INPUT_INVALID", "/surprise"),
    ("empty-file", '', "INPUT_INVALID", ""),
]
for name, raw, code, field in INVALID:
    @case("protocol/" + name)
    def malformed(s, raw=raw, code=code, field=field):
        s.setup()
        error(s.rpc("handle", raw=raw), code, "envelope", "Q1" if raw else None, field)
        s.observe(dispatches=0, real_entries=0, sequence=0, reserved=0, published=0)


for corruption in ("empty-dies", "all-zero", "NaN", "Inf", "negative-volume", "duplicate-id",
                   "duplicate-logical-file", "unknown-error-code", "unknown-method", "unknown-tensor",
                   "missing-temperature-reference", "missing-preview", "missing-method"):
    @case("reject/" + corruption)
    def reject(s, corruption=corruption):
        s.setup()
        reply = s.rpc("corrupted_command", command=fixtures.command(), corruption=corruption)
        subset(reply, {"status": "rejected"}, corruption)
        if corruption == "missing-temperature-reference":
            equal(reply["code"], "REFERENCE_MISSING", corruption)
        elif corruption in ("unknown-method", "unknown-tensor", "unknown-error-code"):
            equal(reply["code"], "UNSUPPORTED", corruption)
        else:
            equal(reply["code"], "INPUT_INVALID", corruption)
        s.observe(dispatches=0, real_entries=0, reserved=0, published=0)


LEGACY_FIELDS = ["model_hash", "selection_mesh_sig", "native_mesh_sig", "reuse",
                 "checker_version", "verification_version", "checker_lock_sha256", "call_state",
                 "start", "confirmation", "method", "material_signature"]
for missing in [*LEGACY_FIELDS, "all"]:
    @case("history/delete-" + missing)
    def history(s, missing=missing):
        root = s.root / "legacy"
        root.mkdir()
        record = fixtures.legacy()
        deleted = LEGACY_FIELDS if missing == "all" else [missing]
        for field in deleted:
            del record[field]
        (root / "manifest.json").write_text(json.dumps(record) + "\n")
        before = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in root.iterdir()}
        s.setup()
        s.rpc("history_reopen", path=str(root))
        listing = s.rpc("history_list")
        equal(listing.get("native_ids"), ["native-old-7"], "preserve original ID")
        summary = s.rpc("history_summary", native_id="native-old-7")
        for field in deleted:
            equal(summary["values"][field], None, "missing history " + field)
            item = summary["missing"][field]
            subset(item, {"field": field, "source": "manifest.json"}, "missing provenance")
            if not item.get("reason"):
                raise AssertionError("missing history reason")
        equal(before, {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in root.iterdir()},
              "production history path must not modify any original bytes")
        s.observe(dispatches=0, real_entries=0, created_result_ids=0, created_assessment_ids=0)
        s.rpc("new_receipt_missing", fields=deleted)
        s.observe(published=0, legacy_fallbacks=0)


for gate, threshold, inclusive in (("residual", 3e-10, True), ("cell", 1e-8, False),
                                    ("global", 1e-9, False), ("side-x-", 1e-9, False),
                                    ("side-x+", 1e-9, False), ("side-y-", 1e-9, False),
                                    ("side-y+", 1e-9, False)):
    for sign in (1, -1):
        @case(f"gates/{gate}/{sign}")
        def gates(s, gate=gate, threshold=threshold, inclusive=inclusive, sign=sign):
            values = [sign * math.nextafter(threshold, 0), sign * threshold,
                      sign * math.nextafter(threshold, math.inf)]
            expected = ["PASS", "PASS" if inclusive else "FAIL", "FAIL"]
            got = s.rpc("numeric_gate", gate=gate, values=[v.hex() for v in values])
            equal(got.get("verdicts"), expected, "original precision strictness " + gate)


@case("gates/opposing-sides-and-unresolved")
def unverified(s):
    got = s.rpc("numeric_gate", gate="four-sides", values=["0x1p-28", "-0x1p-28", "0x0p+0", "0x0p+0"])
    equal(got.get("verdict"), "FAIL", "opposing violations cannot cancel")
    got = s.rpc("numeric_gate", gate="unresolved-engineering-threshold", values=["0x0p+0"])
    subset(got, {"verdict": "UNVERIFIED", "eligible": False}, "no invented engineering tolerance")
    if not got.get("source") or not got.get("reason"):
        raise AssertionError("UNVERIFIED requires source and missing reason")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--subject", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    expected = (HERE / "expected-cases.txt").read_text().splitlines()
    equal(len(expected), len(set(expected)), "expected IDs unique")
    equal(sorted(CASES), sorted(expected), "expected/discovered IDs exact")
    args.output.mkdir(parents=True, exist_ok=True)
    executed, failed = [], []
    began = time.monotonic()
    for name, fn in CASES.items():
        start = time.monotonic()
        with tempfile.TemporaryDirectory(prefix="case-", dir=args.output) as directory:
            subject = Subject(args.subject, directory)
            try:
                fn(subject)
                print("PASS: " + name, flush=True)
            except Exception as exc:
                failed.append(name)
                print(f"FAIL: {name}: {type(exc).__name__}: {exc}", flush=True)
            finally:
                executed.append(name)
                try:
                    subject.close()
                except Exception as exc:
                    if name not in failed:
                        failed.append(name)
                    print(f"FAIL: {name}: adapter cleanup: {exc}", flush=True)
                dest = args.output / (name.replace("/", "__") + ".json")
                dest.write_text(json.dumps(dict(case=name, seconds=time.monotonic()-start,
                    exchange_bytes=subject.bytes, trace=subject.trace), ensure_ascii=False) + "\n")
    equal(sorted(executed), sorted(expected), "expected/executed IDs exact")
    equal(len(executed), len(set(executed)), "each case executed exactly once")
    report = dict(expected=len(expected), discovered=len(CASES), executed=len(executed),
                  failed=len(failed), skipped=0, failed_cases=failed,
                  seconds=time.monotonic()-began, peak_rss_native=resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss,
                  engineering_acceptance="UNVERIFIED", executable_capabilities=False)
    (args.output / "summary.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report), flush=True)
    return int(bool(failed))


if __name__ == "__main__":
    sys.exit(main())
